#pragma once

// Private to the FramePumpWorker translation units (FramePumpPipeline.cpp,
// ReplaySaveCoordinator.cpp). Not part of the FramePumpService API.

#include "capture/FramePumpService.h"

#include "capture/wgc_shims.h"
#include "capture/AudioCapture.h"
#include "capture/CaptureBorderState.h"
#include "capture/CaptureSessionState.h"
#include "capture/ScreenshotRequest.h"
#include "capture/SegmentRecorder.h"
#include "capture/ReplayPerformance.h"
#include "capture/hdr/GpuToneMapper.h"

#include <QElapsedTimer>
#include <QRect>
#include <QSize>
#include <QString>
#include <QTimer>
#include <QVector>

// Holds every WinRT/D3D pointer plus the poll timer and fps counters for one
// active capture. Destroying it releases everything in reverse-construction
// order (see docs/replay-buffer.md).
struct FramePumpWorker::Pipeline
{
    ID3D11Device*                 d3dDevice   = nullptr;
    ID3D11DeviceContext*          d3dCtx      = nullptr;
    IDirect3DDevice*              winrtDevice = nullptr;
    IGraphicsCaptureItem*         item        = nullptr;
    IDirect3D11CaptureFramePool*  framePool   = nullptr;
    IGraphicsCaptureSession*      session     = nullptr;
    QTimer*                       readinessTimer = nullptr;
    QTimer*                       timer       = nullptr;
    SegmentRecorder*              recorder    = nullptr;   // 0.5 Step 4 H.264 segment writer
    AudioCapture*                 audio       = nullptr;    // 0.5 Step 7 WASAPI loopback
    QString                       audioFailure;             // reason matching the requested source
    // #aud6: the output the user moved to while a picture was in flight. The
    // rebuild waits for the one-shot and poll() replays it for this device.
    QString                       deferredAudioDevice;
    QVector<float>                audioBuf;
    QString                       gameName;                // for the saved-clip Clips/ path
    QString                       executablePath;          // for sidebar game icon metadata
    HWND                          hwnd        = nullptr;
    unsigned long                 pid         = 0;
    quint64                       processStarted = 0;
    QSize                         clientSize;
    QRect                         lastClientCrop;
    ID3D11Texture2D*              clientTexture = nullptr;
    // Newest frame Windows delivered, not copied yet. Only a frame that will be
    // recorded, or one a screenshot waits for, is worth its copy; the rest is
    // replaced here by the next one. Takes one of the pool's buffers.
    IDirect3D11CaptureFrame*      latestFrame = nullptr;
    QRect                         latestCrop;
    bool                          hasPicture = false;   // clientTexture (tone-mapped: hdrToneMapper) is valid
    quint64                       framesCopied = 0;
    QElapsedTimer                 validationClock;
    QElapsedTimer                 frameClock;
    qint64                        resumeAfterQpc = 0;       // last moment the window was unavailable
    CaptureSession::State         state = CaptureSession::State::Live;
    bool                          recordReplay = false;
    QString                       replayCacheKey;
    QString                       cacheDir;
    int                           recordFps = 0;

    // What actually happened to the Windows capture border for this session (p4-2).
    // Never assumed — derived from the OS build, the access request and the read-back.
    CaptureBorder::State          borderState  = CaptureBorder::Unknown;
    QString                       borderDetail;

    // t24 experimental HDR tone-map stage (isolated, hidden flag, see
    // ConfigKeys::InternalCaptureExperimentalHdr). hdrToneMapActive is only
    // ever true when the frame pool itself was created FP16 AND the mapper
    // initialized — the SDR path (BGRA8 pool, no mapper) is completely
    // untouched otherwise.
    capture::hdr::GpuToneMapper*  hdrToneMapper     = nullptr;
    bool                          hdrToneMapActive  = false;
    bool                          hdrToneMapWarned  = false;  // log a failed apply() once, not per-frame

