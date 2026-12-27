#include "capture/FramePumpService.h"
#include "core/ShutdownWait.h"
#include "core/MainThreadScope.h"
#include "core/GameIdentity.h"

#include "capture/AudioCapture.h"
#include "capture/AudioSourcePolicy.h"
#include "capture/CaptureBorderState.h"
#include "capture/CapturePublisher.h"
#include "capture/SegmentRecorder.h"
#include "config/ConfigKeys.h"
#include "config/CaptureLocations.h"
#include "config/ConfigManager.h"
#include "config/Paths.h"
#include "games/GameDetector.h"

#include "capture/ReplayPerformance.h"
#include <QClipboard>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QStorageInfo>
#include <QDir>
#include <windows.h>
#include <psapi.h>
#include <QDebug>
#include <QCryptographicHash>
#include <QDataStream>
#include <QImage>
#include <QIODevice>
#include <QMetaObject>
#include <QFuture>
#include <QPromise>
#include <QThreadPool>
#include <QScopeGuard>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QTimer>

#include <utility>

// The FramePumpWorker implementation is split across FramePumpPipeline.cpp
// (lifecycle, bring-up, poll) and ReplaySaveCoordinator.cpp (save path).

// How long an unfinished clip file may sit in a Clips folder before it counts
// as abandoned. Same 10 minutes the segment cache uses.
constexpr qint64 kStaleClipPartMaxAgeSecs = 600;

namespace
{
QSize parseResolution(const QString& value, const QSize& fallback)
{
    const QStringList parts = value.toLower().split(QLatin1Char('x'));
    if (parts.size() != 2)
        return fallback;
    bool okW = false;
    bool okH = false;
    const int w = parts.at(0).trimmed().toInt(&okW);
    const int h = parts.at(1).trimmed().toInt(&okH);
    if (!okW || !okH || w < 2 || h < 2)
        return fallback;
    return QSize(w, h);
}

QString replayCacheKey(const ForegroundGame& target)
{
    QByteArray identity;
    QDataStream stream(&identity, QIODevice::WriteOnly);
    stream << quint64(reinterpret_cast<quintptr>(target.hwnd)) << quint32(target.pid)
           << target.processStarted << target.externalSource << target.externalSessionId << target.externalId;
    return QString::fromLatin1(QCryptographicHash::hash(identity, QCryptographicHash::Sha256).left(12).toHex());
}

} // namespace

// ===========================================================================
//  FramePumpService — GUI-thread front-end
// ===========================================================================

