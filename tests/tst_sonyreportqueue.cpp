#include <QtTest>

#include "input/Gamepad.h"
#include "input/SonyReportLayout.h"
#include "input/SonyReportQueue.h"
#include "input/StickNav.h"

#include <atomic>
#include <thread>

// aud3-p3: the direct-HID -> GUI thread hand-off. Everything here is pure:
// synthetic reports, no device, no event loop.
namespace {
using Family = SonyReportLayout::Family;

// DualSense USB report 0x01: [0]=id [1..4]=LX LY RX RY ... [8..10]=buttons.
constexpr int kLen = 64;
constexpr int kAxes = 1;
constexpr int kButtons = 8;
constexpr unsigned char kCross = 0x20;   // byte 8, bit 5
constexpr unsigned char kHatNeutral = 0x08;

QByteArray dsReport(unsigned char lx = 128, unsigned char ly = 128,
                    unsigned char face = 0, unsigned char rx = 128,
                    unsigned char ry = 128)
{
    QByteArray r(kLen, '\0');
    r[0] = char(0x01);
    r[kAxes + 0] = char(lx);
    r[kAxes + 1] = char(ly);
    r[kAxes + 2] = char(rx);
    r[kAxes + 3] = char(ry);
    r[kButtons] = char(kHatNeutral | face);
    return r;
}

quint64 key(const QByteArray& r, Family f = Family::DualSense)
{
    return SonyReportQueue::edgeKey(reinterpret_cast<const unsigned char*>(r.constData()),
                                    int(r.size()), f);
}

bool push(SonyReportQueue& q, const QByteArray& r)
{
    return q.push(r, key(r));
}

unsigned char lx(const QByteArray& r) { return static_cast<unsigned char>(r[kAxes]); }
bool crossDown(const QByteArray& r) { return (static_cast<unsigned char>(r[kButtons]) & kCross) != 0; }
} // namespace

class SonyReportQueueTest : public QObject
{
    Q_OBJECT

private slots:
    void stickOnlyBurstCollapsesToLatest()
    {
        SonyReportQueue q;
        QVERIFY(push(q, dsReport(128)));   // first report asks for a drain
        // A long stall's worth of stick jitter: same zone, same buttons.
        for (int i = 0; i < 500; ++i)
            QVERIFY(!push(q, dsReport(static_cast<unsigned char>(130 + (i % 20)))));
        QVERIFY(!push(q, dsReport(140)));
        QCOMPARE(q.pendingCount(), 1);
        const auto out = q.takeAll();
        QCOMPARE(out.size(), 1);
        QCOMPARE(lx(out[0]), static_cast<unsigned char>(140));   // latest wins
        QCOMPARE(q.overflowCount(), quint64(0));
    }

    void pressReleasePairsSurviveInOrder()
    {
        SonyReportQueue q;
        push(q, dsReport(128));
        push(q, dsReport(129));
        push(q, dsReport(128, 128, kCross));   // press
        push(q, dsReport(131, 128, kCross));   // stick noise while held
        push(q, dsReport(128, 128, 0));        // release
        push(q, dsReport(128, 128, kCross));   // press again
        push(q, dsReport(128, 128, 0));        // release again
        push(q, dsReport(133, 128, 0));
        const auto out = q.takeAll();
        QCOMPARE(out.size(), 5);
        const bool expected[5] = {false, true, false, true, false};
        for (int i = 0; i < 5; ++i)
            QCOMPARE(crossDown(out[i]), expected[i]);
        QCOMPARE(lx(out[0]), static_cast<unsigned char>(129));   // collapsed to newest
        QCOMPARE(lx(out[1]), static_cast<unsigned char>(131));
        QCOMPARE(lx(out[4]), static_cast<unsigned char>(133));
    }

    void stickDirectionEdgesSurvive()
    {
        // Left stick as D-pad: a flick out and back inside one stall must
        // still reach the decoder as Right-press then Right-release.
        SonyReportQueue q;
        push(q, dsReport(128));
        push(q, dsReport(200));   // beyond enter threshold
        push(q, dsReport(210));
        push(q, dsReport(140));   // back inside leave threshold
        const auto out = q.takeAll();
        QCOMPARE(out.size(), 3);
        QCOMPARE(lx(out[1]), static_cast<unsigned char>(210));
        QCOMPARE(lx(out[2]), static_cast<unsigned char>(140));

        // Right stick vertical drives the scroll controls: also an edge.
        push(q, dsReport(128, 128, 0, 128, 128));
        push(q, dsReport(128, 128, 0, 128, 250));
        QCOMPARE(q.takeAll().size(), 2);
        // Right stick horizontal drives nothing discrete: collapses.
        push(q, dsReport(128, 128, 0, 128, 128));
        push(q, dsReport(128, 128, 0, 250, 128));
        QCOMPARE(q.takeAll().size(), 1);
    }

