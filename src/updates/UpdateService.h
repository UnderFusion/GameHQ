#pragma once

#include "updates/ReleaseInfo.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>

class RemoteReleaseNotes;
class GitHubReleaseSource;
class UpdateDownloader;
class QTimer;

// QML-facing update-check state machine. Owns a GitHubReleaseSource and
// turns its raw results into a state a settings page can bind to directly.
// Package download and SHA-256 verification are implemented here; installation
// is handed to the separate safe updater helper. A failed check never regresses a
// known-good result: it only ever falls back to UpToDate/UpdateAvailable.
class UpdateService : public QObject
{
    Q_OBJECT
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    // QML-friendly mirror of state(): "Idle", "Checking", "UpToDate",
    // "UpdateAvailable", "Downloading", "ReadyToInstall", "Installing", "Failed".
    Q_PROPERTY(QString stateName READ stateName NOTIFY stateChanged)
    Q_PROPERTY(QString installedVersion READ installedVersion CONSTANT)
    Q_PROPERTY(QString latestVersion READ latestVersion NOTIFY releaseChanged)
    Q_PROPERTY(QString releaseName READ releaseName NOTIFY releaseChanged)
    // Remote Markdown is sanitized presentation content, never installation evidence.
    Q_PROPERTY(QString notes READ notes NOTIFY notesChanged)
    Q_PROPERTY(QVariantList noteBlocks READ noteBlocks NOTIFY notesChanged)
    Q_PROPERTY(bool notesLoading READ notesLoading NOTIFY notesChanged)
    Q_PROPERTY(QString releaseUrl READ releaseUrl NOTIFY releaseChanged)
    Q_PROPERTY(qint64 size READ size NOTIFY releaseChanged)
    Q_PROPERTY(QDateTime publishedAt READ publishedAt NOTIFY releaseChanged)
    Q_PROPERTY(int progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorChanged)
    Q_PROPERTY(QDateTime lastChecked READ lastChecked NOTIFY lastCheckedChanged)
    // True when the current Failed state came from a background/manual check
    // (no download was attempted yet) rather than from a download or install
    // preflight failure — lets QML offer "Check again" vs "Retry download".
    Q_PROPERTY(bool failedDuringCheck READ failedDuringCheck NOTIFY stateChanged)
    Q_PROPERTY(bool waitingForStable READ waitingForStable NOTIFY stateChanged)

public:
    enum class State
    {
        Idle,
        Checking,
        UpToDate,
        UpdateAvailable,
        Downloading,
        ReadyToInstall,
        PreparingForUpdate,
        Quiescent,
        Installing,
        Failed,
    };
    Q_ENUM(State)

    // owner/repo select the GitHub repo to poll; installedVersion should be
    // the running app's VERSION-file string (e.g. "0.6.7").
    // trustStatePath holds the anti-rollback release sequence and must live in
    // the user data root, not inside the replaceable program files.
    UpdateService(QString owner, QString repo, QString installedVersion, QString stagingRoot,
                  QString trustStatePath,
                  QObject *parent = nullptr);

    State state() const { return m_state; }
    QString stateName() const;
    QString installedVersion() const { return m_installedVersion; }
    QString latestVersion() const { return m_release ? identityOf(*m_release) : QString(); }
    QString releaseName() const { return m_release ? m_release->name : QString(); }
    QString notes() const;
    bool notesLoading() const;
    void setNotesLocale(const QString &locale);
    Q_INVOKABLE void retryNotes();
    QVariantList noteBlocks() const;
    QString releaseUrl() const { return m_release ? m_release->webUrl : QString(); }
    qint64 size() const { return m_release ? m_release->zipSize : 0; }
    QDateTime publishedAt() const { return m_release ? m_release->publishedAt : QDateTime(); }
    int progress() const { return m_progress; }
    QString errorText() const { return m_errorText; }
    QDateTime lastChecked() const { return m_lastChecked; }
    bool failedDuringCheck() const { return m_failedDuringCheck; }

    // Config-key persistence (updates.skipped_version, internal.updates.etag,
    // ...) is owned by the caller; these let it prime/read this instance.
    void restoreCachedRelease();
    // Opt-in beta channel. Call before restoreCachedRelease(); a later change
    // drops a cached answer that belongs to the other channel.
    void setIncludeBetas(bool include, bool recheck = false);
    bool includeBetas() const { return m_includeBetas; }
    bool waitingForStable() const;
    void primeCachedEtag(const QString &etag) { m_etag = etag; }
    void primeSkippedVersion(const QString &version) { m_skippedVersion = version; }
    // Without this the persisted timestamp was never read back, so the "at most
    // one automatic check a day" gate started over on every launch.
    void primeLastChecked(const QDateTime &when) { m_lastChecked = when; }
    // A rate-limit cooldown must survive a restart, or quitting and reopening
    // GameHQ becomes a way to hammer an exhausted budget.
    void primeNextAllowedCheck(const QDateTime &when) { m_nextAllowedCheck = when; }
    QDateTime nextAllowedCheck() const { return m_nextAllowedCheck; }
    QString cachedEtag() const { return m_etag; }
    // The ETag actually worth sending: an ETag with no cached release behind it
    // only buys a 304 that resolves to "up to date".
    QString conditionalEtag() const;