FramePumpService::FramePumpService(ConfigManager* config, CaptureLocations* locations,
                                   QObject* parent)
    : QObject(parent)
    , m_config(config)
    , m_locations(locations)
    , m_targets(config)
{
    // A crash or a power cut mid-export leaves a reserved *.part behind. It is
    // invisible to the gallery, but nothing else would ever remove it. Only
    // files older than the threshold go: an export takes seconds, never ten
    // minutes, so a running one can never be swept away.
    if (m_locations)
        CapturePublisher::sweepStale(m_locations->clipsBaseRoot(), kStaleClipPartMaxAgeSecs);

    m_worker = new FramePumpWorker();   // no parent → we move it to m_thread
    m_worker->moveToThread(&m_thread);
    m_thread.setObjectName(QStringLiteral("GameHQ capture"));
    connect(&m_thread, &QThread::started, m_worker, &FramePumpWorker::onThreadStarted);
    // Release COM resources on their owning thread before reporting completion.
    connect(&m_thread, &QThread::finished, m_worker, &FramePumpWorker::onThreadFinished,
            Qt::DirectConnection);
    connect(&m_thread, &QThread::finished, this, &FramePumpService::shutdownFinished,
            Qt::QueuedConnection);
    connect(&m_buffer, &ReplayBufferState::stateChanged, this, &FramePumpService::bufferStateChanged);
    connect(&m_buffer, &ReplayBufferState::stateChanged, this, &FramePumpService::bufferStatusChanged);
    connect(&m_buffer, &ReplayBufferState::stateChanged, this, &FramePumpService::publishCaptureTarget);
    connect(&m_buffer, &ReplayBufferState::recordingStateChanged,
            this, &FramePumpService::recordingStateChanged);
    connect(&m_buffer, &ReplayBufferState::failed, this, &FramePumpService::failed);
    connect(&m_buffer, &ReplayBufferState::stateChanged, this,
            [this](ReplayBufferState::State state, const QString&) {
                if (state == ReplayBufferState::Starting || state == ReplayBufferState::Stopped
                    || state == ReplayBufferState::Failed) {
                    m_metrics.clear();
                    m_capturePaused = false;
                    emit metricsChanged();
                    m_borderState = CaptureBorder::Unknown;
                    m_borderDetail.clear();
                    emit captureBorderStateChanged();
                }
                if (state == ReplayBufferState::Stopped)
                    m_targetGame = {};
            });
    connect(m_worker, &FramePumpWorker::bufferStateChanged, this, &FramePumpService::onBufferState);
    // Another sound output or display may be what a waiting retry needs.
    connect(m_worker, &FramePumpWorker::audioOutputChanged, this, [this] { m_retry.clear(); });
    if (auto* app = qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
        connect(app, &QGuiApplication::screenAdded, this, [this] { m_retry.clear(); });
        connect(app, &QGuiApplication::screenRemoved, this, [this] { m_retry.clear(); });
    }
    connect(m_worker, &FramePumpWorker::borderStateChanged, this,
            [this](quint64 generation, int state, const QString& detail) {
                // Only the live generation may speak for the border, same fencing rule
                // the buffer state uses.
                if (generation != m_buffer.generation())
                    return;
                const auto next = static_cast<CaptureBorder::State>(state);
                if (next == m_borderState && detail == m_borderDetail)
                    return;
                m_borderState = next;
                m_borderDetail = detail;
                emit captureBorderStateChanged();
            });
    connect(m_worker, &FramePumpWorker::metricsReady, this,
            [this](quint64 generation, const QVariantMap& sample) {
                if (generation != m_buffer.generation() || m_preparingForUpdate || m_exitRequested
                    || !m_targetHasReplay || m_capturePaused || !m_buffer.canSave())
                    return;
                m_metrics = sample;
                emit metricsChanged();
            });
    connect(m_worker, &FramePumpWorker::restartRequested, this,
            [this](quint64 generation, const QString& reason) {
                if (generation != m_buffer.generation() || m_preparingForUpdate)
                    return;
                qInfo().noquote() << QStringLiteral("FramePump: %1 — rebuilding capture pipeline")
                                         .arg(reason);
                restartPipeline();
            });
    connect(m_worker, &FramePumpWorker::capturePausedChanged, this,
            [this](quint64 generation, bool paused) {
                if (generation != m_buffer.generation())
                    return;
                m_capturePaused = paused;
                m_metrics.clear();
                emit metricsChanged();
                publishCaptureTarget();
            });
    connect(m_worker, &FramePumpWorker::replaySpaceChanged, this, [this](bool paused) {
        m_replaySpaceLow = paused;
        if (m_exitRequested || m_preparingForUpdate)
            return;
        if (paused) {
            if (m_targetHasReplay)
                stopBuffer();
            emit replaySpaceLow();
        } else {
            autoTick();
        }
    });
    connect(m_worker, &FramePumpWorker::captureTargetLost, this, [this](quint64 generation) {
        if (generation != m_buffer.generation())
            return;
        if (GameDetector::windowMatchesProcess(m_targetGame.hwnd, m_targetGame.pid,
                                              m_targetGame.processStarted))
            clearCaptureTargets(); // input desktop changed
        stopBuffer();
        autoTick();
    });
    connect(m_worker, &FramePumpWorker::clipSaving, this, &FramePumpService::clipSaving);
    // There is one admitted replay export at a time. Immediate rejections carry
    // their own request id and must never overwrite the active export identity.
    connect(m_worker, &FramePumpWorker::clipSaved, this,
            [this](const QString& path, const QString& game, const QString& thumb, const QString& exe) {
                emit clipSaved(path, game, thumb, exe, m_activeReplayOperation);
            });
    connect(m_worker, &FramePumpWorker::clipFailed, this,
            [this](const QString& game, const QString& reason) {
                emit clipFailed(game, reason, m_activeReplayOperation);
            });
    connect(m_worker, &FramePumpWorker::saveRequestFinished, this, [this](quint64 requestId) {
        if (m_owners.finishSave(requestId)) {
            m_activeReplayOperation = 0;
            ownersChanged("save finished", requestId);
        }
    });
    connect(m_worker, &FramePumpWorker::windowScreenshotReady, this,
            [this](quint64 generation, quint64 requestId, const QImage& image, const QString& game, const QString& exePath) {
                if (!m_owners.finishScreenshot(requestId))
                    return;
                const bool sameTarget = generation == m_buffer.generation()
                    && GameDetector::onInputDesktop()
                    && GameDetector::windowMatchesProcess(m_targetGame.hwnd, m_targetGame.pid,
                                                          m_targetGame.processStarted)
                    && GameDetector::shouldCapture(m_targetGame, m_config);
                const auto operationId = std::exchange(m_activeScreenshotOperation, 0);
                ownersChanged("screenshot finished", requestId);
                if (sameTarget)
                    emit windowScreenshotReady(image, game, exePath, operationId);
                else
                    emit windowScreenshotFailed(QStringLiteral("Screenshot cancelled because the capture target changed"), operationId);
            });
    connect(m_worker, &FramePumpWorker::windowScreenshotFailed, this,
            [this](quint64, quint64 requestId, const QString& reason) {
                if (!m_owners.finishScreenshot(requestId))
                    return;
                const auto operationId = std::exchange(m_activeScreenshotOperation, 0);
                ownersChanged("screenshot failed", requestId);
                emit windowScreenshotFailed(reason, operationId);
            });
    connect(m_worker, &FramePumpWorker::exportBusyChanged, this, [this](bool busy) {
        if (m_exportBusy == busy)
            return;
        m_exportBusy = busy;
        emit exportBusyChanged(busy);
    });
    connect(m_worker, &FramePumpWorker::updateReady, this, [this](quint64 generation) {
        if (!m_preparingForUpdate || generation != m_buffer.generation())
            return;
        m_buffer.requestStop();
        emit updateReady();
    });

    // A light foreground poll feeds the target policy and arms automatic replay.
    m_autoEnabled = m_config ? m_config->value(ConfigKeys::ReplayAuto, true).toBool() : true;
    m_ownerClock.start();
    publishCursorPolicy();
    if (m_config) {
        connect(m_config, &ConfigManager::valueChanged, this, [this](const QString& key) {
            if (key == ConfigKeys::CaptureScreenshotCursor || key == ConfigKeys::ReplayCursor)
                publishCursorPolicy();
            if (key == ConfigKeys::CaptureMode || key == ConfigKeys::CaptureAllowedExecutables
                || key == ConfigKeys::CaptureBackground) {
                enforceTargetPolicy();
                if (key == ConfigKeys::CaptureBackground && !m_targets.backgroundEnabled() && !hasPinnedTarget())
                    useAutomaticCapture();
                else
                    autoTick();
            }
        });
        connect(m_config, &ConfigManager::groupReset, this, [this] {
            publishCursorPolicy();
            autoTick();
        });
    }
    m_autoTimer = new QTimer(this);
    m_autoTimer->setInterval(1500);
    connect(m_autoTimer, &QTimer::timeout, this, &FramePumpService::autoTick);
    m_autoTimer->start();

    m_thread.start();
}

