#pragma once

#include "capture/HwH264Encoder.h"
#include "capture/SegmentLease.h"

#include <QString>
#include <QStringList>
#include <QtGlobal>

#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <vector>

// Forward declarations (avoid pulling d3d11.h / mfreadwrite.h into the header).
struct ID3D11Texture2D;
struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11VideoDevice;
struct ID3D11VideoContext;
struct ID3D11VideoProcessor;
struct ID3D11VideoProcessorEnumerator;
struct ID3D11VideoProcessorOutputView;
struct IMFSinkWriter;
struct IMFSample;
struct IMFMediaType;

// 0.5 Step 4/7 — rolling H.264+AAC / fragmented-MP4 replay segment writer.
//
// One IMFSinkWriter per ~N-second segment (Finalize + new file each roll), with
// TWO streams: video (H.264) and audio (AAC). Both are fed from the MTA worker.
// Video: BGRA (DXGI_FORMAT_B8G8R8A8_UNORM) → RGB32 input → auto Color Converter
// MFT → H.264 encoder. Audio: interleaved float32 PCM → auto AAC encoder.
// Top-down orientation via positive MF_MT_DEFAULT_STRIDE.
//
// Encoder reuse (#39): when enabled and a hardware H.264 encoder accepts
// NV12, ONE HwH264Encoder lives for the whole recording. The D3D11 video
// processor converts BGRA -> NV12 (limited range, BT.709 above 576 lines,
// like the Color Converter MFT) on the GPU, the encoder output is drained at every segment boundary,
// and each segment's sink writer stores the H.264 samples unchanged. Any
// failure discards the in-flight segment and falls back, logged, to the
// per-segment sink-writer encoder above.
//
// Single-thread affinity: construct, feed, and end ALL on the MTA frame-pump
// worker thread (the one that owns the D3D immediate context). MFStartup/MFShutdown
// are ref-counted internally, so multiple recorders on that thread are safe.
class SegmentRecorder
{
public:
    SegmentRecorder() = default;
    ~SegmentRecorder();

    SegmentRecorder(const SegmentRecorder&) = delete;
    SegmentRecorder& operator=(const SegmentRecorder&) = delete;

    enum class CacheHistory { Restore, ResumeLiveWindow, SessionOnly };

    // Encodes captured frames at (encodeWidth,encodeHeight) rounded down to
    // even. fps is the TARGET rate (source frames beyond it are dropped). Opens
    // segment 0.
    // lengthSeconds sizes the on-disk ring: only ~lengthSeconds of segments are
    // kept, oldest deleted as it rolls (Step 5).
    // dev/ctx: the D3D device the source textures live on. When the encode size
    // is smaller than the source, a D3D11 VideoProcessor downscales ON THE GPU
    // before readback — a 4K game encoded at 1080p then reads back ~8 MB/frame
    // instead of ~33 MB and Media Foundation color-converts the small frame,
    // cutting the CPU cost of recording roughly 4x. Falls back to full-size
    // readback if the video processor is unavailable.
    // If audioRateHz > 0 and audioChannels > 0, an AAC audio stream is also
    // added (Step 7 — WASAPI loopback).
    bool begin(int sourceWidth, int sourceHeight, int encodeWidth, int encodeHeight,
               int fps, int bitrateMbps, int segmentSeconds, int lengthSeconds,
               const QString& cacheDir, ID3D11Device* dev, ID3D11DeviceContext* ctx,
               unsigned audioRateHz = 0, unsigned audioChannels = 0,
               CacheHistory history = CacheHistory::Restore);

    // Freeze the buffer for a save (Step 6): finalize the in-flight segment,
    // lease the newest chronological window covering ~lengthSeconds, and
    // immediately reopen a new segment so recording continues uninterrupted.
    // Empty if inactive or the latest footage was lost. Existing leases survive.
    SegmentLease snapshotForSave();

    // Feed one captured video frame. sampleTime100ns is a monotonic capture
    // timestamp in 100-ns units (e.g. QElapsedTimer::nsecsElapsed()/100).
    void writeFrame(ID3D11Texture2D* tex, ID3D11Device* dev,
                    ID3D11DeviceContext* ctx, qint64 sampleTime100ns);

    // Feed one audio buffer. samples is interleaved float32 PCM, numFrames is
    // the count of audio frames (not samples). audioTime100ns MUST be on the
    // SAME clock/epoch as writeFrame's sampleTime100ns — audio shares the
    // video origin so the streams stay in sync. Samples that predate the
    // first video frame are dropped.
    void writeAudio(const float* samples, unsigned numFrames, qint64 audioTime100ns);

    // Loopback delivers no packets while nothing plays. Extend the audio
    // track with digital silence up to audioTime100ns (same clock as
    // writeAudio) so a quiet stretch still yields a continuous AAC track.
    void padAudioSilence(qint64 audioTime100ns);

    // Opportunistic cleanup after export; never releases another task's lease.
    void trimRing();

    // Roll to a fresh segment if the current one has reached its duration.
    void rollIfDue();

