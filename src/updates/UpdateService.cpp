#include "updates/UpdateService.h"
#include "updates/RemoteReleaseNotes.h"
#include <QFileInfo>
#include <QFile>
#include <QSaveFile>
#include "updates/ReleaseCatalog.h"
#include "updates/GitHubReleaseSource.h"
#include "updates/UpdateDownloader.h"
#include "updates/VersionNumber.h"
#include "updates/UpdateFileWork.h"
#include "updates/UpdatePreflight.h"
#include "updates/UpdateSchedule.h"
#include "core/UpdateLayout.h"
#include "localization/NativeText.h"

#include <QDesktopServices>
#include <QDir>
#include <QLocale>
#include <QTimeZone>
#include <QUrl>
#include <QtLogging>
#include <QTimer>
#include <filesystem>
#include <limits>

QVariantList UpdateService::noteBlocks() const
{
    return m_notes->blocks();
}

QString UpdateService::notes() const { return m_notes->markdown(); }
bool UpdateService::notesLoading() const { return m_notes->loading(); }
void UpdateService::retryNotes() { m_notes->retry(); }
void UpdateService::setNotesLocale(const QString &locale)
{
    if (m_notesLocale == locale)
        return;
    m_notesLocale = locale;
    if (m_release)
        m_notes->select(m_release->version, m_release->tag, m_release->notes, locale);
}

UpdateService::UpdateService(QString owner, QString repo, QString installedVersion,
                             QString stagingRoot, QString trustStatePath, QObject *parent)
    : QObject(parent)
    , m_notes(new RemoteReleaseNotes(owner, repo,
          QFileInfo(trustStatePath).absolutePath() + QStringLiteral("/release-notes-cache"), this))
    , m_source(new GitHubReleaseSource(std::move(owner), std::move(repo), this))
    // Copied, not moved: m_releaseCachePath below is initialised later from the
    // same path, and a moved-from string put the discovery cache at the root
    // of the working directory's drive instead of beside the trust state.
    , m_downloader(new UpdateDownloader(stagingRoot, trustStatePath, this))
    , m_installedVersion(std::move(installedVersion))
    , m_packageRoot(QString::fromStdWString(update_layout::packageRootFromDownloads(
          std::filesystem::path(QDir(stagingRoot).absolutePath().toStdWString())).wstring()))
    , m_releaseCachePath(QFileInfo(trustStatePath).absolutePath() + QStringLiteral("/release-notes-cache/discovery.json"))
{
    m_channelCheckTimer = new QTimer(this);
    m_channelCheckTimer->setSingleShot(true);
    connect(m_channelCheckTimer, &QTimer::timeout, this, [this] {
        if (!m_channelCheckPending)
            return;
        if (busy() || UpdateSchedule::inCooldown(m_nextAllowedCheck, QDateTime::currentDateTimeUtc())
            || (m_lastCheckRequest.isValid() && m_lastCheckRequest.elapsed() < 5000)) {
            scheduleChannelCheck();
            return;
        }
        checkNow();
    });
    connect(m_notes, &RemoteReleaseNotes::changed, this, &UpdateService::notesChanged);
    connect(m_source, &GitHubReleaseSource::succeeded, this, &UpdateService::onSucceeded);
    connect(m_source, &GitHubReleaseSource::unchanged, this, &UpdateService::onUnchanged);
    connect(m_source, &GitHubReleaseSource::notFound, this, &UpdateService::onNotFound);
    connect(m_source, &GitHubReleaseSource::rateLimited, this, &UpdateService::onRateLimited);
    connect(m_source, &GitHubReleaseSource::failed, this, &UpdateService::onFailed);
    connect(m_downloader, &UpdateDownloader::progressChanged, this, [this](int progress) {
        if (m_progress == progress)
            return;
        m_progress = progress;
        Q_EMIT progressChanged();
    });
    connect(m_downloader, &UpdateDownloader::ready, this, &UpdateService::onDownloadReady);
    connect(m_downloader, &UpdateDownloader::cancelled, this, [this] {
        if (m_state != State::Downloading)
            return;
        m_installWhenReady = false;
        m_progress = 0;
        Q_EMIT progressChanged();
        setState(State::UpdateAvailable);
    });
    connect(m_downloader, &UpdateDownloader::failed, this, [this](const QString &reason) {
        if (m_state != State::Downloading)
            return;
        m_installWhenReady = false;
        m_errorText = reason;
        Q_EMIT errorChanged();
        m_progress = 0;
        Q_EMIT progressChanged();
        m_failedDuringCheck = false;
        setState(State::Failed);
    });
}

