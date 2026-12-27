#include "integration/ExternalGameContext.h"

#include <QJsonObject>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QReadLocker>
#include <QTimer>
#include <QWriteLocker>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace integration
{
struct ProcessReport
{
    QDateTime latestStartUtc;
    std::atomic_bool reused{false};

    bool acceptsBirth(const QDateTime &started)
    {
        // Even after the replacement exits, its children keep the same
        // numeric parent. Remember proven reuse for the rest of this launch.
        if (started.isValid() && started > latestStartUtc)
            reused.store(true, std::memory_order_relaxed);
        return !reused.load(std::memory_order_relaxed);
    }
};
} // namespace integration

namespace
{
bool boundedString(const QJsonObject &object, const QString &key, int maximum,
                   QString &value, QString &error, bool required = false)
{
    const QJsonValue field = object.value(key);
    if (field.isUndefined() && !required) {
        value.clear();
        return true;
    }
    if (!field.isString() || field.toString().isEmpty() || field.toString().size() > maximum) {
        error = key + QStringLiteral(" is missing or invalid");
        return false;
    }
    value = field.toString();
    return true;
}

// How long after a store-URL launch request the game's own process may start.
constexpr qint64 kLaunchWindowSecs = 10 * 60;
// A snapshot-only launch's game was already running when GameHQ first heard
// of it; this allows only for a Steam restart still under way at that moment.
constexpr qint64 kSnapshotSlackSecs = 30;
constexpr qint64 kLaunchClockSlackSecs = 5;

void recordSessionTimes(integration::ExternalGameSession &session,
                        const integration::ExternalGameSession *previous, const QDateTime &now)
{
    session.firstSeenAtUtc = previous && previous->firstSeenAtUtc.isValid()
        ? previous->firstSeenAtUtc : now;
    if (!session.startedProcessId || session.phase != QStringLiteral("started"))
        return;
    // The reported process must already exist when we receive its PID.
    // Never move that bound forward on a duplicate event or a reconnect.
    if (previous && previous->startedProcessId == session.startedProcessId
        && previous->processReport) {
        session.processReport = previous->processReport;
        return;
    }
    session.processReport = std::make_shared<integration::ProcessReport>();
    session.processReport->latestStartUtc = now;
    if (session.occurredAtUtc.isValid()) {
        // A delayed event can be earlier than receipt. Allow the same small
        // timing margin as the launch request, but never extend past receipt.
        session.processReport->latestStartUtc =
            qMin(now, session.occurredAtUtc.addSecs(kLaunchClockSlackSecs));
    }
}

bool hasUsableProcessReport(const integration::ExternalGameSession &session)
{
    return session.processReport && !session.processReport->reused.load(std::memory_order_relaxed);
}

// A folder at least two levels below its drive ("D:/Steam/Game", not
// "D:/Games"): a coarse library root would vouch for every program under it.
bool isSpecificInstallDirectory(const QString &directory)
{
    const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(directory));
    return clean.split(QLatin1Char('/'), Qt::SkipEmptyParts).size() >= 3;
}

bool pathInside(const QString &candidate, const QString &directory)
{
    if (candidate.isEmpty() || directory.isEmpty())
        return false;
    const QString cleanCandidate = QDir::cleanPath(QDir::fromNativeSeparators(candidate));
    const QString cleanDirectory = QDir::cleanPath(QDir::fromNativeSeparators(directory));
    if (!QDir::isAbsolutePath(cleanCandidate) || !QDir::isAbsolutePath(cleanDirectory)
        || QDir(cleanDirectory).isRoot()) {
        return false;
    }
    const QString relative = QDir(cleanDirectory).relativeFilePath(cleanCandidate);
    // On another drive relativeFilePath() returns the candidate unchanged
    // (still absolute); that is never "inside" the install directory.
    return !QDir::isAbsolutePath(relative)
        && relative != QStringLiteral(".") && relative != QStringLiteral("..")
        && !relative.startsWith(QStringLiteral("../"));
}

