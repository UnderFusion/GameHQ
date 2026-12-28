// Encoder reuse on a chosen GPU: the recorder gets a D3D11 device on the AMD or
// NVIDIA adapter and generated textures, never a window or a screen capture.
// Rows for a GPU this PC does not have are skipped.
#include "capture/EncoderThread.h"
#include "capture/HwH264Encoder.h"
#include "capture/ReplayExporter.h"
#include "capture/SegmentRecorder.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QMutex>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include <d3d11.h>
#include <dxgi1_4.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <psapi.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {

constexpr unsigned kAmd = 0x1002;
constexpr unsigned kNvidia = 0x10de;
constexpr int kFps = 30;
constexpr unsigned kWidth = 1920, kHeight = 1080;   // 1080 is not a multiple of 16
constexpr int kPictures = 8;

QMutex g_logMutex;
QStringList g_log;
QtMessageHandler g_previousHandler = nullptr;

void keepLog(QtMsgType type, const QMessageLogContext& context, const QString& text)
{
    {
        QMutexLocker lock(&g_logMutex);
        g_log << text;
    }
    if (g_previousHandler)
        g_previousHandler(type, context, text);
}

QStringList logLines(const QString& part)
{
    QMutexLocker lock(&g_logMutex);
    return g_log.filter(part);
}

// The driver's own fault, now and then on NVIDIA (see EncoderThread). How the
// recording survives it has tests of its own, which provoke it.
bool driverGaveUp()
{
    return !logLines(QStringLiteral("giving it up")).isEmpty();
}

DWORD handleCount()
{
    DWORD count = 0;
    GetProcessHandleCount(GetCurrentProcess(), &count);
    return count;
}

// What a long recording must not keep adding to.
struct Usage {
    long handles = 0;
    double privateMb = 0;
    double graphicsMb = 0;   // dedicated and shared, this process only
    int files = 0;
    double diskMb = 0;
    double cpuSeconds = 0;   // this process, all threads
    int driverHangs = 0;     // so far; each leaves its encoder behind
};

Usage measure(ID3D11Device* device, const QString& dir)
{
    Usage usage;
    usage.handles = long(handleCount());
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    if (K32GetProcessMemoryInfo(GetCurrentProcess(),
                                reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)))
        usage.privateMb = double(memory.PrivateUsage) / 1048576.0;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIAdapter3> adapter3;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(dxgi.GetAddressOf())))
        && SUCCEEDED(dxgi->GetAdapter(adapter.GetAddressOf()))
        && SUCCEEDED(adapter->QueryInterface(IID_PPV_ARGS(adapter3.GetAddressOf())))) {
        for (const auto group : {DXGI_MEMORY_SEGMENT_GROUP_LOCAL, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL}) {
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            if (SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, group, &info)))
                usage.graphicsMb += double(info.CurrentUsage) / 1048576.0;
        }
    }
    FILETIME created{}, exited{}, kernel{}, user{};
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        const auto seconds = [](const FILETIME& time) {
            return double((quint64(time.dwHighDateTime) << 32) | time.dwLowDateTime) / 1e7;
        };
        usage.cpuSeconds = seconds(kernel) + seconds(user);
    }
    const QFileInfoList files = QDir(dir).entryInfoList(QDir::Files);
    usage.files = int(files.size());
    for (const QFileInfo& file : files)
        usage.diskMb += double(file.size()) / 1048576.0;
    return usage;
}

// Grey level of one pixel: a gradient that moves, so frames differ.
int greyAt(int picture, unsigned x, unsigned y)
{
    return int((x / 8 + y / 8 + unsigned(picture) * 16) % 200) + 28;
}

struct Gpu {
    QString name;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    std::vector<ComPtr<ID3D11Texture2D>> pictures;
};

// Same device flags as FramePumpPipeline, on the first adapter of the vendor.
QString openGpu(unsigned vendor, Gpu& gpu)
{
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf()))))
        return QStringLiteral("No DXGI factory");
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; SUCCEEDED(factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf())); ++i) {
        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);
        if (desc.VendorId != vendor || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            continue;
        if (FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                gpu.device.GetAddressOf(), nullptr, gpu.context.GetAddressOf())))
            return QStringLiteral("No D3D11 device on this GPU");
        gpu.name = QString::fromWCharArray(desc.Description);
        return {};
    }
    return QStringLiteral("This PC has no GPU of vendor 0x%1").arg(vendor, 4, 16, QLatin1Char('0'));
}

bool drawPictures(Gpu& gpu)
{
    std::vector<unsigned char> pixels(size_t(kWidth) * kHeight * 4, 255);
    for (int picture = 0; picture < kPictures; ++picture) {
        for (unsigned y = 0; y < kHeight; ++y)
            for (unsigned x = 0; x < kWidth; ++x)
                std::fill_n(pixels.data() + (size_t(y) * kWidth + x) * 4, 3,
                            static_cast<unsigned char>(greyAt(picture, x, y)));
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = kWidth;
        desc.Height = kHeight;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        D3D11_SUBRESOURCE_DATA data{};
        data.pSysMem = pixels.data();
        data.SysMemPitch = kWidth * 4;
        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(gpu.device->CreateTexture2D(&desc, &data, texture.GetAddressOf())))
            return false;
        gpu.pictures.push_back(texture);
    }
    return true;
}

