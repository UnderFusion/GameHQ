// FramePumpWorker: thread/apartment lifecycle, capture pipeline bring-up and
// teardown, and the per-frame poll. The replay save stages live in
// ReplaySaveCoordinator.cpp; the GUI-thread front-end in FramePumpService.cpp.
#include "capture/FramePumpPipeline.h"
#include "capture/FramePollPolicy.h"

#include "capture/wgc_shims.h"
#include "capture/AudioCapture.h"
#include "capture/AudioSourcePolicy.h"
#include "capture/CaptureBorderState.h"
#include "capture/CaptureUtil.h"
#include "capture/HdrCapabilities.h"
#include "capture/hdr/GpuToneMapper.h"
#include "capture/hdr/HdrToneMapMath.h"
#include "capture/SegmentRecorder.h"
#include "capture/WindowCaptureGeometry.h"
#include "capture/ReplayExportTask.h"
#include "capture/ReplayEncodeLimits.h"
#include "config/Paths.h"
#include "core/GameIdentity.h"

#include <QDebug>
#include <QStorageInfo>
#include <QElapsedTimer>
#include <QImage>
#include <QScopeGuard>
#include <QSize>
#include <QThread>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <memory>

#include <algorithm>
#include <cstring>
#include <cwchar>

#include <mfapi.h>
#include <dwmapi.h>
#include <roapi.h>       // RoInitialize / RoUninitialize / RoGetActivationFactory
#include <winstring.h>   // WindowsCreateString / WindowsDeleteString

// ===========================================================================
//  FramePumpWorker — all WGC/D3D work, runs on a dedicated MTA thread
// ===========================================================================


namespace {

// GraphicsCaptureAccess.RequestAccessAsync(Borderless), resolved once per process.
// Must run on the MTA worker thread. Returns an AppCapabilityAccessStatus value, or
// CaptureBorder::AccessNotRequested when the request could not even be started.
//
// p4-1 measured UserPromptRequired here for this unpackaged build — the OS will not
// hand Borderless access to a process without package identity, and there is nowhere
// to show the consent prompt from a background capture thread. We record that answer
// honestly instead of ignoring it.
int requestBorderlessAccess()
{
    static const int status = []() -> int {
        HSTRING cls = nullptr;
        if (FAILED(WindowsCreateString(kWgcCaptureAccessClass,
                                       UINT32(wcslen(kWgcCaptureAccessClass)), &cls)))
            return CaptureBorder::AccessNotRequested;
        const auto releaseCls = qScopeGuard([&] { WindowsDeleteString(cls); });

        IGraphicsCaptureAccessStatics* statics = nullptr;
        HRESULT hr = RoGetActivationFactory(cls, IID_IGraphicsCaptureAccessStatics,
                                            reinterpret_cast<void**>(&statics));
        if (FAILED(hr) || !statics) {
            qInfo().nospace() << "FramePump: GraphicsCaptureAccess unavailable hr=0x"
                              << Qt::hex << quint32(hr);
            return CaptureBorder::AccessNotRequested;
        }

        IAsyncOperationAppCapabilityAccessStatus* op = nullptr;
        hr = statics->RequestAccessAsync(GraphicsCaptureAccessKind_Borderless, &op);
        statics->Release();
        if (FAILED(hr) || !op) {
            qInfo().nospace() << "FramePump: RequestAccessAsync(Borderless) failed hr=0x"
                              << Qt::hex << quint32(hr);
            return CaptureBorder::AccessNotRequested;
        }
        const auto releaseOp = qScopeGuard([&] { op->Release(); });

        IAsyncInfoShim* info = nullptr;
        if (FAILED(op->QueryInterface(IID_IAsyncInfoShim, reinterpret_cast<void**>(&info))) || !info)
            return CaptureBorder::AccessNotRequested;
        const auto releaseInfo = qScopeGuard([&] { info->Close(); info->Release(); });

        // Bounded wait: this runs once, during pipeline bring-up, and must never
        // wedge the worker if the broker never answers.
        INT32 asyncStatus = WgcAsyncStatus_Started;
        for (int i = 0; i < 100; ++i) {          // <= ~2 s
            if (FAILED(info->get_Status(&asyncStatus)))
                return CaptureBorder::AccessNotRequested;
            if (asyncStatus != WgcAsyncStatus_Started)
                break;
            if (QThread::currentThread()->isInterruptionRequested())
            return CaptureBorder::AccessNotRequested;
        Sleep(20);
        }
        if (asyncStatus != WgcAsyncStatus_Completed)
            return CaptureBorder::AccessNotRequested;

        INT32 result = CaptureBorder::AccessNotRequested;
        if (FAILED(op->GetResults(&result)))
            return CaptureBorder::AccessNotRequested;
        return int(result);
    }();
    return status;
}

} // namespace

FramePumpWorker::FramePumpWorker(QObject* parent)
    : QObject(parent)
    , m_cache(Paths::replayCacheDir())
{
}

FramePumpWorker::~FramePumpWorker()
{
    finishExport();
    teardown();
}

void FramePumpWorker::onThreadStarted()
{
    // WGC dimensions and DWM frame bounds are physical pixels.
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // Fresh worker thread → uninitialised apartment → MTA is available.
    const HRESULT hr = RoInitialize(RO_INIT_MULTITHREADED);
    m_apartmentReady = SUCCEEDED(hr);
    if (!m_apartmentReady)
        qWarning().nospace() << "FramePump: RoInitialize(MTA) failed hr=0x"
                             << Qt::hex << quint32(hr);
    else
        qInfo() << "FramePump: worker thread MTA ready";

    // Recorder/exporter MFStartup/MFShutdown pairs then only move the refcount.
    m_mfHeld = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_FULL));

    // Both timers outlive individual capture pipelines, including while idle.
    // The single-instance lock has been acquired. Every disk ring at startup
    // belongs to an earlier run, including fresh files left by the old build.
    m_cache.sweep(true);
    // The service deletes the worker on the GUI thread after joining it.
    // Stop these worker-owned timers before its event dispatcher goes away.
    auto* sweep = new QTimer(this);
    connect(thread(), &QThread::finished, sweep, &QTimer::stop, Qt::DirectConnection);
    connect(sweep, &QTimer::timeout, this, [this] { m_cache.sweep(m_cache.paused()); });
    sweep->start(60000);
    auto* maintenance = new QTimer(this);
    connect(thread(), &QThread::finished, maintenance, &QTimer::stop, Qt::DirectConnection);
    connect(maintenance, &QTimer::timeout, this, [this] {
        m_cache.reapClosedWindows();
        if (m_cache.paused() || (m_pipe && m_pipe->recordReplay)) {
            if (!checkReplaySpace() && m_pipe && m_pipe->recordReplay) {
                stopPump();
                m_cache.retireParked();
            }
        }
    });
    maintenance->start(2000);
}

bool FramePumpWorker::checkReplaySpace()
{
    return checkReplaySpace([] {
        const auto free = QStorageInfo(Paths::replayCacheDir()).bytesAvailable();
        return free >= 0 ? free : QStorageInfo(Paths::dataDir()).bytesAvailable();
    });
}

bool FramePumpWorker::checkReplaySpace(const std::function<qint64()>& available)
{
    const bool wasPaused = m_cache.paused();
    const bool ready = m_cache.checkSpace(available);
    if (wasPaused != m_cache.paused()) {
        qInfo() << "FramePump: replay paused for low disk space:" << m_cache.paused();
        emit replaySpaceChanged(m_cache.paused());
    }
    return ready;
}

void FramePumpWorker::onThreadFinished()
{
    finishExport();
    teardown();
    m_cache.retireParked();
    if (m_mfHeld) {
        MFShutdown();
        m_mfHeld = false;
    }
    if (m_apartmentReady) {
        RoUninitialize();
        m_apartmentReady = false;
    }
    qInfo() << "FramePump: worker shutdown complete";
}

void FramePumpWorker::shutdownForExit()
{
    stopPump();
    if (!m_exportBusy) {
        thread()->quit();
        return;
    }
    // The exporter owns its snapshot independently. Keep its completion
    // callback alive to publish the result before retiring the thread.
    connect(this, &FramePumpWorker::saveRequestFinished, this, [this] { thread()->quit(); });
}

void FramePumpWorker::finishExport()
{
    ++m_exportGeneration;
    m_exportTask.reset(); // waits without relying on the worker event loop
    m_exportBusy = false;
}

