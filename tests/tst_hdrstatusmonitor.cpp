#include "ui/HdrStatusMonitor.h"
#include "config/ConfigManager.h"

#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <atomic>

namespace {
capture::HdrReport display(bool hdr, const QString& name = QStringLiteral("A"))
{
    capture::HdrOutputInfo output;
    output.deviceName = name;
    output.valid = true;
    output.hdrActive = hdr;
    capture::HdrReport report;
    report.outputs.append(output);
    report.anyHdrActive = hdr;
    return report;
}
}

class TestHdrStatusMonitor : public QObject
{
    Q_OBJECT

private slots:
    void statusFollowsTheFullProbe()
    {
        HdrStatusMonitor monitor(&m_config, {[](bool) { return display(true); },
                                             [](const auto& previous, bool) { return previous; }});
        QSignalSpy status(&monitor, &HdrStatusMonitor::statusChanged);
        QSignalSpy configuration(&monitor, &HdrStatusMonitor::displayConfigurationChanged);
        QCOMPARE(monitor.state(), QStringLiteral("not_checked"));
        QVERIFY(!monitor.displayActive());

        monitor.refresh();
        QTRY_COMPARE(status.size(), 1);
        QCOMPARE(monitor.state(), QStringLiteral("active"));
        QVERIFY(monitor.displayActive());
        // The first answer is not a change: it must not restart the replay buffer.
        QCOMPARE(configuration.size(), 0);
    }

    void requestsDuringAProbeBecomeOneFollowUp()
    {
        QSemaphore gate;
        std::atomic_int queries = 0;
        HdrStatusMonitor monitor(&m_config, {[&](bool) {
                                                 ++queries;
                                                 gate.acquire();
                                                 return capture::HdrReport{};
                                             },
                                             [](const auto& previous, bool) { return previous; }});
        QSignalSpy status(&monitor, &HdrStatusMonitor::statusChanged);
        monitor.refresh();
        monitor.refresh();
        monitor.refresh();
        gate.release(3);
        QTRY_COMPARE(status.size(), 2);
        QTest::qWait(50);
        QCOMPARE(queries.load(), 2);
        QCOMPARE(monitor.state(), QStringLiteral("no_displays"));
    }

    void pollReportsAChangedDisplayOnce()
    {
        std::atomic_bool hdr = false;
        HdrStatusMonitor monitor(&m_config, {[](bool) { return display(false); },
                                             [&](const auto&, bool) { return display(hdr); }});
        QSignalSpy status(&monitor, &HdrStatusMonitor::statusChanged);
        QSignalSpy configuration(&monitor, &HdrStatusMonitor::displayConfigurationChanged);
        monitor.refresh();
        QTRY_COMPARE(status.size(), 1);
        QCOMPARE(monitor.state(), QStringLiteral("inactive"));

        hdr = true;
        QTRY_COMPARE_WITH_TIMEOUT(configuration.size(), 1, 5000);
        QCOMPARE(monitor.state(), QStringLiteral("active"));
        QTest::qWait(1500);   // at least one more poll, same answer
        QCOMPARE(configuration.size(), 1);
        QCOMPARE(status.size(), 2);
    }

private:
    QTemporaryDir m_dir;
    ConfigManager m_config{m_dir.filePath(QStringLiteral("config.json"))};
};

QTEST_GUILESS_MAIN(TestHdrStatusMonitor)
#include "tst_hdrstatusmonitor.moc"