// Client text in a log line: control characters cannot forge lines and the
// length stays bounded.
QString logSafe(const QString &text, int maximum = 120)
{
    if (text.isEmpty())
        return QStringLiteral("none");
    QString safe = text.left(maximum);
    for (QChar &c : safe) {
        if (c.unicode() < 0x20 || c.unicode() == 0x7f)
            c = QLatin1Char('?');
    }
    if (text.size() > maximum)
        safe += QStringLiteral("...");
    return QLatin1Char('"') + safe + QLatin1Char('"');
}

// The span in which a launch's own process may have started, and what it is
// measured from. Invalid when nothing dates the launch.
struct LaunchWindow
{
    QDateTime earliest;
    QDateTime latest;
    QDateTime reference; // shown in the log against the process start
    QString basis;
};

LaunchWindow launchWindowFor(const integration::ExternalGameSession &session,
                             const integration::ReportedProcess *reported)
{
    LaunchWindow window;
    if (session.launchRequestedAtUtc.isValid()) {
        // The "starting" event precedes the process.
        window.reference = session.launchRequestedAtUtc;
        window.earliest = window.reference.addSecs(-kLaunchClockSlackSecs);
        window.basis = QStringLiteral("the launch");
    } else if (session.occurredAtUtc.isValid()) {
        // Without it, Playnite reports "started" shortly after the process appears.
        window.reference = session.occurredAtUtc;
        window.earliest = window.reference.addSecs(-120);
        window.basis = QStringLiteral("the event");
    } else if (reported && reported->running && reported->startedUtc.isValid()) {
        // A snapshot without times: the launcher Playnite still tracks in the
        // game's folder dates the launch.
        window.reference = reported->startedUtc.toUTC();
        window.earliest = window.reference.addSecs(-kLaunchClockSlackSecs);
        window.basis = QStringLiteral("the reported process");
    } else if (session.firstSeenAtUtc.isValid()) {
        // A snapshot without times, for a launch made before the plugin
        // connected: the game is already running, but only recently. A
        // program started after that is not what the launch started.
        window.reference = session.firstSeenAtUtc;
        window.earliest = window.reference.addSecs(-kLaunchWindowSecs);
        window.latest = window.reference.addSecs(kSnapshotSlackSecs);
        window.basis = QStringLiteral("the snapshot");
        return window;
    } else {
        return window;
    }
    // A program first started long after the launch (a bundled tool, a crash
    // reporter) is not the game the launch started.
    window.latest = window.earliest.addSecs(kLaunchWindowSecs);
    return window;
}

// The folder and the timing say a program belongs to the launch; they do not
// say it is the game. A helper from the same folder (a crash reporter, an
// anti-cheat or a mod tool) passes both. What a launch leaves that a helper
// does not: the game is started by its launcher or store client, outside the
// folder, and is the only program from the folder started that way. Children
// of a program in the folder are never the game, and two such programs, or
// processes GameHQ cannot inspect, authorize nothing.
bool startedFromOutside(const integration::RunningProcess &process, const QDateTime &startedUtc,
                        const QString &folder, const QHash<quint32, integration::RunningProcess> &all,
                        const integration::ProcessLookup &lookup)
{
    if (!process.parentPid || !startedUtc.isValid())
        return false;
    const auto parent = all.constFind(process.parentPid);
    if (parent == all.cend() || parent->executablePath.isEmpty()
        || pathInside(parent->executablePath, folder))
        return false;
    // A parent pid can be reused: the parent must be older than its child.
    const integration::ReportedProcess facts = lookup(process.parentPid);
    return facts.running && facts.startedUtc.isValid() && facts.startedUtc.toUTC() <= startedUtc;
}