void UpdateService::onDownloadReady(const VerifiedUpdate &verified)
{
    if (m_state != State::Downloading)
        return;
    m_verified = verified;
    setState(State::ReadyToInstall);
    if (m_installWhenReady) {
        m_installWhenReady = false;
        // Queued so the downloader finishes its own ready handling first;
        // installAndRestart() re-checks the state and ignores a stale call.
        QMetaObject::invokeMethod(this, &UpdateService::installAndRestart,
                                  Qt::QueuedConnection);
    }
}

#ifdef GAMEHQ_UPDATE_SERVICE_TEST_HOOKS
void UpdateService::deliverVerifiedDownloadForTesting(const VerifiedUpdate &verified)
{
    if (!m_release.has_value())
        return;
    setState(State::Downloading);
    onDownloadReady(verified);
}
#endif

QString UpdateService::stateName() const
{
    switch (m_state) {
    case State::Idle: return QStringLiteral("Idle");
    case State::Checking: return QStringLiteral("Checking");
    case State::UpToDate: return QStringLiteral("UpToDate");
    case State::UpdateAvailable: return QStringLiteral("UpdateAvailable");
    case State::Downloading: return QStringLiteral("Downloading");
    case State::ReadyToInstall: return QStringLiteral("ReadyToInstall");
    case State::PreparingForUpdate: return QStringLiteral("PreparingForUpdate");
    case State::Quiescent: return QStringLiteral("Quiescent");
    case State::Installing: return QStringLiteral("Installing");
    case State::Failed: return QStringLiteral("Failed");
    }
    return QStringLiteral("Idle");
}

void UpdateService::setState(State state)
{
    if (m_state == state)
        return;
    const bool wasPreparing = m_state == State::PreparingForUpdate || m_state == State::Quiescent;
    m_state = state;
    Q_EMIT stateChanged();
    if (wasPreparing && state != State::Quiescent && state != State::Installing)
        Q_EMIT preparationCancelled();
    scheduleChannelCheck();
}

bool UpdateService::releaseIsNewerThanInstalled(const ReleaseInfo &release) const
{
    // The installed identity carries the build's beta number, so Beta 2 is
    // newer than an installed Beta 1 of the same VERSION, and the stable
    // release is newer than both.
    const auto latest = ReleaseIdentity::parse(identityOf(release));
    const auto installed = ReleaseIdentity::parse(m_installedVersion);
    return latest.has_value() && installed.has_value() && *latest > *installed;
}

bool UpdateService::channelAccepts(const ReleaseInfo &release) const
{
    return !release.draft && (!release.prerelease || m_includeBetas);
}

QString UpdateService::identityOf(const ReleaseInfo &release)
{
    return release.identity.isEmpty() ? release.version : release.identity;
}

bool UpdateService::waitingForStable() const
{
    const auto installed = ReleaseIdentity::parse(m_installedVersion);
    return !m_includeBetas && installed.has_value() && installed->isBeta()
        && (m_state == State::Idle || m_state == State::UpToDate);
}

void UpdateService::setIncludeBetas(bool include, bool recheck)
{
    if (m_includeBetas == include)
        return;
    m_includeBetas = include;
    m_source->setIncludeBetas(include);
    // The cached ETag answered for the other channel: a 304 would keep its
    // result, so the next check must be unconditional.
    if (!m_etag.isEmpty()) {
        m_etag.clear();
        Q_EMIT etagUpdated(m_etag);
    }
    // A download or install in flight finishes as chosen; only a beta that is
    // merely being offered disappears when the channel closes.
    if (!include && m_release.has_value() && m_release->prerelease
        && (m_state == State::UpdateAvailable || m_state == State::UpToDate
            || m_state == State::Failed || m_state == State::Idle || m_state == State::Checking)) {
        retireRelease();
        if (m_state != State::Checking)
            setState(State::UpToDate);
    }
    // Also refresh waitingForStable when changing channel without a state transition.
    Q_EMIT stateChanged();
    if (recheck) {
        m_channelCheckPending = true;
        scheduleChannelCheck();
    }
}