void FramePumpWorker::teardown()
{
    if (m_pipe) {
        delete m_pipe;   // ~Pipeline releases every WinRT/D3D object + the timer
        m_pipe = nullptr;
        m_cache.deactivate();
    }
}

namespace
{
constexpr qint64 kFreshFrameMs = FramePollPolicy::freshMs;

QRect clientCrop(HWND hwnd, const QSize& content)
{
    WINDOWINFO window{};
    window.cbSize = sizeof(window);
    if (!GetWindowInfo(hwnd, &window))
        return {};
    const auto rect = [](const RECT& r) {
        return QRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
    };
    RECT visible{};
    const QRect client = rect(window.rcClient);
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &visible, sizeof(visible)))) {
        const QRect crop = WindowCaptureGeometry::clientCrop(rect(visible), client, content);
        if (!crop.isEmpty())
            return crop;
    }
    return WindowCaptureGeometry::clientCrop(rect(window.rcWindow), client, content);
}

ID3D11Texture2D* copyClientTexture(ID3D11Texture2D* source, ID3D11Texture2D*& target,
                                   const QRect& crop, ID3D11Device* device,
                                   ID3D11DeviceContext* context)
{
    D3D11_TEXTURE2D_DESC desc{};
    source->GetDesc(&desc);
    if (crop.isEmpty() || UINT(crop.right()) >= desc.Width || UINT(crop.bottom()) >= desc.Height)
        return nullptr;
    if (!target) {
        desc.Width = UINT(crop.width());
        desc.Height = UINT(crop.height());
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.SampleDesc.Quality = 0;
        desc.Usage = D3D11_USAGE_DEFAULT;
        // The recorder's D3D11 video processor creates an input view on this
        // texture for the reused hardware encoder (#39). Without render-target
        // binding the driver rejects that view with E_INVALIDARG and every SDR
        // session silently falls back to a new encoder per segment.
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        desc.CPUAccessFlags = desc.MiscFlags = 0;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &target)))
            return nullptr;
    }
    const D3D11_BOX box{ UINT(crop.x()), UINT(crop.y()), 0,
                         UINT(crop.right() + 1), UINT(crop.bottom() + 1), 1 };
    context->CopySubresourceRegion(target, 0, 0, 0, 0, source, 0, &box);
    return target;
}

long long qpcNow100ns()
{
    return CaptureUtil::qpcNow100ns();
}

QImage readBgraTexture(ID3D11Texture2D* texture, ID3D11Device* device,
                       ID3D11DeviceContext* context)
{
    if (!texture || !device || !context)
        return {};

    D3D11_TEXTURE2D_DESC sourceDesc{};
    texture->GetDesc(&sourceDesc);
    if (sourceDesc.Format != DXGI_FORMAT_B8G8R8A8_UNORM
        || sourceDesc.Width == 0 || sourceDesc.Height == 0)
        return {};

    D3D11_TEXTURE2D_DESC stagingDesc = sourceDesc;
    stagingDesc.MipLevels = 1;
    stagingDesc.ArraySize = 1;
    stagingDesc.SampleDesc.Count = 1;
    stagingDesc.SampleDesc.Quality = 0;
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.BindFlags = 0;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    stagingDesc.MiscFlags = 0;

    ID3D11Texture2D* staging = nullptr;
    if (FAILED(device->CreateTexture2D(&stagingDesc, nullptr, &staging)) || !staging)
        return {};

    context->CopyResource(staging, texture);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    const HRESULT mapHr = context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(mapHr)) {
        staging->Release();
        return {};
    }

    QImage image(int(sourceDesc.Width), int(sourceDesc.Height), QImage::Format_ARGB32);
    const size_t rowBytes = size_t(sourceDesc.Width) * 4;
    for (UINT y = 0; !image.isNull() && y < sourceDesc.Height; ++y) {
        std::memcpy(image.scanLine(int(y)),
                    static_cast<const unsigned char*>(mapped.pData)
                        + size_t(y) * mapped.RowPitch,
                    rowBytes);
    }
    context->Unmap(staging, 0);
    staging->Release();
    return image;
}

// #41: request the pointer policy and return what Windows reports back
// (1 drawn, 0 hidden), or -1 when this build has no control over it.
int setSessionCursor(IGraphicsCaptureSession* session, bool enabled)
{
    IGraphicsCaptureSession2* session2 = nullptr;
    if (!session || FAILED(session->QueryInterface(IID_IGraphicsCaptureSession2,
                                                   reinterpret_cast<void**>(&session2)))
        || !session2)
        return -1;
    session2->put_IsCursorCaptureEnabled(enabled ? 1 : 0);
    unsigned char actual = enabled ? 0 : 1;
    const HRESULT read = session2->get_IsCursorCaptureEnabled(&actual);
    session2->Release();
    return SUCCEEDED(read) ? (actual ? 1 : 0) : -1;
}

IDirect3D11CaptureFramePoolStatics2* framePoolStatics(HRESULT* result)
{
    IDirect3D11CaptureFramePoolStatics2* statics = nullptr;
    HSTRING poolClass = nullptr;
    WindowsCreateString(kWgcFramePoolClass, UINT32(wcslen(kWgcFramePoolClass)), &poolClass);
    *result = RoGetActivationFactory(poolClass, IID_IDirect3D11CaptureFramePoolStatics2,
                                     reinterpret_cast<void**>(&statics));
    if (poolClass) WindowsDeleteString(poolClass);
    return SUCCEEDED(*result) ? statics : nullptr;
}

} // namespace

// Every start-stage failure carries the command generation back to the GUI.
bool FramePumpWorker::failStep(const char* step, long hr)
{
    const QString reason = QStringLiteral("%1 failed hr=0x%2")
                               .arg(QLatin1String(step))
                               .arg(quint32(hr), 8, 16, QLatin1Char('0'));
    qWarning() << "FramePump:" << reason;
    reportBufferState(ReplayBufferState::Failed, reason);
    return false;
}

// 1-2. D3D11 device (BGRA support is mandatory for WGC) bridged to a WinRT
//      IDirect3DDevice.
bool FramePumpWorker::createDevices(Pipeline* pipe)
{
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                   D3D11_SDK_VERSION, &pipe->d3dDevice, nullptr,
                                   &pipe->d3dCtx);
    if (FAILED(hr)) return failStep("D3D11CreateDevice", hr);

    // The bridge export lives in d3d11.dll but the mingw import lib may not expose
    // the symbol, so resolve it at runtime (exactly as the proven spike does).
    // Resolved once per process (function-local static) — the previous per-arm
    // LoadLibraryW leaked a module reference on every start.
    static const auto pfnBridge = []() -> PFN_CreateDirect3D11DeviceFromDXGIDevice {
        const HMODULE d3dll = LoadLibraryExW(L"d3d11.dll", nullptr,
                                             LOAD_LIBRARY_SEARCH_SYSTEM32);
        return d3dll ? reinterpret_cast<PFN_CreateDirect3D11DeviceFromDXGIDevice>(
                           GetProcAddress(d3dll, "CreateDirect3D11DeviceFromDXGIDevice"))
                     : nullptr;
    }();
    if (!pfnBridge)
        return failStep("resolve CreateDirect3D11DeviceFromDXGIDevice", E_FAIL);

    IDXGIDevice* dxgiDevice = nullptr;
    hr = pipe->d3dDevice->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDevice));
    if (FAILED(hr)) return failStep("QI IDXGIDevice", hr);

    IInspectable* inspDevice = nullptr;
    hr = pfnBridge(dxgiDevice, &inspDevice);
    dxgiDevice->Release();
    if (FAILED(hr) || !inspDevice) {
        if (inspDevice) inspDevice->Release();
        return failStep("CreateDirect3D11DeviceFromDXGIDevice", hr);
    }

    hr = inspDevice->QueryInterface(IID_IDirect3DDevice, reinterpret_cast<void**>(&pipe->winrtDevice));
    inspDevice->Release();
    if (FAILED(hr)) return failStep("QI IDirect3DDevice", hr);
    return true;
}