    // Finalize the in-flight segment and release everything.
    void end();

    // Mark the in-flight file as unusable after a device/capture discontinuity.
    // end() will release it without Finalize and remove it from disk.
    void discardCurrentSegment() { m_discardCurrentSegment = true; }

    bool isActive() const { return m_active; }
    // Process-wide switch read by begin(); the capture service copies it from
    // config before each recording. Default on.
    static void setEncoderReuseEnabled(bool enabled);
    static bool encoderReuseEnabled();
    // True while this recorder feeds one reused hardware encoder.
    bool reusesEncoder() const { return m_reuse; }
    // Restored files are not trusted as finalized media until this recording
    // has successfully closed a segment containing video samples.
    bool hasClosedMedia() const;
    bool hasSegmentFailure() const { return m_failedSegmentsInARow != 0; }
    unsigned segmentCount() const { return m_segIndex + (m_writer ? 1 : 0); }
    bool hasAudio() const { return m_audioStream > 0; }
    // Audio was requested but the encoder rejected it, so segments are now
    // video-only. Callers that require audio must treat this as a failure.
    quint64 framesWritten() const { return m_framesWritten; }
    quint64 framesDropped() const { return m_framesDropped; }
    qint64 audioDriftMs() const
    {
        return m_audioClockPts < 0 ? 0 : (m_audioClockPts - m_lastGlobalPts) / 10000;
    }
    bool audioLost() const { return m_audioLost; }

private:
    friend class TestSegmentRecorder;
    friend class CaptureAcknowledgementTest;
    // Forward audio gaps longer than this are real silence and get zero-filled.
    static constexpr long long kAudioGapFill100ns = 1000000;   // 100 ms
    // Past this a gap is not silence to fill but a stall (sleep, a frozen
    // capture, a suspended process): the audio clock re-anchors instead, or
    // waking from hours of sleep would encode hours of zeros in one call.
    static constexpr long long kAudioMaxGapFill100ns = 20000000;   // 2 s
    void fillSilentAudioTail();
    void fillAudioSilence(long long untilPts, bool allowRoll = true);
    void writeAudioAt(const float* samples, unsigned numFrames, bool allowRoll = true);
    void restoreRing();
    // A fully-built sink writer for one segment (streams added, BeginWriting
    // done). Built either synchronously (first segment, fallback) or by the
    // prep thread below so a segment roll doesn't stall the capture pump for
    // the ~300 ms the H.264/AAC encoder init costs — that stall was dropping
    // both frames and audio at every 5 s boundary of saved clips.
    struct PendingWriter {
        IMFSinkWriter* writer = nullptr;
        unsigned long  videoStream = 0;
        unsigned long  audioStream = 0;   // 0 = no audio stream
        QString        path;
        bool           passthrough = false;   // video stream takes encoded H.264
    };

    bool buildWriter(const QString& path, PendingWriter& out, bool wantAudio,
                     bool passthrough) const;
    // buildWriter stages, in call order. All const — they run on the worker OR
    // the prep thread and must not touch mutable recorder state.
    IMFSinkWriter* createSegmentSink(const std::wstring& wpath) const;
    bool addVideoStream(IMFSinkWriter* writer, unsigned long& videoStream) const;
    bool addPassthroughVideoStream(IMFSinkWriter* writer, unsigned long& videoStream) const;
    bool addAudioStream(IMFSinkWriter* writer, unsigned long& audioStream) const;
    void startPrep();                 // kick off building the NEXT segment's writer
    void joinPrep();                  // wait for the prep thread (if running)
    void discardPrep();               // join + release/delete an unused prepared writer
    // Releases a prepared writer that never got a sample and removes its file,
    // whatever m_prepState says. Every path that drops m_prep goes through it.
    void releasePrep();
    bool openSegment();
    void closeSegment();
    bool ensureStaging(ID3D11Device* dev, unsigned w, unsigned h, int dxgiFmt);
    bool initGpuScaler(ID3D11Device* dev, ID3D11DeviceContext* ctx, bool nv12 = false);
    bool startEncoderReuse(ID3D11Device* dev, ID3D11DeviceContext* ctx, QString* why);
    void stopEncoderReuse(const QString& why);
    void writeEncodedFrame(ID3D11Texture2D* tex, ID3D11Device* dev,
                           ID3D11DeviceContext* ctx, long long gpts);
    void writeEncoderOutput(std::vector<IMFSample*>& samples);
    void writeHeldVideo(long long nextSegPts);
    void releaseHeldVideo();
    void drainEncoderIntoSegment(bool keep);
    bool scaleFrame(ID3D11Texture2D* tex);   // Blt source -> m_scaled (GPU)
    void releaseGpuScaler();

    // encoder params
    unsigned  m_srcW = 0, m_srcH = 0;        // even input dims
    unsigned  m_w = 0, m_h = 0;              // even encode dims
    unsigned  m_inW = 0, m_inH = 0;          // MF input dims (= m_w/m_h when GPU-scaled)
    int       m_fps = 30;
    unsigned  m_bitrate = 12000000;
    long long m_segTicks = 50000000;         // segmentSeconds * 1e7
    long long m_frameInterval = 333333;      // 1e7 / fps
    QString   m_cacheDir;
    CacheHistory m_cacheHistory = CacheHistory::Restore;