void UpdateService::scheduleChannelCheck()
{
    if (!m_channelCheckPending)
        return;
    m_channelCheckTimer->stop();
    if (busy())
        return;
    qint64 delay = m_lastCheckRequest.isValid()
        ? qMax<qint64>(0, 5001 - m_lastCheckRequest.elapsed()) : 0;
    if (UpdateSchedule::inCooldown(m_nextAllowedCheck, QDateTime::currentDateTimeUtc()))
        delay = qMax(delay, QDateTime::currentDateTimeUtc().msecsTo(m_nextAllowedCheck) + 1);
    m_channelCheckTimer->start(static_cast<int>(qMin<qint64>(delay, std::numeric_limits<int>::max())));
}

// A revalidation answer counts only while the preparation that asked for it
// still waits in Quiescent. After a cancellation, approving would install
// without the capture quiescence, and treating it as discovery would replace
// the ReadyToInstall package; it is dropped and frees the source instead.
bool UpdateService::discardStaleRevalidation()
{
    if (!m_revalidatingInstall || m_state == State::Quiescent)
        return false;
    m_revalidatingInstall = false;
    qInfo() << "UpdateService: discarding a revalidation answer after the installation was cancelled";
    scheduleChannelCheck();
    return true;
}

bool UpdateService::finishObsoleteChannelCheck()
{
    if (!m_channelCheckPending || m_revalidatingInstall || m_state != State::Checking)
        return false;
    // Let the old request finish before issuing one unconditional request for
    // the final selected channel. Never apply its ETag or stale release offer.
    setState(fallbackAfterCheck());
    return true;
}

// Drops the offer everywhere it lives: memory, the discovery cache and the
// release notes, so no later fallback or restart can bring it back.
void UpdateService::retireRelease()
{
    QFile::remove(m_releaseCachePath);
    m_notes->clear();
    if (!m_release.has_value())
        return;
    m_release.reset();
    Q_EMIT releaseChanged();
}

// A check that produced nothing usable never disturbs the last known-good
// result; fall back to whatever that result still justifies.
UpdateService::State UpdateService::fallbackAfterCheck() const
{
    return m_release.has_value() && channelAccepts(*m_release)
            && releaseIsNewerThanInstalled(*m_release)
            && identityOf(*m_release) != m_skippedVersion
        ? State::UpdateAvailable
        : State::UpToDate;
}

void UpdateService::setNextAllowedCheck(const QDateTime &when)
{
    if (m_nextAllowedCheck == when)
        return;
    m_nextAllowedCheck = when;
    Q_EMIT nextAllowedCheckChanged(m_nextAllowedCheck);
}

QString UpdateService::cooldownMessage() const
{
    return m_nextAllowedCheck.isValid()
        ? NativeText::get(
              //: Update-check cooldown message; %1 is a locale-formatted date and time.
              //% "GitHub temporarily limited update checks. GameHQ will try again after %1."
              QT_TRID_NOOP("gamehq.error.update.check_rate_limited_until"),
              "GitHub temporarily limited update checks. GameHQ will try again after %1.")
              .arg(QLocale().toString(m_nextAllowedCheck.toLocalTime(), QLocale::ShortFormat))
        : NativeText::get(
              //: Update-check cooldown message when the retry time is unavailable.
              //% "GitHub temporarily limited update checks. GameHQ will try again later."
              QT_TRID_NOOP("gamehq.error.update.check_rate_limited"),
              "GitHub temporarily limited update checks. GameHQ will try again later.");
}