bool launcherStartedOnlyThis(quint32 pid, const QDateTime &startedUtc, const QString &folder,
                             quint32 reportedPid, const integration::ProcessLookup &lookup,
                             const integration::ProcessListLookup &runningProcesses)
{
    if (!lookup || !runningProcesses)
        return false;
    QHash<quint32, integration::RunningProcess> all;
    for (const integration::RunningProcess &process : runningProcesses())
        all.insert(process.pid, process);
    const auto self = all.constFind(pid);
    if (self == all.cend() || !startedFromOutside(*self, startedUtc, folder, all, lookup))
        return false;
    for (const integration::RunningProcess &other : std::as_const(all)) {
        // Playnite's reported process is the launch's own launcher (checked above).
        if (other.pid == pid || other.pid == reportedPid || other.executablePath.isEmpty()
            || !pathInside(other.executablePath, folder))
            continue;
        const integration::ReportedProcess facts = lookup(other.pid);
        if (facts.running && startedFromOutside(other, facts.startedUtc.toUTC(), folder, all, lookup))
            return false;
    }
    return true;
}

QString logTime(const QDateTime &utc)
{
    return utc.isValid() ? utc.toUTC().toString(QStringLiteral("HH:mm:ss.zzz'Z'"))
                         : QStringLiteral("none");
}

QString sessionSummary(const integration::ExternalGameSession &session)
{
    const QString exe = session.launchExecutable.isEmpty()
        ? QStringLiteral("none")
        : logSafe(QFileInfo(QDir::fromNativeSeparators(session.launchExecutable)).fileName(), 64);
    return QStringLiteral("game=%1 session=%2 pid=%3 launchExe=%4 installDir=%5 requested=%6 occurred=%7")
        .arg(logSafe(session.name, 64), logSafe(session.sessionId.left(8), 8),
             session.startedProcessId ? QString::number(session.startedProcessId)
                                      : QStringLiteral("none"),
             exe,
             logSafe(QDir::cleanPath(QDir::fromNativeSeparators(session.installDirectory)), 200),
             logTime(session.launchRequestedAtUtc), logTime(session.occurredAtUtc));
}
}