void FramePumpService::onBufferState(quint64 generation, ReplayBufferState::State state,
                                     const QString& reason, ReplayFault fault)
{
    if (generation != m_buffer.generation() || !m_targetHasReplay || !m_targetGame.valid) {
        m_buffer.confirm(generation, state, reason);
        return;
    }
    const QString key = replayStartKey(m_targetGame);
    const qint64 now = m_ownerClock.elapsed();
    if (state != ReplayBufferState::Failed) {
        if (ReplayBufferState::isRecording(state))
            m_retry.recording(key, now);
        m_buffer.confirm(generation, state, reason);
        return;
    }
    const bool wasRecording = ReplayBufferState::isRecording(m_buffer.state());
    if (!m_preparingForUpdate
        && m_retry.failed(key, fault, wasRecording, now) == ReplayRetryPolicy::Action::RebuildNow) {
        qWarning().noquote() << QStringLiteral("FramePump: %1 - rebuilding capture pipeline").arg(reason);
        restartPipeline();
        return;
    }
    // Not rebuilt every capture tick; screenshots keep working (#37).
    if (m_retry.blocked(key, now))
        qInfo().noquote() << QStringLiteral("FramePump: replay for %1 (%2x%3) failed (%4) - "
                                            "screenshots only, replay retried later")
                                 .arg(m_targetGame.gameName).arg(m_targetGame.w)
                                 .arg(m_targetGame.h).arg(reason);
    m_buffer.confirm(generation, state, reason);
    QMetaObject::invokeMethod(m_worker, "releaseFailedSession", Qt::QueuedConnection,
                              Q_ARG(quint64, generation));
}

void FramePumpService::ownersChanged(const char* reason, quint64 requestId)
{
    qInfo().noquote() << QStringLiteral("ReplayOwner[%1]: %2 auto=%3 manual=%4 screenshot=%5 savePending=%6")
        .arg(requestId).arg(QLatin1String(reason))
        .arg(m_owners.owns(ReplayBufferOwners::Auto))
        .arg(m_owners.owns(ReplayBufferOwners::ManualSave))
        .arg(m_owners.owns(ReplayBufferOwners::WindowScreenshot)).arg(m_owners.savePending());
    if (!m_preparingForUpdate && !m_exitRequested && !m_owners.needsSession())
        stopBuffer();
}

void FramePumpService::saveReplay(const CaptureRequest& request)
{
    emit requestAccepted(request, CaptureRequest::Kind::Replay);
    const QString chain = request.tag();
    // Every exit below logs. Before this, the four early rejections emitted
    // clipFailed() and nothing else, so a save that died here left no trace of
    // the press at all - the exact shape of the reported "View/Back does
    // nothing" symptom.
    qInfo().noquote() << QStringLiteral("ReplaySave[%1]: accepted").arg(chain);
    const auto reject = [this, &chain, &request](const QString& game, const QString& reason) {
        qWarning().noquote() << QStringLiteral("ReplaySave[%1]: failed - %2").arg(chain, reason);
        emit clipFailed(game, reason, request.id);
    };
    if (m_preparingForUpdate) {
        reject(QStringLiteral("Replay"), QStringLiteral("Replay capture is paused for an update"));
        return;
    }
    if (m_exitRequested) {
        reject(QStringLiteral("Replay"), QStringLiteral("GameHQ is shutting down"));
        return;
    }
    if (m_owners.savePending()) {
        reject(QStringLiteral("Replay"), QStringLiteral("A replay save is already in progress"));
        return;
    }
    if (m_replaySpaceLow) {
        reject(QStringLiteral("Replay"), ReplayCache::lowSpaceReason());
        return;
    }
    if (!GameDetector::onInputDesktop()) {
        reject(QStringLiteral("Replay"), QStringLiteral("Capture is paused while Windows is locked"));
        return;
    }
    const auto foreground = GameDetector::current();
    auto current = selectTarget(foreground);
    if (!current.valid && foreground.isPlaynitePauseMenu) {
        if (!m_buffer.canSave()
            || !GameDetector::canRetainBehindPauseMenu(foreground, m_targetGame, m_config)) {
            reject(QStringLiteral("Replay"), QStringLiteral("No replay ready during game pause"));
            return;
        }
        current = m_targetGame;
    }
    if (!current.valid) {
        qInfo().noquote() << QStringLiteral("ReplaySave: no eligible window - %1")
                                 .arg(GameDetector::describeEligibility(foreground, m_config));
        reject(QStringLiteral("Replay"), QStringLiteral("No eligible window for replay capture"));
        return;
    }
    // Never a replay of another application than the one selected: a save
    // while the taskbar or a thin window is selected says why it cannot record.
    if (!replayStartAllowed(current)) {
        const QString last = GameDetector::sameCaptureTarget(current, m_targetGame) ? m_buffer.saveRejection()
                                                                                     : QString();
        reject(current.gameName, !replayEncodable(current) ? ReplayEncodeLimits::tooSmallFailure()
                                 : ReplayBufferState::isAudioFailure(last) ? last
                                 : ReplayEncodeLimits::retryPendingFailure());
        return;
    }
    const bool changeTarget = !GameDetector::sameCaptureTarget(current, m_targetGame);
    if (!GameDetector::captureWindowAvailable(current.hwnd) || (!changeTarget && m_capturePaused)) {
        reject(current.gameName, QStringLiteral("Capture is paused because the game has no fresh frames"));
        return;
    }
    if (changeTarget && m_owners.owns(ReplayBufferOwners::WindowScreenshot)) {
        reject(QStringLiteral("Replay"), QStringLiteral("A screenshot of another window is still pending"));
        return;
    }
    const int idleSeconds = m_config
        ? m_config->value(ConfigKeys::ReplayManualIdleSeconds, 90).toInt() : 90;
    const quint64 requestId = m_owners.acquireManual(m_ownerClock.elapsed(), idleSeconds);
    ownersChanged("manual save requested", requestId);
    if (!m_buffer.startRequested() || changeTarget || !m_targetHasReplay)
        startBuffer(current);
    if (!m_buffer.canSave()) {
        // A cold arm keeps its owner until the next save or bounded idle expiry.
        // No pending save is silently deferred until readiness.
        reject(m_buffer.gameName().isEmpty() ? QStringLiteral("Replay") : m_buffer.gameName(),
               m_buffer.saveRejection());
        return;
    }
    const QString failure = dispatchReplaySave(requestId, request.id, chain);
    if (!failure.isEmpty())
        reject(QStringLiteral("Replay"), failure);
}