// 3. HWND → GraphicsCaptureItem via the interop activation factory.
bool FramePumpWorker::createCaptureItem(Pipeline* pipe, void* hwndPtr, unsigned long pid, int* outW, int* outH)
{
    IGraphicsCaptureItemInterop* interop = nullptr;
    HSTRING itemClass = nullptr;
    WindowsCreateString(kWgcCaptureItemClass, UINT32(wcslen(kWgcCaptureItemClass)), &itemClass);
    HRESULT hr = RoGetActivationFactory(itemClass, IID_IGraphicsCaptureItemInterop,
                                        reinterpret_cast<void**>(&interop));
    if (itemClass) WindowsDeleteString(itemClass);
    if (FAILED(hr) || !interop)
        return failStep("RoGetActivationFactory(interop)", hr);

    // Device initialization and WinRT activation can outlive the original HWND.
    // Check on both sides of item creation, before any capture session starts.
    if (GameDetector::windowMatchesProcess(hwndPtr, pid, pipe->processStarted))
        hr = interop->CreateForWindow(static_cast<HWND>(hwndPtr), IID_IGraphicsCaptureItem,
                                      reinterpret_cast<void**>(&pipe->item));
    else
        hr = E_HANDLE;
    interop->Release();
    if (FAILED(hr) || !pipe->item) return failStep("CreateForWindow", hr);
    if (!GameDetector::windowMatchesProcess(hwndPtr, pid, pipe->processStarted))
        return failStep("capture window owner changed", E_HANDLE);

    WgcSizeInt32 size{ 0, 0 };
    hr = pipe->item->get_Size(&size);
    if (FAILED(hr)) return failStep("item->get_Size", hr);
    qInfo() << "FramePump: capture item size" << size.Width << "x" << size.Height;
    *outW = size.Width;
    *outH = size.Height;
    return true;
}

// 3b. Rolling H.264 buffer (Step 4/5) into the TEMPORARY segment ring in
//     replay-cache/ (sized to ~lengthSeconds, oldest deleted). This is NOT the
//     saved clip — Share-hold snapshots this ring and remuxes it into one file
//     under <capturesRoot>/<Game>/Clips/ (Step 6/8, saveReplayOnWorker).
//
// A failed recorder may still serve screenshots through capture-only WGC,
// but must report Failed for replay instead of claiming that it is recording.
void FramePumpWorker::attachRecorder(Pipeline* pipe, unsigned long pid, int srcW, int srcH,
                                     int encodeWidth, int encodeHeight, int fps, int bitrateMbps,
                                     int segmentSeconds, int lengthSeconds, int audioSource)
{
    const QSize encodeSize = ReplayEncodeLimits::fitInsideEven(QSize(srcW, srcH),
                                                               QSize(encodeWidth, encodeHeight));
    // Below the encoder's minimum frame size the recorder would only fail
    // (#37: a 1280x32 taskbar strip). Screenshots keep the capture-only pipeline.
    if (!ReplayEncodeLimits::encodable(encodeSize)) {
        qInfo().noquote() << QStringLiteral("FramePump: %1x%2 source encodes at %3x%4, below the "
                                            "%5-pixel replay minimum - screenshots only")
                                 .arg(srcW).arg(srcH).arg(encodeSize.width())
                                 .arg(encodeSize.height()).arg(ReplayEncodeLimits::kMinEncodeDimension);
        reportBufferState(ReplayBufferState::Failed, ReplayEncodeLimits::tooSmallFailure());
        pipe->encStartQpc100ns = qpcNow100ns();
        return;
    }
    // Record the configured source: the game's own process tree by default,
    // the default output on request, or nothing. When audio is wanted it is
    // never silently dropped, and game audio never silently becomes desktop
    // audio: a clip without the requested sound looks like a success to the
    // user, so a start that keeps failing fails the replay buffer with a
    // reason the save notification can show.
    const auto source = AudioSourcePolicy::Source(audioSource);
    if (source != AudioSourcePolicy::Source::Off) {
        const bool game = source == AudioSourcePolicy::Source::Game;
        const AudioCapture::Mode mode = game ? AudioCapture::Mode::Game
                                             : AudioCapture::Mode::Desktop;
        const bool supported = !game || AudioCapture::processLoopbackSupported();
        pipe->audioFailure = !game ? ReplayBufferState::audioFailure()
                           : supported ? ReplayBufferState::gameAudioFailure()
                                       : ReplayBufferState::gameAudioUnsupported();
        constexpr int kAudioStartAttempts = 3;
        for (int attempt = 1; supported && attempt <= kAudioStartAttempts && !pipe->audio;
             ++attempt) {
            auto audio = std::make_unique<AudioCapture>();
            if (audio->start(mode, pid)) {
                pipe->audio = audio.release();   // owned by Pipeline from here
                break;
            }
            audio.reset();
            qWarning().noquote() << QStringLiteral("FramePump: %1 start failed (attempt %2/%3)")
                                        .arg(game ? QStringLiteral("game audio")
                                                  : QStringLiteral("desktop audio"))
                                        .arg(attempt).arg(kAudioStartAttempts);
            if (attempt < kAudioStartAttempts) {
                for (int i = 0; i < 10 && !thread()->isInterruptionRequested(); ++i)
                    QThread::msleep(25);
                if (thread()->isInterruptionRequested())
                    break;
            }
        }
        if (!pipe->audio) {
            qWarning().noquote() << QStringLiteral(
                "FramePump: %1 is selected but cannot be captured — replay buffer fails "
                "instead of recording video-only or another source")
                .arg(game ? QStringLiteral("game audio") : QStringLiteral("desktop audio"));
            reportBufferState(ReplayBufferState::Failed, pipe->audioFailure);
            pipe->encStartQpc100ns = qpcNow100ns();
            return;
        }
        pipe->audioBuf.resize(int(pipe->audio->bufferFrames() * pipe->audio->channels()));
        qInfo() << "FramePump: audio attached";
    }
    QString cacheProfile = QStringLiteral("%1-%2x%3-%4fps")
                               // Never restore desktop-audio segments into a
                               // game-audio ring (or the reverse) after a switch.
                               .arg(!pipe->audio ? QStringLiteral("video")
                                    : pipe->audio->mode() == AudioCapture::Mode::Game
                                        ? QStringLiteral("gameaudio")
                                        : QStringLiteral("audio"))
                               .arg(encodeSize.width())
                               .arg(encodeSize.height())
                               .arg(fps);
    if (pipe->audio) {
        cacheProfile += QStringLiteral("-%1hz-%2ch")
                            .arg(pipe->audio->sampleRate())
                            .arg(pipe->audio->channels());
    }
    if (!pipe->replayCacheKey.isEmpty())
        cacheProfile += QLatin1Char('-') + pipe->replayCacheKey;
    const QString cacheDir = Paths::replayCacheDir() + QLatin1Char('/')
                             + GameIdentity::pathComponent(pipe->gameName) + QLatin1Char('/')
                             + cacheProfile;
    // Replay segments must stay inside the replay cache.
    if (!m_cache.safeProfile(cacheDir)) {
        qWarning() << "FramePump: refusing a replay cache folder outside the cache root"
                   << cacheDir << "— capture-only";
        reportBufferState(ReplayBufferState::Failed,
                          ReplayEncodeLimits::recorderStartFailure());
        return;
    }
    const bool sessionOnly = pipe->replayCacheKey.isEmpty();
    const bool resume = m_cache.activate(cacheDir, {sessionOnly ? nullptr : pipe->hwnd,
                                                   pipe->pid, pipe->processStarted});
    const auto history = sessionOnly ? SegmentRecorder::CacheHistory::SessionOnly
        : resume ? SegmentRecorder::CacheHistory::ResumeLiveWindow : SegmentRecorder::CacheHistory::Restore;
    pipe->recorder = new SegmentRecorder();
    if (!pipe->recorder->begin(srcW, srcH, encodeSize.width(), encodeSize.height(),
                               fps, bitrateMbps, segmentSeconds, lengthSeconds, cacheDir,
                               pipe->d3dDevice, pipe->d3dCtx,
                               pipe->audio ? pipe->audio->sampleRate() : 0,
                               pipe->audio ? pipe->audio->channels() : 0, history)) {
        qWarning() << "FramePump: segment recorder failed to start — capture-only";
        delete pipe->recorder;
        pipe->recorder = nullptr;
        reportBufferState(ReplayBufferState::Failed,
                          ReplayEncodeLimits::recorderStartFailure());
    } else if (pipe->audio && !pipe->recorder->hasAudio()) {
        // The AAC encoder refused the audio input; the recorder would carry on
        // video-only, which is exactly the silent clip this must prevent.
        qWarning() << "FramePump: recorder has no audio track although audio is enabled";
        delete pipe->recorder;
        pipe->recorder = nullptr;
        reportBufferState(ReplayBufferState::Failed, pipe->audioFailure);
    }
    pipe->encStartQpc100ns = qpcNow100ns();   // A/V share this epoch
}