    // audio params (Step 7)
    unsigned  m_audioRate     = 0;
    unsigned  m_audioChannels = 0;
    unsigned  m_audioBitrate  = 192000;       // 192 kbps AAC
    bool      m_audioLost     = false;

    // on-disk ring (Step 5): finalized segment file paths, oldest first
    QStringList m_segments;
    QHash<QString, qint64> m_finalizedSizes;
    QString     m_curPath;                   // current in-flight segment file
    int         m_keepSegments = 12;         // ceil(lengthSeconds / segmentSeconds)
    // Vets a segment found on disk before restoreRing() admits it; null means
    // ReplayExporter::hasReadableVideoStarted (the recorder already holds the
    // MF ref). Tests with placeholder files swap it.
    bool (*m_segmentProbe)(const QString&) = nullptr;
    bool        m_discardCurrentSegment = false;
    QString     m_lastClosedMediaPath;
    // A failed sample write leaves a hole the segment can never recover from
    // (missing video, or audio that drifts out of sync). The segment is
    // poisoned: the next roll comes at once and discards it, so it never
    // reaches a clip. Write and finalization failures share a retry budget.
    // Only successfully closing new video restores readiness.
    static constexpr int kMaxFailedSegmentsInARow = 3;
    bool        m_segmentWriteFailed = false;
    int         m_failedSegmentsInARow = 0;
    int         m_injectWriteFailures = 0;   // tests: fail the next N writes
    long        writeSample(unsigned long stream, IMFSample* sample);
    void        noteWriteFailure(const char* what);

    // current segment
    IMFSinkWriter* m_writer = nullptr;
    unsigned long  m_videoStream = 0;        // SinkWriter stream indices
    unsigned long  m_audioStream = 0;
    unsigned       m_segIndex = 0;

    // timing (100-ns ticks; global = since first frame)
    long long m_originTime    = -1;
    long long m_segStartPts   = 0;
    long long m_lastSegPts    = -1;
    long long m_nextDuePts    = 0;           // schedule-anchored fps throttle
    long long m_lastGlobalPts = 0;
    bool      m_rebaseOnNextFrame = false;   // first frame after reopen = exact t=0

    // audio timing: continuous SAMPLE-COUNT clock (100-ns ticks on the video
    // timeline). Anchored on the first packet, advanced by numFrames/rate per
    // packet, re-anchored only on large wall-clock drift. Never derived from
    // poll timestamps — those bunch up after a stall and used to get dropped.
    long long m_audioClockPts = -1;

    // per-segment stats for the diagnostics log
    int m_segVideoFrames = 0;
    int m_segAudioPackets = 0;

    // next-segment writer prepared off-thread (see PendingWriter)
    // 0=idle 1=building 2=ready 3=failed
    std::atomic<int> m_prepState{0};
    std::thread      m_prepThread;
    PendingWriter    m_prep;
    bool m_lastOpenUsedPrep = false;

    // reusable readback staging texture
    ID3D11Texture2D* m_staging = nullptr;
    unsigned m_stgW = 0, m_stgH = 0;
    int      m_stgFmt = 0;

    // GPU downscaler (D3D11 VideoProcessor); all null when m_scaleOnGpu false
    bool m_scaleOnGpu = false;
    ID3D11DeviceContext*              m_ctx      = nullptr;   // borrowed (pipeline owns)
    ID3D11VideoDevice*                m_vdev     = nullptr;
    ID3D11VideoContext*               m_vctx     = nullptr;
    ID3D11VideoProcessorEnumerator*   m_vpEnum   = nullptr;
    ID3D11VideoProcessor*             m_vp       = nullptr;
    ID3D11Texture2D*                  m_scaled   = nullptr;   // encode-size BGRA RT
    ID3D11VideoProcessorOutputView*   m_vpOut    = nullptr;
    bool m_scaleFailLogged = false;

    // encoder reuse (#39)
    bool m_reuse = false;
    bool m_forceKeyframe = false;            // next encoded frame starts a segment
    std::unique_ptr<HwH264Encoder> m_encoder;
    IMFMediaType* m_passthroughType = nullptr;   // immutable copy; read by the prep thread
    // Reused encoder: the newest encoded sample waits until the next one
    // arrives, so its duration covers the real gap before that frame.
    IMFSample*    m_heldVideo = nullptr;
    long long     m_heldVideoPts = 0;
    ID3D11Device* m_dev = nullptr;           // borrowed (pipeline owns)
    quint64 m_framesWritten = 0;
    quint64 m_framesDropped = 0;
    unsigned m_segDroppedFrames = 0;
    unsigned m_segInFlightPeak = 0;          // reused encoder: buffering peak, frames
    static std::atomic<bool> s_encoderReuse;

    bool m_active = false;
    bool m_mfOwned = false;                  // this instance holds an MFStartup ref
};