namespace integration
{
bool isXboxShellSurface(const QString &processName, const QString &windowTitle)
{
    const QString exe = processName.toLower();
    if (exe == QStringLiteral("xboxpcapp.exe") || exe == QStringLiteral("gamebar.exe"))
        return true;
    // ApplicationFrameHost hosts every packaged app; only its Xbox window
    // counts, never Calculator, Settings or any other app it frames.
    return exe == QStringLiteral("applicationframehost.exe")
        && windowTitle.trimmed().compare(QStringLiteral("Xbox"), Qt::CaseInsensitive) == 0;
}

bool DiagnosticLogBudget::allow(qint64 nowMs, bool &reportSuppressed)
{
    reportSuppressed = false;
    if (!m_started || nowMs - m_windowStartMs >= m_windowMs) {
        reportSuppressed = m_suppressed;
        m_started = true;
        m_windowStartMs = nowMs;
        m_lines = 0;
        m_suppressed = false;
    }
    if (m_lines >= m_maxLines) {
        m_suppressed = true;
        return false;
    }
    ++m_lines;
    return true;
}

QString matchConfidenceName(MatchConfidence confidence)
{
    switch (confidence) {
    case MatchConfidence::ExactProcess: return QStringLiteral("exact process");
    case MatchConfidence::DescendantProcess: return QStringLiteral("descendant process");
    case MatchConfidence::LaunchExecutable: return QStringLiteral("launch executable");
    case MatchConfidence::LaunchedInstallDirectory: return QStringLiteral("launched from install folder");
    case MatchConfidence::InstallDirectory: return QStringLiteral("install folder only");
    case MatchConfidence::None: break;
    }
    return QStringLiteral("none");
}

ExternalGameContext::ExternalGameContext(QObject *parent)
    : QObject(parent)
{
    m_logClock.start();
}

bool ExternalGameContext::allowLifecycleLog()
{
    bool reportSuppressed = false;
    const bool allowed = m_lifecycleLogBudget.allow(m_logClock.elapsed(), reportSuppressed);
    if (reportSuppressed)
        qInfo().noquote() << "Playnite session: some lifecycle log lines were suppressed";
    return allowed;
}

QString ExternalGameContext::key(const QString &sourceId, const QString &sessionId)
{
    return sourceId + QChar(0x1f) + sessionId;
}

bool ExternalGameContext::parseSession(const QString &sourceId, const QJsonObject &object,
                                       const QString &phase, ExternalGameSession &session,
                                       QString &error)
{
    error.clear();
    session = {};
    session.sourceId = sourceId;
    session.phase = phase;
    if (!boundedString(object, QStringLiteral("sessionId"), 128,
                       session.sessionId, error, true)
        || !boundedString(object, QStringLiteral("playniteGameId"), 128,
                          session.playniteGameId, error)
        || !boundedString(object, QStringLiteral("name"), 256, session.name, error)
        || !boundedString(object, QStringLiteral("sourceName"), 128,
                          session.sourceName, error)
        || !boundedString(object, QStringLiteral("installDirectory"), 4096,
                          session.installDirectory, error)
        || !boundedString(object, QStringLiteral("launchExecutable"), 4096,
                          session.launchExecutable, error)
        || !boundedString(object, QStringLiteral("selectedRomFile"), 4096,
                          session.selectedRomFile, error)) {
        return false;
    }

    const QJsonValue platforms = object.value(QStringLiteral("platformNames"));
    if (!platforms.isUndefined()) {
        if (!platforms.isArray() || platforms.toArray().size() > 16) {
            error = QStringLiteral("platformNames is invalid");
            return false;
        }
        for (const QJsonValue value : platforms.toArray()) {
            if (!value.isString() || value.toString().isEmpty() || value.toString().size() > 128) {
                error = QStringLiteral("platformNames contains an invalid value");
                return false;
            }
            session.platformNames.push_back(value.toString());
        }
    }

    const QJsonValue processId = object.value(QStringLiteral("startedProcessId"));
    if (!processId.isUndefined()) {
        const double value = processId.toDouble(-1);
        if (!processId.isDouble() || value < 0 || std::floor(value) != value
            || value > std::numeric_limits<quint32>::max()) {
            error = QStringLiteral("startedProcessId is invalid");
            return false;
        }
        // Playnite reports 0 when it could not identify the started process
        // (folder- or script-tracked launches). That is "unknown", not a
        // reason to drop the whole lifecycle message or state snapshot.
        session.startedProcessId = static_cast<quint32>(value);
    }

    const QJsonValue occurred = object.value(QStringLiteral("occurredAtUtc"));
    if (!occurred.isUndefined()) {
        if (!occurred.isString()) {
            error = QStringLiteral("occurredAtUtc is invalid");
            return false;
        }
        session.occurredAtUtc = QDateTime::fromString(occurred.toString(), Qt::ISODate);
        if (!session.occurredAtUtc.isValid()) {
            error = QStringLiteral("occurredAtUtc is invalid");
            return false;
        }
        session.occurredAtUtc = session.occurredAtUtc.toUTC();
    }
    return true;
}

bool ExternalGameContext::upsert(const QString &sourceId, const QJsonObject &object,
                                 const QString &phase, QString &error)
{
    ExternalGameSession session;
    if (!parseSession(sourceId, object, phase, session, error))
        return false;
    QWriteLocker locker(&m_lock);
    const QString sessionKey = key(sourceId, session.sessionId);
    if (!m_sessions.contains(sessionKey)) {
        // Playnite runs one session per game: a new launch of the same game
        // ends the earlier one even when its "stopped" never arrived (plugin
        // 0.4.14 and older overwrote it silently), so no ghost session lingers.
        // A reconnect snapshot (replaceSource) stays authoritative as sent.
        if (!session.playniteGameId.isEmpty()) {
            for (auto it = m_sessions.begin(); it != m_sessions.end();) {
                if (it->sourceId == sourceId && it->playniteGameId == session.playniteGameId) {
                    if (allowLifecycleLog()) {
                        qInfo().noquote() << QStringLiteral("Playnite session superseded: game=%1 session=%2")
                                                 .arg(logSafe(it->name, 64), logSafe(it->sessionId.left(8), 8));
                    }
                    it = m_sessions.erase(it);
                } else {
                    ++it;
                }
            }
        }
        int held = 0;
        auto oldest = m_sessions.end();
        for (auto it = m_sessions.begin(); it != m_sessions.end(); ++it) {
            if (it->sourceId != sourceId)
                continue;
            ++held;
            if (oldest == m_sessions.end() || it->sequence < oldest->sequence)
                oldest = it;
        }
        if (held >= MaxSessionsPerSource && oldest != m_sessions.end()) {
            // Quoted: the session id is client text and must not forge log lines.
            qWarning() << "External game context for" << sourceId
                       << "is full; dropping its oldest session" << oldest->sessionId;
            m_sessions.erase(oldest);
        }
    }
    const auto previous = m_sessions.constFind(sessionKey);
    recordSessionTimes(session, previous == m_sessions.cend() ? nullptr : &previous.value(), nowUtc());
    if (previous != m_sessions.cend() && previous->launchRequestedAtUtc.isValid())
        session.launchRequestedAtUtc = previous->launchRequestedAtUtc;
    else if (phase == QStringLiteral("starting"))
        session.launchRequestedAtUtc = session.occurredAtUtc;
    session.sequence = m_nextSequence++;
    m_sessions.insert(sessionKey, session);
    if (allowLifecycleLog())
        qInfo().noquote() << QStringLiteral("Playnite session %1: %2").arg(phase, sessionSummary(session));
    locker.unlock();
    m_stateVersion.fetch_add(1, std::memory_order_relaxed);
    emit changed();
    return true;
}

bool ExternalGameContext::replaceSource(const QString &sourceId, const QJsonArray &games,
                                        QString &error)
{
    if (games.size() > MaxSessionsPerSource) {
        error = QStringLiteral("state snapshot contains too many games");
        return false;
    }
    QList<ExternalGameSession> parsed;
    QHash<QString, bool> seen;
    for (const QJsonValue value : games) {
        if (!value.isObject()) {
            error = QStringLiteral("state snapshot contains a non-object game");
            return false;
        }
        ExternalGameSession session;
        if (!parseSession(sourceId, value.toObject(), QStringLiteral("started"),
                          session, error)) {
            return false;
        }
        if (seen.contains(session.sessionId)) {
            error = QStringLiteral("state snapshot contains duplicate sessions");
            return false;
        }
        seen.insert(session.sessionId, true);
        parsed.push_back(session);
    }
    {
        QWriteLocker locker(&m_lock);
        // A reconnect snapshot carries no event times; keep the ones already
        // known for the same launch so its timing evidence survives.
        const QDateTime now = nowUtc();
        for (ExternalGameSession &session : parsed) {
            const auto known = m_sessions.constFind(key(sourceId, session.sessionId));
            recordSessionTimes(session, known == m_sessions.cend() ? nullptr : &known.value(), now);
            if (known == m_sessions.cend())
                continue;
            if (!session.occurredAtUtc.isValid())
                session.occurredAtUtc = known->occurredAtUtc;
            session.launchRequestedAtUtc = known->launchRequestedAtUtc;
        }
        for (auto it = m_sessions.begin(); it != m_sessions.end();) {
            if (it->sourceId == sourceId)
                it = m_sessions.erase(it);
            else
                ++it;
        }
        for (ExternalGameSession &session : parsed) {
            session.sequence = m_nextSequence++;
            m_sessions.insert(key(sourceId, session.sessionId), session);
        }
        if (allowLifecycleLog()) {
            qInfo().noquote() << QStringLiteral("Playnite session snapshot: %1 running game(s)")
                                     .arg(parsed.size());
        }
        for (int i = 0; i < parsed.size() && i < MaxExplainedSessions; ++i) {
            if (allowLifecycleLog()) {
                qInfo().noquote() << QStringLiteral("Playnite session snapshot: %1")
                                         .arg(sessionSummary(parsed.at(i)));
            }
        }
    }
    m_stateVersion.fetch_add(1, std::memory_order_relaxed);
    emit changed();
    return true;
}

bool ExternalGameContext::remove(const QString &sourceId, const QString &sessionId)
{
    QWriteLocker locker(&m_lock);
    const auto known = m_sessions.constFind(key(sourceId, sessionId));
    if (known == m_sessions.cend())
        return false;
    if (allowLifecycleLog()) {
        qInfo().noquote() << QStringLiteral("Playnite session stopped: game=%1 session=%2")
                                 .arg(logSafe(known->name, 64), logSafe(sessionId.left(8), 8));
    }
    m_sessions.remove(key(sourceId, sessionId));
    locker.unlock();
    m_stateVersion.fetch_add(1, std::memory_order_relaxed);
    emit changed();
    return true;
}

void ExternalGameContext::clearSource(const QString &sourceId)
{
    bool removed = false;
    {
        QWriteLocker locker(&m_lock);
        for (auto it = m_sessions.begin(); it != m_sessions.end();) {
            if (it->sourceId == sourceId) {
                it = m_sessions.erase(it);
                removed = true;
            } else {
                ++it;
            }
        }
    }
    if (removed) {
        m_stateVersion.fetch_add(1, std::memory_order_relaxed);
        emit changed();
    }
}

void ExternalGameContext::scheduleSourceExpiry(const QString &sourceId, int graceMs)
{
    cancelSourceExpiry(sourceId);
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, this, [this, sourceId, timer] {
        m_expiryTimers.remove(sourceId);
        clearSource(sourceId);
        timer->deleteLater();
    });
    m_expiryTimers.insert(sourceId, timer);
    timer->start(qMax(0, graceMs));
}