QString FramePumpService::dispatchReplaySave(quint64 requestId, quint64 operationId, const QString& chain)
{
    // The owner token must still be the current manual owner with no save in
    // flight. A refused claim never dispatches: otherwise the worker would run
    // an export no pending state tracks, and its completion would overwrite
    // (or clear) another save's operation id.
    if (!m_owners.beginSave(requestId)) {
        ownersChanged("save claim refused", requestId);
        return m_owners.savePending() ? QStringLiteral("A replay save is already in progress")
                                      : QStringLiteral("Could not start replay save");
    }
    m_activeReplayOperation = operationId;
    ownersChanged("save dispatched", requestId);
    qInfo().noquote() << QStringLiteral("ReplaySave[%1]: armed generation=%2 owner=%3 game=%4")
                             .arg(chain).arg(m_buffer.generation()).arg(requestId)
                             .arg(m_buffer.gameName().isEmpty() ? QStringLiteral("?")
                                                                : m_buffer.gameName());
    const QString clipsBaseRoot = m_locations ? m_locations->clipsBaseRoot() : Paths::capturesRoot();
    if (!QMetaObject::invokeMethod(m_worker, "saveReplayOnWorker", Qt::QueuedConnection,
                                  Q_ARG(QString, clipsBaseRoot), Q_ARG(quint64, m_buffer.generation()),
                                  Q_ARG(quint64, requestId), Q_ARG(quint64, operationId))) {
        m_owners.finishSave(requestId);
        m_activeReplayOperation = 0;
        ownersChanged("save dispatch failed", requestId);
        return QStringLiteral("Could not dispatch replay save");
    }
    return {};
}

void FramePumpService::captureWindowScreenshot(quint64 operationId)
{
    if (m_exitRequested) {
        emit windowScreenshotFailed(QStringLiteral("GameHQ is shutting down"), operationId);
        return;
    }
    if (m_preparingForUpdate) {
        emit windowScreenshotFailed(QStringLiteral("screenshot capture is paused for an update"), operationId);
        return;
    }
    const bool onInputDesktop = GameDetector::onInputDesktop();
    const auto foreground = onInputDesktop ? GameDetector::current() : ForegroundGame{};
    const auto current = onInputDesktop ? selectTarget(foreground) : ForegroundGame{};
    if (!current.valid) {
        const QString reason = QStringLiteral("No eligible window for screenshot capture");
        qInfo().noquote() << QStringLiteral("Screenshot[%1]: skipped - %2").arg(operationId).arg(reason);
        // Why, without the window title (#43): game flags, Playnite match, mode.
        qInfo().noquote() << QStringLiteral("Screenshot[%1]: %2").arg(operationId)
                                 .arg(onInputDesktop ? GameDetector::describeEligibility(foreground, m_config)
                                                     : QStringLiteral("another desktop has the input"));
        emit windowScreenshotSkipped(reason, operationId);
        return;
    }
    if (!GameDetector::captureWindowAvailable(current.hwnd)) {
        emit windowScreenshotFailed(QStringLiteral("The game window is minimized or unavailable"), operationId);
        return;
    }
    const bool sameTarget = GameDetector::sameCaptureTarget(m_targetGame, current);
    const quint64 requestId = m_owners.acquireScreenshot();
    if (!requestId) {
        emit windowScreenshotFailed(QStringLiteral("A screenshot is already pending"), operationId);
        return;
    }
    m_activeScreenshotOperation = operationId;
    if (!sameTarget)
        m_owners.releaseColdManual();
    if (m_autoEnabled)
        m_owners.setAuto(true);
    ownersChanged("screenshot requested", requestId);
    if (!m_buffer.startRequested() || !sameTarget)
        startBuffer(current, m_autoEnabled
            || (m_owners.owns(ReplayBufferOwners::ManualSave) && !m_owners.savePending()));
    if (!m_buffer.startRequested()) {
        m_owners.finishScreenshot(requestId);
        m_activeScreenshotOperation = 0;
        ownersChanged("screenshot arm failed", requestId);
        emit windowScreenshotFailed(QStringLiteral("Could not start window capture"), operationId);
        return;
    }
    if (!QMetaObject::invokeMethod(m_worker, "captureScreenshotOnWorker", Qt::QueuedConnection,
                                  Q_ARG(quint64, m_buffer.generation()), Q_ARG(quint64, requestId))) {
        m_owners.finishScreenshot(requestId);
        m_activeScreenshotOperation = 0;
        ownersChanged("screenshot dispatch failed", requestId);
        emit windowScreenshotFailed(QStringLiteral("Could not dispatch window capture"), operationId);
        return;
    }
    // Backstop: a capture that never produces a frame (stopped pump, fresh
    // session with nothing presented yet) must not hold the lease forever,
    // or every later press reports "already pending".
    constexpr int kWindowScreenshotTimeoutMs = 5000;
    QTimer::singleShot(kWindowScreenshotTimeoutMs, this, [this, requestId] {
        if (!m_owners.finishScreenshot(requestId))
            return;
        QMetaObject::invokeMethod(m_worker, "cancelScreenshotOnWorker", Qt::QueuedConnection,
                                  Q_ARG(quint64, requestId));
        const auto operationId = std::exchange(m_activeScreenshotOperation, 0);
        ownersChanged("screenshot timed out", requestId);
        emit windowScreenshotFailed(QStringLiteral("No game frame available for screenshot"), operationId);
    });
}