// 4-5. Free-threaded frame pool (no DispatcherQueue → pollable from this thread),
//      then the capture session.
//
// t24 experimental HDR gate: format selection ONLY happens here, and only
// when hdrExperimentalEnabled is true (ConfigKeys::InternalCaptureExperimentalHdr,
// hidden/default-on). All three of these must hold before FP16 is even
// attempted: the config flag, HdrCapabilities reporting the target display
// as HDR-active, and the GPU tone-mapper initializing successfully. Any
// failure anywhere in that chain falls straight back to the original
// hardcoded BGRA8 pool below — the SDR path this function has always taken
// is otherwise completely unchanged.
bool FramePumpWorker::createSession(Pipeline* pipe, void* hwndVoid, int srcW, int srcH,
                                    bool hdrExperimentalEnabled,
                                    const CaptureBorder::SessionPolicy& borderPolicy)
{
    HWND hwnd = reinterpret_cast<HWND>(hwndVoid);
    HRESULT hr = S_OK;
    IDirect3D11CaptureFramePoolStatics2* poolStatics2 = framePoolStatics(&hr);
    if (FAILED(hr) || !poolStatics2)
        return failStep("RoGetActivationFactory(FramePoolStatics2)", hr);

    DirectXPixelFormat poolFormat = DirectXPixelFormat_B8G8R8A8UIntNormalized;
    capture::HdrOutputInfo output;
    if (hdrExperimentalEnabled)
        output = capture::HdrCapabilities::forWindow(hwnd);
    const bool displayHdrActive = output.valid && output.hdrActive;
    // Only probe the GPU (a real COM call) when the cheaper checks already
    // passed — shouldAttemptFp16Capture() re-checks all three anyway.
    const bool gpuFp16Supported = displayHdrActive
        && capture::hdr::GpuToneMapper::checkFp16Support(pipe->d3dDevice);

    if (capture::hdr::shouldAttemptFp16Capture(hdrExperimentalEnabled, displayHdrActive,
                                               gpuFp16Supported)) {
        auto mapper = std::make_unique<capture::hdr::GpuToneMapper>();
        const float sdrWhiteNits = output.sdrWhiteLevelNits > 0.0f
            ? output.sdrWhiteLevelNits
            : capture::hdr::kDefaultSdrWhiteLevelNits;
        if (mapper->init(pipe->d3dDevice, pipe->d3dCtx,
                         UINT(pipe->clientSize.width()), UINT(pipe->clientSize.height()),
                         sdrWhiteNits)) {
            pipe->hdrToneMapper = mapper.release();   // owned by Pipeline from here
            pipe->hdrSdrWhiteNits = sdrWhiteNits;
            poolFormat = DirectXPixelFormat_R16G16B16A16Float;
            qInfo().noquote() << QStringLiteral(
                "FramePump: experimental HDR path armed (%1) — capturing FP16, "
                "tone-mapping to BGRA8 before encode (SDR white %2 nits)")
                .arg(output.describe())
                .arg(sdrWhiteNits, 0, 'f', 0);
        } else {
            mapper.reset();
            qWarning() << "FramePump: experimental HDR tone-mapper init failed — "
                          "falling back to BGRA8 SDR capture";
        }
    } else if (hdrExperimentalEnabled && displayHdrActive) {
        qInfo() << "FramePump: GPU lacks FP16 texture/sample support — "
                   "falling back to BGRA8 SDR capture";
    }

    // 4 buffers (was 2): the pump stalls for tens of ms every 5 s while the
    // segment writer finalizes + reopens (encoder MFT re-init). With only 2
    // buffers WGC drops frames during that stall — a periodic hitch in every
    // saved clip. 4 buffers ride it out; the drain loop in poll() catches up.
    const WgcSizeInt32 size{ srcW, srcH };
    hr = poolStatics2->CreateFreeThreaded(pipe->winrtDevice, poolFormat,
                                          4 /*buffers*/, size, &pipe->framePool);

    // FP16 pool creation itself failing (rare: CheckFormatSupport said yes
    // but WGC disagrees) must not abort the whole capture attempt — tear
    // down the tone-mapper and re-arm with the proven BGRA8 SDR path in the
    // SAME call, exactly like every other gate above.
    if ((FAILED(hr) || !pipe->framePool) && pipe->hdrToneMapper) {
        qWarning().nospace() << "FramePump: CreateFreeThreaded(FP16) failed hr=0x"
                             << Qt::hex << quint32(hr) << Qt::dec
                             << " — re-arming with BGRA8 SDR capture";
        delete pipe->hdrToneMapper;
        pipe->hdrToneMapper = nullptr;
        // A failed call may still have written a pool; never overwrite it unreleased.
        if (pipe->framePool) {
            IInspectable* stale = pipe->framePool;
            pipe->framePool = nullptr;
            wgcCloseAndRelease(stale);
        }
        poolFormat = DirectXPixelFormat_B8G8R8A8UIntNormalized;
        hr = poolStatics2->CreateFreeThreaded(pipe->winrtDevice, poolFormat,
                                              4 /*buffers*/, size, &pipe->framePool);
    }
    poolStatics2->Release();
    if (FAILED(hr) || !pipe->framePool)
        return failStep("CreateFreeThreaded", hr);
    pipe->poolW = srcW;
    pipe->poolH = srcH;
    pipe->poolFormat = poolFormat;
    pipe->hdrToneMapActive = (pipe->hdrToneMapper != nullptr);

    hr = pipe->framePool->CreateCaptureSession(pipe->item, &pipe->session);
    if (FAILED(hr) || !pipe->session) return failStep("CreateCaptureSession", hr);

    // Try to suppress the yellow WGC capture border BEFORE StartCapture — that is the
    // documented order, and the only one that can take effect for the very first frame.
    //
    // put_IsBorderRequired(false) returns S_OK and reads back false even when the
    // process holds no Borderless access at all (measured in p4-1: this unpackaged
    // build gets UserPromptRequired), so the HRESULT is NOT evidence. Collect every
    // fact and let CaptureBorder::derive() decide; it is the only thing allowed to
    // conclude Hidden, and it never does so on a pre-22000 build.
    const CaptureBorder::Facts border = borderPolicy.collect([pipe] {
        CaptureBorder::Facts facts;
        facts.osBuild = CaptureUtil::windowsBuildNumber();

        IGraphicsCaptureSession3* session3 = nullptr;
        facts.sessionInterfaceAvailable =
            SUCCEEDED(pipe->session->QueryInterface(IID_IGraphicsCaptureSession3,
                                                    reinterpret_cast<void**>(&session3)))
            && session3 != nullptr;

        if (facts.sessionInterfaceAvailable) {
            facts.accessStatus = requestBorderlessAccess();
            facts.setterSucceeded = SUCCEEDED(session3->put_IsBorderRequired(0));
            unsigned char required = 1;
            facts.readBackSucceeded = SUCCEEDED(session3->get_IsBorderRequired(&required));
            facts.readBackBorderRequired = (required != 0);
            session3->Release();
        }
        return facts;
    });

    pipe->borderState  = CaptureBorder::derive(border);
    pipe->borderDetail = CaptureBorder::describe(border, pipe->borderState);
    qInfo().noquote() << "FramePump: capture border" << pipe->borderDetail;
    emit borderStateChanged(m_pumpGeneration, int(pipe->borderState), pipe->borderDetail);

    // Before StartCapture, so the very first frame already follows it.
    applySessionCursor(pipe);

    hr = pipe->session->StartCapture();
    if (FAILED(hr)) return failStep("StartCapture", hr);
    return true;
}

bool FramePumpWorker::wantedSessionCursor(const Pipeline* pipe) const
{
    return pipe->recordReplay ? m_replayCursor : m_screenshotCursor;
}

// Applies to the live session prospectively: frames already in the replay
// ring keep the pointer state they were recorded with.
void FramePumpWorker::applySessionCursor(Pipeline* pipe)
{
    if (!pipe || !pipe->session)
        return;
    const bool wanted = wantedSessionCursor(pipe);
    const int previous = pipe->sessionCursor;
    pipe->sessionCursor = setSessionCursor(pipe->session, wanted);
    // Frames already queued in the pool, or composed in the next few vsyncs,
    // can carry the old pointer state. 50 ms covers three 60 Hz frames.
    if (pipe->sessionCursor != previous)
        pipe->cursorPolicyQpc100ns = qpcNow100ns() + 50 * 10000;
    if (pipe->sessionCursor < 0) {
        if (!m_cursorUnsupportedLogged)
            qWarning() << "FramePump: this Windows build cannot change mouse pointer capture"
                          " - the pointer is always captured";
        m_cursorUnsupportedLogged = true;
    } else if (pipe->sessionCursor != previous) {
        qInfo().noquote() << QStringLiteral("FramePump: mouse pointer %1 in the %2 session")
            .arg(pipe->sessionCursor ? QStringLiteral("captured") : QStringLiteral("hidden"),
                 pipe->recordReplay ? QStringLiteral("replay") : QStringLiteral("screenshot"));
    }
    if (pipe->sessionCursor >= 0 && (pipe->sessionCursor == 1) != wanted)
        qWarning() << "FramePump: Windows kept the mouse pointer" << (pipe->sessionCursor ? "on" : "off")
                   << "although" << (wanted ? "on" : "off") << "was requested";
}

