#pragma once

#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMutex>
#include <QObject>
#include <QReadWriteLock>
#include <QStringList>

#include <atomic>
#include <functional>
#include <utility>

class QTimer;

namespace integration
{
struct ExternalGameSession
{
    QString sourceId;
    QString sessionId;
    QString playniteGameId;
    QString name;
    QString sourceName;
    QStringList platformNames;
    QString installDirectory;
    QString launchExecutable;
    QString selectedRomFile;
    quint32 startedProcessId = 0;
    QDateTime occurredAtUtc;
    QDateTime launchRequestedAtUtc; // the "starting" event, kept across later phases
    // GameHQ's own clock when it first heard of this session, kept across
    // updates. The only timing a reconnect snapshot leaves for a launch that
    // happened before the plugin connected (#43).
    QDateTime firstSeenAtUtc;
    QString phase;
    quint64 sequence = 0;   // insertion/update order, for evicting the oldest
};

// LaunchedInstallDirectory: a store-URL launch (Steam and similar) that Playnite
// could tie to neither a process nor an executable, matched by a process that
// started inside the game's folder during that launch (#43).
enum class MatchConfidence { None, InstallDirectory, LaunchedInstallDirectory, LaunchExecutable,
                             DescendantProcess, ExactProcess };

// What GameHQ can see of the process Playnite reported for a launch.
struct ReportedProcess
{
    bool running = false;   // false: it has exited (or never existed)
    QString executablePath; // empty when it runs but cannot be inspected
    QDateTime startedUtc;
};
using ProcessLookup = std::function<ReportedProcess(quint32)>;

// Short English name for logs ("exact process", "none", ...).
QString matchConfidenceName(MatchConfidence confidence);

struct ExternalGameMatch
{
    MatchConfidence confidence = MatchConfidence::None;
    ExternalGameSession session;
    bool authorizesWindowedCapture() const
    {
        return confidence == MatchConfidence::ExactProcess
            || confidence == MatchConfidence::DescendantProcess
            || confidence == MatchConfidence::LaunchExecutable
            || confidence == MatchConfidence::LaunchedInstallDirectory;
    }
};

// Whether a fresh match still vouches for a target that already carries the
// Playnite identity of sourceId/sessionId/gameId. A target that only the match
// made capturable (windowedAuthorizationRequired) keeps it only while the match
// still authorizes windowed capture; the folder alone never keeps it.
bool retainsExternalIdentity(const ExternalGameMatch &match, bool windowedAuthorizationRequired,
                             const QString &sourceId, const QString &sessionId,
                             const QString &gameId);

// Xbox full screen experience surfaces (the Xbox app home, Game Bar) that can
// hold the foreground while a game launched from Playnite is running. Only
// these may hand the capture gate over to a verified Playnite game window.
bool isXboxShellSurface(const QString &processName, const QString &windowTitle);

// A fixed number of diagnostic log lines per time window. allow() reports, at
// the start of the next window, that lines were dropped in the previous one.
// Not thread-safe: the caller serialises access.
class DiagnosticLogBudget
{
public:
    DiagnosticLogBudget(int maxLines, qint64 windowMs) : m_maxLines(maxLines), m_windowMs(windowMs) {}
    bool allow(qint64 nowMs, bool &reportSuppressed);

private:
    int m_maxLines;
    qint64 m_windowMs;
    qint64 m_windowStartMs = 0;
    int m_lines = 0;
    bool m_started = false;
    bool m_suppressed = false;
};

class ExternalGameContext final : public QObject
{
    Q_OBJECT
public:
    // Most sessions one source may hold. A lifecycle message for a new
    // session beyond this evicts that source's least recently updated one, so
    // a client cannot grow GameHQ's memory without limit.
    static constexpr int MaxSessionsPerSource = 64;
    // Lifecycle log lines kept per window; the rest are counted as suppressed.
    static constexpr int MaxLifecycleLogLines = 32;
    static constexpr qint64 LifecycleLogWindowMs = 60 * 1000;