void FramePumpService::prepareForUpdate()
{
    if (m_preparingForUpdate || m_exitRequested)
        return;
    m_preparingForUpdate = true;
    clearCaptureTargets();
    publishCaptureTarget();
    ownersChanged("update preparation");
    emit preparingForUpdateChanged(true);
    if (m_autoTimer)
        m_autoTimer->stop();
    if (m_exportBusy)
        emit updateWaitingForExport();
    QMetaObject::invokeMethod(m_worker, "prepareForUpdate", Qt::QueuedConnection,
                              Q_ARG(quint64, m_buffer.generation()));
}

void FramePumpService::cancelUpdatePreparation()
{
    if (!m_preparingForUpdate || m_exitRequested)
        return;
    m_preparingForUpdate = false;
    emit preparingForUpdateChanged(false);
    QMetaObject::invokeMethod(m_worker, "cancelUpdatePreparation", Qt::QueuedConnection);
    if (m_autoTimer && !m_autoTimer->isActive())
        m_autoTimer->start();
}

qint64 FramePumpService::estimatedReplayMiB(int rate, int seconds) const
{
    const int segment = m_config ? m_config->value(ConfigKeys::ReplaySegmentSeconds, 5).toInt() : 5;
    return (ReplayPerformance::estimate(rate, seconds, segment) + ReplayPerformance::MiB - 1)
        / ReplayPerformance::MiB;
}

QVariantMap FramePumpService::replayPreset(int profile) const
{
    const auto preset = ReplayPerformance::Quality::preset(profile);
    return {{QStringLiteral("fps"), preset.fps},
            {QStringLiteral("bitrateMbps"), preset.bitrateMbps}};
}

QVariantMap FramePumpService::replayQuality(int profile) const
{
    const auto defaults = ReplayPerformance::Quality::Default;
    const int fps = m_config ? m_config->value(ConfigKeys::ReplayFps, defaults.fps).toInt()
                             : defaults.fps;
    const int bitrate = m_config
        ? m_config->value(ConfigKeys::ReplayBitrateMbps, defaults.bitrateMbps).toInt()
        : defaults.bitrateMbps;
    const auto quality = ReplayPerformance::Quality::resolve(profile, fps, bitrate);
    return {{QStringLiteral("fps"), quality.fps},
            {QStringLiteral("bitrateMbps"), quality.bitrateMbps}};
}

QVariantMap FramePumpService::resourceSnapshot() const
{
    QVariantMap snapshot = m_metrics;
    snapshot.insert(QStringLiteral("state"), int(bufferState()));
    snapshot.insert(QStringLiteral("paused"), m_capturePaused);
    const QStorageInfo disk(Paths::replayCacheDir());
    if (disk.isValid() && disk.isReady()) {
        snapshot.insert(QStringLiteral("freeMiB"), disk.bytesAvailable() / ReplayPerformance::MiB);
        snapshot.insert(QStringLiteral("totalMiB"), disk.bytesTotal() / ReplayPerformance::MiB);
    }
    PROCESS_MEMORY_COUNTERS_EX counters{};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                                sizeof(counters)))
        snapshot.insert(QStringLiteral("privateMiB"), qint64(counters.PrivateUsage / ReplayPerformance::MiB));
    DWORD handles = 0;
    if (GetProcessHandleCount(GetCurrentProcess(), &handles))
        snapshot.insert(QStringLiteral("handles"), int(handles));
    return snapshot;
}

quint64 FramePumpService::scanRecoverableClips()
{
    const auto generation = ++m_recoveryGeneration;
    if (!m_locations || m_preparingForUpdate || m_exitRequested)
        return 0;
    const auto root = m_locations->clipsBaseRoot();
    if (root.isEmpty())
        return 0;

    // The disk probe owns only values. The continuation runs on this object's
    // thread and is dropped automatically if the service has gone away.
    QPromise<int> result;
    result.start();
    result.future().then(this, [this, root, generation](int count) {
        if (generation == m_recoveryGeneration && !m_preparingForUpdate && !m_exitRequested
            && m_locations && root == m_locations->clipsBaseRoot())
            emit recoverableClipsScanned(count, QDir::toNativeSeparators(root), generation);
    });
    QThreadPool::globalInstance()->start([root, result = std::move(result)]() mutable {
        result.addResult(CapturePublisher::recoverFinalized(root, false));
        result.finish();
    });
    return generation;
}

int FramePumpService::recoverClips(bool publishFiles)
{
    if (publishFiles)
        ++m_recoveryGeneration;
    if (!m_locations || m_preparingForUpdate || m_exitRequested
        || (publishFiles && !m_recoveredClipHandler))
        return 0;
    const auto root = m_locations->clipsBaseRoot();
    return CapturePublisher::recoverFinalized(root, publishFiles, [&](const QString& path) {
        return m_recoveredClipHandler(path, GameIdentity::inferFromPath(root, path));
    });
}

void FramePumpService::copyReplayMetrics() const
{
    auto values = resourceSnapshot();
    values.insert(QStringLiteral("version"), QCoreApplication::applicationVersion());
    QGuiApplication::clipboard()->setText(QString::fromUtf8(QJsonDocument::fromVariant(values).toJson()));
}

void FramePumpService::restartBuffer()
{
    // Settings changed: what failed before may work now.
    m_retry.clear();
    restartPipeline();
}

void FramePumpService::restartPipeline()
{
    m_autoEnabled = m_config ? m_config->value(ConfigKeys::ReplayAuto, true).toBool() : true;
    if (m_preparingForUpdate)
        return;
    if (!m_autoEnabled)
        m_owners.setAuto(false);
    ownersChanged("settings or capture restart", m_owners.manualToken());
    updateAutoTarget(GameDetector::current(), true);
}