void FramePumpWorker::setCursorPolicy(bool screenshotCursor, bool replayCursor)
{
    if (m_screenshotCursor == screenshotCursor && m_replayCursor == replayCursor)
        return;
    m_screenshotCursor = screenshotCursor;
    m_replayCursor = replayCursor;
    if (m_pipe)
        applySessionCursor(m_pipe);
}

bool FramePumpWorker::screenshotNeedsStillCapture() const
{
    // No control at all: Windows draws the pointer in every session, so a
    // second one would only cost time and produce the same pixels.
    return m_pipe && m_pipe->sessionCursor >= 0
        && (m_pipe->sessionCursor == 1) != m_screenshotCursor;
}

bool FramePumpWorker::startStillCapture(quint64 requestId, QString* reason)
{
    Pipeline* const pipe = m_pipe;
    auto still = std::make_unique<Pipeline::StillCapture>();
    still->requestId = requestId;
    still->cursor = m_screenshotCursor;
    const auto fail = [reason](const QString& what, HRESULT hr) {
        *reason = QStringLiteral("Could not start the screenshot capture (%1 hr=0x%2)")
                      .arg(what).arg(quint32(hr), 8, 16, QLatin1Char('0'));
        qWarning().noquote() << "Screenshot:" << *reason;
        return false;
    };
    if (pipe->hdrToneMapActive) {
        still->toneMapper = new capture::hdr::GpuToneMapper();
        if (!still->toneMapper->init(pipe->d3dDevice, pipe->d3dCtx, UINT(pipe->clientSize.width()),
                                     UINT(pipe->clientSize.height()), pipe->hdrSdrWhiteNits))
            return fail(QStringLiteral("HDR tone mapping"), E_FAIL);
    }
    HRESULT hr = S_OK;
    IDirect3D11CaptureFramePoolStatics2* statics = framePoolStatics(&hr);
    if (!statics)
        return fail(QStringLiteral("frame pool factory"), hr);
    hr = statics->CreateFreeThreaded(pipe->winrtDevice, pipe->poolFormat, 2,
                                     WgcSizeInt32{ pipe->poolW, pipe->poolH }, &still->framePool);
    statics->Release();
    if (FAILED(hr) || !still->framePool)
        return fail(QStringLiteral("frame pool"), hr);
    hr = still->framePool->CreateCaptureSession(pipe->item, &still->session);
    if (FAILED(hr) || !still->session)
        return fail(QStringLiteral("session"), hr);
    // Without pointer control (pre-2004 builds) Windows draws the pointer in
    // every session, the replay one included, so the one-shot frame matches
    // what the live path would have saved. Only a refused setting fails.
    const int cursorApplied = setSessionCursor(still->session, still->cursor);
    if (cursorApplied >= 0 && cursorApplied != int(still->cursor))
        return fail(QStringLiteral("mouse pointer setting"), E_NOTIMPL);
    if (cursorApplied < 0)
        still->cursor = true;
    // Same border verdict as the replay session; never a new access prompt.
    if (pipe->borderState == CaptureBorder::Hidden) {
        IGraphicsCaptureSession3* session3 = nullptr;
        if (SUCCEEDED(still->session->QueryInterface(IID_IGraphicsCaptureSession3,
                                                     reinterpret_cast<void**>(&session3))) && session3) {
            session3->put_IsBorderRequired(0);
            session3->Release();
        }
    }
    still->startQpc100ns = qpcNow100ns();
    hr = still->session->StartCapture();
    if (FAILED(hr))
        return fail(QStringLiteral("StartCapture"), hr);
    pipe->still = still.release();
    return true;
}

// Runs on the replay poll tick after the replay frames, so it never delays
// or reorders what the recorder receives. Every frame of this fresh session
// was composed after its StartCapture; the newest valid one is saved.
void FramePumpWorker::pollStillCapture()
{
    Pipeline::StillCapture* const still = m_pipe->still;
    IDirect3D11CaptureFrame* latest = nullptr;
    QRect latestCrop;
    for (int index = 0; index < 8; ++index) {
        IDirect3D11CaptureFrame* frame = nullptr;
        const HRESULT hr = still->framePool->TryGetNextFrame(&frame);
        if (FAILED(hr)) {
            if (latest) latest->Release();
            finishStillCapture({}, QStringLiteral("Windows capture stopped delivering frames"));
            return;
        }
        if (!frame)
            break;
        WgcSizeInt32 content{};
        const QSize frameSize = SUCCEEDED(frame->get_ContentSize(&content))
            ? QSize(content.Width, content.Height) : QSize();
        const QRect crop = clientCrop(m_pipe->hwnd, frameSize);
        // A size the replay session would also reject is never saved.
        if (frameSize != QSize(m_pipe->poolW, m_pipe->poolH) || crop.isEmpty()
            || crop.size() != m_pipe->clientSize) {
            frame->Release();
            continue;
        }
        if (latest) latest->Release();
        latest = frame;
        latestCrop = crop;
    }
    if (!latest)
        return;
    QImage image;
    IDirect3DSurface* surface = nullptr;
    if (SUCCEEDED(latest->get_Surface(&surface)) && surface) {
        IDirect3DDxgiInterfaceAccess* access = nullptr;
        if (SUCCEEDED(surface->QueryInterface(IID_IDirect3DDxgiInterfaceAccess,
                                              reinterpret_cast<void**>(&access))) && access) {
            ID3D11Texture2D* tex = nullptr;
            if (SUCCEEDED(access->GetInterface(__uuidof(ID3D11Texture2D),
                                               reinterpret_cast<void**>(&tex))) && tex) {
                ID3D11Texture2D* out = copyClientTexture(tex, still->clientTexture, latestCrop,
                                                         m_pipe->d3dDevice, m_pipe->d3dCtx);
                if (out && still->toneMapper)
                    out = still->toneMapper->apply(out);
                image = readBgraTexture(out, m_pipe->d3dDevice, m_pipe->d3dCtx);
                tex->Release();
            }
            access->Release();
        }
        surface->Release();
    }
    latest->Release();
    finishStillCapture(image, image.isNull() ? QStringLiteral("Could not read pixels from the game window")
                                             : QString());
}

// Frames are back after a pause; the replay rebuild stops this poll timer.
// A one-shot screenshot in flight (the #37 static-window fallback) is served
// by this timer and owns the session, so the service would defer the rebuild
// until the screenshot timed out. Stay paused until it is done: the next
// frame afterwards resumes normally.
void FramePumpWorker::resumeAfterPause()
{
    if (!m_pipe || !m_pipe->paused || m_pipe->still)
        return;
    m_pipe->paused = false;
    emit capturePausedChanged(m_pumpGeneration, false);
    if (m_pipe->recorder) {
        m_pipe->timer->stop();
        emit restartRequested(m_pumpGeneration, QStringLiteral("Game frames resumed"));
    }
}

void FramePumpWorker::finishStillCapture(const QImage& image, const QString& failure)
{
    const quint64 requestId = m_pipe->still->requestId;
    const bool cursor = m_pipe->still->cursor;
    const qint64 ms = (qpcNow100ns() - m_pipe->still->startQpc100ns) / 10000;
    delete m_pipe->still;
    m_pipe->still = nullptr;
    if (!failure.isEmpty()) {
        emit windowScreenshotFailed(m_pumpGeneration, requestId, failure);
        return;
    }
    qInfo().noquote() << QStringLiteral("Screenshot: captured window client %1x%2 from a one-shot "
                                        "session (pointer %3, %4 ms)")
        .arg(image.width()).arg(image.height())
        .arg(cursor ? QStringLiteral("on") : QStringLiteral("off")).arg(ms);
    emit windowScreenshotReady(m_pumpGeneration, requestId, image, m_pipe->gameName,
                               m_pipe->executablePath);
}