void ExternalGameContext::cancelSourceExpiry(const QString &sourceId)
{
    if (QTimer *timer = m_expiryTimers.take(sourceId)) {
        timer->stop();
        timer->deleteLater();
    }
}

QList<ExternalGameSession> ExternalGameContext::sessions() const
{
    QReadLocker locker(&m_lock);
    return m_sessions.values();
}

int ExternalGameContext::sessionCount() const
{
    QReadLocker locker(&m_lock);
    return m_sessions.size();
}

QList<ExternalGameSession> ExternalGameContext::launchedSessions() const
{
    QList<ExternalGameSession> launched;
    for (const ExternalGameSession &session : sessions()) {
        if (hasUsableProcessReport(session))
            launched.push_back(session);
    }
    return launched;
}

bool matchesLaunchedProcess(const ExternalGameSession &session, quint32 pid,
                            const std::function<bool(quint32, quint32)> &isDescendant,
                            const QDateTime &processStartedUtc, const ProcessLookup &lookupReported)
{
    if (!pid || !hasUsableProcessReport(session))
        return false;
    const bool exact = pid == session.startedProcessId;
    if (exact && processStartedUtc.isValid())
        return session.processReport->acceptsBirth(processStartedUtc);
    if (!exact && (!isDescendant || !isDescendant(pid, session.startedProcessId)))
        return false;
    if (!lookupReported)
        return true; // Legacy callers have only the PID relationship.

    const ReportedProcess reported = lookupReported(session.startedProcessId);
    // A real launcher can exit while the game keeps its parent PID.
    if (!reported.running)
        return !exact;
    return reported.startedUtc.isValid() && session.processReport->acceptsBirth(reported.startedUtc)
        && (exact || !processStartedUtc.isValid() || reported.startedUtc <= processStartedUtc);
}

