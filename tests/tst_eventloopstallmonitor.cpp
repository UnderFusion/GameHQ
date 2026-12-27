#include "input/EventLoopStallMonitor.h"

#include <QRegularExpression>
#include <QTest>
#include <QThread>
#include <QTimer>

using namespace std::chrono_literals;

class TestEventLoopStallMonitor : public QObject
{
    Q_OBJECT

private slots:
    void init() { MainThreadScope::takeLongest(); }

    void longStallNamesTheRunningWork()
    {
        EventLoopStallMonitor monitor;
        QCOMPARE(monitor.observe(900, {"capture check", 850ms}, 1000),
                 QStringList{QStringLiteral(
                     "Perf: GUI event loop stalled ~900 ms during capture check (850 ms)")});
        // Every long stall is reported, also right after another one.
        QCOMPARE(monitor.observe(300, {"XInput poll", 280ms}, 1500).size(), 1);
    }

    void shortWorkIsNotBlamedForALongStall()
    {
        EventLoopStallMonitor monitor;
        const QStringList expected{
            QStringLiteral("Perf: GUI event loop stalled ~900 ms during unlabelled work")};
        QCOMPARE(monitor.observe(900, {"XInput poll", 3ms}, 1000), expected);
        QCOMPARE(monitor.observe(900, {}, 2000), expected);
    }

    void repeatedShortStallsAreSummarised()
    {
        EventLoopStallMonitor monitor;
        // One short stall every 1.5 s, the pattern of the reported log.
        int stalls = 0;
        QStringList lines;
        for (qint64 now = 1500; lines.isEmpty() && now < 1'000'000; now += 1500) {
            const bool capture = ++stalls % 4 != 0;
            lines = monitor.observe(stalls == 7 ? 120 : 60,
                                    capture ? MainThreadScope::Work{"capture check", 58ms}
                                            : MainThreadScope::Work{},
                                    now);
        }
        QCOMPARE(lines, QStringList{QStringLiteral(
            "Perf: 201 short GUI event loop stall(s) in 300 s, worst ~120 ms, "
            "most often during capture check (150)")});
        // The next window starts empty.
        QVERIFY(monitor.observe(0, {}, 2'000'000).isEmpty());
    }

    void summaryDoesNotNeedAnotherStall()
    {
        EventLoopStallMonitor monitor;
        QVERIFY(monitor.observe(60, {}, 1000).isEmpty());
        QVERIFY(monitor.observe(0, {}, 300'999).isEmpty());
        QCOMPARE(monitor.observe(0, {}, 301'000).size(), 1);
    }

    void pendingSummaryIsWrittenOnExit()
    {
        auto monitor = std::make_unique<EventLoopStallMonitor>();
        monitor->observe(60, {}, 0);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(
            QStringLiteral("^Perf: 1 short GUI event loop stall")));
        monitor.reset();
    }

    void scopeKeepsTheLongestWorkOfItsThread()
    {
        {
            const MainThreadScope outer("outer");
            {
                const MainThreadScope inner("inner");
            }
            QThread::msleep(5);
        }
        std::unique_ptr<QThread> worker(QThread::create([] {
            const MainThreadScope scope("worker");
            QThread::msleep(30);
        }));
        worker->start();
        QVERIFY(worker->wait());
        const MainThreadScope::Work work = MainThreadScope::takeLongest();
        QCOMPARE(work.label, "outer");
        QVERIFY(work.time >= 4ms);
        QVERIFY(!MainThreadScope::takeLongest().label);
    }

    void blockedEventLoopIsReportedWithItsScope()
    {
        EventLoopStallMonitor monitor;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(
            QStringLiteral("^Perf: GUI event loop stalled ~\\d+ ms during test work \\(\\d+ ms\\)$")));
        bool blocked = false;
        QTimer::singleShot(0, this, [&blocked] {
            const MainThreadScope scope("test work");
            QThread::msleep(700);
            blocked = true;
        });
        QTRY_VERIFY(blocked);
        QTest::qWait(50);
    }
};

QTEST_GUILESS_MAIN(TestEventLoopStallMonitor)
#include "tst_eventloopstallmonitor.moc"