    explicit ExternalGameContext(QObject *parent = nullptr);

    bool upsert(const QString &sourceId, const QJsonObject &object,
                const QString &phase, QString &error);
    bool replaceSource(const QString &sourceId, const QJsonArray &games,
                       QString &error);
    bool remove(const QString &sourceId, const QString &sessionId);
    void clearSource(const QString &sourceId);
    void scheduleSourceExpiry(const QString &sourceId, int graceMs);
    void cancelSourceExpiry(const QString &sourceId);

    QList<ExternalGameSession> sessions() const;
    int sessionCount() const;
    // Bumped on every session change, so diagnostics can tell that Playnite's
    // view changed while the same process stayed in the foreground (#43).
    quint64 stateVersion() const { return m_stateVersion.load(std::memory_order_relaxed); }
    // Started sessions whose launched process id is known: the only ones whose
    // windows can be verified by process identity rather than by name or path.
    QList<ExternalGameSession> launchedSessions() const;
    ExternalGameMatch matchForeground(
        quint32 foregroundPid, const QString &executablePath, bool alreadyGame,
        const std::function<bool(quint32, quint32)> &isDescendant,
        const QDateTime &processStartedUtc = QDateTime(),
        const ProcessLookup &lookupReported = {}) const;
    // One bounded line per session (newest first, at most MaxExplainedSessions)
    // saying how the process relates to it: reported pid, launch executable,
    // install folder and start time against the launch. For logs only; it
    // never changes what matchForeground() authorises (#43).
    static constexpr int MaxExplainedSessions = 4;
    QString explainForeground(
        quint32 foregroundPid, const QString &executablePath,
        const std::function<bool(quint32, quint32)> &isDescendant,
        const QDateTime &processStartedUtc,
        const ProcessLookup &lookupReported = {}) const;
    // Replaces the clock that stamps firstSeenAtUtc; tests only.
    void setClockForTesting(std::function<QDateTime()> nowUtc) { m_nowUtc = std::move(nowUtc); }

signals:
    void changed();

private:
    static bool parseSession(const QString &sourceId, const QJsonObject &object,
                             const QString &phase, ExternalGameSession &session,
                             QString &error);
    static QString key(const QString &sourceId, const QString &sessionId);
    // Lifecycle log lines are rate-limited per window so a chatty client
    // cannot flood the log. Called with m_lock held for writing.
    bool allowLifecycleLog();
    // Records pid as the process a folder-only match for session vouches for,
    // or refuses it while another such process still holds the launch.
    bool bindFolderLaunch(const ExternalGameSession &session, quint32 pid,
                          const QDateTime &startedUtc, const ProcessLookup &lookup,
                          const QList<ExternalGameSession> &current) const;
    QDateTime nowUtc() const { return m_nowUtc ? m_nowUtc() : QDateTime::currentDateTimeUtc(); }

    QHash<QString, ExternalGameSession> m_sessions;
    quint64 m_nextSequence = 1;
    std::atomic<quint64> m_stateVersion{0};
    mutable QReadWriteLock m_lock;
    QHash<QString, QTimer *> m_expiryTimers;
    std::function<QDateTime()> m_nowUtc;
    QElapsedTimer m_logClock;
    DiagnosticLogBudget m_lifecycleLogBudget{MaxLifecycleLogLines, LifecycleLogWindowMs};
    // The one process a folder-only launch match has vouched for, per session:
    // the launch authorizes that process until it exits, not every program
    // in the folder.
    struct FolderBinding
    {
        quint32 pid = 0;
        QDateTime startedUtc;
        QDateTime sessionSeenUtc; // tells a new launch reusing the session id apart
    };
    mutable QMutex m_bindingLock;
    mutable QHash<QString, FolderBinding> m_folderBindings;
};
} // namespace integration
