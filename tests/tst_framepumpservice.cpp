#include "capture/ReplayBufferState.h"
#include "capture/FramePollPolicy.h"
#include "capture/CaptureSessionState.h"
#include "capture/ReplayRetryPolicy.h"
#include "capture/ReplayPerformance.h"
#include "capture/ReplayBufferOwners.h"
#include "capture/AudioSourcePolicy.h"

#include <QMetaEnum>
#include <QSignalSpy>
#include <QtTest>

// Exercise the state authority used by the real service, with worker facts
// supplied deterministically. WGC startup and real-game observation belong to
// the p2 group milestone, not this device-independent test.
class TestFramePumpService : public QObject
{
    Q_OBJECT
private slots:
    void repeatedGameSessions()
    {
        ReplayBufferState state;
        for (int i = 0; i < 2000; ++i) {
            const auto generation = state.requestStart(QString::number(i));
            QVERIFY(state.confirm(generation, ReplayBufferState::Recording));
            QVERIFY(state.confirm(generation, ReplayBufferState::Ready));
            state.requestStop();
            QVERIFY(!state.confirm(generation, ReplayBufferState::Recording));
            QVERIFY(!state.canSave());
        }
    }

    void interruptedCapture()
    {
        using namespace ReplayPerformance;
        QVERIFY(!interrupted(16, false));
        QVERIFY(interrupted(20000, false));   // slept, or a pool that went quiet
        QVERIFY(interrupted(1000, true));
    }

    void staticResizeNeedsNoSecondFrame()
    {
        FramePollPolicy::PendingResize resize;
        QVERIFY(!resize.due(5000));
        resize.observe({1280, 720}, {1280, 700}, 1000);
        QVERIFY(!resize.due(1499));
        QVERIFY(resize.due(1500));
        resize.observe({1280, 720}, {1280, 680}, 1600);
        resize.observe({1280, 720}, {1280, 680}, 1800);
        QVERIFY(!resize.due(2099));
        QVERIFY(resize.due(2100));
        resize = {}; // a matching frame arrived after all
        QVERIFY(!resize.due(3000));
    }

    void monitorRecording()
    {
        using namespace ReplayPerformance;
        Health h;
        for (int i = 0; i < 20; ++i)
            QVERIFY(!h.observe(0, 0, true, 600));
        for (int i = 0; i < 4; ++i)
            QVERIFY(!h.observe(30, 0, false, 600));
        QVERIFY(h.observe(30, 0, false, 600));
        QVERIFY(!h.observe(30, 1, true, 20));
        for (int i = 2; i < 6; ++i)
            QVERIFY(!h.observe(30, i, true, -300));
        QVERIFY(h.observe(30, 6, true, -300));
        QVERIFY(!h.observe(30, 7, true, -5));
        QCOMPARE(reserve(14, 300, 5), 512 * MiB);
        QVERIFY(reserve(500, 7200, 60) > 512 * MiB);
        QVERIFY(estimate(20, 900, 5) > estimate(14, 900, 5));
    }

    void pollDeadlines()
    {
        using namespace FramePollPolicy;
        QCOMPARE(screenshot(true, false, 299, false, -1, true), Screenshot::Wait);
        QCOMPARE(screenshot(true, false, 300, false, -1, true), Screenshot::StillSession);
        QCOMPARE(screenshot(true, false, 300, false, freshMs, true), Screenshot::StillSession);
        QCOMPARE(screenshot(true, false, 200, false, 1999, true), Screenshot::CachedFrame);
        QCOMPARE(screenshot(true, true, 300, true, 0, true), Screenshot::Wait);
        QCOMPARE(screenshot(true, false, 300, false, 1, false), Screenshot::StillSession);
        QCOMPARE(screenshot(false, false, 300, true, 0, false), Screenshot::Wait);
        QVERIFY(!holdDue(stillMs - 1, 5000, true, true));      // frames still arrive
        QVERIFY(holdDue(stillMs, 10, true, false));            // the last change was skipped
        QVERIFY(holdDue(stillMs, 10, false, true));            // a segment without video
        QVERIFY(!holdDue(5000, holdMs - 1, false, false));
        QVERIFY(holdDue(5000, holdMs, false, false));
    }

