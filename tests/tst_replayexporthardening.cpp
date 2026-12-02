// aud3-f7: malformed fMP4 metadata and a stalled sample reader must fail
// safely - bounded loops, bounded memory, no reads outside a box.
//
// The Fmp4Index cases write crafted byte buffers to disk (the parser reads a
// path); the copy-loop cases drive ReplayExporter's sample loop with a fake
// IMFSourceReader. Nothing here opens a window or needs a GPU.

#include "capture/Fmp4Index.h"
#include "capture/ReplayExporterDetail.h"

#include <QtTest>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <functional>
#include <vector>

namespace {

// ---- fMP4 byte builders ---------------------------------------------------

QByteArray u32(quint32 v)
{
    QByteArray b(4, '\0');
    b[0] = char(v >> 24); b[1] = char(v >> 16); b[2] = char(v >> 8); b[3] = char(v);
    return b;
}
QByteArray u64(quint64 v) { return u32(quint32(v >> 32)) + u32(quint32(v)); }

QByteArray box(const char* type, const QByteArray& payload)
{
    return u32(quint32(8 + payload.size())) + QByteArray(type, 4) + payload;
}
QByteArray fullBox(const char* type, int version, quint32 flags, const QByteArray& rest)
{
    return box(type, u32((quint32(version) << 24) | (flags & 0xffffff)) + rest);
}

// Everything a test may want to break; defaults describe a valid file.
struct Spec {
    // moov
    QByteArray tkhd = fullBox("tkhd", 0, 0, u32(0) + u32(0) + u32(1));   // exactly 16 bytes payload
    QByteArray mdhd = fullBox("mdhd", 0, 0, u32(0) + u32(0) + u32(90000)); // exactly 16 bytes payload
    QByteArray hdlr = fullBox("hdlr", 0, 0, u32(0) + QByteArray("vide"));  // exactly 12 bytes payload
    quint32 trexDuration = 0, trexSize = 0;
    // moof
    std::function<QByteArray()> tfdt = [] { return fullBox("tfdt", 0, 0, u32(0)); };   // exactly 8 bytes payload
    QByteArray tfhdExtra;            // fields after track_ID, matching tfhdFlags
    quint32 tfhdFlags = 0;
    // trun: data offset + per-sample duration and size, three 4-byte samples.
    quint32 trunFlags = 0x1 | 0x100 | 0x200;
    quint32 trunCount = 3;
    QByteArray trunEntries = u32(3000) + u32(4) + u32(3000) + u32(4) + u32(3000) + u32(4);
    bool patchDataOffset = true;
    QByteArray mdatPayload = QByteArray(12, 'x');
    QByteArray prefix;               // raw bytes placed before moov
    QByteArray trailer;              // raw bytes appended after mdat
};

QByteArray buildFile(const Spec& s)
{
    const QByteArray trak = box("trak", s.tkhd + box("mdia", s.mdhd + s.hdlr));
    const QByteArray mvex = box("mvex", fullBox("trex", 0, 0,
                                u32(1) + u32(1) + u32(s.trexDuration) + u32(s.trexSize) + u32(0)));
    const QByteArray moov = box("moov", trak + mvex);

    const auto moofWith = [&](qint32 dataOffset) {
        QByteArray trun = u32(s.trunCount);
        if (s.trunFlags & 0x1) trun += u32(quint32(dataOffset));
        trun += s.trunEntries;
        const QByteArray traf = box("traf", fullBox("tfhd", 0, s.tfhdFlags, u32(1) + s.tfhdExtra)
                                    + s.tfdt() + fullBox("trun", 0, s.trunFlags, trun));
        return box("moof", fullBox("mfhd", 0, 0, u32(1)) + traf);
    };
    QByteArray moof = moofWith(0);
    if (s.patchDataOffset)
        moof = moofWith(qint32(moof.size() + 8));   // first byte of the mdat payload
    return s.prefix + moov + moof + box("mdat", s.mdatPayload) + s.trailer;
}

// ---- fake Media Foundation objects for the copy loop ----------------------

// Scripted source reader: each ReadSample consumes the next step. After the
// script it keeps answering "success, no sample, no flags" - the stall - and
// a hard backstop ends even that so an unguarded loop cannot hang the test.
class FakeReader final : public IMFSourceReader {
public:
    struct Step { DWORD flags = 0; bool sample = false; LONGLONG ts = 0; };
    std::vector<Step> script;
    int reads = 0;
    static constexpr int kBackstop = 2000000;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override { *out = nullptr; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE GetStreamSelection(DWORD, WINBOOL*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetStreamSelection(DWORD, WINBOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetNativeMediaType(DWORD, DWORD, IMFMediaType**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetCurrentMediaType(DWORD, IMFMediaType**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetCurrentMediaType(DWORD, DWORD*, IMFMediaType*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetCurrentPosition(REFGUID, REFPROPVARIANT) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Flush(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetServiceForStream(DWORD, REFGUID, REFIID, void**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetPresentationAttribute(DWORD, REFGUID, PROPVARIANT*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE ReadSample(DWORD, DWORD, DWORD* actual, DWORD* flags, LONGLONG* ts,
                                         IMFSample** sample) override
    {
        const int i = reads++;
        if (actual) *actual = 0;
        *flags = 0;
        *ts = 0;
        *sample = nullptr;
        if (i >= kBackstop) { *flags = MF_SOURCE_READERF_ERROR; return S_OK; }
        if (i >= int(script.size())) return S_OK;   // the stall
        const Step& s = script[size_t(i)];
        *flags = s.flags;
        *ts = s.ts;
        if (s.sample) {
            IMFSample* created = nullptr;
            if (FAILED(MFCreateSample(&created))) return E_FAIL;
            created->SetSampleDuration(333333);
            *sample = created;
        }
        return S_OK;
    }
};

class FakeWriter final : public IMFSinkWriter {
public:
    int written = 0;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override { *out = nullptr; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE AddStream(IMFMediaType*, DWORD*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetInputMediaType(DWORD, IMFMediaType*, IMFAttributes*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE BeginWriting() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE WriteSample(DWORD, IMFSample*) override { ++written; return S_OK; }
    HRESULT STDMETHODCALLTYPE SendStreamTick(DWORD, LONGLONG) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE PlaceMarker(DWORD, void*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE NotifyEndOfSegment(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Flush(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Finalize() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetServiceForStream(DWORD, REFGUID, REFIID, void**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetStatistics(DWORD, MF_SINK_WRITER_STATISTICS*) override { return E_NOTIMPL; }
};

using ReplayExporter::detail::CopyStatus;

CopyStatus runCopy(FakeReader& reader, FakeWriter& writer, int& samples)
{
    LONGLONG segMaxEnd = 0, lastTs = 0;
    DWORD lastLen = 0;
    samples = 0;
    return ReplayExporter::detail::copySamples(&reader, 0, &writer, 0, 0, 333333, "video",
                                               segMaxEnd, samples, lastTs, lastLen);
}

} // namespace

class TestReplayExportHardening : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir{ QDir::currentPath() + QStringLiteral("/fmp4-hardening-XXXXXX") };
    int m_fileNo = 0;

    QString write(const QByteArray& bytes)
    {
        const QString path = m_dir.filePath(QStringLiteral("case-%1.mp4").arg(++m_fileNo));
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size())
            return QString();
        return path;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_dir.isValid());
        QVERIFY(SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE)));
    }
    void cleanupTestCase() { MFShutdown(); }

    // Boundary case: every box exactly as long as the fields read from it,
    // the last sample ending on the last byte of the file.
    void minimalValidFileStillParses()
    {
        const QString path = write(buildFile(Spec{}));
        QVERIFY(!path.isEmpty());
        std::vector<Fmp4Index::Track> tracks;
        QString why;
        QVERIFY2(Fmp4Index::read(path, tracks, &why), qPrintable(why));
        QCOMPARE(tracks.size(), size_t(1));
        const Fmp4Index::Track& t = tracks.front();
        QCOMPARE(t.id, 1u);
        QCOMPARE(t.timescale, 90000u);
        QVERIFY(t.video);
        QCOMPARE(t.samples.size(), size_t(3));
        QCOMPARE(t.samples[2].time, qint64(2 * 333333));
        QCOMPARE(t.samples[2].duration, qint64(333333));
        QCOMPARE(t.samples[2].offset + t.samples[2].size, QFileInfo(path).size());

        // Version 1 boxes at their exact minimum lengths parse too.
        Spec v1;
        v1.tkhd = fullBox("tkhd", 1, 0, u64(0) + u64(0) + u32(1));
        v1.mdhd = fullBox("mdhd", 1, 0, u64(0) + u64(0) + u32(90000));
        v1.tfdt = [] { return fullBox("tfdt", 1, 0, u64(90000)); };
        const QString v1Path = write(buildFile(v1));
        QVERIFY2(Fmp4Index::read(v1Path, tracks, &why), qPrintable(why));
        QCOMPARE(tracks.front().samples.front().time, qint64(10000000));
    }

    void malformedMetadataFailsSafely_data()
    {
        QTest::addColumn<QByteArray>("bytes");
        // The rejection must come from the check that guards the broken field,
        // not from some later inconsistency an out-of-range read happened to cause.
        QTest::addColumn<QString>("reason");
        const auto add = [](const char* name, const Spec& s, const char* reason) {
            QTest::newRow(name) << buildFile(s) << QString::fromLatin1(reason);
        };

        Spec s;
        s.tkhd = fullBox("tkhd", 0, 0, QByteArray());              add("tkhd-version-only", s, "malformed moov");
        s = {}; s.tkhd = box("tkhd", QByteArray());                 add("tkhd-empty", s, "malformed moov");
        s = {}; s.tkhd = fullBox("tkhd", 0, 0, u32(0) + u32(0));    add("tkhd-v0-truncated", s, "malformed moov");
        s = {}; s.tkhd = fullBox("tkhd", 1, 0, u64(0) + u64(0));    add("tkhd-v1-truncated", s, "malformed moov");
        s = {}; s.tkhd = fullBox("tkhd", 2, 0, u64(0) + u64(0) + u32(1)); add("tkhd-unknown-version", s, "malformed moov");
        s = {}; s.mdhd = fullBox("mdhd", 0, 0, u32(0) + u32(0));    add("mdhd-v0-truncated", s, "malformed moov");
        s = {}; s.mdhd = fullBox("mdhd", 1, 0, u64(0) + u32(0));    add("mdhd-v1-truncated", s, "malformed moov");
        s = {}; s.mdhd = fullBox("mdhd", 0, 0, u32(0) + u32(0) + u32(0)); add("zero-timescale", s, "malformed moov");
        s = {}; s.hdlr = fullBox("hdlr", 0, 0, u32(0));             add("hdlr-truncated", s, "malformed moov");
        s = {}; s.tfdt = [] { return fullBox("tfdt", 1, 0, u32(0)); };  add("tfdt-v1-truncated", s, "short tfdt");
        s = {}; s.tfdt = [] { return box("tfdt", QByteArray()); };      add("tfdt-empty", s, "short tfdt");
        s = {}; s.tfdt = [] { return fullBox("tfdt", 1, 0, u64(~quint64(0) - 10)); };
        add("tfdt-time-near-2^64", s, "sample time out of range");
        // trun too short for its own header.
        s = {}; s.trunFlags = 0; s.trunCount = 0; s.trunEntries.clear(); s.patchDataOffset = false;
        {
            // Rebuild by hand: a trun with only version/flags (4 bytes).
            QByteArray bytes = buildFile(s);
            const int at = bytes.indexOf("trun");
            QVERIFY(at > 4);
            // shrink trun payload from 8 to 4 bytes and fix the parents
            QByteArray shortTrun = bytes;
            shortTrun.remove(at + 8, 4);
            const auto patchSize = [&](const char* type) {
                const int p = shortTrun.indexOf(type) - 4;
                const quint32 old = (quint32(quint8(shortTrun[p])) << 24) | (quint32(quint8(shortTrun[p + 1])) << 16)
                                  | (quint32(quint8(shortTrun[p + 2])) << 8) | quint32(quint8(shortTrun[p + 3]));
                shortTrun.replace(p, 4, u32(old - 4));
            };
            patchSize("trun"); patchSize("traf"); patchSize("moof");
            QTest::newRow("trun-truncated") << shortTrun << QStringLiteral("short trun");
        }
        // trun entries declared longer than the box.
        s = {}; s.trunCount = 4;                                    add("trun-entries-past-end", s, "trun entries past its end");
        // Explicit base data offset that would overflow when the trun data
        // offset is added.
        s = {}; s.tfhdFlags = 0x1; s.tfhdExtra = u64(0x7fffffffffffffffull); add("tfhd-base-past-int64", s, "tfhd base offset outside the file");
        s = {}; s.tfhdFlags = 0x2;                                  add("tfhd-truncated-description-index", s, "short tfhd");

        // Extreme 64-bit sizes. A size above INT64_MAX became negative after
        // a signed cast and stepped the walk backwards.
        s = {}; s.prefix = box("free", QByteArray()) + u32(1) + QByteArray("free") + u64(~quint64(0) - 7);
        add("top-level-largesize-steps-back", s, "runs past the end of the file");
        s = {}; s.prefix = u32(1) + QByteArray("free") + u64(~quint64(0));
        add("top-level-largesize-max", s, "runs past the end of the file");
        s = {}; s.tkhd = u32(1) + QByteArray("tkhd") + u64(~quint64(0));
        add("moov-child-largesize-max", s, "malformed moov");
        s = {}; s.tkhd = box("free", QByteArray()) + u32(1) + QByteArray("free") + u64(~quint64(0) - 7);
        add("moov-child-largesize-steps-back", s, "malformed moov");
    }

    void malformedMetadataFailsSafely()
    {
        QFETCH(QByteArray, bytes);
        QFETCH(QString, reason);
        const QString path = write(bytes);
        QVERIFY(!path.isEmpty());
        std::vector<Fmp4Index::Track> tracks;
        QString why;
        QElapsedTimer timer;
        timer.start();
        QVERIFY(!Fmp4Index::read(path, tracks, &why));
        QVERIFY(tracks.empty());
        QVERIFY2(why.contains(reason), qPrintable(why));
        QVERIFY2(timer.elapsed() < 2000, qPrintable(QStringLiteral("took %1 ms").arg(timer.elapsed())));
    }

    // A 12-byte trun whose samples all come from the defaults (zero bytes per
    // entry, zero default size) must not expand into billions of entries.
    void defaultDrivenSampleCountIsBounded_data()
    {
        QTest::addColumn<quint32>("count");
        QTest::addColumn<bool>("accepted");
        QTest::newRow("at-budget") << quint32(Fmp4Index::kMaxSamplesPerFile) << true;
        QTest::newRow("one-over-budget") << quint32(Fmp4Index::kMaxSamplesPerFile + 1) << false;
        QTest::newRow("2-million") << quint32(2000000) << false;
        QTest::newRow("uint32-max") << quint32(0xffffffffu) << false;
    }

    void defaultDrivenSampleCountIsBounded()
    {
        QFETCH(quint32, count);
        QFETCH(bool, accepted);
        Spec s;
        s.trexDuration = 3000;
        s.trexSize = 0;
        s.trunFlags = 0;
        s.trunCount = count;
        s.trunEntries.clear();
        s.patchDataOffset = false;
        const QByteArray bytes = buildFile(s);
        QVERIFY(bytes.size() < 1024);
        const QString path = write(bytes);
        std::vector<Fmp4Index::Track> tracks;
        QString why;
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(Fmp4Index::read(path, tracks, &why), accepted);
        if (accepted)
            QCOMPARE(tracks.front().samples.size(), size_t(count));
        else
            QVERIFY(why.contains(QStringLiteral("samples")));
        QVERIFY2(timer.elapsed() < 5000, qPrintable(QStringLiteral("took %1 ms").arg(timer.elapsed())));
    }

    // The budget is per file, not per trun: many small truns add up.
    void sampleBudgetSpansFragments()
    {
        Spec s;
        s.trexDuration = 3000;
        s.trexSize = 0;
        s.trunFlags = 0;
        s.trunCount = quint32(Fmp4Index::kMaxSamplesPerFile / 2 + 1);
        s.trunEntries.clear();
        s.patchDataOffset = false;
        QByteArray bytes = buildFile(s);
        // Append a second copy of the moof (everything after the moov).
        const int moofAt = bytes.indexOf("moof") - 4;
        const int mdatAt = bytes.indexOf("mdat") - 4;
        bytes.insert(mdatAt, bytes.mid(moofAt, mdatAt - moofAt));
        const QString path = write(bytes);
        std::vector<Fmp4Index::Track> tracks;
        QString why;
        QVERIFY(!Fmp4Index::read(path, tracks, &why));
        QVERIFY(why.contains(QStringLiteral("samples")));
    }

    // ---- copySamples ---------------------------------------------------

    void stalledReaderFailsInsteadOfSpinning()
    {
        FakeReader reader;   // empty script: every read is "ok, no sample, no flags"
        FakeWriter writer;
        int samples = -1;
        QCOMPARE(runCopy(reader, writer, samples), CopyStatus::ReadFailed);
        QCOMPARE(samples, 0);
        QCOMPARE(writer.written, 0);
        // The loop's own guard ended it, long before the fake's backstop.
        QCOMPARE(reader.reads, ReplayExporter::detail::kMaxConsecutiveEmptyReads);
    }

    void stallAfterSamplesStillFails()
    {
        FakeReader reader;
        reader.script = { { 0, true, 0 }, { 0, true, 333333 } };
        FakeWriter writer;
        int samples = 0;
        QCOMPARE(runCopy(reader, writer, samples), CopyStatus::ReadFailed);
        QCOMPARE(samples, 2);
        QCOMPARE(reader.reads, 2 + ReplayExporter::detail::kMaxConsecutiveEmptyReads);
    }

    // Stream ticks and gaps between samples are normal and must not count
    // against the guard once a sample arrives; their total may exceed it.
    void streamTicksBetweenSamplesArePreserved()
    {
        const int run = ReplayExporter::detail::kMaxConsecutiveEmptyReads - 1;
        FakeReader reader;
        for (int k = 0; k < 3; ++k) {
            for (int i = 0; i < run; ++i)
                reader.script.push_back({ DWORD(i % 2 ? MF_SOURCE_READERF_STREAMTICK : 0), false, 0 });
            reader.script.push_back({ 0, true, LONGLONG(k) * 333333 });
        }
        reader.script.push_back({ MF_SOURCE_READERF_ENDOFSTREAM, false, 0 });
        FakeWriter writer;
        int samples = 0;
        QCOMPARE(runCopy(reader, writer, samples), CopyStatus::Ok);
        QCOMPARE(samples, 3);
        QCOMPARE(writer.written, 3);
        QCOMPARE(reader.reads, int(reader.script.size()));
    }
};

QTEST_GUILESS_MAIN(TestReplayExportHardening)
#include "tst_replayexporthardening.moc"