FramePumpService::~FramePumpService()
{
    shutdownForExit();
    // An export, a segment rotation or an encoder call may still be running;
    // the worker finishes them (no file is cut short) before it quits.
    ShutdownWait::untilDone("capture worker (export/encoder/audio)",
                            [this](int ms) { return m_thread.wait(ms); });
    delete m_worker;
}

void FramePumpService::shutdownForExit()
{
    if (m_exitRequested)
        return;
    m_exitRequested = true;
    clearCaptureTargets();
    publishCaptureTarget();
    qInfo() << "FramePump: shutdown requested";
    m_autoTimer->stop();
    m_thread.requestInterruption();
    // FIFO dispatch lets admitted saves start before the terminal command.
    // Their completion publishes the clip and releases its segment lease.
    QMetaObject::invokeMethod(m_worker, &FramePumpWorker::shutdownForExit, Qt::QueuedConnection);
}

void FramePumpService::autoTick()
{
    const MainThreadScope scope("capture check");
    if (m_preparingForUpdate || m_exitRequested)
        return;
    if (!GameDetector::onInputDesktop()) {
        clearCaptureTargets();
        stopBuffer();
        emit foregroundGameDetected({}, {}, false);
        publishCaptureTarget();
        return;
    }
    const quint64 manualToken = m_owners.manualToken();
    if (m_owners.expireIdle(m_ownerClock.elapsed()))
        ownersChanged("manual idle expired", manualToken);
    updateAutoTarget(GameDetector::current());
}

QList<ForegroundGame> FramePumpService::captureTargets()
{
    // Runs while the tray menu opens, inside the shell's right-click: no
    // foreground detection, process snapshot or Playnite match here (t60). The
    // capture tick keeps the list current; a window that closed since is left
    // out, and pinTarget() verifies the chosen one fully.
    if (m_preparingForUpdate || m_exitRequested)
        return {};
    return m_targets.recent();
}

void FramePumpService::pinTarget(const ForegroundGame& target)
{
    if (m_preparingForUpdate || m_exitRequested || !GameDetector::onInputDesktop()
        || !m_targets.pin(target))
        return;
    autoTick();
}

void FramePumpService::useAutomaticCapture()
{
    m_targets.unpin();
    const auto selected = GameDetector::onInputDesktop()
        ? selectTarget(GameDetector::current()) : ForegroundGame{};
    if (!GameDetector::sameCaptureTarget(selected, m_targetGame)) {
        m_owners.setAuto(false);
        m_owners.releaseColdManual();
        stopBuffer();
    }
    autoTick();
}

void FramePumpService::clearCaptureTargets()
{
    m_targets.clear();
    m_selectedTarget = {};
    m_selectedInBackground = false;
    m_owners.setAuto(false);
    m_owners.releaseColdManual();
}

void FramePumpService::publishCaptureTarget()
{
    const bool selected = m_selectedTarget.valid;
    const bool sameSession = GameDetector::sameCaptureTarget(m_selectedTarget, m_targetGame);
    const bool paused = selected && (!GameDetector::captureWindowAvailable(m_selectedTarget.hwnd)
                                    || (sameSession && m_capturePaused));
    const bool recognized = selected && (m_selectedTarget.isGame || m_selectedTarget.hasExternalIdentity
        || (m_config && m_config->value(ConfigKeys::CaptureMode).toString() == QLatin1String("whitelist")));
    emit captureTargetChanged(m_selectedTarget.gameName, recognized, selected,
                              m_selectedInBackground, hasPinnedTarget(), paused);
    emit selectedBufferStateChanged(sameSession && m_targetHasReplay
        ? int(m_buffer.state()) : int(ReplayBufferState::Stopped));
}

void FramePumpService::updateAutoTarget(const ForegroundGame& g, bool restartRequested)
{
    enforceTargetPolicy();
    if (restartRequested)
        m_restartPending = true;
    const bool hadPin = hasPinnedTarget();
    const auto selected = selectTarget(g);
    const bool sticky = m_targets.backgroundEnabled() || hasPinnedTarget();
    if (!sticky && !hadPin && m_autoEnabled && m_owners.owns(ReplayBufferOwners::Auto) && m_buffer.startRequested()
        && GameDetector::canRetainBehindPauseMenu(g, m_targetGame, m_config)) {
        m_noGameTicks = 0;
        return;
    }
    m_selectedTarget = selected;
    m_selectedInBackground = selected.valid
        && (g.viaShellFallback || !GameDetector::sameCaptureTarget(selected, g));
    const auto publish = qScopeGuard([this] { publishCaptureTarget(); });
    if (g.valid && !g.isExcludedProcess) {
        emit foregroundGameDetected(g.gameName, g.executablePath,
                                    GameDetector::isConfirmedGame(g));
    } else {
        emit foregroundGameDetected({}, {}, false);
    }
    // #37: a taskbar click must not instantly throw away the replay of the
    // window in use for a strip the encoder refuses. Like any foreground
    // change it only gets the short grace: without background capture or a
    // pin the previous application is never recorded on (kept footage stays
    // in the segment cache for its return). Selection shows the window in front.
    if (m_autoEnabled && keepsReplayBehind(selected)) {
        if (++m_unrecordableTicks < 2) {
            logReplaySkipped(selected, "previous replay kept for the foreground grace");
            return;
        }
    } else {
        m_unrecordableTicks = 0;
    }
    if (m_autoEnabled && selected.valid) {
        m_noGameTicks = 0;
        if (!m_owners.owns(ReplayBufferOwners::Auto)) {
            m_owners.setAuto(true);
            ownersChanged("auto acquired");
        }
    } else {
        if (m_owners.owns(ReplayBufferOwners::Auto) && (sticky || hadPin || ++m_noGameTicks >= 2)) {
            m_owners.setAuto(false);
            ownersChanged("auto released after foreground grace");
        }
    }
    if (!selected.valid && (sticky || hadPin) && m_targetGame.valid) {
        m_owners.releaseColdManual();
        stopBuffer();
    }
    if (!selected.valid || !m_owners.needsSession())
        return;
    const bool sameTarget = GameDetector::sameCaptureTarget(m_targetGame, selected);
    if ((sticky || hadPin) && !sameTarget && m_targetGame.valid) {
        m_owners.releaseColdManual();
        stopBuffer();
    }
    const bool replayOwner = m_owners.owns(ReplayBufferOwners::Auto)
        || (m_owners.owns(ReplayBufferOwners::ManualSave) && !m_owners.savePending());
    if (!replayOwner)
        return;
    // An explicit request keeps its target. Defer a settings/recovery restart
    // until the approved game is back and in-flight frame requests have finished.
    if (!sticky && m_owners.hasExplicitOwner()
        && (!m_restartPending || !sameTarget || m_owners.savePending()
            || m_owners.owns(ReplayBufferOwners::WindowScreenshot)))
        return;
    if (sameTarget && m_owners.owns(ReplayBufferOwners::WindowScreenshot))
        return;
    if (sticky && !GameDetector::captureWindowAvailable(selected.hwnd))
        return;
    // Screenshots only: too small for the encoder, or its replay failed and
    // waits out its retry delay. Never rebuilt every tick (#37).
    if (m_replaySpaceLow)
        return;
    if (!replayStartAllowed(selected)) {
        logReplaySkipped(selected, replayEncodable(selected) ? "replay failed, retried later"
                                                             : "too small for replay recording");
        if (m_targetGame.valid && !sameTarget) {
            m_owners.releaseColdManual();
            stopBuffer();
        } else if (sameTarget && (m_restartPending
                                  || (m_targetHasReplay && m_buffer.startRequested()))) {
            // The recording window shrank below the minimum (the worker may
            // already wait for a rebuild): continue it capture-only, so
            // screenshots keep working and readiness stops claiming a replay.
            startBuffer(selected);
        }
        return;
    }
    if (m_restartPending || !m_buffer.startRequested() || !sameTarget || !m_targetHasReplay)
        startBuffer(selected);
}