    void sessionStates_data()
    {
        using namespace CaptureSession;
        QTest::addColumn<State>("now");
        QTest::addColumn<Facts>("facts");
        QTest::addColumn<State>("next");
        const Facts moving;
        const auto with = [&](auto change) { Facts f = moving; change(f); return f; };
        const Facts still = with([](Facts& f) { f.pictureAgeMs = 60000; });
        const Facts hidden = with([](Facts& f) { f.windowAvailable = false; f.pictureAgeMs = 60000; });
        const Facts gone = with([](Facts& f) { f.targetAlive = f.windowAvailable = false; });
        const Facts back = with([](Facts& f) { f.newFrame = true; });
        const Facts backStill = with([](Facts& f) { f.backForMs = 2000; });
        QTest::newRow("moving") << State::Live << moving << State::Live;
        QTest::newRow("stands still") << State::Live << still << State::Still;
        QTest::newRow("moves again") << State::Still << moving << State::Live;
        QTest::newRow("still for long") << State::Still << still << State::Still;
        QTest::newRow("minimised") << State::Live << hidden << State::Hidden;
        QTest::newRow("minimised while still") << State::Still << hidden << State::Hidden;
        QTest::newRow("closed") << State::Still << gone << State::TargetLost;
        QTest::newRow("closed while minimised") << State::Hidden << gone << State::TargetLost;
        QTest::newRow("just back") << State::Hidden << moving << State::Hidden;
        QTest::newRow("back and moving") << State::Hidden << back << State::Rebuilding;
        QTest::newRow("back without a change") << State::Hidden << backStill << State::Rebuilding;
        QTest::newRow("back, screenshot in flight") << State::Hidden
            << with([](Facts& f) { f.newFrame = f.oneShotBusy = true; }) << State::Hidden;
        QTest::newRow("back, screenshots only") << State::Hidden
            << with([](Facts& f) { f.newFrame = true; f.recording = false; }) << State::Live;
        for (const State end : {State::Rebuilding, State::Failed, State::TargetLost}) {
            QTest::addRow("ended %d stays ended", int(end)) << end << back << end;
            QTest::addRow("ended %d, closed", int(end)) << end << gone << end;
        }
    }

    void sessionStates()
    {
        using namespace CaptureSession;
        QFETCH(State, now);
        QFETCH(Facts, facts);
        QFETCH(State, next);
        QCOMPARE(int(CaptureSession::next(now, facts)), int(next));
        QCOMPARE(polls(next), next <= State::Hidden);
        QCOMPARE(records(next), next == State::Live || next == State::Still);
    }

    void oneShotBusyCoversPendingAndStillShots()
    {
        using namespace CaptureSession;
        QVERIFY(!oneShotBusy(false, false));
        QVERIFY(oneShotBusy(true, false));    // a request still waiting for its frame
        QVERIFY(oneShotBusy(false, true));    // a one-shot picture session polling
        QVERIFY(oneShotBusy(true, true));
    }

    // #aud6: a rebuild stops polling, so it waits for a pending or running
    // one-shot picture and replays its request afterwards.
    void rebuildWaitsForOneShotPictures()
    {
        using namespace CaptureSession;
        Facts back;
        back.newFrame = true;
        Facts pending = back;
        pending.oneShotBusy = oneShotBusy(true, false);
        QCOMPARE(int(next(State::Hidden, pending)), int(State::Hidden));
        Facts still = back;
        still.oneShotBusy = oneShotBusy(false, true);
        QCOMPARE(int(next(State::Hidden, still)), int(State::Hidden));
        QVERIFY(next(State::Hidden, back) == State::Rebuilding);
    }

    void endpointChangeFindsItsOutput()
    {
        using namespace CaptureSession;
        EndpointFacts facts;
        QCOMPARE(int(endpointChange(facts)), int(Endpoint::Rebuild));
        facts.recording = false;
        QCOMPARE(int(endpointChange(facts)), int(Endpoint::Ignore));
        facts.recording = true;
        facts.sameEndpoint = true;
        QCOMPARE(int(endpointChange(facts)), int(Endpoint::Ignore));
    }

    void compatibleEndpointSwapsInPlaceEvenMidScreenshot()
    {
        using namespace CaptureSession;
        EndpointFacts facts;
        facts.formatMatches = true;
        facts.screenshotPending = true;
        QCOMPARE(int(endpointChange(facts)), int(Endpoint::Swap));
        facts = EndpointFacts{};
        facts.formatMatches = true;
        facts.stillCapture = true;
        QCOMPARE(int(endpointChange(facts)), int(Endpoint::Swap));
    }

    void incompatibleEndpointLetsPendingPicturesFinish()
    {
        using namespace CaptureSession;
        EndpointFacts facts;   // format differs: only a new pipeline can follow
        QCOMPARE(int(endpointChange(facts)), int(Endpoint::Rebuild));
        facts.screenshotPending = true;
        QCOMPARE(int(endpointChange(facts)), int(Endpoint::RebuildAfterOneShot));
        facts = EndpointFacts{};
        facts.stillCapture = true;
        QCOMPARE(int(endpointChange(facts)), int(Endpoint::RebuildAfterOneShot));
    }

    void everyFaultWaitsLongerEachTime_data()
    {
        QTest::addColumn<ReplayFault>("fault");
        QTest::addColumn<qint64>("first");
        QTest::newRow("too small") << ReplayFault::WindowTooSmall << qint64(30000);
        QTest::newRow("recorder") << ReplayFault::RecorderFailed << qint64(30000);
        QTest::newRow("audio") << ReplayFault::AudioFailed << qint64(5000);
        QTest::newRow("capture") << ReplayFault::CaptureFailed << qint64(5000);
    }