struct Decoded {
    int frames = 0;
    bool startsWithKeyframe = false;
    bool ordered = true;
    double firstError = 255.0;   // mean grey error of the first picture
};

ComPtr<IMFSourceReader> openVideo(const QString& file)
{
    ComPtr<IMFAttributes> attributes;
    MFCreateAttributes(attributes.GetAddressOf(), 1);
    ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(reinterpret_cast<LPCWSTR>(file.utf16()),
                                           attributes.Get(), reader.GetAddressOf())))
        return nullptr;
    reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
    if (FAILED(reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE)))
        return nullptr;
    return reader;
}

// Mean difference between a decoded NV12 picture and the drawn one, in luma.
double greyError(IMFSample* sample, IMFSourceReader* reader, int picture)
{
    ComPtr<IMFMediaType> type;
    reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, type.GetAddressOf());
    const UINT32 stride = MFGetAttributeUINT32(type.Get(), MF_MT_DEFAULT_STRIDE, kWidth);
    ComPtr<IMFMediaBuffer> buffer;
    BYTE* bytes = nullptr;
    DWORD length = 0;
    if (FAILED(sample->ConvertToContiguousBuffer(buffer.GetAddressOf()))
        || FAILED(buffer->Lock(&bytes, nullptr, &length)))
        return 255.0;
    double sum = 0.0;
    int points = 0;
    for (unsigned y = 4; y < kHeight; y += 24) {
        for (unsigned x = 4; x < kWidth; x += 40) {
            const size_t at = size_t(y) * stride + x;
            if (at >= length)
                continue;
            sum += std::abs(double(bytes[at]) - (16.0 + greyAt(picture, x, y) * 219.0 / 255.0));
            ++points;
        }
    }
    buffer->Unlock();
    return points ? sum / points : 255.0;
}

// Reads the stored samples for the keyframe, then decodes every picture.
bool decode(const QString& file, int firstPicture, Decoded& out)
{
    ComPtr<IMFSourceReader> stored = openVideo(file);
    if (!stored)
        return false;
    ComPtr<IMFSample> first;
    DWORD flags = 0;
    LONGLONG time = 0;
    if (FAILED(stored->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &time,
                                  first.GetAddressOf())) || !first)
        return false;
    out.startsWithKeyframe = time == 0
        && MFGetAttributeUINT32(first.Get(), MFSampleExtension_CleanPoint, 0) != 0;

    ComPtr<IMFSourceReader> reader = openVideo(file);
    ComPtr<IMFMediaType> nv12;
    MFCreateMediaType(nv12.GetAddressOf());
    nv12->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    nv12->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    if (!reader || FAILED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr,
                                                      nv12.Get())))
        return false;
    LONGLONG last = -1;
    for (int i = 0; i < 10000; ++i) {
        ComPtr<IMFSample> sample;
        if (FAILED(reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags,
                                      &time, sample.GetAddressOf())))
            return false;
        if (sample) {
            if (out.frames == 0)
                out.firstError = greyError(sample.Get(), reader.Get(), firstPicture);
            out.ordered = out.ordered && time > last;
            last = time;
            ++out.frames;
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
            return true;
    }
    return false;
}

// One generated picture the way the encoder takes it, straight from memory.
ComPtr<IMFSample> nv12Picture(int frame)
{
    const DWORD size = kWidth * kHeight * 3 / 2;
    ComPtr<IMFMediaBuffer> buffer;
    ComPtr<IMFSample> sample;
    BYTE* bytes = nullptr;
    if (FAILED(MFCreateMemoryBuffer(size, buffer.GetAddressOf()))
        || FAILED(MFCreateSample(sample.GetAddressOf()))
        || FAILED(buffer->Lock(&bytes, nullptr, nullptr)))
        return nullptr;
    for (unsigned y = 0; y < kHeight; ++y)
        for (unsigned x = 0; x < kWidth; ++x)
            bytes[size_t(y) * kWidth + x] = BYTE(greyAt(frame, x, y));
    std::fill_n(bytes + size_t(kWidth) * kHeight, kWidth * kHeight / 2, BYTE(128));
    buffer->Unlock();
    buffer->SetCurrentLength(size);
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(frame * 10000000LL / kFps);
    sample->SetSampleDuration(10000000LL / kFps);
    return sample;
}

// One recording of generated pictures with 1 s segments and sound.
struct Session {
    Gpu& gpu;
    SegmentRecorder recorder;
    int frame = 0;
    int paceMs = 8;                    // the encoder's queue holds 30 frames
    std::vector<double> rollMs;
    std::vector<long> handles;         // one count after every roll