QSize FramePumpService::replayResolution() const
{
    return parseResolution(
        m_config ? m_config->value(ConfigKeys::ReplayResolution,
                                   QStringLiteral("1920x1080")).toString()
                 : QStringLiteral("1920x1080"),
        QSize(1920, 1080));
}

QString FramePumpService::replayStartKey(const ForegroundGame& target) const
{
    return replayCacheKey(target) + QStringLiteral("-%1x%2").arg(target.w).arg(target.h);
}

bool FramePumpService::replayEncodable(const ForegroundGame& target) const
{
    return ReplayEncodeLimits::encodable(QSize(target.w, target.h), replayResolution());
}

bool FramePumpService::replayStartAllowed(const ForegroundGame& target) const
{
    return !m_replaySpaceLow && replayEncodable(target)
        && !m_retry.blocked(replayStartKey(target), m_ownerClock.elapsed());
}

bool FramePumpService::keepsReplayBehind(const ForegroundGame& selected) const
{
    // Never against a pin or a game background capture keeps: those win. The
    // previous replay must still pass the capture policy its session runs
    // under. updateAutoTarget() bounds this to the foreground grace.
    return selected.valid && !replayStartAllowed(selected) && !m_targets.holdsTarget()
        && m_targetGame.valid && m_targetHasReplay
        && m_buffer.startRequested()
        && !GameDetector::sameCaptureTarget(m_targetGame, selected)
        && GameDetector::shouldCapture(m_targetGame, m_config)
        && GameDetector::windowMatchesProcess(m_targetGame.hwnd, m_targetGame.pid,
                                              m_targetGame.processStarted);
}

void FramePumpService::logReplaySkipped(const ForegroundGame& target, const char* why)
{
    const QString key = replayStartKey(target) + QLatin1Char('|') + QLatin1String(why);
    if (m_replaySkipLogged.contains(key))
        return;
    if (m_replaySkipLogged.size() >= 32)
        m_replaySkipLogged.clear();
    m_replaySkipLogged.insert(key);
    const QSize encode = ReplayEncodeLimits::fitInsideEven(QSize(target.w, target.h), replayResolution());
    qInfo().noquote() << QStringLiteral("FramePump: no replay for %1 (%2x%3, encodes at %4x%5): %6")
                             .arg(target.gameName).arg(target.w).arg(target.h)
                             .arg(encode.width()).arg(encode.height()).arg(QLatin1String(why));
}