    void everyFaultWaitsLongerEachTime()
    {
        QFETCH(ReplayFault, fault);
        QFETCH(qint64, first);
        using Action = ReplayRetryPolicy::Action;
        const QString key = QStringLiteral("window");
        ReplayRetryPolicy policy;
        qint64 now = 1000, wait = first;
        for (int attempt = 0; attempt < 10; ++attempt) {
            QVERIFY(policy.failed(key, fault, false, now) == Action::Wait);
            QVERIFY(policy.blocked(key, now + wait - 1));
            QVERIFY(!policy.blocked(key, now + wait));
            QVERIFY(!policy.blocked(QStringLiteral("other window"), now));
            now += wait;
            wait = qMin(wait * 2, qint64(300000));
        }
        QVERIFY(policy.failed(key, fault, false, now) == Action::Wait);
        policy.clear();                          // changed device or setting
        QVERIFY(!policy.blocked(key, now));
    }

    void aRecordingThatKeepsBreakingStopsRebuilding()
    {
        using Action = ReplayRetryPolicy::Action;
        const QString key = QStringLiteral("window");
        ReplayRetryPolicy policy;
        qint64 now = 1000;
        for (int i = 0; i < 3; ++i, now += 4000) {
            policy.recording(key, now);
            QVERIFY(policy.failed(key, ReplayFault::AudioFailed, true, now + 2000) == Action::RebuildNow);
            QVERIFY(!policy.blocked(key, now + 2000));
        }
        // Then it waits, and starting for two seconds does not reset the wait.
        qint64 last = 0;
        for (int i = 0; i < 5; ++i) {
            QVERIFY(policy.failed(key, ReplayFault::AudioFailed, true, now) == Action::Wait);
            qint64 wait = 0;
            while (policy.blocked(key, now + wait))
                wait += 1000;
            QVERIFY2(wait > last, qPrintable(QString::number(wait)));
            last = wait;
            now += wait;
            policy.recording(key, now);
            QVERIFY(!policy.blocked(key, now));
            now += 2000;
        }
        // A minute of recording is a recovery.
        policy.recording(key, now);
        now += 200000;
        QVERIFY(policy.failed(key, ReplayFault::AudioFailed, true, now) == Action::RebuildNow);
        // Conditions that end on their own never delay a start.
        policy.clear();
        QVERIFY(policy.failed(key, ReplayFault::LowSpace, false, now) == Action::Wait);
        QVERIFY(policy.failed(key, ReplayFault::UpdatePending, false, now) == Action::Wait);
        QVERIFY(policy.failed(key, ReplayFault::WindowUnavailable, false, now) == Action::Wait);
        QVERIFY(!policy.blocked(key, now));
    }

    void queuedWorkerDelay_data()
    {
        QTest::addColumn<int>("steps");
        QTest::addColumn<int>("delay");
        QTest::newRow("access broker timeout") << 100 << 20;
        QTest::newRow("audio endpoint retries") << 2 << 250;
        QTest::newRow("idle worker") << 0 << 0;
    }

    void queuedWorkerDelay()
    {
        QFETCH(int, steps);
        QFETCH(int, delay);
        QThread thread;
        auto* worker = new QObject;
        worker->moveToThread(&thread);
        connect(&thread, &QThread::finished, worker, &QObject::deleteLater);
        QElapsedTimer clock;
        qint64 screenshot = -1, stop = -1;
        clock.start();
        QMetaObject::invokeMethod(worker, [=] {
            for (int i = 0; i < steps; ++i)
                QThread::msleep(delay);
        }, Qt::QueuedConnection);
        QMetaObject::invokeMethod(worker, [&] { screenshot = clock.elapsed(); }, Qt::QueuedConnection);
        QMetaObject::invokeMethod(worker, [&] { stop = clock.elapsed(); thread.quit(); }, Qt::QueuedConnection);
        thread.start();
        thread.wait();
        qInfo() << "Simulated queued screenshot / stop (ms)" << screenshot << stop;
        QVERIFY(screenshot >= steps * delay - 20);
        QVERIFY(stop >= screenshot);
    }