bool UpdateService::busy() const
{
    switch (m_state) {
    case State::Checking:
    case State::Downloading:
    case State::ReadyToInstall:
    case State::PreparingForUpdate:
    case State::Quiescent:
    case State::Installing:
        return true;
    default:
        return m_revalidatingInstall;
    }
}

void UpdateService::setReleaseApiBase(const QString &base)
{
    m_source->setApiBase(base);
}

void UpdateService::checkNow()
{
    // A download, a verified package or an accepted installation owns the
    // service. Discovery would replace its state (a later answer reset
    // ReadyToInstall to UpdateAvailable, a cooldown fallback did so at once),
    // and a pre-install revalidation owns the source until it answers.
    if (busy()) {
        if (m_state != State::Checking)
            qInfo() << "UpdateService: check ignored while" << stateName()
                    << (m_revalidatingInstall ? "(revalidating)" : "");
        return;
    }
    // Inside a rate-limit cooldown a request is guaranteed to fail and spends
    // quota that is already gone. Say when it can be tried instead.
    if (UpdateSchedule::inCooldown(m_nextAllowedCheck, QDateTime::currentDateTimeUtc())) {
        m_errorText = cooldownMessage();
        Q_EMIT errorChanged();
        setState(fallbackAfterCheck());
        return;
    }
    // Rapid re-clicks of "Check again" must not turn into request bursts
    // against GitHub's anonymous rate limit.
    if (m_lastCheckRequest.isValid() && m_lastCheckRequest.elapsed() < 5000)
        return;
    m_channelCheckPending = false;
    m_channelCheckTimer->stop();
    m_lastCheckRequest.start();
    m_errorText.clear();
    Q_EMIT errorChanged();
    setState(State::Checking);
    m_source->checkLatest(conditionalEtag());
}

// An ETag is only useful next to the release it described. After a restart the
// ETag was primed from config but the release was not, so the first check sent
// If-None-Match, got 304, and resolved to UpToDate - an available update simply
// disappeared until GitHub's ETag happened to change.
QString UpdateService::conditionalEtag() const
{
    return m_release.has_value() ? m_etag : QString();
}

void UpdateService::restoreCachedRelease()
{
    if (busy())
        return;
    QFile cached(m_releaseCachePath);
    if (!cached.open(QIODevice::ReadOnly) || cached.size() > 1024 * 1024)
        return;
    const auto release = ReleaseCatalog::restoreSnapshot(cached.readAll());
    if (!release || !channelAccepts(*release) || !releaseIsNewerThanInstalled(*release))
        return;
    // ETag and snapshot are persisted separately. The first refresh must be
    // unconditional so an interrupted write cannot bind an ETag to old notes.
    m_etag.clear();
    applyRelease(*release);
}

void UpdateService::applyRelease(const ReleaseInfo &release)
{
    if (release.draft) {
        qInfo() << "UpdateService: ignoring draft release" << release.version;
        setState(State::UpToDate);
        return;
    }
    if (release.prerelease && !m_includeBetas) {
        qInfo() << "UpdateService: ignoring prerelease" << identityOf(release);
        setState(State::UpToDate);
        return;
    }
    if (!releaseIsNewerThanInstalled(release)) {
        qInfo() << "UpdateService: latest release" << identityOf(release)
                 << "is not newer than installed" << m_installedVersion;
        retireRelease();
        setState(State::UpToDate);
        return;
    }
    if (identityOf(release) == m_skippedVersion) {
        qInfo() << "UpdateService: release" << identityOf(release) << "was skipped by the user";
        m_release = release;
        Q_EMIT releaseChanged();
        setState(State::UpToDate);
        return;
    }

    m_release = release;
    m_notes->select(release.version, release.tag, release.notes, m_notesLocale);
    QDir().mkpath(QFileInfo(m_releaseCachePath).absolutePath());
    QSaveFile cached(m_releaseCachePath);
    const QByteArray snapshot = ReleaseCatalog::cacheSnapshot(release);
    if (cached.open(QIODevice::WriteOnly) && cached.write(snapshot) == snapshot.size())
        cached.commit();
    qInfo() << "UpdateService: offering update" << identityOf(release) << "over installed"
            << m_installedVersion;
    Q_EMIT releaseChanged();
    setState(State::UpdateAvailable);
}