void FramePumpService::startBuffer(const ForegroundGame& g, bool recordReplay)
{
    if (m_preparingForUpdate || m_exitRequested || !m_owners.needsSession())
        return;
    m_restartPending = false;
    const QString gameName = g.gameName.isEmpty() ? QStringLiteral("Unknown Game") : g.gameName;
    const quint64 generation = m_buffer.requestStart(gameName);
    if (!GameDetector::shouldCapture(g, m_config)) {
        m_buffer.confirm(generation, ReplayBufferState::Failed,
                         QStringLiteral("No eligible foreground game for replay capture"));
        return;
    }
    // A screenshot of a window replay cannot record runs capture-only (#37).
    if (recordReplay && !replayStartAllowed(g))
        recordReplay = false;
    m_targetGame = g;
    m_targetHasReplay = recordReplay;
    m_capturePaused = false;
    m_noGameTicks = 0;
    // Hand-edited config must not reach the encoder unchecked: bitrate is
    // multiplied by 1e6 into an unsigned, and segment/length drive the ring.
    const auto qualityDefaults = ReplayPerformance::Quality::Default;
    const int configuredFps = m_config
        ? m_config->value(ConfigKeys::ReplayFps, qualityDefaults.fps).toInt()
        : qualityDefaults.fps;
    const int configuredBitrate = m_config
        ? m_config->value(ConfigKeys::ReplayBitrateMbps, qualityDefaults.bitrateMbps).toInt()
        : qualityDefaults.bitrateMbps;
    int preset = ReplayPerformance::Quality::DefaultProfile;
    if (recordReplay && !g.executablePath.isEmpty()) {
        const auto path = QDir::cleanPath(QDir::fromNativeSeparators(g.executablePath)).toCaseFolded();
        m_profileKey = QStringLiteral("replay.profile.") + QString::fromLatin1(
            QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256).toHex());
        m_profileName = gameName;
        preset = m_config ? m_config->value(m_profileKey, 0).toInt() : 0;
        emit metricsChanged();
    }
    // The same resolver the settings page uses to display the effective values.
    const auto quality = ReplayPerformance::Quality::resolve(preset, configuredFps, configuredBitrate);
    const int fps = quality.fps;
    const int mbps = quality.bitrateMbps;
    const int seg  = qBound(1, m_config ? m_config->value(ConfigKeys::ReplaySegmentSeconds, 5).toInt() : 5, 60);
    const int len  = qBound(5, m_config ? m_config->value(ConfigKeys::ReplayLengthSeconds, 300).toInt() : 300, 7200);
    const QSize res = replayResolution();
    const AudioSourcePolicy::Resolution audio = AudioSourcePolicy::resolve(
        m_config ? m_config->value(ConfigKeys::AudioSource, QStringLiteral("auto")).toString()
                 : QStringLiteral("auto"),
        m_config ? m_config->value(ConfigKeys::AudioEnabled, true).toBool() : true,
        AudioCapture::processLoopbackSupported());
    // t24: hidden, default-on — see ConfigKeys::InternalCaptureExperimentalHdr.
    const bool hdrExperimentalEnabled = m_config
        ? m_config->value(ConfigKeys::InternalCaptureExperimentalHdr,
                          ConfigKeys::InternalCaptureExperimentalHdrDefault).toBool()
        : ConfigKeys::InternalCaptureExperimentalHdrDefault;
    // #39: read on the GUI thread, published before the worker builds the recorder.
    SegmentRecorder::setEncoderReuseEnabled(m_config
        ? m_config->value(ConfigKeys::InternalCaptureEncoderReuse,
                          ConfigKeys::InternalCaptureEncoderReuseDefault).toBool()
        : ConfigKeys::InternalCaptureEncoderReuseDefault);
    // Copy at dispatch, never read mutable GUI-thread config on the worker.
    const CaptureBorder::SessionPolicy borderPolicy(m_config
        ? m_config->value(ConfigKeys::CaptureHideBorder, true).toBool() : true);
    // Retain foreground replay's short-gap recovery for the same window and
    // process instance. Background/pinned sessions always start a fresh ring.
    const QString cacheKey = recordReplay && g.processStarted
        && !m_targets.backgroundEnabled() && !hasPinnedTarget() ? replayCacheKey(g) : QString();
    qInfo().noquote() << QStringLiteral("FramePump: start requested on %1 (audio: %2)")
                             .arg(gameName, AudioSourcePolicy::toConfigValue(audio.source));
    const bool queued = QMetaObject::invokeMethod(m_worker,
        [worker = m_worker, generation, g, res, fps, mbps, seg, len, gameName,
         audio, hdrExperimentalEnabled, borderPolicy, recordReplay, cacheKey] {
            worker->startPump(generation, qulonglong(reinterpret_cast<quintptr>(g.hwnd)), g.pid,
                              res.width(), res.height(), fps, mbps, seg, len, gameName, g.executablePath,
                              int(audio.source), hdrExperimentalEnabled, borderPolicy,
                              g.processStarted, recordReplay, cacheKey);
        }, Qt::QueuedConnection);
    if (!queued)
        m_buffer.confirm(generation, ReplayBufferState::Failed,
                         QStringLiteral("Could not dispatch replay startup"));
}

// Copied at dispatch, never read on the worker (#41).
void FramePumpService::publishCursorPolicy()
{
    const bool screenshot = m_config
        ? m_config->value(ConfigKeys::CaptureScreenshotCursor, false).toBool() : false;
    const bool replay = m_config ? m_config->value(ConfigKeys::ReplayCursor, true).toBool() : true;
    QMetaObject::invokeMethod(m_worker, [worker = m_worker, screenshot, replay] {
        worker->setCursorPolicy(screenshot, replay);
    }, Qt::QueuedConnection);
}

void FramePumpService::enforceTargetPolicy()
{
    if (m_preparingForUpdate || !m_targetGame.valid)
        return;
    // In Only in games a target that is a game only because Playnite's launch
    // authorized it must prove that again: its stored verdict, an explicit
    // owner or the foreground grace never outlive the authorization (#43).
    const QString mode = m_config ? m_config->value(ConfigKeys::CaptureMode).toString()
                                  : QStringLiteral("only_in_games");
    const bool reprove = m_targetGame.externallyAuthorized
        && mode != QLatin1String("always") && mode != QLatin1String("whitelist");
    if (GameDetector::shouldCapture(m_targetGame, m_config)
        && GameDetector::windowMatchesProcess(m_targetGame.hwnd, m_targetGame.pid,
                                              m_targetGame.processStarted)
        && (!reprove || GameDetector::canRetainCaptureTarget(m_targetGame, m_config)))
        return;
    m_owners.setAuto(false);
    m_owners.releaseColdManual();
    // An already admitted export owns its segment lease separately. Stop
    // capturing the revoked target immediately, even if that export is busy.
    stopBuffer();
}

void FramePumpService::stopBuffer()
{
    m_restartPending = false;
    if (m_buffer.state() == ReplayBufferState::Stopped)
        return;
    m_targetGame = {};
    m_targetHasReplay = false;
    m_capturePaused = false;
    const quint64 generation = m_buffer.requestStop();
    m_noGameTicks = 0;
    QMetaObject::invokeMethod(m_worker, "stopPumpForGeneration", Qt::QueuedConnection,
                              Q_ARG(quint64, generation));
}