void FramePumpWorker::startPump(quint64 generation, qulonglong hwndVal, unsigned long pid, int encodeWidth,
                                int encodeHeight, int fps, int bitrateMbps, int segmentSeconds,
                                int lengthSeconds, const QString& gameName,
                                const QString& executablePath, int audioSource,
                                bool hdrExperimentalEnabled, CaptureBorder::SessionPolicy borderPolicy,
                                quint64 processStarted, bool recordReplay, const QString& replayCacheKey)
{
    if (generation <= m_pumpGeneration || thread()->isInterruptionRequested())
        return;
    stopPump();
    m_pumpGeneration = generation;
    // Not signalled: the GUI already marked this generation Starting.
    setBufferState(ReplayBufferState::Starting);
    if (m_updatePreparing) {
        reportBufferState(ReplayBufferState::Failed,
                          QStringLiteral("Replay capture is paused for an update"));
        return;
    }
    if (!m_apartmentReady) {
        reportBufferState(ReplayBufferState::Failed,
                          QStringLiteral("Capture worker apartment is not initialized"));
        qWarning() << "FramePump: cannot start — worker apartment not initialised";
        return;
    }

    if (recordReplay)
        m_cache.setSpaceReserve(ReplayPerformance::reserve(bitrateMbps, lengthSeconds, segmentSeconds));
    if (recordReplay && !checkReplaySpace()) {
        reportBufferState(ReplayBufferState::Failed, ReplayCache::lowSpaceReason());
        return;
    }
    HWND hwnd = reinterpret_cast<HWND>(static_cast<quintptr>(hwndVal));
    if (!GameDetector::onInputDesktop() || !GameDetector::windowMatchesProcess(hwnd, pid, processStarted)
        || !GameDetector::captureWindowAvailable(hwnd)) {
        failStep("capture window", E_HANDLE);
        return;
    }
    // Every early return below destroys the half-built pipeline; on success
    // ownership moves to m_pipe.
    auto ownedPipe = std::make_unique<Pipeline>();
    Pipeline* const pipe = ownedPipe.get();
    pipe->gameName = gameName;
    pipe->executablePath = executablePath;
    pipe->hwnd = hwnd;
    pipe->pid = pid;
    pipe->processStarted = processStarted;
    pipe->recordReplay = recordReplay;
    pipe->replayCacheKey = replayCacheKey;
    pipe->validationClock.start();

    int srcW = 0, srcH = 0;
    if (!createDevices(pipe) || !createCaptureItem(pipe, hwnd, pid, &srcW, &srcH))
        return;
    pipe->clientSize = clientCrop(hwnd, QSize(srcW, srcH)).size();
    if (pipe->clientSize.isEmpty()) {
        failStep("capture client area", E_INVALIDARG);
        return;
    }
    if (!createSession(pipe, hwnd, srcW, srcH, hdrExperimentalEnabled, borderPolicy))
        return;
    if (recordReplay && GameDetector::windowMatchesProcess(hwnd, pid, processStarted))
        attachRecorder(pipe, pid, pipe->clientSize.width(), pipe->clientSize.height(),
                       encodeWidth, encodeHeight, fps, bitrateMbps, segmentSeconds, lengthSeconds, audioSource);

    // 6. Poll timer on this (worker) thread. PreciseTimer: the default coarse
    // timer has 5% slack, which at 16 ms drifts the poll cadence enough to
    // overflow the frame pool between ticks.
    pipe->timer = new QTimer();   // no parent → affinity = this thread; owned by Pipeline
    pipe->timer->setTimerType(Qt::PreciseTimer);
    pipe->timer->setInterval(16); // ~60 Hz; the pool itself caps at the monitor rate
    connect(pipe->timer, &QTimer::timeout, this, &FramePumpWorker::poll);
    pipe->fpsClock.start();
    pipe->frameClock.start();

    m_pipe = ownedPipe.release();
    m_pipe->timer->start();
    // Readiness is lifecycle bookkeeping, not part of WGC frame arrival or
    // the encoder hot path. Continue checking after Ready to detect re-open failure.
    pipe->readinessTimer = new QTimer();
    pipe->readinessTimer->setInterval(250);
    connect(pipe->readinessTimer, &QTimer::timeout, this, &FramePumpWorker::checkReplayReadiness);
    pipe->readinessTimer->start();
    checkReplayReadiness();
    qInfo() << "FramePump: started (hwnd" << Qt::hex << hwndVal << Qt::dec << ")";

    // createSession() already logged the experimental-HDR decision when the
    // flag was on (armed, or why it fell back). This just covers the plain
    // case: flag off, target happens to be HDR — still BGRA8 SDR, by design.
    if (!pipe->hdrToneMapActive) {
        const capture::HdrOutputInfo output = capture::HdrCapabilities::forWindow(hwnd);
        if (output.valid && output.hdrActive)
            qInfo().noquote() << QStringLiteral(
                "FramePump: capture target is on an HDR display (%1) — capturing BGRA8 SDR, "
                "highlights will clip (internal.capture.experimental_hdr is off or unavailable)"
                ).arg(output.describe());
        else if (output.valid)
            qInfo().noquote() << QStringLiteral("FramePump: capture target display is SDR (%1)")
                                     .arg(output.deviceName);
    }
}

bool FramePumpWorker::setBufferState(ReplayBufferState::State state, const QString& reason)
{
    if (m_bufferState == state)
        return false;
    m_bufferState = state;
    m_audioFailure = state == ReplayBufferState::Failed && ReplayBufferState::isAudioFailure(reason)
        ? reason : QString();
    return true;
}

void FramePumpWorker::reportBufferState(ReplayBufferState::State state, const QString& reason)
{
    if (setBufferState(state, reason))
        emit bufferStateChanged(m_pumpGeneration, state, reason);
}

void FramePumpWorker::checkReplayReadiness()
{
    if (!m_pipe || !m_pipe->recordReplay)
        return;
    if (!m_pipe->recorder || !m_pipe->recorder->isActive()) {
        reportBufferState(ReplayBufferState::Failed, QStringLiteral("Replay recorder is not active"));
    } else if (m_bufferState == ReplayBufferState::Recording
               && m_pipe->recorder->hasClosedMedia()) {
        reportBufferState(ReplayBufferState::Ready);
    } else if (m_bufferState == ReplayBufferState::Ready
               && !m_pipe->recorder->hasClosedMedia()) {
        reportBufferState(ReplayBufferState::Recording);
    }
}

void FramePumpWorker::stopPumpForGeneration(quint64 generation)
{
    if (generation <= m_pumpGeneration)
        return;
    stopPump();
    m_pumpGeneration = generation;
}

void FramePumpWorker::stopPump()
{
    // Not signalled: the GUI requested the stop. A stopped buffer must not
    // keep answering saves with the previous pipeline's audio failure.
    setBufferState(ReplayBufferState::Stopped);
    if (!m_pipe)
        return;
    if (m_screenshotPending) {
        m_screenshotPending = false;
        emit windowScreenshotFailed(m_pumpGeneration, m_screenshotRequestId,
            QStringLiteral("Screenshot cancelled because the capture target changed"));
    }
    if (m_pipe->still) {
        const quint64 requestId = m_pipe->still->requestId;
        delete m_pipe->still;
        m_pipe->still = nullptr;
        emit windowScreenshotFailed(m_pumpGeneration, requestId,
            QStringLiteral("Screenshot cancelled because the capture target changed"));
    }
    teardown();
    qInfo() << "FramePump: stopped";
}