    void audioRearmsAreBoundedForCaptureAndEncoderFailures()
    {
        // One budget serves both failure kinds: a repeating AAC encoder drop
        // must stop after three re-arms just like a failing WASAPI stream.
        ReplayBufferState::AudioRearmBudget budget;
        QVERIFY(budget.allow(1000));      // capture read failure
        QVERIFY(budget.allow(5000));      // encoder lost audio
        QVERIFY(budget.allow(9000));      // encoder lost audio
        QVERIFY(!budget.allow(13000));    // fourth in the window: fail
        QVERIFY(!budget.allow(60000));
        // A quiet window restores recovery.
        QVERIFY(budget.allow(13000 + ReplayBufferState::AudioRearmBudget::kWindowMs + 1));
    }
    void audioFailureStaysTheSaveAnswerAcrossRearm()
    {
        ReplayBufferState buffer;
        quint64 generation = buffer.requestStart(QStringLiteral("Game"));
        QVERIFY(buffer.confirm(generation, ReplayBufferState::Failed,
                               ReplayBufferState::audioFailure()));
        QCOMPARE(buffer.saveRejection(), ReplayBufferState::audioFailure());
        // A save on a failed buffer re-arms it; the user must still learn why.
        generation = buffer.requestStart(QStringLiteral("Game"));
        QCOMPARE(buffer.saveRejection(), ReplayBufferState::audioFailure());
        QVERIFY(buffer.confirm(generation, ReplayBufferState::Recording));
        QCOMPARE(buffer.saveRejection(),
                 ReplayBufferState::saveRejection(ReplayBufferState::Recording));
        QVERIFY(buffer.confirm(generation, ReplayBufferState::Failed, "recorder failed"));
        QCOMPARE(buffer.saveRejection(),
                 ReplayBufferState::saveRejection(ReplayBufferState::Failed));
    }

    void audioSourceResolvesWithoutSilentDesktopFallback_data()
    {
        QTest::addColumn<QString>("configured");
        QTest::addColumn<bool>("legacyEnabled");
        QTest::addColumn<bool>("supported");
        QTest::addColumn<QString>("expected");
        QTest::addColumn<bool>("unsupported");
        QTest::newRow("auto-prefers-game") << "auto" << true << true << "game" << false;
        QTest::newRow("auto-old-windows-uses-desktop") << "auto" << true << false << "desktop" << false;
        QTest::newRow("auto-keeps-legacy-off") << "auto" << false << true << "off" << false;
        QTest::newRow("unknown-value-is-auto") << "bogus" << true << true << "game" << false;
        QTest::newRow("explicit-desktop") << "desktop" << false << true << "desktop" << false;
        QTest::newRow("explicit-off") << "off" << true << true << "off" << false;
        QTest::newRow("explicit-game") << "game" << false << true << "game" << false;
        // Never quietly records unrelated apps: an explicit game choice on an
        // old build stays game and reports why it cannot record.
        QTest::newRow("explicit-game-old-windows") << "game" << true << false << "game" << true;
    }
    void audioSourceResolvesWithoutSilentDesktopFallback()
    {
        QFETCH(QString, configured);
        QFETCH(bool, legacyEnabled);
        QFETCH(bool, supported);
        QFETCH(QString, expected);
        QFETCH(bool, unsupported);
        const auto resolution = AudioSourcePolicy::resolve(configured, legacyEnabled, supported);
        QCOMPARE(AudioSourcePolicy::toConfigValue(resolution.source), expected);
        QCOMPARE(resolution.gameAudioUnsupported, unsupported);
        QCOMPARE(AudioSourcePolicy::effectiveSelection(configured, legacyEnabled, supported),
                 expected);
    }
    void processLoopbackNeedsBuild20348()
    {
        QVERIFY(!AudioSourcePolicy::isProcessLoopbackBuild(0));
        QVERIFY(!AudioSourcePolicy::isProcessLoopbackBuild(19045));   // Windows 10 22H2
        QVERIFY(AudioSourcePolicy::isProcessLoopbackBuild(20348));
        QVERIFY(AudioSourcePolicy::isProcessLoopbackBuild(22631));    // Windows 11
    }
    void gameAudioFailureKeepsItsOwnReason()
    {
        ReplayBufferState buffer;
        for (const QString& reason : { ReplayBufferState::gameAudioFailure(),
                                       ReplayBufferState::gameAudioUnsupported() }) {
            QVERIFY(ReplayBufferState::isAudioFailure(reason));
            quint64 generation = buffer.requestStart(QStringLiteral("Game"));
            QVERIFY(buffer.confirm(generation, ReplayBufferState::Failed, reason));
            QCOMPARE(buffer.saveRejection(), reason);
            generation = buffer.requestStart(QStringLiteral("Game"));
            QCOMPARE(buffer.saveRejection(), reason);
            QVERIFY(buffer.confirm(generation, ReplayBufferState::Recording));
        }
        QVERIFY(!ReplayBufferState::isAudioFailure(QStringLiteral("recorder failed")));
    }

    void manualColdArmBecomesReadyAndSaves()
    {
        ReplayBufferState buffer;
        ReplayBufferOwners owners;
        const auto token = owners.acquireManual(0, 90);
        const auto generation = buffer.requestStart("Manual game");
        QVERIFY(owners.needsSession());
        QVERIFY(!buffer.canSave());
        QVERIFY(!owners.savePending()); // cold rejection does not release or queue a save
        QVERIFY(buffer.confirm(generation, ReplayBufferState::Recording));
        QVERIFY(buffer.confirm(generation, ReplayBufferState::Ready));
        QVERIFY(buffer.canSave());
        QCOMPARE(owners.acquireManual(7000, 90), token);
        QVERIFY(owners.beginSave(token));
        QVERIFY(owners.savePending());
        QVERIFY(!owners.expireIdle(1000000)); // export cannot expire mid-flight
        QCOMPARE(owners.acquireManual(1000001, 90), quint64(0)); // repeated save is rejected
        QVERIFY(!owners.finishSave(token + 1));
        QVERIFY(owners.finishSave(token));
        QVERIFY(!owners.needsSession());
    }