void UpdateService::onSucceeded(const ReleaseInfo &release, const QString &etag)
{
    if (discardStaleRevalidation())
        return;
    if (finishObsoleteChannelCheck())
        return;
    // A newer release that is still uploading its assets is not a completed
    // check: skip the ETag (a cached one would answer 304 forever and hide the
    // finished assets) and leave lastChecked stale so the hourly automatic
    // wake retries instead of waiting out the 24h gate.
    const bool offerable = channelAccepts(release) && releaseIsNewerThanInstalled(release);
    const bool incomplete = offerable && !release.hasCompleteUpdateAssets();
    m_retriedWithoutCache = false;
    qInfo() << "UpdateService: release metadata received" << identityOf(release);
    setNextAllowedCheck({});   // GitHub answered, so any cooldown is over
    if (!incomplete) {
        m_lastChecked = QDateTime::currentDateTimeUtc();
        Q_EMIT lastCheckedChanged();
        if (etag != m_etag) {
            m_etag = etag;
            Q_EMIT etagUpdated(etag);
        }
    }
    if (m_revalidatingInstall) {
        m_revalidatingInstall = false;
        // Judged on the channel the download was accepted on (the request
        // was pinned to it), so leaving the beta channel mid-install does not
        // turn the accepted beta into a "changed" release.
        const bool unchanged = m_release.has_value() && !release.draft
            && release.prerelease == m_release->prerelease
            && identityOf(release) == identityOf(*m_release)
            && release.version == m_release->version
            && release.zipName == m_release->zipName
            && release.zipUrl == m_release->zipUrl
            && release.checksumUrl == m_release->checksumUrl
            && release.zipSize == m_release->zipSize;
        if (!unchanged) {
            m_errorText = NativeText::get(
                //: Update error shown when fresh release metadata differs from the downloaded release.
                //% "The release changed after download. Check again before installing."
                QT_TRID_NOOP("gamehq.error.update.release_changed"),
                "The release changed after download. Check again before installing.");
            Q_EMIT errorChanged();
            if (incomplete) {
                setState(fallbackAfterCheck());
                return;
            }
            applyRelease(release);
            return;
        }
        Q_EMIT installApproved(m_verified);
        return;
    }
    if (incomplete) {
        qInfo() << "UpdateService: release" << release.version
                << "is missing its update assets; keeping the previous result and re-checking later";
        setState(fallbackAfterCheck());
        return;
    }
    applyRelease(release);
}

void UpdateService::onUnchanged(const QString & /*etag*/)
{
    if (discardStaleRevalidation())
        return;
    if (finishObsoleteChannelCheck())
        return;
    if (m_revalidatingInstall) {
        m_revalidatingInstall = false;
        cancelPreparation(NativeText::get(
            //: Update error shown when the server cannot freshly validate the downloaded release.
            //% "The release could not be freshly revalidated before installation."
            QT_TRID_NOOP("gamehq.error.update.revalidation_not_fresh"),
            "The release could not be freshly revalidated before installation."));
        return;
    }
    // "Nothing changed" is only an answer when there is a cached result it can
    // refer to. Without one, ask again unconditionally rather than reporting
    // up to date on the strength of a release we do not have.
    if (!m_release.has_value() && !m_retriedWithoutCache) {
        m_retriedWithoutCache = true;
        m_etag.clear();
        Q_EMIT etagUpdated(m_etag);
        m_source->checkLatest(QString());
        return;
    }
    // 304 means the cached release is still the latest one, so an offer stays
    // visible. Hourly checks get 304 most of the time; clearing the release
    // here made an available update vanish an hour after it was found.
    m_retriedWithoutCache = false;
    qInfo() << "UpdateService: release metadata unchanged (HTTP 304)";
    setNextAllowedCheck({});   // GitHub answered, so any cooldown is over
    m_lastChecked = QDateTime::currentDateTimeUtc();
    Q_EMIT lastCheckedChanged();
    setState(fallbackAfterCheck());
}

