// The parts SegmentRecorder is built from, each on its own: no capture, no GPU,
// no encoder. The whole recorder is covered by tst_segmentrecorder.
#include "capture/GpuFrameReader.h"
#include "capture/ReusedEncoderVideo.h"
#include "capture/SegmentRing.h"
#include "capture/SegmentTimeline.h"
#include "capture/SinkWriterVideo.h"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>

#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

#include <vector>

namespace {

constexpr long long kSecond = 10000000LL;
constexpr long long kFrame = kSecond / 30;
constexpr qint64 kOrigin = 123 * kSecond;

SegmentTimeline timeline()
{
    SegmentTimeline t;
    t.start(5 * kSecond, kFrame);
    return t;
}

long long record(SegmentTimeline& t, qint64 time)
{
    const long long gpts = t.acceptFrame(time);
    t.rebaseSegment(gpts);
    t.frameRecorded(gpts);
    return gpts;
}

struct FakeSegment final : SegmentVideoSink {
    struct Written { long long time; long long duration; };
    long long start = 0;
    bool open = true;
    std::vector<Written> written;

    bool takesVideo() const override { return open; }
    long long segmentStart() const override { return start; }
    void writeVideo(const char*, IMFSample* sample) override
    {
        LONGLONG time = -1, duration = -1;
        sample->GetSampleTime(&time);
        sample->GetSampleDuration(&duration);
        written.push_back({time, duration});
    }
};

IMFSample* sampleAt(long long time)
{
    IMFSample* sample = nullptr;
    if (FAILED(MFCreateSample(&sample)))
        qFatal("Cannot create a sample");
    sample->SetSampleTime(time);
    return sample;
}

} // namespace

class TestSegmentParts : public QObject
{
    Q_OBJECT

    static QString segment(const QTemporaryDir& dir, int index)
    {
        const QString path = dir.filePath(
            QStringLiteral("2026-01-01_00-00-%1-000_clip.mp4").arg(index, 2, 10, QLatin1Char('0')));
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(QByteArray::number(index)) <= 0)
            qFatal("Cannot create segment fixture");
        return path;
    }