bool FramePumpWorker::pollAudio()
{
    if (!m_pipe->paused && m_pipe->audio && m_pipe->recorder && m_pipe->recorder->hasAudio()) {
        constexpr int kMaxAudioPacketsPerTick = 32;
        int packets = 0;
        for (; packets < kMaxAudioPacketsPerTick && !thread()->isInterruptionRequested(); ++packets) {
            long long t100 = 0;
            const unsigned ch = m_pipe->audio->channels();
            const unsigned maxFrames = ch ? unsigned(m_pipe->audioBuf.size()) / ch : 0;
            const unsigned got = m_pipe->audio->poll(m_pipe->audioBuf.data(), maxFrames, &t100);
            if (got == 0)
                break;
            // Audio timestamps are relative to the AUDIO capture's own start;
            // re-express them on the video clock's QPC epoch so the
            // recorder can keep both streams on one timeline.
            const qint64 rel = m_pipe->audio->startQpc100ns() + t100
                             - m_pipe->encStartQpc100ns;
            m_pipe->recorder->writeAudio(m_pipe->audioBuf.constData(), got, rel);
        }
        if (m_pipe->audio->deviceInvalidated() || m_pipe->audio->failed()) {
            // A Windows HDR/display-mode switch can rebuild the HDMI/DP audio
            // endpoint; other read errors can leave the stream dead. Stop this
            // timer immediately so the error is not logged every 16 ms, drop
            // the now-incomplete A/V segment, and let the GUI-thread service
            // rebuild both WGC and WASAPI. A re-arm that cannot start audio
            // again fails the buffer explicitly (attachRecorder).
            if (m_pipe->timer)
                m_pipe->timer->stop();
            m_pipe->recorder->discardCurrentSegment();
            const bool invalidated = m_pipe->audio->deviceInvalidated();
            // A stream that dies again right after every re-arm would loop
            // forever; past the budget, fail explicitly.
            if (!m_audioRearmBudget.allow(qpcNow100ns() / 10000)) {
                qWarning() << "FramePump: audio capture keeps failing — replay buffer stopped";
                reportBufferState(ReplayBufferState::Failed, m_pipe->audioFailure);
                return false;
            }
            qWarning() << "FramePump: audio capture" << (invalidated ? "endpoint was invalidated"
                                                                     : "stopped delivering")
                       << "— requesting clean re-arm";
            emit restartRequested(m_pumpGeneration, invalidated
                ? QStringLiteral("Windows audio endpoint changed")
                : QStringLiteral("Windows audio capture failed"));
            return false;
        }
        // Nothing playing is not a failure: keep the AAC track continuous with
        // digital silence, leaving packet latency headroom so late real
        // packets are not overtaken.
        constexpr qint64 kAudioLatencyHeadroom100ns = 2000000;   // 200 ms
        if (packets < kMaxAudioPacketsPerTick && !thread()->isInterruptionRequested())
            m_pipe->recorder->padAudioSilence(qpcNow100ns() - m_pipe->encStartQpc100ns
                                              - kAudioLatencyHeadroom100ns);
    } else if (!m_pipe->paused && m_pipe->audio && m_pipe->recorder && m_pipe->recorder->audioLost()) {
        // The encoder dropped the audio track mid-session; never keep recording
        // video-only segments while system audio is enabled.
        if (m_pipe->timer)
            m_pipe->timer->stop();
        m_pipe->recorder->discardCurrentSegment();
        // Same budget as read failures: an encoder that keeps dropping audio
        // must end in the explicit audio failure, not endless re-arms.
        if (!m_audioRearmBudget.allow(qpcNow100ns() / 10000)) {
            qWarning() << "FramePump: audio encoder keeps failing — replay buffer stopped";
            reportBufferState(ReplayBufferState::Failed, m_pipe->audioFailure);
            return false;
        }
        qWarning() << "FramePump: recorder lost its audio track — requesting clean re-arm";
        emit restartRequested(m_pumpGeneration, QStringLiteral("Replay audio encoder failed"));
        return false;
    }
    return true;
}

