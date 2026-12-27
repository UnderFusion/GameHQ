#include "ui/CurrentGameService.h"
#include "core/GameIdentity.h"
#include "core/ProcessIdentity.h"
#include "core/ShutdownWait.h"
#include "games/GameDetector.h"
#include "storage/CaptureDatabase.h"

#include <QFileInfo>
#include <QHash>
#include <QSet>

#include <algorithm>
#include <memory>
#include <utility>

#include <windows.h>
#include <tlhelp32.h>

namespace
{
QString fileNameOf(const QString& path)
{
    return QFileInfo(path).fileName().toLower();
}

// The default probe. Only a process with a library game's file name is opened,
// and a path is resolved on disk once.
class RunningGames
{
public:
    int operator()(const QVector<GameEntry>& games, int preferredGameId)
    {
        QSet<QString> wanted;
        for (const GameEntry& game : games) {
            if (!game.executablePath.isEmpty())
                wanted.insert(fileNameOf(game.executablePath));
        }
        if (wanted.isEmpty())
            return -1;

        QSet<QString> runningNames;
        QSet<QString> running;
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE)
            return preferredGameId;   // a failed check says nothing about a live game
        PROCESSENTRY32W entry = {};
        entry.dwSize = sizeof(entry);
        for (BOOL ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry)) {
            const QString name = QString::fromWCharArray(entry.szExeFile).toLower();
            if (!wanted.contains(name))
                continue;
            HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
            if (!proc)
                continue;
            const QString imagePath = ProcessIdentity::imagePathOf(proc);
            CloseHandle(proc);
            if (imagePath.isEmpty())
                continue;
            runningNames.insert(name);
            running.insert(keyOf(imagePath));
        }
        const DWORD enumerationEnd = GetLastError();
        CloseHandle(snapshot);
        if (enumerationEnd != ERROR_NO_MORE_FILES)
            return preferredGameId;

        int first = -1;
        for (const GameEntry& game : games) {
            if (game.executablePath.isEmpty() || !runningNames.contains(fileNameOf(game.executablePath))
                || !running.contains(keyOf(game.executablePath)))
                continue;
            if (game.id == preferredGameId)
                return game.id;
            if (first < 0)
                first = game.id;
        }
        return first;
    }

private:
    QString keyOf(const QString& path)
    {
        auto it = m_keys.constFind(path);
        if (it == m_keys.cend())
            it = m_keys.insert(path, GameIdentity::executableKey(path));
        return *it;
    }

    QHash<QString, QString> m_keys;   // library games and their processes only
};

bool sameExecutables(const QVector<GameEntry>& a, const QVector<GameEntry>& b)
{
    return std::equal(a.cbegin(), a.cend(), b.cbegin(), b.cend(),
                      [](const GameEntry& x, const GameEntry& y) {
                          return x.id == y.id && x.executablePath == y.executablePath;
                      });
}
} // namespace

CurrentGameService::CurrentGameService(CaptureDatabase* db, RunningGameProbe probe,
                                       int sessionRecheckMs)
    : m_db(db)
    , m_probe(probe ? std::move(probe) : RunningGameProbe(RunningGames()))
    , m_sessionRecheckMs(sessionRecheckMs)
{
    m_pool.setMaxThreadCount(1);
    m_pool.setObjectName(QStringLiteral("GameHQ running game"));
}

CurrentGameService::~CurrentGameService()
{
    // The worker uses m_probe and posts to this object. An answer already
    // posted is dropped with the object.
    ShutdownWait::untilDone("running game check", [this](int ms) { return m_pool.waitForDone(ms); });
}

bool CurrentGameService::syncToForegroundGame()
{
    const ForegroundGame foreground = GameDetector::current();
    const bool usable = foreground.valid && !foreground.isExcludedProcess;
    return update(usable ? foreground.gameName : QString(),
                  usable ? foreground.executablePath : QString(),
                  usable && GameDetector::isConfirmedGame(foreground));
}