void UpdateService::onNotFound()
{
    if (discardStaleRevalidation())
        return;
    if (finishObsoleteChannelCheck())
        return;
    if (m_revalidatingInstall) {
        // The verified package stays ReadyToInstall: the owner may retry,
        // and every retry asks GitHub again before installing.
        QFile::remove(m_releaseCachePath);
        m_revalidatingInstall = false;
        cancelPreparation(NativeText::get(
            //: Update error shown when a downloaded release no longer exists online.
            //% "The downloaded release was withdrawn before installation."
            QT_TRID_NOOP("gamehq.error.update.release_withdrawn"),
            "The downloaded release was withdrawn before installation."));
        return;
    }
    // GitHub answered that no offerable release exists: authoritative, unlike
    // a failed request. Forget the offer in memory too, or the next failure,
    // 304 or cooldown fallback offers the withdrawn release again.
    qInfo() << "UpdateService: no offerable release; retiring"
            << (m_release ? identityOf(*m_release) : QStringLiteral("nothing"));
    retireRelease();
    setNextAllowedCheck({});   // GitHub answered, so any cooldown is over
    m_lastChecked = QDateTime::currentDateTimeUtc();
    Q_EMIT lastCheckedChanged();
    m_errorText.clear();
    Q_EMIT errorChanged();
    setState(State::UpToDate);
}

void UpdateService::onRateLimited(qint64 resetEpochSeconds)
{
    if (discardStaleRevalidation())
        return;
    const QDateTime resetAt = resetEpochSeconds > 0
        ? QDateTime::fromSecsSinceEpoch(resetEpochSeconds, QTimeZone::UTC)
        : QDateTime();
    // Remember it. Reporting the limit and then forgetting it meant the hourly
    // automatic wake walked straight back into it, as did a retried install.
    setNextAllowedCheck(UpdateSchedule::cooldownUntil(resetAt, QDateTime::currentDateTimeUtc()));
    if (m_revalidatingInstall) {
        m_revalidatingInstall = false;
        cancelPreparation(NativeText::get(
            //: Update error shown when GitHub rate-limits the final installation check.
            //% "GitHub could not revalidate this release before installation. Try again later."
            QT_TRID_NOOP("gamehq.error.update.revalidation_rate_limited"),
            "GitHub could not revalidate this release before installation. Try again later."));
        return;
    }
    qWarning() << "UpdateService: GitHub rate-limited the update check, resets at" << resetAt;
    m_errorText = cooldownMessage();
    Q_EMIT errorChanged();
    // Never treat rate limiting as "no update" or as a hard failure: fall back
    // to whatever the last known-good result was.
    setState(fallbackAfterCheck());
}

void UpdateService::onFailed(const QString &errorText)
{
    if (discardStaleRevalidation())
        return;
    if (finishObsoleteChannelCheck())
        return;
    if (m_revalidatingInstall) {
        m_revalidatingInstall = false;
        cancelPreparation(NativeText::get(
            //: Update error; %1 is the unchanged network or server detail.
            //% "The release could not be revalidated: %1"
            QT_TRID_NOOP("gamehq.error.update.revalidation_failed"),
            "The release could not be revalidated: %1").arg(errorText));
        return;
    }
    qWarning() << "UpdateService: check failed:" << errorText;
    m_errorText = NativeText::get(
        //: Update-check error; %1 is the unchanged network or server detail.
        //% "Update check failed: %1"
        QT_TRID_NOOP("gamehq.error.update.check_failed"),
        "Update check failed: %1").arg(errorText);
    Q_EMIT errorChanged();
    // A failed check never disturbs a known-good result; only report Failed
    // when there is nothing good to fall back to.
    if (m_release.has_value()) {
        setState(fallbackAfterCheck());
    } else {
        m_failedDuringCheck = true;
        setState(State::Failed);
    }
}

void UpdateService::downloadUpdate()
{
    // Idle states only: Failed retries, UpdateAvailable starts. A ready
    // package or an accepted installation is never replaced by a new download.
    if (!m_release.has_value() || busy() || m_downloader->isActive())
        return;
    m_errorText.clear();
    Q_EMIT errorChanged();
    m_progress = 0;
    Q_EMIT progressChanged();
    setState(State::Downloading);
    runPreflight(true, [this] { m_downloader->start(*m_release); });
}