    void manualOwnershipSurvivesSettingsRestartAndStaleCallbacks()
    {
        ReplayBufferState buffer;
        ReplayBufferOwners owners;
        owners.setAuto(true);
        const auto token = owners.acquireManual(0, 90);
        const auto oldGeneration = buffer.requestStart("Manual game");
        QVERIFY(buffer.confirm(oldGeneration, ReplayBufferState::Recording));
        QVERIFY(buffer.confirm(oldGeneration, ReplayBufferState::Ready));
        QVERIFY(owners.beginSave(token));
        owners.setAuto(false); // settings disable always-on while manually owned
        QVERIFY(owners.needsSession());
        const auto newGeneration = buffer.requestStart("Manual game");
        QVERIFY(!buffer.confirm(oldGeneration, ReplayBufferState::Failed));
        QCOMPARE(owners.manualToken(), token);
        QVERIFY(buffer.confirm(newGeneration, ReplayBufferState::Recording));
        QVERIFY(owners.finishSave(token)); // original export may finish after pipe replacement
        QVERIFY(!owners.needsSession());
        const auto newToken = owners.acquireManual(5000, 90);
        QVERIFY(newToken != token);
        QVERIFY(!owners.finishSave(token));
        QCOMPARE(owners.manualToken(), newToken);
    }

    void hdrAndManualOwnersReleaseIndependently()
    {
        ReplayBufferOwners owners;
        const auto manual = owners.acquireManual(0, 90);
        const auto hdr = owners.acquireScreenshot();
        QVERIFY(hdr != 0);
        QCOMPARE(owners.acquireScreenshot(), quint64(0));
        QVERIFY(owners.finishScreenshot(hdr));
        QVERIFY(owners.owns(ReplayBufferOwners::ManualSave));
        const auto nextHdr = owners.acquireScreenshot();
        QVERIFY(!owners.finishScreenshot(hdr));
        QVERIFY(owners.beginSave(manual));
        QVERIFY(owners.finishSave(manual));
        QVERIFY(owners.owns(ReplayBufferOwners::WindowScreenshot));
        QVERIFY(owners.needsSession());
        QVERIFY(owners.finishScreenshot(nextHdr));
        QVERIFY(!owners.needsSession());
    }

    void saveFailureReleasesManualOwnershipButKeepsAuto()
    {
        ReplayBufferState buffer;
        ReplayBufferOwners owners;
        owners.setAuto(true);
        const auto token = owners.acquireManual(0, 90);
        const auto generation = buffer.requestStart("Manual game");
        QVERIFY(buffer.confirm(generation, ReplayBufferState::Recording));
        QVERIFY(buffer.confirm(generation, ReplayBufferState::Ready));
        QVERIFY(owners.beginSave(token));
        // A recording failure does not release an export still using its lease.
        QVERIFY(buffer.confirm(generation, ReplayBufferState::Failed, "recorder failed"));
        QVERIFY(owners.savePending());
        QVERIFY(owners.finishSave(token)); // terminal export failure acknowledgment
        QVERIFY(!owners.owns(ReplayBufferOwners::ManualSave));
        QVERIFY(owners.owns(ReplayBufferOwners::Auto));
        QVERIFY(owners.needsSession());
        owners.setAuto(false);
        QVERIFY(!owners.needsSession());
    }

    void coldArmExpiresWithoutStoppingOtherOwners()
    {
        ReplayBufferOwners owners;
        owners.acquireManual(1000, 90);
        QVERIFY(!owners.expireIdle(90999));
        QVERIFY(owners.expireIdle(91000));
        QVERIFY(!owners.needsSession());
        owners.setAuto(true);
        owners.acquireManual(100000, 90);
        owners.acquireManual(180000, 90); // an explicit retry refreshes the idle deadline
        QVERIFY(!owners.expireIdle(190000));
        QVERIFY(owners.expireIdle(270000));
        QVERIFY(owners.owns(ReplayBufferOwners::Auto));
        owners.setAuto(false);
        owners.acquireManual(0, -1);
        QVERIFY(!owners.expireIdle(9999));
        QVERIFY(owners.expireIdle(10000));
        owners.acquireManual(0, 1000000);
        QVERIFY(owners.expireIdle(600000));
    }