    explicit Session(Gpu& on) : gpu(on) {}
    ~Session()
    {
        recorder.discardCurrentSegment();
        recorder.end();
    }
    bool begin(const QString& dir)
    {
        return recorder.begin(kWidth, kHeight, kWidth, kHeight, kFps, 8, 1, 120, dir,
                              gpu.device.Get(), gpu.context.Get(), 48000, 2);
    }
    void write(int count, ID3D11Texture2D* instead = nullptr)
    {
        const std::vector<float> sound(48000 / kFps * 2, 0.05f);
        QElapsedTimer pace;
        pace.start();
        for (int i = 0; i < count; ++i, ++frame) {
            const qint64 time = 10000000LL + frame * 10000000LL / kFps;
            const qsizetype rolls = logLines(QStringLiteral("segment roll took")).size();
            QElapsedTimer spent;
            spent.start();
            recorder.writeFrame(instead ? instead : gpu.pictures[size_t(frame % kPictures)].Get(),
                                gpu.device.Get(), gpu.context.Get(), time);
            recorder.writeAudio(sound.data(), 48000 / kFps, time);
            if (logLines(QStringLiteral("segment roll took")).size() > rolls) {
                rollMs.push_back(double(spent.nsecsElapsed()) / 1e6);
                handles.push_back(long(handleCount()));
            }
            const qint64 due = qint64(i + 1) * paceMs;
            if (pace.elapsed() < due)
                QTest::qSleep(int(due - pace.elapsed()));
        }
    }
};

QString rollSummary(std::vector<double> ms)
{
    if (ms.empty())
        return QStringLiteral("no rolls");
    std::sort(ms.begin(), ms.end());
    return QStringLiteral("%1 rolls, median %2 ms, worst %3 ms").arg(ms.size())
        .arg(ms[ms.size() / 2], 0, 'f', 1).arg(ms.back(), 0, 'f', 1);
}

void addGpuRows()
{
    QTest::addColumn<unsigned>("vendor");
    QTest::newRow("AMD") << kAmd;
    QTest::newRow("NVIDIA") << kNvidia;
}

} // namespace

class TestEncoderReuse : public QObject
{
    Q_OBJECT

    // Skip reason, or empty: the GPU exists and has an H.264 encoder.
    static QString openRow(Gpu& gpu)
    {
        QFETCH(unsigned, vendor);
        if (const QString why = openGpu(vendor, gpu); !why.isEmpty())
            return why;
        if (!drawPictures(gpu))
            return QStringLiteral("No textures on this GPU");
        // Some real cards have no H.264 encoder at all.
        HwH264Encoder encoder;
        QString why;
        const bool opened = encoder.open({kWidth, kHeight, unsigned(kFps), 8000000}, &why,
                                         gpu.device.Get());
        const QString& text = opened ? encoder.description() : why;
        return text.contains(QStringLiteral("no hardware H.264 encoder"))
            ? QStringLiteral("This GPU has no H.264 encoder") : QString();
    }