    ReplayPerformance::Health health;
    // Bounded per-session stage timings for the local replay diagnostics.
    ReplayPerformance::SessionTimings timings;
    QElapsedTimer fpsClock;
    QElapsedTimer pollClock;          // gap between poll ticks, reset on state change
    long long encStartQpc100ns = 0;   // shared QPC epoch for WGC and WASAPI
    int  frameCount = 0;
    UINT lastW = 0, lastH = 0;
    int  lastFmt = 0;
    bool firstFrameLogged = false;
    // The pool is created for the window's size at arm time. A game that
    // changes resolution keeps delivering frames at the old pool size, so a
    // content size that differs (and has settled) re-arms the pipeline.
    INT32 poolW = 0, poolH = 0;
    FramePollPolicy::PendingResize pendingResize;
    DirectXPixelFormat poolFormat = DirectXPixelFormat_B8G8R8A8UIntNormalized;
    float hdrSdrWhiteNits = 0.0f;

    // #41 pointer policy actually in force on `session`: 1 or 0 when Windows
    // read it back, -1 when the OS offers no control (it then always draws it).
    int sessionCursor = -1;
    // Frames composed before this QPC time (100 ns) may still show the
    // previous pointer setting; a screenshot never uses them.
    long long cursorPolicyQpc100ns = 0;
    long long lastFrameQpc100ns = 0;   // capture time of the frame in clientTexture

    // One screenshot whose pointer policy differs from the replay session's.
    // A separate session on the same item and device, without an encoder; it
    // exists only until its first fresh frame, a cancel or the pipeline ends.
    // The replay session's own pointer setting is never touched for it.
    struct StillCapture
    {
        IDirect3D11CaptureFramePool*  framePool = nullptr;
        IGraphicsCaptureSession*      session   = nullptr;
        ID3D11Texture2D*              clientTexture = nullptr;
        capture::hdr::GpuToneMapper*  toneMapper = nullptr;
        long long                     startQpc100ns = 0;
        bool                          cursor = false;

        ~StillCapture()
        {
            if (toneMapper) { delete toneMapper; toneMapper = nullptr; }
            if (clientTexture) { clientTexture->Release(); clientTexture = nullptr; }
            if (session)   { IInspectable* s = session;   session = nullptr;   wgcCloseAndRelease(s); }
            if (framePool) { IInspectable* p = framePool; framePool = nullptr; wgcCloseAndRelease(p); }
        }
    };
    StillCapture*                 still = nullptr;
    // The one screenshot request in flight: pending on the live session or
    // running its one-shot still session. Single owner of the pending state
    // and of the one completion edge (#aud6, see ScreenshotRequest.h).
    ScreenshotRequest             screenshot;

    void dropLatestFrame()
    {
        if (latestFrame) { latestFrame->Release(); latestFrame = nullptr; }
    }
    // The last copied picture as the recorder takes it, or null.
    ID3D11Texture2D* picture() const
    {
        return !hasPicture ? nullptr : hdrToneMapActive ? hdrToneMapper->lastOutput() : clientTexture;
    }

    ~Pipeline()
    {
        // Borrows item, devices and context: always released first.
        if (still) { delete still; still = nullptr; }
        if (readinessTimer) { readinessTimer->stop(); delete readinessTimer; }
        if (timer) { timer->stop(); delete timer; timer = nullptr; }
        // Finalize + release the recorder BEFORE the D3D device/context it borrows
        // (its staging texture was created from d3dDevice).
        if (recorder) { recorder->end(); delete recorder; recorder = nullptr; }
        if (audio) { audio->stop(); delete audio; audio = nullptr; }
        // Also before d3dDevice/d3dCtx — GpuToneMapper's shaders/textures were
        // created from them.
        if (hdrToneMapper) { delete hdrToneMapper; hdrToneMapper = nullptr; }
        if (clientTexture) clientTexture->Release();
        dropLatestFrame();
        // Close (WinRT dispose) the session first - that stops capture - then
        // the pool, which frees its buffers and its hold on winrtDevice.
        // Release() alone left every switched-away pool alive (#39).
        if (session)   { IInspectable* s = session;   session = nullptr;   wgcCloseAndRelease(s); }
        if (framePool) { IInspectable* p = framePool; framePool = nullptr; wgcCloseAndRelease(p); }
        if (item)        { item->Release();         item = nullptr; }
        if (winrtDevice) { winrtDevice->Release();  winrtDevice = nullptr; }
        if (d3dCtx)      { d3dCtx->Release();        d3dCtx = nullptr; }
        if (d3dDevice)   { d3dDevice->Release();     d3dDevice = nullptr; }
    }
};