    void onlyConfirmedStartupReportsRecording()
    {
        ReplayBufferState buffer;
        QSignalSpy recording(&buffer, &ReplayBufferState::recordingStateChanged);
        QSignalSpy states(&buffer, &ReplayBufferState::stateChanged);
        const auto generation = buffer.requestStart("Game A");
        QCOMPARE(buffer.state(), ReplayBufferState::Starting);
        QVERIFY(buffer.startRequested());
        QVERIFY(!buffer.canSave());
        QCOMPARE(recording.size(), 0); // a queued start is not recording
        QVERIFY(!buffer.confirm(generation, ReplayBufferState::Ready));
        QVERIFY(buffer.confirm(generation, ReplayBufferState::Recording));
        QCOMPARE(recording.size(), 1);
        QCOMPARE(recording.at(0).at(0).toBool(), true);
        QCOMPARE(recording.at(0).at(1).toString(), QString("Game A"));
        QVERIFY(buffer.canSave()); // worker may finalize the first partial segment
        QVERIFY(buffer.confirm(generation, ReplayBufferState::Ready));
        QVERIFY(buffer.canSave());
        QCOMPARE(states.size(), 3);
        QCOMPARE(recording.size(), 1); // legacy bool remains true when Ready
    }

    void startupFailureIsTerminalForThatGeneration()
    {
        ReplayBufferState buffer;
        QSignalSpy failed(&buffer, &ReplayBufferState::failed);
        QSignalSpy recording(&buffer, &ReplayBufferState::recordingStateChanged);
        const auto generation = buffer.requestStart("Game A");
        QVERIFY(buffer.confirm(generation, ReplayBufferState::Failed, "StartCapture failed"));
        QCOMPARE(buffer.state(), ReplayBufferState::Failed);
        QCOMPARE(failed.size(), 1);
        QCOMPARE(failed.at(0).at(0).toString(), QString("StartCapture failed"));
        QCOMPARE(recording.size(), 0);
        QVERIFY(!buffer.startRequested());
        QVERIFY(!buffer.canSave());
        QVERIFY(!buffer.confirm(generation, ReplayBufferState::Recording));
        QVERIFY(!buffer.confirm(generation, ReplayBufferState::Ready));
        QVERIFY(!buffer.confirm(generation, ReplayBufferState::Failed));
        QCOMPARE(failed.size(), 1);
        const auto retry = buffer.requestStart("Game A");
        QVERIFY(retry > generation);
        QVERIFY(buffer.confirm(retry, ReplayBufferState::Recording));
    }

    void staleWorkerFactsCannotOverwriteNewerRequests()
    {
        ReplayBufferState buffer;
        QSignalSpy failed(&buffer, &ReplayBufferState::failed);
        const auto first = buffer.requestStart("Game A");
        QVERIFY(buffer.confirm(first, ReplayBufferState::Recording));
        const auto second = buffer.requestStart("Game B");
        QVERIFY(!buffer.confirm(first, ReplayBufferState::Ready));
        QVERIFY(!buffer.confirm(first, ReplayBufferState::Failed, "old failure"));
        QCOMPARE(buffer.state(), ReplayBufferState::Starting);
        QCOMPARE(buffer.gameName(), QString("Game B"));
        QCOMPARE(failed.size(), 0);
        QVERIFY(buffer.confirm(second, ReplayBufferState::Recording));
        QVERIFY(buffer.confirm(second, ReplayBufferState::Ready));
        const auto stopped = buffer.requestStop();
        QVERIFY(stopped > second);
        QVERIFY(!buffer.confirm(second, ReplayBufferState::Failed));
        QVERIFY(!buffer.confirm(second, ReplayBufferState::Recording));
        QVERIFY(!buffer.confirm(second, ReplayBufferState::Ready));
        QCOMPARE(buffer.state(), ReplayBufferState::Stopped);
        QVERIFY(buffer.gameName().isEmpty());
        QCOMPARE(failed.size(), 0);
    }

    void activeRecordingAdmitsPartialSaveButInactiveStatesReject()
    {
        ReplayBufferState buffer;
        QVERIFY(!buffer.canSave());
        QVERIFY(!ReplayBufferState::saveRejection(buffer.state()).isEmpty());
        const auto generation = buffer.requestStart("Game A");
        QVERIFY(!buffer.canSave());
        QVERIFY(!ReplayBufferState::saveRejection(buffer.state()).isEmpty());
        QVERIFY(buffer.confirm(generation, ReplayBufferState::Recording));
        QVERIFY(buffer.canSave()); // no closed segment or full duration required
        QVERIFY(ReplayBufferState::canSave(buffer.state())); // worker guard
        QVERIFY(buffer.confirm(generation, ReplayBufferState::Ready));
        QVERIFY(buffer.canSave());
        QVERIFY(ReplayBufferState::saveRejection(buffer.state()).isEmpty());
        QVERIFY(buffer.confirm(generation, ReplayBufferState::Recording));
        QVERIFY(buffer.canSave()); // worker can finalize current in-flight video
        QVERIFY(buffer.confirm(generation, ReplayBufferState::Ready));
        QVERIFY(buffer.confirm(generation, ReplayBufferState::Failed, "recorder stopped"));
        QVERIFY(!buffer.canSave());
        QVERIFY(!ReplayBufferState::saveRejection(buffer.state()).isEmpty());
    }