ExternalGameMatch ExternalGameContext::matchForeground(
    quint32 foregroundPid, const QString &executablePath, bool alreadyGame,
    const std::function<bool(quint32, quint32)> &isDescendant,
    const QDateTime &processStartedUtc, const ProcessLookup &lookupReported,
    const ProcessListLookup &runningProcesses) const
{
    const QList<ExternalGameSession> snapshot = sessions();
    for (const ExternalGameSession &session : snapshot) {
        if (session.startedProcessId == foregroundPid
            && matchesLaunchedProcess(session, foregroundPid, isDescendant, processStartedUtc,
                                      lookupReported))
            return { MatchConfidence::ExactProcess, session };
    }
    if (foregroundPid != 0 && isDescendant) {
        for (const ExternalGameSession &session : snapshot) {
            if (session.startedProcessId != foregroundPid
                && matchesLaunchedProcess(session, foregroundPid, isDescendant, processStartedUtc,
                                          lookupReported)) {
                return { MatchConfidence::DescendantProcess, session };
            }
        }
    }
    if (foregroundPid && executablePath.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)) {
        const QString path = QDir::cleanPath(QDir::fromNativeSeparators(executablePath));
        const ExternalGameSession* candidate = nullptr;
        bool ambiguous = false;
        for (const ExternalGameSession &session : snapshot) {
            if (session.phase == QStringLiteral("started") && !session.launchExecutable.isEmpty()
                && path.compare(QDir::cleanPath(QDir::fromNativeSeparators(session.launchExecutable)),
                                Qt::CaseInsensitive) == 0
                && pathInside(path, session.installDirectory)) {
                // An executable can have multiple running instances. A known
                // conflicting PID or a second session makes the path ambiguous:
                // it never authorizes capture, but the weaker install-directory
                // identity below still applies to an already-detected game.
                if (session.startedProcessId || candidate) {
                    ambiguous = true;
                    break;
                }
                candidate = &session;
            }
        }
        if (candidate && !ambiguous)
            return { MatchConfidence::LaunchExecutable, *candidate };
    }
    // A Steam (or other store URL) launch gives Playnite neither the game's
    // process nor its executable, so a windowed game never matched above and
    // "Only in games" skipped it (#43). Accept the install folder only when the
    // launch named no executable, exactly one running session holds the path,
    // and the process started during that launch: a tool already running from
    // the folder, or a second game sharing it, stays unauthorised.
    if (foregroundPid && processStartedUtc.isValid()
        && executablePath.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)) {
        const ExternalGameSession* candidate = nullptr;
        bool ambiguous = false;
        for (const ExternalGameSession &session : snapshot) {
            if (!pathInside(executablePath, session.installDirectory)
                || !isSpecificInstallDirectory(session.installDirectory)) {
                continue;
            }
            if (candidate) {
                ambiguous = true;
                break;
            }
            candidate = &session;
        }
        if (candidate && !ambiguous && candidate->phase == QStringLiteral("started")
            && candidate->launchExecutable.isEmpty() && candidate->startedProcessId != foregroundPid) {
            // Playnite's folder watcher can report another process: a launch
            // stub that restarted the game through Steam and exited (#43,
            // Beta 8 log), or a launcher still open in the same folder. It is
            // neither the game nor its ancestor (checked above) and does not
            // contradict the folder. A reported process running elsewhere does.
            bool reportedAllows = candidate->startedProcessId == 0;
            ReportedProcess reported;
            if (!reportedAllows && lookupReported) {
                reported = lookupReported(candidate->startedProcessId);
                reportedAllows = !reported.running
                    || (candidate->processReport->acceptsBirth(reported.startedUtc)
                        && pathInside(reported.executablePath, candidate->installDirectory));
            }
            const LaunchWindow window = launchWindowFor(
                *candidate, candidate->startedProcessId ? &reported : nullptr);
            const QDateTime started = processStartedUtc.toUTC();
            if (reportedAllows && window.earliest.isValid() && started >= window.earliest
                && started <= window.latest
                && launcherStartedOnlyThis(foregroundPid, started, candidate->installDirectory,
                                           candidate->startedProcessId, lookupReported,
                                           runningProcesses))
                return { MatchConfidence::LaunchedInstallDirectory, *candidate };
        }
    }
    if (alreadyGame) {
        for (const ExternalGameSession &session : snapshot) {
            if (pathInside(executablePath, session.installDirectory))
                return { MatchConfidence::InstallDirectory, session };
        }
    }
    return {};
}