    void drainHandshakeKeepsOneOutstanding()
    {
        SonyReportQueue q;
        QVERIFY(push(q, dsReport(128)));
        QVERIFY(!push(q, dsReport(128, 128, kCross)));
        QVERIFY(!push(q, dsReport(128, 128, 0)));
        QCOMPARE(q.takeAll().size(), 3);
        // Drained: the next report, even an unchanged one, needs a new drain
        // and is queued (nothing pending to merge into).
        QVERIFY(push(q, dsReport(129)));
        QCOMPARE(q.pendingCount(), 1);
        // An empty drain (already taken) re-arms too.
        QCOMPARE(q.takeAll().size(), 1);
        QCOMPARE(q.takeAll().size(), 0);
        QVERIFY(push(q, dsReport(130)));
    }

    void boundRespectedWithoutLosingLatestEdge()
    {
        constexpr int kCap = 8;
        SonyReportQueue q(kCap);
        for (int i = 0; i < 21; ++i)
            push(q, dsReport(128, 128, (i % 2) ? kCross : 0));   // 21 edges
        QCOMPARE(q.pendingCount(), kCap);
        QCOMPARE(q.overflowCount(), quint64(21 - kCap));
        // A stick-only report after the edge still merges into it.
        push(q, dsReport(135, 128, 0));
        QCOMPARE(q.pendingCount(), kCap);
        bool lost = false;
        const auto out = q.takeAll(&lost);
        QVERIFY(lost);
        q.takeAll(&lost);
        QVERIFY(!lost);
        QCOMPARE(out.size(), kCap);
        // The newest entries survive, still alternating and in order; the
        // last one is the final release with the latest stick sample.
        for (int i = 0; i < kCap; ++i)
            QCOMPARE(crossDown(out[i]), ((21 - kCap + i) % 2) != 0);
        QVERIFY(!crossDown(out.last()));
        QCOMPARE(lx(out.last()), static_cast<unsigned char>(135));
    }

    void edgeKeyIgnoresUndecodedBytes()
    {
        // DS4 USB 0x01: buttons at 5..7; bits 2..7 of byte 7 are a counter.
        QByteArray a(64, '\0');
        a[0] = char(0x01);
        for (int i = 1; i <= 4; ++i)
            a[i] = char(128);
        a[5] = char(kHatNeutral);
        QByteArray b = a;
        b[7] = char(0xFC);   // counter only
        b[20] = char(0x55);  // sensor / battery noise
        QCOMPARE(key(a, Family::Ds4), key(b, Family::Ds4));
        b[7] = char(0xFD);   // PS button
        QVERIFY(key(a, Family::Ds4) != key(b, Family::Ds4));

        // Analog triggers (DualSense USB bytes 5/6) are latest-wins.
        QByteArray t = dsReport();
        QByteArray u = t;
        u[5] = char(200);
        QCOMPARE(key(t), key(u));

        // Not a decoded state report.
        QByteArray feature(64, '\0');
        feature[0] = char(0x05);
        QCOMPARE(key(feature), quint64(0));
        QCOMPARE(key(QByteArray(4, '\x01')), quint64(0));
        QVERIFY(key(dsReport()) != 0);
    }

    void sameZoneDecodesToSameDirections()
    {
        // The collapse is only lossless if two axis values in one zone give
        // the decoder's StickNav the same answer for every prior state.
        const StickNav::AxisConfig nav{SonyReportLayout::kStickNavCenter,
                                       SonyReportLayout::kStickNavEnter,
                                       SonyReportLayout::kStickNavLeave, false};
        const quint32 prevs[3] = {0, 1u << Gamepad::DpadRight, 1u << Gamepad::DpadLeft};
        for (int v = 0; v < 256; ++v) {
            for (int w = 0; w < 256; ++w) {
                if (SonyReportQueue::navZone(v) != SonyReportQueue::navZone(w))
                    continue;
                for (quint32 prev : prevs) {
                    if (StickNav::bits(nav, v, 128, prev) != StickNav::bits(nav, w, 128, prev))
                        QFAIL(qPrintable(QStringLiteral("zone split at %1/%2").arg(v).arg(w)));
                }
            }
        }
    }

    void concurrentProducerLosesNoEdge()
    {
        SonyReportQueue q(1 << 16);
        constexpr int kReports = 20000;
        std::atomic_bool done{false};
        std::thread producer([&] {
            for (int i = 0; i < kReports; ++i) {
                // An edge every 10th report, stick noise in between.
                const bool down = (i / 10) % 2 != 0;
                push(q, dsReport(static_cast<unsigned char>(128 + i % 7), 128,
                                 down ? kCross : 0));
            }
            done.store(true);
        });
        QVector<QByteArray> got;
        while (!done.load())
            got += q.takeAll();
        producer.join();
        got += q.takeAll();
        // Every press/release reached the consumer, in order, never twice.
        int edges = 0;
        for (int i = 1; i < got.size(); ++i) {
            if (crossDown(got[i]) != crossDown(got[i - 1]))
                ++edges;
        }
        QCOMPARE(edges, kReports / 10 - 1);
        QVERIFY(!crossDown(got.first()));
        QCOMPARE(crossDown(got.last()), ((kReports - 1) / 10) % 2 != 0);
        QCOMPARE(q.overflowCount(), quint64(0));
    }
};

QTEST_GUILESS_MAIN(SonyReportQueueTest)
#include "tst_sonyreportqueue.moc"