private slots:
    void initTestCase() { QVERIFY(SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_FULL))); }
    void cleanupTestCase() { MFShutdown(); }

    // --- timeline
    void timelineKeepsEverySecondFrameOfADoubleRateSource()
    {
        SegmentTimeline t = timeline();
        QCOMPARE(t.lastFrameTime(), qint64(-1));
        int recorded = 0;
        for (int i = 0; i < 120; ++i) {
            const qint64 now = kOrigin + i * (kFrame / 2);
            if (!t.frameDue(now))
                continue;
            record(t, now);
            ++recorded;
        }
        QCOMPARE(recorded, 60);
        QVERIFY(!t.frameDue(t.lastFrameTime()));   // time never repeats or goes back
    }

    void timelineStartsEachSegmentAtItsFirstFrame()
    {
        SegmentTimeline t = timeline();
        record(t, kOrigin);
        QVERIFY(!t.awaitingFirstFrame());
        t.acceptFrame(kOrigin + 5 * kSecond - 1);
        QVERIFY(!t.rollDue());
        t.acceptFrame(kOrigin + 5 * kSecond);
        QVERIFY(t.rollDue());
        t.segmentReopened();
        QVERIFY(t.awaitingFirstFrame());
        QCOMPARE(t.lastSegmentPts(), -1LL);
        const long long first = record(t, kOrigin + 5 * kSecond + 777);
        QCOMPARE(t.segmentStart(), first);
        QCOMPARE(t.lastSegmentPts(), 0LL);
        QVERIFY(!t.awaitingFirstFrame());
    }

    void timelineHoldsAStillPictureUpToTheRoll()
    {
        SegmentTimeline t = timeline();
        record(t, kOrigin);
        QVERIFY(!t.stillPictureEnd(kOrigin + 4 * kSecond));   // same segment
        const auto end = t.stillPictureEnd(kOrigin + 6 * kSecond);
        QVERIFY(end.has_value());
        QCOMPARE(*end, 6 * kSecond - kFrame);
    }

    void timelineAudioRunsOnSamplesAndReportsRealSilence()
    {
        SegmentTimeline t = timeline();
        long long silence = 0;
        QVERIFY(!t.audioArrived(kOrigin, &silence));              // no video yet
        record(t, kOrigin);
        QVERIFY(!t.audioArrived(kOrigin - 1, &silence));          // predates it
        QVERIFY(t.audioArrived(kOrigin + 100, &silence));
        QCOMPARE(silence, -1LL);
        QCOMPARE(t.advanceAudio(4800, 48000), 100LL);
        // A packet stamped a little late follows on without a hole.
        QVERIFY(t.audioArrived(kOrigin + kSecond / 10 + 5000, &silence));
        QCOMPARE(silence, -1LL);
        QCOMPARE(t.advanceAudio(4800, 48000), 100 + kSecond / 10);
        // A second without packets is silence to fill; the clock waits for it.
        QVERIFY(t.audioArrived(kOrigin + 100 + 12 * kSecond / 10, &silence));
        QCOMPARE(silence, 100 + 12 * kSecond / 10);
        QVERIFY(!t.skipAudioStall(silence));
        QCOMPARE(t.audioFramesUntil(silence, 48000), 48000LL);
        // Hours of sleep are a stall: jumped over, never filled.
        const long long hour = 3600 * kSecond;
        QVERIFY(t.skipAudioStall(hour));
        QCOMPARE(t.audioFramesUntil(hour, 48000), 0LL);
        // That audio is far past the open segment, which has not rolled yet.
        QVERIFY(!t.audioSegmentPts(hour));
    }

    // The device endpoint was rebuilt and its clock came back 600 ms behind:
    // the packets that follow must be stamped after those already written into
    // the open segment, never before.
    void audioStaysInOrderWhenTheDeviceClockJumpsBack()
    {
        SegmentTimeline t = timeline();
        record(t, kOrigin);
        constexpr long long kPacket = kSecond / 100;   // 10 ms at 48 kHz
        long long silence = 0;
        long long lastSegPts = -1;
        const auto packet = [&](long long wall, const char* what) {
            QVERIFY2(t.audioArrived(kOrigin + wall, &silence), what);
            QCOMPARE(silence, -1LL);   // nothing here is a gap to fill
            const long long gpts = t.advanceAudio(480, 48000);
            const long long segPts = t.audioSegmentPts(gpts).value_or(-1);
            QVERIFY2(segPts > lastSegPts, what);
            lastSegPts = segPts;
        };
        // One second of packets delivered the way the device hands them over.
        long long wall = 0;
        for (int i = 1; i <= 100; ++i) {
            wall = i * kPacket;
            packet(wall, "ordinary packets stay in order");
        }
        // 600 ms back, then on as before: the sample clock keeps running.
        wall -= 6 * kSecond / 10;
        for (int i = 0; i < 20; ++i) {
            wall += kPacket;
            packet(wall, "a clock jump back must not rewind audio");
        }
    }

    // No sound card keeps exactly our time. Four hours of game sound from one
    // that is a little fast or slow must stay with the picture, without silence
    // being cut in and without a step backwards.
    void audioStaysWithThePictureWhenTheSoundCardClockIsOff_data()
    {
        QTest::addColumn<int>("partsPerMillion");
        QTest::newRow("exact") << 0;
        QTest::newRow("slow") << -200;
        QTest::newRow("fast") << 200;
        QTest::newRow("very fast") << 1000;
    }
    void audioStaysWithThePictureWhenTheSoundCardClockIsOff()
    {
        QFETCH(const int, partsPerMillion);
        SegmentTimeline t = timeline();
        record(t, kOrigin);
        long long corrected = 0, lastEnd = 0;
        constexpr int kPackets = 4 * 3600 * 100;   // 480 frames each: 10 ms
        for (int i = 0; i < kPackets; ++i) {
            const long long wall = i * (kSecond / 100) - i * (kSecond / 100) / 1000000 * partsPerMillion;
            long long silence = 0;
            QVERIFY(t.audioArrived(kOrigin + wall, &silence));
            QCOMPARE(silence, -1LL);
            const int correction = t.audioCorrection(kOrigin + wall);
            corrected += correction;
            const long long start = t.advanceAudio(unsigned(480 + correction), 48000);
            QVERIFY(start >= lastEnd);
            lastEnd = start;
            if (qAbs(start - wall) > 4 * kSecond / 100)
                QFAIL(qPrintable(QStringLiteral("%1 ms apart after %2 s").arg((start - wall) / 10000).arg(i / 100)));
        }
        // What the clocks differ by, less the 30 ms that are left alone.
        const long long expected = -48LL * 4 * 3600 * partsPerMillion / 1000;
        QVERIFY2(qAbs(corrected - expected) <= 48 * 40 + qAbs(expected) / 100,
                 qPrintable(QString::number(corrected)));
    }

    void timelinePlacesBoundaryAudioInTheNewSegment()
    {
        SegmentTimeline t = timeline();
        record(t, kOrigin);
        t.acceptFrame(kOrigin + 5 * kSecond);
        t.segmentReopened();
        const long long start = record(t, kOrigin + 5 * kSecond);
        QCOMPARE(t.audioSegmentPts(start + 42).value_or(-1), 42LL);
        QCOMPARE(t.audioSegmentPts(start - kFrame).value_or(-1), 0LL);   // straddles: clamped
        QVERIFY(!t.audioSegmentPts(start - kFrame - 1));                 // belongs to the old one
    }

    // --- ring
    void audioWaitsForTheFirstVideoFrameAfterASave()
    {
        SegmentTimeline t = timeline();
        record(t, kOrigin);
        record(t, kOrigin + kSecond);
        t.segmentReopened();
        for (int i = 1; i <= 3; ++i)
            QVERIFY(!t.audioSegmentPts(kSecond + i * kSecond / 100));
        record(t, kOrigin + kSecond + kFrame);
        QCOMPARE(t.audioSegmentPts(kSecond + 4 * kSecond / 100).value_or(-1), 4 * kSecond / 100 - kFrame);
    }

    void successiveSavesKeepTheRecordedWindow()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SegmentRing ring;
        ring.start(dir.path(), 6, 5);
        for (int i = 0; i < 6; ++i)
            ring.append(segment(dir, i));
        ring.append(segment(dir, 6), kSecond);
        const auto first = ring.lease();
        QCOMPARE(first.paths().size(), 6);
        ring.append(segment(dir, 7), 2 * kSecond);
        ring.append(segment(dir, 8), 2 * kSecond);
        QCOMPARE(ring.lease().paths().size(), 8);  // 5 full + 1s + 2s + 2s
        SegmentRing resumed;
        resumed.start(dir.path(), 6, 5);
        resumed.adopt(ring.finalized());
        QCOMPARE(resumed.lease().paths(), ring.lease().paths());
        resumed.append(segment(dir, 9));
        QCOMPARE(resumed.lease().paths().size(), 8);
        QVERIFY(QFile::exists(first.paths().first()));
    }

    void ringLeasesOnlyTheNewestWindow()
    {
        QTemporaryDir dir;
        SegmentRing ring;
        ring.start(dir.path(), 2, 5);
        QVERIFY(!ring.hasClosedMedia());
        QVERIFY(ring.lease().isEmpty());
        const QString first = segment(dir, 0), second = segment(dir, 1), third = segment(dir, 2);
        ring.append(first);
        QVERIFY(ring.hasClosedMedia());
        {
            const SegmentLease exporting = ring.lease();
            ring.append(second);
            ring.append(third);
            // Out of the window but still being exported: kept, not saved again.
            QCOMPARE(ring.segments(), (QStringList{first, second, third}));
            QCOMPARE(ring.lease().paths(), (QStringList{second, third}));
        }
        ring.trim();
        QCOMPARE(ring.segments(), (QStringList{second, third}));
        QVERIFY(!QFile::exists(first));
    }

    void ringTakesBackOnlyUnchangedSegments()
    {
        QTemporaryDir dir;
        SegmentRing before;
        before.start(dir.path(), 6, 5);
        const QString same = segment(dir, 0), changed = segment(dir, 1);
        before.append(same);
        before.append(changed);
        const FinalizedRing known = before.finalized();
        QCOMPARE(known.size(), 2);
        segment(dir, 2);   // another recorder's file in the same folder
        QFile file(changed);
        QVERIFY(file.open(QIODevice::Append) && file.write("more") == 4);
        file.close();
        QCOMPARE(before.finalized().size(), 1);

        SegmentRing after;
        after.start(dir.path(), 6, 5);
        after.adopt(known);
        QCOMPARE(after.segments(), QStringList{same});
        QVERIFY(!after.hasClosedMedia());   // taken back, not recorded by this one
    }

    void ringRemovalWaitsForTheExport()
    {
        QTemporaryDir dir;
        SegmentRing ring;
        ring.start(dir.path(), 6, 5);
        const QString leased = segment(dir, 0), loose = segment(dir, 1);
        ring.append(leased);
        SegmentLease exporting = ring.lease();
        ring.append(loose);
        ring.removeAll();
        QVERIFY(ring.segments().isEmpty());
        QVERIFY(QFile::exists(leased));
        QVERIFY(!QFile::exists(loose));
        exporting = {};
        QVERIFY(!QFile::exists(leased));
    }

    // --- video backends
    void perSegmentVideoStampsNominalDurations()
    {
        SinkWriterVideo video;
        GpuFrameReader reader;
        SegmentVideoFormat format;
        format.srcW = format.w = 320;
        format.srcH = format.h = 180;
        format.frameInterval = kFrame;
        video.start(format, reader);
        QVERIFY(!video.scalesOnGpu());
        FakeSegment sink;
        sink.start = 5 * kSecond;
        IMFSample* sample = sampleAt(0);
        video.write(sample, 8 * kSecond, sink);   // 3 s after the segment started
        sample->Release();
        QCOMPARE(sink.written.size(), size_t(1));
        QCOMPARE(sink.written[0].time, 3 * kSecond);
        QCOMPARE(sink.written[0].duration, kFrame);
    }

    void reusedEncoderVideoStretchesAFrameOverTheGap()
    {
        ReusedEncoderVideo video;
        QVERIFY(!video.isActive());
        FakeSegment sink;
        sink.start = 5 * kSecond;
        std::vector<IMFSample*> encoded{sampleAt(4 * kSecond),   // older than the segment
                                        sampleAt(5 * kSecond), sampleAt(7 * kSecond)};
        video.store(encoded, sink);
        QVERIFY(encoded.empty());
        // The newest one waits for its successor to know how long it lasts.
        QCOMPARE(sink.written.size(), size_t(1));
        QCOMPARE(sink.written[0].time, 0LL);
        QCOMPARE(sink.written[0].duration, 2 * kSecond);

        sink.open = false;   // a failed segment takes nothing more
        encoded = {sampleAt(8 * kSecond)};
        video.store(encoded, sink);
        QCOMPARE(sink.written.size(), size_t(1));
        video.releaseHeld();
    }
};

QTEST_GUILESS_MAIN(TestSegmentParts)
#include "tst_segmentparts.moc"