bool retainsExternalIdentity(const ExternalGameMatch &match, bool windowedAuthorizationRequired,
                             const QString &sourceId, const QString &sessionId,
                             const QString &gameId)
{
    if (match.confidence == MatchConfidence::None
        || (windowedAuthorizationRequired && !match.authorizesWindowedCapture()))
        return false;
    return match.session.sourceId == sourceId && match.session.sessionId == sessionId
        && match.session.playniteGameId == gameId;
}

QString ExternalGameContext::explainForeground(
    quint32 foregroundPid, const QString &executablePath,
    const std::function<bool(quint32, quint32)> &isDescendant,
    const QDateTime &processStartedUtc, const ProcessLookup &lookupReported) const
{
    QList<ExternalGameSession> snapshot = sessions();
    if (snapshot.isEmpty())
        return QStringLiteral("no Playnite game is running");
    std::sort(snapshot.begin(), snapshot.end(),
              [](const ExternalGameSession &a, const ExternalGameSession &b) {
                  return a.sequence > b.sequence;
              });
    const QString path = QDir::cleanPath(QDir::fromNativeSeparators(executablePath));
    QStringList parts;
    for (int i = 0; i < snapshot.size() && i < MaxExplainedSessions; ++i) {
        const ExternalGameSession &session = snapshot.at(i);
        QString pid = QStringLiteral("none");
        ReportedProcess reported;
        bool haveReported = false;
        if (session.startedProcessId) {
            const bool self = session.startedProcessId == foregroundPid;
            const bool ancestor = !self && foregroundPid && isDescendant
                && isDescendant(foregroundPid, session.startedProcessId);
            QString relation = self ? QStringLiteral("this process")
                : ancestor ? QStringLiteral("an ancestor") : QStringLiteral("another process");
            if (!self && !ancestor && lookupReported) {
                reported = lookupReported(session.startedProcessId);
                haveReported = true;
                relation += !reported.running ? QStringLiteral(", exited")
                    : reported.executablePath.isEmpty() ? QStringLiteral(", running, path unknown")
                    : pathInside(reported.executablePath, session.installDirectory)
                        ? QStringLiteral(", running inside the install folder")
                        : QStringLiteral(", running outside the install folder");
            }
            pid = QStringLiteral("%1 (%2)").arg(session.startedProcessId).arg(relation);
        }
        QString exe = QStringLiteral("none");
        if (!session.launchExecutable.isEmpty()) {
            const QString launch = QDir::cleanPath(QDir::fromNativeSeparators(session.launchExecutable));
            exe = path.compare(launch, Qt::CaseInsensitive) == 0 ? QStringLiteral("this file")
                                                                  : QStringLiteral("another file");
        }
        QString folder = QStringLiteral("none");
        if (!session.installDirectory.isEmpty()) {
            if (!pathInside(executablePath, session.installDirectory))
                folder = QStringLiteral("outside");
            else if (isSpecificInstallDirectory(session.installDirectory))
                folder = QStringLiteral("inside");
            else
                folder = QStringLiteral("inside a too broad folder");
        }
        const LaunchWindow window = launchWindowFor(session, haveReported ? &reported : nullptr);
        QString start = QStringLiteral("unknown");
        if (processStartedUtc.isValid() && window.reference.isValid()) {
            const qint64 ms = window.reference.msecsTo(processStartedUtc.toUTC());
            start = QStringLiteral("%1 s %2 %3")
                        .arg(QString::number(qAbs(ms) / 1000.0, 'f', 1),
                             ms < 0 ? QStringLiteral("before") : QStringLiteral("after"),
                             window.basis);
        }
        parts << QStringLiteral("%1 %2: pid %3, launch exe %4, install folder %5, process start %6")
                     .arg(logSafe(session.name, 64), session.phase, pid, exe, folder, start);
    }
    if (snapshot.size() > MaxExplainedSessions)
        parts << QStringLiteral("%1 more").arg(snapshot.size() - MaxExplainedSessions);
    return parts.join(QStringLiteral("; "));
}
} // namespace integration
