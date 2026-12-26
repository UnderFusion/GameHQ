#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QThreadPool>
#include <QVector>

#include <functional>

class CaptureDatabase;
struct GameEntry;

class CurrentGameService : public QObject
{
    Q_OBJECT
public:
    // Finds a library game that is running: the preferred one if it still is,
    // otherwise the first, or -1. Runs on this service's one worker thread.
    using RunningGameProbe =
        std::function<int(const QVector<GameEntry>& games, int preferredGameId)>;

    // How long an answer of the probe stands while the front window does not
    // change: shorter while it keeps a game in session, so a game that was
    // closed behind another window leaves soon.
    static constexpr int kSessionRecheckMs = 5000;
    static constexpr int kIdleRecheckMs = 30000;

    // An empty probe means the real process list.
    explicit CurrentGameService(CaptureDatabase* db, RunningGameProbe probe = {},
                                int sessionRecheckMs = kSessionRecheckMs);
    ~CurrentGameService() override;

    int currentGameId() const { return m_currentGameId; }
    bool currentGameAvailable() const { return m_currentGameHasCaptures; }
    bool lastUpdateChangedGameMetadata() const { return m_lastUpdateChangedGameMetadata; }

    // cpo-p07: the mapping game context's identity. The canonical executable key
    // of the session's game (GameIdentity::executableKey - the same
    // normalization assignment rows are written with), or empty when no game is
    // in session or the row carries no executable path.
    //
    // Deliberately read from the SESSION, never from the raw foreground window:
    // the session already survives an open overlay (an excluded process is not a
    // game) and a game that is still running, so this key cannot be retargeted
    // just because the user opened the overlay.
    QString currentGameExecutableKey() const;
    // Display name of the session's game ("" when none): the Settings label.
    QString currentGameName() const;

    bool syncToForegroundGame();
    // Three separate questions: what is in the foreground (gameName), is it
    // confirmed to be a game (GameDetector::isConfirmedGame), and is it already
    // a library game (a row with that identity). Only a confirmed game may
    // create a row; a browser or editor in front never does, full screen or not.
    //
    // Returns whether the session changed. When no library game is in front, a
    // game running behind it is looked up on the worker thread: the session
    // stays as it is until the answer arrives and sessionChanged() follows.
    bool update(const QString& gameName, const QString& executablePath, bool confirmedGame);

signals:
    // The session changed outside update(), from a finished process check.
    void sessionChanged();

private:
    static constexpr int kClearAfterMisses = 3;

    bool setSession(int gameId, const QVector<GameEntry>& games);
    void probeRunningGames(const QString& foregroundExecutable, const QVector<GameEntry>& games);
    void finishProbe(quint64 generation, int gameId);
    // The session's game row (id -1 when the session has no game or the row is
    // gone). One lookup, so the key and the name can never disagree about which
    // game is in session.
    GameEntry currentGameEntry() const;

    CaptureDatabase* m_db;
    RunningGameProbe m_probe;
    const int m_sessionRecheckMs;
    int m_currentGameId = -1;
    bool m_currentGameHasCaptures = false;
    bool m_lastUpdateChangedGameMetadata = false;
    int m_foregroundMisses = 0;

    // The window whose executable the library last learned.
    QString m_rememberedName;
    QString m_rememberedExecutable;

    // Resolving an executable reads the disk, so its key is kept with the path.
    mutable QString m_keyPath;
    mutable QString m_key;

    // One check at a time. A new generation makes the answer of a running one
    // stale: a library game came to the front since, or the library changed.
    quint64 m_probeGeneration = 0;
    bool m_probeRunning = false;
    QElapsedTimer m_probeAge;              // invalid: the next look-up is due at once
    QString m_probeForeground;
    QVector<GameEntry> m_probeGames;
    QThreadPool m_pool;
};
