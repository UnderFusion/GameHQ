#include "capture/HdrCapabilities.h"
#include "config/ConfigKeys.h"

#include <QTest>
#include <QThread>

#include <algorithm>
#include <memory>

class TestHdrCapabilities : public QObject
{
    Q_OBJECT

private slots:
    void reportsCurrentDisplayState()
    {
        const capture::HdrReport report = capture::HdrCapabilities::query(
            ConfigKeys::InternalCaptureExperimentalHdrDefault);
        for (const QString& line : report.summaryLines())
            qInfo().noquote() << line;
        if (report.outputs.isEmpty())
            QSKIP("No local DXGI display outputs are available");
        QVERIFY(std::any_of(report.outputs.cbegin(), report.outputs.cend(),
                            [](const capture::HdrOutputInfo& output) {
                                return output.valid;
                            }));
    }

    // aud3-p1: AppController runs the full probe on a QThreadPool worker that
    // has no COM apartment. The encoder answer must match the caller thread's
    // and the worker must not be left inside the MTA afterwards.
    void queryFromWorkerThreadMatchesCallerThread()
    {
        const bool experimental = ConfigKeys::InternalCaptureExperimentalHdrDefault;
        const capture::HdrReport here = capture::HdrCapabilities::query(experimental);

        capture::HdrReport there;
        HRESULT comAfter = E_FAIL;
        std::unique_ptr<QThread> worker(QThread::create([&] {
            there = capture::HdrCapabilities::query(experimental);
            // S_OK means the probe left no apartment behind on this thread.
            comAfter = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            if (SUCCEEDED(comAfter))
                CoUninitialize();
        }));
        worker->start();
        QVERIFY(worker->wait(60000));

        QCOMPARE(there.hevcMain10Encoder, here.hevcMain10Encoder);
        QCOMPARE(there.outputs.size(), here.outputs.size());
        QCOMPARE(comAfter, S_OK);
    }

    void publicDefaultDescribesToneMappedOutputs()
    {
        QVERIFY(ConfigKeys::InternalCaptureExperimentalHdrDefault);
        const capture::HdrReport report = capture::HdrCapabilities::query(
            ConfigKeys::InternalCaptureExperimentalHdrDefault);
        QVERIFY(report.captureFormat.contains(QStringLiteral("FP16")));
        QVERIFY(report.screenshotSupport.contains(QStringLiteral("Tone-mapped")));
        QVERIFY(report.activeFallback.contains(QStringLiteral("tone-mapped"),
                                               Qt::CaseInsensitive)
                || !report.anyHdrActive);
    }

    void comparesRuntimeDisplayState()
    {
        capture::HdrOutputInfo output;
        output.deviceName = QStringLiteral("\\\\.\\DISPLAY1");
        output.desktopRect = QRect(0, 0, 3840, 2160);
        output.valid = true;
        output.hdrActive = true;
        output.advancedColorMode = 2;
        output.bitsPerColor = 10;
        output.sdrWhiteLevelNits = 240.0f;

        capture::HdrReport original;
        original.outputs.push_back(output);
        original.anyHdrActive = true;
        original.hevcMain10Encoder = true;

        capture::HdrReport same = original;
        same.hevcMain10Encoder = false;
        same.captureFormat = QStringLiteral("Different configured policy");
        QVERIFY(capture::HdrCapabilities::sameDisplayState(original, same));

        capture::HdrReport toggled = original;
        toggled.outputs[0].hdrActive = false;
        toggled.outputs[0].advancedColorMode = 0;
        toggled.anyHdrActive = false;
        QVERIFY(!capture::HdrCapabilities::sameDisplayState(original, toggled));

        capture::HdrReport whiteChanged = original;
        whiteChanged.outputs[0].sdrWhiteLevelNits = 480.0f;
        QVERIFY(!capture::HdrCapabilities::sameDisplayState(original, whiteChanged));
    }
};

QTEST_GUILESS_MAIN(TestHdrCapabilities)
#include "tst_hdrcapabilities.moc"