    void recordingQualityResolvesDefaultsAndPresets()
    {
        using namespace ReplayPerformance::Quality;
        QCOMPARE(Default.fps, 30);
        QCOMPARE(Default.bitrateMbps, 14);
        const Profile def = resolve(DefaultProfile, 30, 14);
        QCOMPARE(def.fps, 30);
        QCOMPARE(def.bitrateMbps, 14);
        // Remembered presets override the global options, however often resolved.
        const Profile balanced = resolve(BalancedProfile, 60, 35);
        QCOMPARE(balanced.fps, 30);
        QCOMPARE(balanced.bitrateMbps, 8);
        const Profile high = resolve(HighProfile, 30, 14);
        QCOMPARE(high.fps, 60);
        QCOMPARE(high.bitrateMbps, 20);
        QCOMPARE(resolve(BalancedProfile, 30, 14).fps, balanced.fps);
        QCOMPARE(resolve(BalancedProfile, 30, 14).bitrateMbps, balanced.bitrateMbps);
        QCOMPARE(preset(BalancedProfile).fps, 30);
        QCOMPARE(preset(BalancedProfile).bitrateMbps, 8);
        QCOMPARE(preset(HighProfile).fps, 60);
        QCOMPARE(preset(HighProfile).bitrateMbps, 20);
    }

    void recordingQualityClampsInvalidOverrides()
    {
        using namespace ReplayPerformance::Quality;
        const Profile low = resolve(DefaultProfile, 0, -5);
        QCOMPARE(low.fps, 1);
        QCOMPARE(low.bitrateMbps, 1);
        const Profile high = resolve(DefaultProfile, 999, 9999);
        QCOMPARE(high.fps, 240);
        QCOMPARE(high.bitrateMbps, 500);
        // An unknown remembered value falls back to the clamped globals.
        const Profile unknown = resolve(7, 60, 35);
        QCOMPARE(unknown.fps, 60);
        QCOMPARE(unknown.bitrateMbps, 35);
        // A known preset still wins over hand-edited globals.
        const Profile known = resolve(BalancedProfile, -10, 0);
        QCOMPARE(known.fps, 30);
        QCOMPARE(known.bitrateMbps, 8);
    }

    void recordingQualityTracksGameSwitchAndEstimate()
    {
        using namespace ReplayPerformance::Quality;
        // Switching games selects a different remembered profile; the worker
        // arguments and the storage estimate read the same resolved bitrate.
        const int gameA = BalancedProfile;
        const int gameB = HighProfile;
        const Profile a = resolve(gameA, 30, 14);
        const Profile b = resolve(gameB, 30, 14);
        QCOMPARE(a.bitrateMbps, 8);
        QCOMPARE(b.bitrateMbps, 20);
        QCOMPARE(ReplayPerformance::estimate(a.bitrateMbps, 300, 5),
                 ReplayPerformance::estimate(8, 300, 5));
        QCOMPARE(ReplayPerformance::estimate(b.bitrateMbps, 300, 5),
                 ReplayPerformance::estimate(20, 300, 5));
        QVERIFY(ReplayPerformance::estimate(b.bitrateMbps, 300, 5)
                > ReplayPerformance::estimate(a.bitrateMbps, 300, 5));
        const Profile configured = resolve(DefaultProfile, 60, 35);
        QCOMPARE(configured.bitrateMbps, 35);
        QCOMPARE(ReplayPerformance::estimate(configured.bitrateMbps, 300, 5),
                 ReplayPerformance::estimate(35, 300, 5));
    }

    void replayStageTimingsTrackWorstAndReset()
    {
        using namespace ReplayPerformance;
        SessionTimings timings;
        timings.observePoll(16, PollActivity::Live);
        timings.observePoll(48, PollActivity::Live);
        timings.observePoll(17, PollActivity::Live);
        timings.observePoll(900, PollActivity::Still);
        timings.observePoll(1200, PollActivity::Hidden);
        timings.snapshotRoll.add(75);
        timings.remux.add(310);
        timings.remux.add(120);
        timings.publish.add(8);

        // Worst, not last: a slow save step must stay visible after a fast one.
        QCOMPARE(timings.pollLive.worstMs, qint64(48));
        QCOMPARE(timings.pollStill.worstMs, qint64(900));
        QCOMPARE(timings.pollHidden.worstMs, qint64(1200));
        QCOMPARE(timings.snapshotRoll.worstMs, qint64(75));
        QCOMPARE(timings.remux.worstMs, qint64(310));
        QCOMPARE(timings.publish.worstMs, qint64(8));
        QCOMPARE(timings.pollLive.samples, 3);
        QCOMPARE(timings.remux.samples, 2);

        // Absent stages (negative sentinel) are ignored, not recorded as 0.
        timings.publish.add(-1);
        QCOMPARE(timings.publish.samples, 1);
        QCOMPARE(timings.publish.worstMs, qint64(8));

        // A new capture session starts from zero, never the old worst.
        timings.reset();
        QCOMPARE(timings.pollLive.worstMs, qint64(0));
        QCOMPARE(timings.pollStill.worstMs, qint64(0));
        QCOMPARE(timings.pollHidden.worstMs, qint64(0));
        QCOMPARE(timings.snapshotRoll.worstMs, qint64(0));
        QCOMPARE(timings.remux.worstMs, qint64(0));
        QCOMPARE(timings.publish.worstMs, qint64(0));
        QCOMPARE(timings.pollLive.samples, 0);
        QCOMPARE(timings.remux.samples, 0);
        QCOMPARE(timings.publish.samples, 0);
    }