bool CurrentGameService::update(const QString& gameName, const QString& executablePath,
                                bool confirmedGame)
{
    m_lastUpdateChangedGameMetadata = false;
    const QVector<GameEntry> games = m_db->listGames();
    int libraryGameId = -1;
    if (!gameName.isEmpty()) {
        m_foregroundMisses = 0;
        const QString key = GameIdentity::key(gameName);
        const auto match = std::find_if(games.cbegin(), games.cend(), [&key](const GameEntry& game) {
            return GameIdentity::key(game.name) == key;
        });
        if (match != games.cend())
            libraryGameId = match->id;
    }

    bool changed = false;
    if (libraryGameId >= 0) {
        // Its own window settles it; a check still running is outdated.
        ++m_probeGeneration;
        m_probeAge.invalidate();
        changed = setSession(libraryGameId, games);
    } else {
        changed = setSession(m_currentGameId, games);
        const bool grace = gameName.isEmpty() && m_currentGameId >= 0
            && m_foregroundMisses < kClearAfterMisses
            && ++m_foregroundMisses < kClearAfterMisses;
        if (!grace)
            probeRunningGames(executablePath, games);
    }

    // A library game learns its executable; a new row is only ever created for
    // a window that is confirmed to be a game. Once per window: the row can
    // only change when the game or its executable does.
    if (!gameName.isEmpty() && !executablePath.isEmpty()
        && (libraryGameId >= 0 || (m_currentGameId < 0 && confirmedGame))
        && (gameName != m_rememberedName || executablePath != m_rememberedExecutable)) {
        bool stored = false;
        m_lastUpdateChangedGameMetadata = m_db->rememberGameExecutable(gameName, executablePath, &stored);
        if (stored) {
            m_rememberedName = gameName;
            m_rememberedExecutable = executablePath;
        }
    }
    return changed;
}

// The listed games are exactly those with a visible capture.
bool CurrentGameService::setSession(int gameId, const QVector<GameEntry>& games)
{
    const bool listed = std::any_of(games.cbegin(), games.cend(),
                                    [gameId](const GameEntry& game) { return game.id == gameId; });
    if (m_currentGameId == gameId && m_currentGameHasCaptures == listed)
        return false;
    m_currentGameId = gameId;
    m_currentGameHasCaptures = listed;
    return true;
}

void CurrentGameService::probeRunningGames(const QString& foregroundExecutable,
                                           const QVector<GameEntry>& games)
{
    if (!sameExecutables(games, m_probeGames)) {
        m_probeGames = games;
        ++m_probeGeneration;
        m_probeAge.invalidate();
    }
    const int recheckMs = m_currentGameId >= 0 ? m_sessionRecheckMs : kIdleRecheckMs;
    const bool due = !m_probeAge.isValid() || foregroundExecutable != m_probeForeground
        || m_probeAge.hasExpired(recheckMs);
    if (!due || m_probeRunning)
        return;

    m_probeRunning = true;
    m_probeForeground = foregroundExecutable;
    m_probeAge.start();
    m_pool.start([this, games, preferred = m_currentGameId, generation = m_probeGeneration] {
        const int gameId = m_probe(games, preferred);
        QMetaObject::invokeMethod(this, [this, generation, gameId] { finishProbe(generation, gameId); },
                                  Qt::QueuedConnection);
    });
}

void CurrentGameService::finishProbe(quint64 generation, int gameId)
{
    m_probeRunning = false;
    if (generation != m_probeGeneration)
        return;   // the next update() asks again if it still needs to
    if (setSession(gameId, m_db->listGames()))
        emit sessionChanged();
}

GameEntry CurrentGameService::currentGameEntry() const
{
    if (!m_db || m_currentGameId < 0)
        return GameEntry();
    for (const GameEntry& game : m_db->listGames()) {
        if (game.id == m_currentGameId)
            return game;
    }
    return GameEntry();
}

QString CurrentGameService::currentGameExecutableKey() const
{
    const QString path = currentGameEntry().executablePath;
    if (path != m_keyPath) {
        m_keyPath = path;
        m_key = GameIdentity::executableKey(path);
    }
    return m_key;
}

QString CurrentGameService::currentGameName() const
{
    return currentGameEntry().name;
}