void UpdateService::runPreflight(bool beforeDownload, std::function<void()> proceed)
{
    struct Outcome { QString error; bool ok = false; };
    const auto token = m_preflight = std::make_shared<std::atomic_bool>(false);
    UpdateFileWork::run(this, token, [root = m_packageRoot, beforeDownload,
                                      bytes = m_release ? m_release->zipSize : 0] {
        if (beforeDownload)
            UpdatePreflight::retireCompletedUpdate(root);
        Outcome outcome;
        outcome.ok = UpdatePreflight::check(root, bytes, outcome.error);
        return outcome;
    }, [this, token, proceed = std::move(proceed)](const Outcome &outcome) {
        if (m_preflight != token)
            return;
        m_preflight.reset();
        if (outcome.ok) {
            proceed();
            return;
        }
        m_installWhenReady = false;
        m_errorText = outcome.error;
        Q_EMIT errorChanged();
        m_failedDuringCheck = false;
        setState(State::Failed);
    });
}

void UpdateService::cancelPreflight()
{
    if (m_preflight)
        m_preflight->store(true);
    m_preflight.reset();
}

void UpdateService::downloadAndInstall()
{
    if (m_state == State::ReadyToInstall) {
        installAndRestart();
        return;
    }
    // A running download installs once it is verified.
    if (m_state == State::Downloading) {
        m_installWhenReady = true;
        return;
    }
    if (busy())
        return;
    // Set before starting: a verified package already staged can report
    // ready synchronously from inside downloadUpdate().
    m_installWhenReady = true;
    downloadUpdate();
    if (m_state != State::Downloading)
        m_installWhenReady = false;
}

void UpdateService::cancelDownload()
{
    if (m_state != State::Downloading)
        return;
    if (m_preflight) {
        cancelPreflight();
        m_installWhenReady = false;
        setState(State::UpdateAvailable);
        return;
    }
    m_downloader->cancel();
}

void UpdateService::installAndRestart()
{
    if (m_state != State::ReadyToInstall)
        return;
    // A cancelled attempt's revalidation is still on the wire; a new attempt
    // would take its answer as its own. It lands within the transfer timeout.
    if (m_revalidatingInstall) {
        qInfo() << "UpdateService: install deferred until the previous revalidation answers";
        return;
    }
    m_errorText.clear();
    Q_EMIT errorChanged();
    setState(State::PreparingForUpdate);
    runPreflight(false, [this] { Q_EMIT prepareForUpdateRequested(); });
}

void UpdateService::markQuiescent()
{
    // Never past an installation check that has not answered yet.
    if (m_state != State::PreparingForUpdate || m_preflight)
        return;
    setState(State::Quiescent);
    Q_EMIT quiescenceReached();
    m_revalidatingInstall = true;
    // Ask on the channel the package was accepted on: a channel change while
    // the request is in flight must not decide this installation.
    m_source->checkLatest(QString(), m_includeBetas || (m_release && m_release->prerelease));
}

void UpdateService::markInstalling()
{
    if (m_state == State::Quiescent)
        setState(State::Installing);
}

void UpdateService::cancelPreparation(const QString &reason)
{
    if (m_state != State::PreparingForUpdate && m_state != State::Quiescent)
        return;
    cancelPreflight();
    m_errorText = reason;
    Q_EMIT errorChanged();
    setState(State::ReadyToInstall);
}

void UpdateService::skipVersion()
{
    // Skipping is an answer to an offer, not to a download or installation.
    if (!m_release.has_value() || busy())
        return;
    m_skippedVersion = identityOf(*m_release);
    Q_EMIT versionSkipped(m_skippedVersion);
    setState(State::UpToDate);
}

void UpdateService::openReleasePage() const
{
    const QString url = m_release ? m_release->webUrl : QString();
    if (!url.isEmpty())
        QDesktopServices::openUrl(QUrl(url));
}