    void replayStageTimingsStayBounded()
    {
        using namespace ReplayPerformance;
        SessionTimings timings;
        timings.observePoll(Q_INT64_C(1) << 60, PollActivity::Live);
        QCOMPARE(timings.pollLive.worstMs, StageTiming::kMaxMs);
        timings.snapshotRoll.add(Q_INT64_C(1) << 60);
        QCOMPARE(timings.snapshotRoll.worstMs, StageTiming::kMaxMs);

        // Storage is fixed: the sample counter saturates instead of growing.
        for (int i = 0; i < StageTiming::kMaxSamples + 5; ++i)
            timings.snapshotRoll.add(10);
        QCOMPARE(timings.snapshotRoll.samples, StageTiming::kMaxSamples);
        QCOMPARE(timings.snapshotRoll.worstMs, StageTiming::kMaxMs);

        // Every reported value stays a bounded non-negative number.
        const QVariantMap report = timings.report();
        for (auto it = report.cbegin(); it != report.cend(); ++it) {
            bool ok = false;
            const qint64 value = it.value().toLongLong(&ok);
            QVERIFY(ok);
            QVERIFY(value >= 0);
            QVERIFY(value <= StageTiming::kMaxMs);
        }
    }

    void replayStageTimingReportIsNumericOnly()
    {
        ReplayPerformance::SessionTimings timings;
        timings.observePoll(23, ReplayPerformance::PollActivity::Live);
        timings.observePoll(410, ReplayPerformance::PollActivity::Still);
        timings.observePoll(780, ReplayPerformance::PollActivity::Hidden);
        timings.snapshotRoll.add(90);
        timings.remux.add(260);
        timings.publish.add(14);
        const QVariantMap report = timings.report();

        const QStringList expected{
            QStringLiteral("pollLiveMs"), QStringLiteral("pollStillMs"),
            QStringLiteral("pollHiddenMs"), QStringLiteral("snapshotMs"),
            QStringLiteral("remuxMs"), QStringLiteral("publishMs")};
        QCOMPARE(report.size(), expected.size());
        for (const QString& key : expected)
            QVERIFY(report.contains(key));

        for (auto it = report.cbegin(); it != report.cend(); ++it) {
            // Redaction: fixed keys, numeric values only, no paths or titles.
            QVERIFY(it.key().endsWith(QStringLiteral("Ms")));
            QVERIFY(!it.key().contains(QLatin1Char('/')));
            QVERIFY(!it.key().contains(QLatin1Char('\\')));
            QVERIFY(!it.key().contains(QLatin1Char('.')));
            const int type = it.value().typeId();
            QVERIFY(type == int(QMetaType::LongLong) || type == int(QMetaType::Int));
            QVERIFY(it.value().toLongLong() >= 0);
        }
        QCOMPARE(report.value(QStringLiteral("pollLiveMs")).toLongLong(), qint64(23));
        QCOMPARE(report.value(QStringLiteral("pollStillMs")).toLongLong(), qint64(410));
        QCOMPARE(report.value(QStringLiteral("pollHiddenMs")).toLongLong(), qint64(780));
        QCOMPARE(report.value(QStringLiteral("snapshotMs")).toLongLong(), qint64(90));
        QCOMPARE(report.value(QStringLiteral("remuxMs")).toLongLong(), qint64(260));
        QCOMPARE(report.value(QStringLiteral("publishMs")).toLongLong(), qint64(14));
    }

    void stateEnumIsAvailableToTheUiMetaObject()
    {
        const QMetaEnum states = QMetaEnum::fromType<ReplayBufferState::State>();
        QVERIFY(states.isValid());
        QCOMPARE(states.keyCount(), 5);
        QCOMPARE(states.keyToValue("Ready"), int(ReplayBufferState::Ready));
    }
};

QTEST_GUILESS_MAIN(TestFramePumpService)
#include "tst_framepumpservice.moc"