    // Command policy (docs/updater.md): discovery commands - checkNow(),
    // skipVersion(), downloadUpdate() - run only while the service is idle
    // (Idle, UpToDate, UpdateAvailable, Failed); while busy() they are ignored
    // here, not only disabled in QML. A channel change while busy is recorded
    // and its check deferred. cancelDownload() acts only on Downloading,
    // installAndRestart() only on ReadyToInstall, and downloadAndInstall() on
    // an idle offer, a running download or a ready package.
    Q_INVOKABLE void checkNow();
    // True while a check, download or install owns the service, including a
    // pre-install revalidation still on the wire. Automatic checks wait
    // instead of interrupting it.
    bool busy() const;
    // Test hook: send release discovery to a local fixture instead of GitHub.
    void setReleaseApiBase(const QString &base);
    Q_INVOKABLE void downloadUpdate();
    // One-click update: downloads (if needed), then starts installAndRestart()
    // as soon as the package is verified. Cancel or failure drops the request.
    Q_INVOKABLE void downloadAndInstall();
    Q_INVOKABLE void cancelDownload();
    Q_INVOKABLE void installAndRestart();
    Q_INVOKABLE void skipVersion();
    Q_INVOKABLE void openReleasePage() const;
    void markQuiescent();
    void markInstalling();
    void cancelPreparation(const QString &reason);
#ifdef GAMEHQ_UPDATE_SERVICE_TEST_HOOKS
    // Test-only seam, compiled solely into tst_updatediscovery: stands in for a
    // signed package the downloader verified, which needs an HTTPS origin.
    void deliverVerifiedDownloadForTesting(const VerifiedUpdate &verified);
    // Lifts the 5 s manual re-check guard so a sequence of answers runs at once.
    void resetRequestGuardForTesting() { m_lastCheckRequest.invalidate(); }
#endif

Q_SIGNALS:
    void stateChanged();
    void releaseChanged();
    void notesChanged();
    void progressChanged();
    void errorChanged();
    void lastCheckedChanged();
    // Caller should persist this to updates.skipped_version.
    void versionSkipped(const QString &version);
    // Caller should persist this to internal.updates.etag.
    void etagUpdated(const QString &etag);
    void nextAllowedCheckChanged(const QDateTime &when);
    void prepareForUpdateRequested();
    void quiescenceReached();
    // Emitted whenever a preparation or quiescence ends without installing,
    // whoever ended it (a failed revalidation, a changed release, the owner),
    // so the caller always resumes the capture work it paused.
    void preparationCancelled();
    void installApproved(const VerifiedUpdate &verified);

private:
    void setState(State state);
    void setNextAllowedCheck(const QDateTime &when);
    QString cooldownMessage() const;
    bool releaseIsNewerThanInstalled(const ReleaseInfo &release) const;
    bool channelAccepts(const ReleaseInfo &release) const;
    // "0.7.10" or "0.7.10-beta2"; what the user sees, skips and compares.
    static QString identityOf(const ReleaseInfo &release);
    State fallbackAfterCheck() const;
    void retireRelease();
    void applyRelease(const ReleaseInfo &release);
    void onSucceeded(const ReleaseInfo &release, const QString &etag);
    void onUnchanged(const QString &etag);
    void onNotFound();
    void onRateLimited(qint64 resetEpochSeconds);
    void onFailed(const QString &errorText);
    void onDownloadReady(const VerifiedUpdate &verified);
    // Checks the installation on the update worker, then continues here. A
    // failure ends in Failed with its reason. The state set before the call
    // (Downloading or PreparingForUpdate) keeps other commands out meanwhile.
    void runPreflight(bool beforeDownload, std::function<void()> proceed);
    void cancelPreflight();
    bool discardStaleRevalidation();
    void scheduleChannelCheck();
    bool finishObsoleteChannelCheck();

    RemoteReleaseNotes *m_notes;
    QString m_notesLocale = QStringLiteral("en-US");
    GitHubReleaseSource *m_source;
    UpdateDownloader *m_downloader;
    QString m_installedVersion;
    QString m_skippedVersion;
    bool m_includeBetas = false;
    QTimer *m_channelCheckTimer;
    bool m_channelCheckPending = false;
    State m_state = State::Idle;
    std::optional<ReleaseInfo> m_release;
    int m_progress = 0;
    QString m_errorText;
    QDateTime m_lastChecked;
    QString m_etag;
    VerifiedUpdate m_verified;
    std::shared_ptr<std::atomic_bool> m_preflight; // set while a preflight runs
    QString m_packageRoot;
    QString m_releaseCachePath;
    QElapsedTimer m_lastCheckRequest;
    bool m_revalidatingInstall = false;
    bool m_failedDuringCheck = false;
    bool m_installWhenReady = false;
    // Guards the one unconditional re-request after a 304 arrived with no
    // cached release, so a server that keeps answering 304 cannot loop.
    bool m_retriedWithoutCache = false;
    QDateTime m_nextAllowedCheck;   // UTC; invalid = no cooldown
};