void FramePumpWorker::poll()
{
    if (!m_pipe || !m_pipe->framePool || thread()->isInterruptionRequested())
        return;

    if (!GameDetector::windowBelongsToProcess(m_pipe->hwnd, m_pipe->pid)
        || (m_pipe->validationClock.elapsed() >= 250
            && (!GameDetector::onInputDesktop()
                || !GameDetector::windowMatchesProcess(m_pipe->hwnd, m_pipe->pid, m_pipe->processStarted)))) {
        m_pipe->paused = true;
        if (m_pipe->timer)
            m_pipe->timer->stop();
        const quint64 generation = m_pumpGeneration;
        QMetaObject::invokeMethod(this, [this, generation] {
            if (generation != m_pumpGeneration)
                return;
            stopPump();
            emit captureTargetLost(generation);
        }, Qt::QueuedConnection);
        return;
    }
    if (m_pipe->validationClock.elapsed() >= 250)
        m_pipe->validationClock.restart();
    if (!GameDetector::captureWindowAvailable(m_pipe->hwnd)) {
        if (!m_screenshotPending && !m_pipe->still && m_pipe->timer->interval() != 100)
            m_pipe->timer->setInterval(100);
        m_pipe->resumeAfterQpc = qpcNow100ns();
        if (!m_pipe->paused) {
            m_pipe->paused = true;
            m_pipe->frameClock.invalidate();
            if (m_pipe->recorder)
                m_pipe->recorder->discardCurrentSegment();
            emit capturePausedChanged(m_pumpGeneration, true);
        }
        return;
    }
    if (m_pipe->timer->interval() != 16)
        m_pipe->timer->setInterval(16);
    if (!m_pipe->paused && m_pipe->frameClock.isValid()
        && m_pipe->frameClock.elapsed() >= kFreshFrameMs) {
        m_pipe->paused = true;
        if (m_pipe->recorder)
            m_pipe->recorder->discardCurrentSegment();
        emit capturePausedChanged(m_pumpGeneration, true);
    }

    // A suspended machine or a removed GPU can leave a pool that succeeds
    // but never supplies another frame. Re-enter through GUI target policy.
    const auto elapsed = m_pipe->fpsClock.elapsed();
    const bool removed = elapsed >= 1000 && m_pipe->d3dDevice
        && FAILED(m_pipe->d3dDevice->GetDeviceRemovedReason());
    if (ReplayPerformance::interrupted(elapsed, removed)) {
        const auto action = ReplayPerformance::deviceRecovery(elapsed, removed, m_captureRearmBudget,
                                                               qpcNow100ns() / 10000);
        m_pipe->timer->stop();
        if (action == ReplayPerformance::Recovery::Rebuild)
            emit restartRequested(m_pumpGeneration, QStringLiteral("Capture device interrupted"));
        else
            reportBufferState(ReplayBufferState::Failed, QStringLiteral("Windows capture stopped delivering frames"));
        return;
    }
    if (!pollAudio())
        return;

    // Two full four-frame pools let capture catch up after a late tick.
    // A continuously refilled pool must still yield to queued control calls.
    constexpr int kMaxFramesPerTick = 8;
    for (int index = 0; index < kMaxFramesPerTick && !thread()->isInterruptionRequested(); ++index) {
        IDirect3D11CaptureFrame* frame = nullptr;
        const HRESULT hr = m_pipe->framePool->TryGetNextFrame(&frame);
        if (FAILED(hr)) {
            // Keeping the 16 ms timer running here logged this every tick.
            // Stop it and rebuild; a pool that keeps failing ends as an
            // explicit failure instead of an endless re-arm loop.
            if (m_pipe->timer)
                m_pipe->timer->stop();
            failStep("TryGetNextFrame", hr);
            if (m_captureRearmBudget.allow(qpcNow100ns() / 10000))
                emit restartRequested(m_pumpGeneration,
                                      QStringLiteral("Windows capture stopped delivering frames"));
            return;
        }
        if (!frame)          // pool drained — nothing more this tick
            break;

        WgcSizeInt32 content{};
        WgcTimeSpan frameTime{};
        if (FAILED(frame->get_ContentSize(&content))
            || FAILED(frame->get_SystemRelativeTime(&frameTime))
            || frameTime.Duration < m_pipe->resumeAfterQpc
            || qpcNow100ns() - frameTime.Duration >= kFreshFrameMs * 10000) {
            frame->Release();
            continue;
        }
        const QSize frameSize(content.Width, content.Height);
        const QRect crop = clientCrop(m_pipe->hwnd, frameSize);
        if (crop.isEmpty() || frameSize != QSize(m_pipe->poolW, m_pipe->poolH)
            || crop.size() != m_pipe->clientSize) {
            frame->Release();
            m_pipe->lastClientCrop = {};
            if (crop.isEmpty())
                continue;
            // A window being dragged changes size every frame; wait for the
            // new size to hold before paying for a re-arm.
            const bool sameSize = frameSize == m_pipe->pendingContentSize
                && crop.size() == m_pipe->pendingClientSize;
            if (!sameSize) {
                m_pipe->pendingContentSize = frameSize;
                m_pipe->pendingClientSize = crop.size();
                m_pipe->pendingContentClock.start();
            } else if (FramePollPolicy::resizeSettled(sameSize, m_pipe->pendingContentClock.elapsed())) {
                if (m_pipe->timer)
                    m_pipe->timer->stop();
                qInfo().noquote() << QStringLiteral(
                    "FramePump: capture content changed from %1x%2 to %3x%4 — re-arming")
                    .arg(m_pipe->poolW).arg(m_pipe->poolH)
                    .arg(content.Width).arg(content.Height);
                emit restartRequested(m_pumpGeneration, QStringLiteral("Game resolution changed"));
                return;
            }
            continue;
        }
        m_pipe->pendingContentSize = {};

        IDirect3DSurface* surface = nullptr;
        if (SUCCEEDED(frame->get_Surface(&surface)) && surface) {
            IDirect3DDxgiInterfaceAccess* access = nullptr;
            if (SUCCEEDED(surface->QueryInterface(IID_IDirect3DDxgiInterfaceAccess,
                                                  reinterpret_cast<void**>(&access))) && access) {
                ID3D11Texture2D* tex = nullptr;
                if (SUCCEEDED(access->GetInterface(__uuidof(ID3D11Texture2D),
                                                   reinterpret_cast<void**>(&tex))) && tex) {
                    D3D11_TEXTURE2D_DESC desc{};
                    tex->GetDesc(&desc);
                    m_pipe->lastW = desc.Width;
                    m_pipe->lastH = desc.Height;
                    m_pipe->lastFmt = int(desc.Format);
                    if (!m_pipe->firstFrameLogged) {
                        qInfo() << "FramePump: first frame" << desc.Width << "x" << desc.Height
                                << "DXGI_FORMAT=" << int(desc.Format);
                        m_pipe->firstFrameLogged = true;
                    }
                    // t24: tone-map FP16 -> BGRA8 before the recorder ever sees the
                    // frame. writeFrame() below is completely unaware this stage
                    // exists — it always receives BGRA8, exactly as before.
                    ID3D11Texture2D* encodeTex = copyClientTexture(tex, m_pipe->clientTexture,
                        crop, m_pipe->d3dDevice, m_pipe->d3dCtx);
                    if (encodeTex && m_pipe->hdrToneMapActive) {
                        encodeTex = m_pipe->hdrToneMapper->apply(encodeTex);
                        if (!encodeTex) {
                            if (!m_pipe->hdrToneMapWarned) {
                                qWarning() << "FramePump: HDR tone-map apply() failed — "
                                              "dropping frames until it recovers (SDR path unaffected)";
                                m_pipe->hdrToneMapWarned = true;
                            }
                        }
                    }
                    // 0.5 Step 4 — feed the live texture to the H.264 segment writer
                    // (throttled to the target fps inside writeFrame).
                    if (encodeTex) {
                        m_pipe->lastClientCrop = crop;
                        m_pipe->lastFrameQpc100ns = frameTime.Duration;
                        m_pipe->frameClock.restart();
                        if (m_screenshotPending
                            && frameTime.Duration >= m_pipe->cursorPolicyQpc100ns)
                            completeScreenshot();
                        if (m_pipe->paused) {
                            resumeAfterPause();
                        } else if (m_pipe->recorder && frameTime.Duration >= m_pipe->encStartQpc100ns) {
                            if (m_bufferState == ReplayBufferState::Starting && m_pipe->recorder->isActive())
                                reportBufferState(ReplayBufferState::Recording);
                            const qint64 t100 = frameTime.Duration - m_pipe->encStartQpc100ns;
                            m_pipe->recorder->writeFrame(encodeTex, m_pipe->d3dDevice,
                                                         m_pipe->d3dCtx, t100);
                        }
                    } else {
                        m_pipe->lastClientCrop = {};
                    }
                    tex->Release();
                }
                access->Release();
            }
            surface->Release();
        }
        frame->Release();
        ++m_pipe->frameCount;
        if (!m_pipe->timer->isActive())
            return;
    }
    if (m_pipe->still)
        pollStillCapture();
    // A static window (an idle browser, the desktop, a paused game) presents
    // no new frame, and none after a pointer-setting change either. A fresh
    // session delivers the current content once, with the current setting (#37).
    const auto decision = FramePollPolicy::screenshot(m_screenshotPending, bool(m_pipe->still),
        m_screenshotPending ? m_screenshotPendingClock.elapsed() : 0, m_pipe->paused,
        m_pipe->frameClock.isValid() ? m_pipe->frameClock.elapsed() : -1,
        m_pipe->lastFrameQpc100ns >= m_pipe->cursorPolicyQpc100ns);
    if (decision == FramePollPolicy::Screenshot::StillSession) {
        m_screenshotPending = false;
        QString reason;
        if (!startStillCapture(m_screenshotRequestId, &reason))
            emit windowScreenshotFailed(m_pumpGeneration, m_screenshotRequestId, reason);
    }
    if (decision == FramePollPolicy::Screenshot::CachedFrame
        && !m_pipe->lastClientCrop.isEmpty()
        && m_pipe->lastClientCrop == clientCrop(m_pipe->hwnd, QSize(m_pipe->poolW, m_pipe->poolH)))
        completeScreenshot();
    if (m_pipe->fpsClock.elapsed() >= 1000) {
        qInfo().noquote() << QStringLiteral("FramePump: %1x%2 DXGI_FORMAT=%3 fps=%4")
                                 .arg(m_pipe->lastW).arg(m_pipe->lastH)
                                 .arg(m_pipe->lastFmt).arg(m_pipe->frameCount);
        if (auto* recorder = m_pipe->recorder; recorder && !m_pipe->paused) {
            const bool impaired = m_pipe->health.observe(m_pipe->frameCount, recorder->framesWritten(),
                                                         recorder->hasAudio(), recorder->audioDriftMs());
            emit metricsReady(m_pumpGeneration, {
                {QStringLiteral("sourceFps"), qRound(m_pipe->frameCount * 1000.0 / m_pipe->fpsClock.elapsed())},
                {QStringLiteral("written"), recorder->framesWritten()},
                {QStringLiteral("dropped"), recorder->framesDropped()},
                {QStringLiteral("audio"), recorder->hasAudio()},
                {QStringLiteral("driftMs"), recorder->audioDriftMs()},
                {QStringLiteral("impaired"), impaired}
            });
        }
        m_pipe->frameCount = 0;
        m_pipe->fpsClock.restart();
    }
}

void FramePumpWorker::captureScreenshotOnWorker(quint64 generation, quint64 requestId)
{
    if (generation != m_pumpGeneration) {
        emit windowScreenshotFailed(generation, requestId,
            QStringLiteral("Screenshot cancelled because the capture target changed"));
        return;
    }
    if (!m_pipe) {
        emit windowScreenshotFailed(m_pumpGeneration, requestId,
            QStringLiteral("No window capture session is available"));
        return;
    }
    if (m_screenshotPending || m_pipe->still) {
        emit windowScreenshotFailed(m_pumpGeneration, requestId, QStringLiteral("A screenshot is already pending"));
        return;
    }
    if (screenshotNeedsStillCapture()) {
        QString reason;
        if (!startStillCapture(requestId, &reason))
            emit windowScreenshotFailed(m_pumpGeneration, requestId, reason);
        return;
    }
    m_screenshotRequestId = requestId;
    m_screenshotPending = true;
    m_screenshotPendingClock.start();
}

void FramePumpWorker::cancelScreenshotOnWorker(quint64 requestId)
{
    if (m_screenshotPending && m_screenshotRequestId == requestId)
        m_screenshotPending = false;
    if (m_pipe && m_pipe->still && m_pipe->still->requestId == requestId) {
        delete m_pipe->still;
        m_pipe->still = nullptr;
    }
}

void FramePumpWorker::completeScreenshot()
{
    m_screenshotPending = false;
    ID3D11Texture2D* texture = m_pipe->hdrToneMapActive
        ? m_pipe->hdrToneMapper->lastOutput() : m_pipe->clientTexture;
    const QImage image = readBgraTexture(texture,
                                         m_pipe->d3dDevice, m_pipe->d3dCtx);
    if (image.isNull()) {
        emit windowScreenshotFailed(m_pumpGeneration, m_screenshotRequestId,
            QStringLiteral("Could not read pixels from the game window"));
        return;
    }
    if (m_pipe->cursorPolicyQpc100ns)
        qInfo().noquote() << QStringLiteral("Screenshot: captured window client %1x%2, frame %3 ms "
                                            "after the pointer setting took effect")
            .arg(image.width()).arg(image.height())
            .arg((m_pipe->lastFrameQpc100ns - m_pipe->cursorPolicyQpc100ns) / 10000);
    else
        qInfo() << "Screenshot: captured window client" << image.size();
    emit windowScreenshotReady(m_pumpGeneration, m_screenshotRequestId, image, m_pipe->gameName,
                            m_pipe->executablePath);
}