    static void checkFiles(const QStringList& files, int frames)
    {
        int total = 0;
        for (const QString& file : files) {
            Decoded video;
            QVERIFY2(decode(file, total % kPictures, video), qPrintable(file));
            QVERIFY2(video.startsWithKeyframe, qPrintable(file));
            QVERIFY2(video.ordered, qPrintable(file));
            QVERIFY2(video.firstError < 4.0, qPrintable(QStringLiteral("%1: grey error %2")
                                                            .arg(file).arg(video.firstError)));
            if (&file != &files.last())
                QCOMPARE(video.frames, kFps);
            total += video.frames;
        }
        QCOMPARE(total, frames);
    }

private slots:
    void initTestCase()
    {
        QVERIFY(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)));
        QVERIFY(SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_FULL)));
        g_previousHandler = qInstallMessageHandler(keepLog);
    }
    void init()
    {
        QMutexLocker lock(&g_logMutex);
        g_log.clear();
    }
    void cleanup()
    {
        HwH264Encoder::refuseForTests(HwH264Encoder::Refuse::Nothing);
        HwH264Encoder::hangForTests(0);
        EncoderThread::setAnswerLimitForTests(EncoderThread::kAnswerLimitMs);
        SegmentRecorder::setEncoderReuseEnabled(true);
    }
    void cleanupTestCase()
    {
        qInstallMessageHandler(g_previousHandler);
        MFShutdown();
        CoUninitialize();
    }

    void oneEncoderServesEverySegment_data() { addGpuRows(); }
    void oneEncoderServesEverySegment()
    {
        Gpu gpu;
        if (const QString why = openRow(gpu); !why.isEmpty())
            QSKIP(qPrintable(why));
        QTemporaryDir dir(QDir::currentPath() + "/encoder-reuse-XXXXXX");
        QVERIFY(dir.isValid());
        constexpr int kSegments = 24;
        Session session(gpu);
        QVERIFY(session.begin(dir.path()));
        QVERIFY(session.recorder.reusesEncoder());
        // One line per recording says which encoder runs on which GPU.
        const QStringList chosen = logLines(QStringLiteral("reusing one hardware encoder"));
        QCOMPARE(chosen.size(), 1);
        QVERIFY2(chosen.first().contains(QStringLiteral(" on ") + gpu.name), qPrintable(chosen.first()));

        session.write(kSegments * kFps);
        QVERIFY(session.recorder.reusesEncoder());   // no fallback on the way
        if (driverGaveUp())
            QSKIP("The graphics driver stopped answering; one segment was lost to it");
        QCOMPARE(session.rollMs.size(), size_t(kSegments - 1));
        const SegmentLease saved = session.recorder.snapshotForSave();
        QCOMPARE(saved.paths().size(), kSegments);
        checkFiles(saved.paths(), kSegments * kFps);

        // Lowest of a few counts: pool threads come and go between them.
        const auto lowest = [&](size_t from) {
            return *std::min_element(session.handles.begin() + long(from),
                                     session.handles.begin() + long(from) + 5);
        };
        const long warm = lowest(4), last = lowest(session.handles.size() - 5);
        qInfo().noquote() << QStringLiteral("%1: handles %2 -> %3 over %4 segments")
            .arg(gpu.name).arg(warm).arg(last).arg(session.handles.size() - 9);
        // A few handles of noise; one leaked per segment would be more.
        QVERIFY2(last - warm < 40, "handles grow with every segment");
    }

    // NVIDIA used to get its encoder from the system-wide list. Picking it for
    // the capture GPU must not change one byte of the video.
    void nvidiaVideoIsUnchanged()
    {
        Gpu gpu;
        if (const QString why = openGpu(kNvidia, gpu); !why.isEmpty())
            QSKIP(qPrintable(why));
        const HwH264Encoder::Settings settings{kWidth, kHeight, unsigned(kFps), 8000000};
        QString names[2];
        QByteArray streams[2];
        for (int run = 0; run < 2; ++run) {
            EncoderThread encoder;
            QString why;
            if (!encoder.open(settings, &why, run ? gpu.device.Get() : nullptr))
                QSKIP(qPrintable(why));
            QCOMPARE(encoder.encoder()->onCaptureAdapter(), run == 1);
            names[run] = encoder.encoder()->encoderName();
            qInfo().noquote() << QStringLiteral("encoding with %1").arg(encoder.encoder()->description());
            if (!names[run].startsWith(QStringLiteral("NVIDIA")))
                QSKIP("The system prefers another GPU's encoder here");
            UINT8 header[256];
            UINT32 headerSize = 0;
            QVERIFY(SUCCEEDED(encoder.encoder()->outputType()->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, header,
                                                                     sizeof(header), &headerSize)));
            streams[run].append(reinterpret_cast<const char*>(header), qsizetype(headerSize));
            std::vector<IMFSample*> encoded;
            for (int frame = 0; frame < 3 * kFps; ++frame) {
                const ComPtr<IMFSample> sample = nv12Picture(frame);
                QVERIFY(sample);
                bool answered = encoder.encode(sample.Get(), frame % kFps == 0, encoded);
                // Paced like a recording; a burst can stall the NVIDIA driver
                // for minutes on a fully loaded PC.
                QTest::qSleep(16);
                if (answered && frame % kFps == kFps - 1)      // like a segment end
                    answered = encoder.drain(encoded, 5000);
                if (driverGaveUp())
                    QSKIP("The graphics driver stopped answering; nothing to compare");
                QVERIFY2(answered, qPrintable(encoder.failure()));
            }
            QCOMPARE(encoder.encoder()->droppedFrames(), 0u);
            QCOMPARE(encoded.size(), size_t(3 * kFps));
            for (IMFSample* sample : encoded) {
                LONGLONG time = 0;
                sample->GetSampleTime(&time);
                ComPtr<IMFMediaBuffer> buffer;
                BYTE* bytes = nullptr;
                DWORD length = 0;
                if (SUCCEEDED(sample->ConvertToContiguousBuffer(buffer.GetAddressOf()))
                    && SUCCEEDED(buffer->Lock(&bytes, nullptr, &length))) {
                    streams[run].append(QByteArray::number(time));
                    streams[run].append(reinterpret_cast<const char*>(bytes), qsizetype(length));
                    buffer->Unlock();
                }
                sample->Release();
            }
        }
        QCOMPARE(names[1], names[0]);
        QVERIFY(streams[0].size() > 10000);
        QVERIFY2(streams[1] == streams[0], "the encoded video differs");
        qInfo().noquote() << QStringLiteral("%1: both choices gave the same %2 bytes")
                                 .arg(names[0]).arg(streams[0].size());
    }

    // The capture GPU's encoder refuses: whatever the system-wide list gave
    // before this choice existed is used, and the log says why.
    void refusalFallsBackToTheSystemOrder_data() { addGpuRows(); }
    void refusalFallsBackToTheSystemOrder()
    {
        Gpu gpu;
        if (const QString why = openRow(gpu); !why.isEmpty())
            QSKIP(qPrintable(why));
        bool systemHasOne = false;
        {
            HwH264Encoder encoder;
            QString why;
            systemHasOne = encoder.open({kWidth, kHeight, unsigned(kFps), 8000000}, &why);
        }
        QTemporaryDir dir(QDir::currentPath() + "/encoder-order-XXXXXX");
        QVERIFY(dir.isValid());
        HwH264Encoder::refuseForTests(HwH264Encoder::Refuse::CaptureAdapter);
        Session session(gpu);
        QVERIFY(session.begin(dir.path()));
        QCOMPARE(session.recorder.reusesEncoder(), systemHasOne);
        const QStringList reason = logLines(gpu.name + QStringLiteral(" refused ("));
        QCOMPARE(reason.size(), 1);
        QVERIFY2(reason.first().contains(QStringLiteral("injected refusal")), qPrintable(reason.first()));
        session.write(3 * kFps);
        if (driverGaveUp())
            QSKIP("The graphics driver stopped answering; one segment was lost to it");
        const SegmentLease saved = session.recorder.snapshotForSave();
        QCOMPARE(saved.paths().size(), 3);
        checkFiles(saved.paths(), 3 * kFps);
    }

    // No encoder can be reused at all: every segment builds its own.
    void refusalEverywhereRecordsWithOneEncoderPerSegment_data() { addGpuRows(); }
    void refusalEverywhereRecordsWithOneEncoderPerSegment()
    {
        Gpu gpu;
        if (const QString why = openRow(gpu); !why.isEmpty())
            QSKIP(qPrintable(why));
        QTemporaryDir dir(QDir::currentPath() + "/encoder-none-XXXXXX");
        QVERIFY(dir.isValid());
        HwH264Encoder::refuseForTests(HwH264Encoder::Refuse::Everything);
        Session session(gpu);
        QVERIFY(session.begin(dir.path()));
        QVERIFY(!session.recorder.reusesEncoder());
        const QStringList reason = logLines(QStringLiteral("hardware encoder reuse unavailable"));
        QCOMPARE(reason.size(), 1);
        QVERIFY2(reason.first().contains(gpu.name), qPrintable(reason.first()));
        session.write(3 * kFps);
        const SegmentLease saved = session.recorder.snapshotForSave();
        QCOMPARE(saved.paths().size(), 3);
        checkFiles(saved.paths(), 3 * kFps);
    }

    // Reuse breaks in the middle of a recording: only the open segment is lost.
    void failureWhileRecordingFallsBack_data() { addGpuRows(); }
    void failureWhileRecordingFallsBack()
    {
        Gpu gpu;
        if (const QString why = openRow(gpu); !why.isEmpty())
            QSKIP(qPrintable(why));
        QTemporaryDir dir(QDir::currentPath() + "/encoder-lost-XXXXXX");
        QVERIFY(dir.isValid());
        Session session(gpu);
        QVERIFY(session.begin(dir.path()));
        QVERIFY(session.recorder.reusesEncoder());
        session.write(2 * kFps + kFps / 2);
        // The video processor cannot read a texture without this binding.
        D3D11_TEXTURE2D_DESC desc{};
        gpu.pictures.front()->GetDesc(&desc);
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> unreadable;
        QVERIFY(SUCCEEDED(gpu.device->CreateTexture2D(&desc, nullptr, unreadable.GetAddressOf())));
        session.write(1, unreadable.Get());
        QVERIFY(!session.recorder.reusesEncoder());
        session.write(2 * kFps);
        QVERIFY(session.recorder.isActive());
        const SegmentLease saved = session.recorder.snapshotForSave();
        QVERIFY(saved.paths().size() >= 4);
        for (const QString& file : saved.paths()) {
            Decoded video;
            QVERIFY2(decode(file, 0, video) && video.frames > 0 && video.startsWithKeyframe,
                     qPrintable(file));
        }
    }

    // Capture rebuilds start a new recorder: its encoder and device must go.
    // The driver never returns from a call: recording must go on without it,
    // and end() must not wait for it either.
    void aStuckDriverDoesNotStopRecording_data() { addGpuRows(); }
    void aStuckDriverDoesNotStopRecording()
    {
        Gpu gpu;
        if (const QString why = openRow(gpu); !why.isEmpty())
            QSKIP(qPrintable(why));
        QTemporaryDir dir(QDir::currentPath() + "/encoder-stuck-XXXXXX");
        QVERIFY(dir.isValid());
        QStringList files;
        {
            Session session(gpu);
            QVERIFY(session.begin(dir.path()));
            session.write(2 * kFps + 10);
            QVERIFY(session.recorder.reusesEncoder());

            // The encoder and the one that replaces it both hang.
            EncoderThread::setAnswerLimitForTests(1000);
            HwH264Encoder::hangForTests(1000);
            QElapsedTimer stuck;
            stuck.start();
            for (int i = 0; i < 20 && session.recorder.reusesEncoder(); ++i)
                session.write(1);   // a frame reaches the encoder a little later
            QVERIFY2(stuck.elapsed() < 60000, qPrintable(QString::number(stuck.elapsed())));
            QVERIFY(!session.recorder.reusesEncoder());
            QVERIFY(session.recorder.isActive());
            QCOMPARE(logLines(QStringLiteral("giving it up")).size(), 2);

            session.paceMs = 1000 / kFps;   // a new encoder per segment needs its time
            session.write(4 * kFps);
            QVERIFY(session.recorder.isActive());
            const SegmentLease saved = session.recorder.snapshotForSave();
            files = saved.paths();
            QVERIFY(files.size() >= 4);   // two before, at least two after
            for (const QString& file : std::as_const(files)) {
                Decoded video;
                QVERIFY2(decode(file, -1, video), qPrintable(file));
                QVERIFY2(video.startsWithKeyframe && video.ordered, qPrintable(file));
            }
        }
        // The driver returns after all: the thread left behind ends by itself.
        const long before = long(handleCount());
        HwH264Encoder::hangForTests(0);
        QTRY_VERIFY_WITH_TIMEOUT(long(handleCount()) < before, 5000);
    }

    // The usual case: only that one encoder is stuck. A new one takes over, so
    // the rest of a long recording keeps its one encoder and its handles.
    void aNewEncoderReplacesAStuckOne_data() { addGpuRows(); }
    void aNewEncoderReplacesAStuckOne()
    {
        Gpu gpu;
        if (const QString why = openRow(gpu); !why.isEmpty())
            QSKIP(qPrintable(why));
        QTemporaryDir dir(QDir::currentPath() + "/encoder-replace-XXXXXX");
        QVERIFY(dir.isValid());
        const auto release = qScopeGuard([] { HwH264Encoder::hangForTests(0); });
        Session session(gpu);
        QVERIFY(session.begin(dir.path()));
        session.write(2 * kFps + 10);
        EncoderThread::setAnswerLimitForTests(1000);
        HwH264Encoder::hangForTests(1);
        session.write(4 * kFps);
        QCOMPARE(logLines(QStringLiteral("giving it up")).size(), 1);
        QCOMPARE(logLines(QStringLiteral("hardware encoder replaced")).size(), 1);
        QVERIFY(session.recorder.isActive());
        QVERIFY(session.recorder.reusesEncoder());
        const SegmentLease saved = session.recorder.snapshotForSave();
        QVERIFY(saved.paths().size() >= 5);   // two before, at least three after
        int frames = 0;
        for (const QString& file : saved.paths()) {
            Decoded video;
            QVERIFY2(decode(file, -1, video), qPrintable(file));
            QVERIFY2(video.startsWithKeyframe && video.ordered, qPrintable(file));
            frames += video.frames;
        }
        // One clip across the change of encoder, played from end to end.
        const QString clip = dir.filePath(QStringLiteral("clip.mp4"));
        QVERIFY(ReplayExporter::concat(saved.paths(), clip, QStringLiteral("encoder-replaced")));
        Decoded whole;
        QVERIFY(decode(clip, -1, whole));
        QVERIFY(whole.startsWithKeyframe && whole.ordered);
        QCOMPARE(whole.frames, frames);
    }

    // An encoder is also closed while it still works on frames: after a failure,
    // or when a stuck driver comes back late. NVIDIA's then went on with a
    // frame in memory it had already freed, which ended the whole program.
    void closingWithFramesInsideIsSafe_data() { addGpuRows(); }
    void closingWithFramesInsideIsSafe()
    {
        Gpu gpu;
        if (const QString why = openRow(gpu); !why.isEmpty())
            QSKIP(qPrintable(why));
        std::vector<ComPtr<IMFSample>> pictures;
        for (int i = 0; i < 6; ++i) {
            pictures.push_back(nv12Picture(i));
            QVERIFY(pictures.back());
        }
        bool set = false;
        const int asked = qEnvironmentVariableIntValue("GAMEHQ_CLOSE_ROUNDS", &set);
        const int rounds = set ? asked : 12;
        int inside = 0;
        for (int round = 0; round < rounds; ++round) {
            EncoderThread thread;
            QString why;
            QVERIFY2(thread.open({kWidth, kHeight, unsigned(kFps), 8000000}, &why, gpu.device.Get()),
                     qPrintable(why));
            std::vector<IMFSample*> encoded;
            for (int i = 0; i <= round % 6; ++i) {
                pictures[size_t(i)]->SetSampleTime(i * 10000000LL / kFps);
                QVERIFY2(thread.encode(pictures[size_t(i)].Get(), i == 0, encoded),
                         qPrintable(thread.failure()));
            }
            for (IMFSample* sample : encoded)
                sample->Release();
            inside += thread.encoder()->framesInFlight() > 0;
        }
        qInfo().noquote() << QStringLiteral("%1: closed %2 of %3 encoders with frames inside")
                                 .arg(gpu.name).arg(inside).arg(rounds);
        QVERIFY(inside > 0);
        QTest::qSleep(500);   // whatever the driver left behind runs now
    }

    void restartsReleaseTheEncoder_data() { addGpuRows(); }
    void restartsReleaseTheEncoder()
    {
        Gpu gpu;
        if (const QString why = openRow(gpu); !why.isEmpty())
            QSKIP(qPrintable(why));
        QTemporaryDir dir(QDir::currentPath() + "/encoder-restart-XXXXXX");
        QVERIFY(dir.isValid());
        constexpr int kSessions = 12;
        std::vector<long> handles;
        std::vector<double> beginMs;
        for (int i = 0; i < kSessions; ++i) {
            {
                Session session(gpu);
                QElapsedTimer timer;
                timer.start();
                QVERIFY(session.begin(dir.path()));
                beginMs.push_back(double(timer.nsecsElapsed()) / 1e6);
                QVERIFY(session.recorder.reusesEncoder());
                session.write(10);
            }
            handles.push_back(long(handleCount()));
        }
        std::sort(beginMs.begin(), beginMs.end());
        qInfo().noquote() << QStringLiteral("%1: handles %2 after 4 recordings, %3 after %4; "
                                            "begin median %5 ms, worst %6 ms")
            .arg(gpu.name).arg(handles[3]).arg(handles.back()).arg(kSessions)
            .arg(beginMs[beginMs.size() / 2], 0, 'f', 1).arg(beginMs.back(), 0, 'f', 1);
        // AMDh264Encoder itself keeps 3 handles per activation, even when it is
        // only activated and shut down. A device left behind costs hundreds.
        QFETCH(unsigned, vendor);
        const long allowed = (vendor == kAmd ? 8 : 5) * (kSessions - 4);
        // Lowest of a few counts: pool threads come and go between them.
        const long early = *std::min_element(handles.begin() + 1, handles.begin() + 5);
        const long late = *std::min_element(handles.end() - 4, handles.end());
        QVERIFY2(late - early <= allowed, "handles grow across recordings");
    }

    // Numbers for the log, in real time and therefore opt-in.
    void rollTimes_data()
    {
        QTest::addColumn<unsigned>("vendor");
        QTest::addColumn<bool>("reuse");
        QTest::newRow("AMD, one encoder per segment") << kAmd << false;
        QTest::newRow("AMD, reused encoder") << kAmd << true;
        QTest::newRow("NVIDIA, one encoder per segment") << kNvidia << false;
        QTest::newRow("NVIDIA, reused encoder") << kNvidia << true;
    }
    void rollTimes()
    {
        if (!qEnvironmentVariableIsSet("GAMEHQ_ENCODER_TIMING"))
            QSKIP("Records 14 s in real time; set GAMEHQ_ENCODER_TIMING=1");
        QFETCH(bool, reuse);
        Gpu gpu;
        if (const QString why = openRow(gpu); !why.isEmpty())
            QSKIP(qPrintable(why));
        QTemporaryDir dir(QDir::currentPath() + "/encoder-timing-XXXXXX");
        QVERIFY(dir.isValid());
        SegmentRecorder::setEncoderReuseEnabled(reuse);
        Session session(gpu);
        session.paceMs = 1000 / kFps;
        QVERIFY(session.begin(dir.path()));
        QCOMPARE(session.recorder.reusesEncoder(), reuse);
        session.write(14 * kFps);
        qInfo().noquote() << QStringLiteral("TIMING %1 on %2: %3, handles %4 -> %5")
            .arg(reuse ? QStringLiteral("reused encoder") : QStringLiteral("encoder per segment"),
                 gpu.name, rollSummary(session.rollMs))
            .arg(session.handles[4]).arg(session.handles.back());
    }

    // Hours of footage with the app's own 5 s segments and 120 s window, fed as
    // fast as the encoder takes it, with a saved clip every half hour. Opt-in:
    // GAMEHQ_SOAK_HOURS=8 QTEST_FUNCTION_TIMEOUT=21600000 (about two hours),
    // with -maxwarnings 0 to see the numbers to the end.
    void longRecordingStaysFlat_data() { addGpuRows(); }
    void longRecordingStaysFlat()
    {
        const double hours = qEnvironmentVariable("GAMEHQ_SOAK_HOURS").toDouble();
        if (hours <= 0)
            QSKIP("Hours of footage; set GAMEHQ_SOAK_HOURS");
        Gpu gpu;
        if (const QString why = openRow(gpu); !why.isEmpty())
            QSKIP(qPrintable(why));
        QTemporaryDir dir(QDir::currentPath() + "/encoder-soak-XXXXXX");
        QVERIFY(dir.isValid());
        const QString ring = dir.filePath("ring");

        SegmentRecorder recorder;
        QVERIFY(recorder.begin(kWidth, kHeight, kWidth, kHeight, kFps, 8, 5, 120, ring,
                               gpu.device.Get(), gpu.context.Get(), 48000, 2));
        QVERIFY(recorder.reusesEncoder());
        constexpr int kSampleEvery = 10 * 60 * kFps;
        constexpr int kClipEvery = 30 * 60 * kFps;
        const std::vector<float> sound(48000 / kFps * 2, 0.05f);
        const qint64 frames = qint64(hours * 3600 * kFps);
        const int paceUs = qEnvironmentVariable("GAMEHQ_SOAK_FRAME_US", "3000").toInt();
        std::vector<Usage> samples;
        QElapsedTimer clock;
        clock.start();
        int clips = 0;
        int hangs = 0;
        quint64 lostBefore = 0;
        for (qint64 frame = 0; frame < frames; ++frame) {
            const qint64 time = 10000000LL + frame * 10000000LL / kFps;
            recorder.writeFrame(gpu.pictures[size_t(frame % kPictures)].Get(), gpu.device.Get(),
                                gpu.context.Get(), time);
            recorder.writeAudio(sound.data(), 48000 / kFps, time);
            // Never faster to make up for a slow moment: that only drops frames.
            const quint64 lost = recorder.framesDropped();
            QThread::usleep(ulong(lost > lostBefore ? 10 * paceUs : paceUs));
            lostBefore = lost;
            QVERIFY2(recorder.isActive(), qPrintable(QStringLiteral("stopped at frame %1").arg(frame)));
            if ((frame + 1) % kClipEvery == 0) {
                const SegmentLease saved = recorder.snapshotForSave();
                QVERIFY(!saved.isEmpty());
                const QString clip = dir.filePath("clip.mp4");
                QVERIFY(ReplayExporter::concat(saved.paths(), clip, QStringLiteral("soak"),
                                               ReplayExporter::Audio::Required));
                QVERIFY(QFile::remove(clip));
                ++clips;
            }
            if ((frame + 1) % kSampleEvery == 0) {
                Usage now = measure(gpu.device.Get(), ring);
                hangs += int(logLines(QStringLiteral("giving it up")).size());
                now.driverHangs = hangs;
                samples.push_back(now);
                qInfo().noquote() << QStringLiteral(
                    "SOAK %1: %2 min of footage after %3 s, handles %4, private %5 MB, graphics %6 MB, "
                    "%7 files / %8 MB, dropped %9, audio drift %10 ms, CPU %11 s, driver hangs %12%13")
                    .arg(gpu.name).arg((frame + 1) / kFps / 60).arg(clock.elapsed() / 1000)
                    .arg(now.handles).arg(now.privateMb, 0, 'f', 1).arg(now.graphicsMb, 0, 'f', 1)
                    .arg(now.files).arg(now.diskMb, 0, 'f', 0)
                    .arg(recorder.framesDropped()).arg(recorder.audioDriftMs())
                    .arg(now.cpuSeconds, 0, 'f', 0).arg(hangs)
                    .arg(recorder.reusesEncoder() ? QString() : QStringLiteral(", ENCODER GIVEN UP"));
                fflush(nullptr);   // progress of an hour-long run
                QMutexLocker lock(&g_logMutex);
                g_log.clear();   // this test's own growth
            }
        }
        const quint64 dropped = recorder.framesDropped();
        const qint64 drift = recorder.audioDriftMs();
        const bool encoderKept = recorder.reusesEncoder();
        recorder.end();
        QVERIFY2(encoderKept, "the encoder was given up on the way");
        QVERIFY2(samples.size() >= 12, "too short to judge");
        // The first half hour fills the window and saves the first clip.
        Usage before = samples[2];
        Usage after = samples.back();
        // Lowest of an hour: frames waiting for a busy encoder add up to 90 MB
        // for a moment. AMD's encoder itself keeps about 3 KB per segment.
        for (size_t i = 3; i < 8; ++i)
            before.privateMb = std::min(before.privateMb, samples[i].privateMb);
        for (size_t i = samples.size() - 6; i < samples.size(); ++i)
            after.privateMb = std::min(after.privateMb, samples[i].privateMb);
        const double steps = double(samples.size() - 3);
        qInfo().noquote() << QStringLiteral(
            "SOAK %1: %2 h, %3 clips, per 10 min: %4 handles, %5 MB private, %6 MB graphics")
            .arg(gpu.name).arg(hours).arg(clips)
            .arg(double(after.handles - before.handles) / steps, 0, 'f', 2)
            .arg((after.privateMb - before.privateMb) / steps, 0, 'f', 2)
            .arg((after.graphicsMb - before.graphicsMb) / steps, 0, 'f', 2);
        // An encoder the driver never gave back stays, once.
        const int left = after.driverHangs - before.driverHangs;
        QVERIFY2(after.handles - before.handles <= 50 + 400 * left, "handles grow");
        QVERIFY2(after.privateMb - before.privateMb <= 60 + 200 * left, "memory grows");
        QVERIFY2(after.graphicsMb - before.graphicsMb <= 60 + 200 * left, "graphics memory grows");
        // 24 finished segments, the open one, the prepared one, one being deleted.
        QVERIFY2(after.files <= 28, "replay files pile up");
        QVERIFY(qAbs(drift) <= 100);
        QVERIFY2(dropped * 100 <= quint64(frames), "more than 1 % of the frames dropped");
    }
};

QTEST_GUILESS_MAIN(TestEncoderReuse)
#include "tst_encoderreuse.moc"
