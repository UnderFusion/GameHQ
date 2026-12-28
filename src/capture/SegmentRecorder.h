#pragma once

#include "capture/GpuFrameReader.h"
#include "capture/ReusedEncoderVideo.h"
#include "capture/SegmentLease.h"
#include "capture/SegmentRing.h"
#include "capture/SegmentTimeline.h"
#include "capture/SinkWriterVideo.h"

#include <QElapsedTimer>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QtGlobal>

#include <atomic>
#include <string>
#include <vector>

// Forward declarations (avoid pulling d3d11.h / mfreadwrite.h into the header).
struct ID3D11Texture2D;
struct ID3D11Device;
struct ID3D11DeviceContext;
struct IMFSinkWriter;
struct IMFSample;

// 0.5 Step 4/7 — rolling H.264+AAC / fragmented-MP4 replay segment writer.
//
// One IMFSinkWriter per ~N-second segment (Finalize + new file each roll), with
// TWO streams: video (H.264) and audio (AAC). Both are fed from the MTA worker.
// Video: BGRA (DXGI_FORMAT_B8G8R8A8_UNORM) → RGB32 input → auto Color Converter
// MFT → H.264 encoder. Audio: interleaved float32 PCM → auto AAC encoder.
// Top-down orientation via positive MF_MT_DEFAULT_STRIDE.
//
// This class owns the segment writers and joins the parts: SegmentTimeline
// (when), SegmentRing (which files), GpuFrameReader (frames off the GPU) and
// the two video backends, SinkWriterVideo and ReusedEncoderVideo.
//
// Encoder reuse (#39): when enabled and a hardware H.264 encoder accepts
// NV12, ONE HwH264Encoder lives for the whole recording. The D3D11 video
// processor converts BGRA -> NV12 (limited range, BT.709 above 576 lines,
// like the Color Converter MFT) on the GPU, the encoder output is drained at every segment boundary,
// and each segment's sink writer stores the H.264 samples unchanged. Any
// failure discards the in-flight segment and falls back, logged, to the
// per-segment sink-writer encoder above.
//
// Completing a segment file (Finalize) normally takes milliseconds, but an
// encoder that will not shut down or a busy disk made it take five seconds and
// more, and every frame of that time was missing from the replay. A roll
// therefore hands the finished segment to the helper thread that also prepares
// the next file. Only a save and end() wait for it.
//
// Single-thread affinity: construct, feed, and end ALL on the MTA frame-pump
// worker thread (the one that owns the D3D immediate context). MFStartup/MFShutdown
// are ref-counted internally, so multiple recorders on that thread are safe.
class SegmentRecorder final : private SegmentVideoSink
{
public:
    SegmentRecorder();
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
               CacheHistory history = CacheHistory::Restore,
               const FinalizedRing& known = {});

    // The finalized segments of this ring, for a later recorder of the same
    // window: begin(known) takes them back without opening a file. Read it
    // after end(), which may add the last segment.
    FinalizedRing finalizedRing() const { return m_ring.finalized(); }
    // SessionOnly footage is deleted by end() unless another recorder of the
    // same window takes over.
    void keepRingAfterEnd(bool keep) { m_keepRing = keep; }

    // Freeze the buffer for a save (Step 6): finalize the in-flight segment,
    // lease the newest chronological window covering ~lengthSeconds, and
    // immediately reopen a new segment so recording continues uninterrupted.
    // Empty if inactive or the latest footage was lost. Existing leases survive.
    SegmentLease snapshotForSave();

    // Feed one captured video frame. sampleTime100ns is a monotonic capture
    // timestamp in 100-ns units (e.g. QElapsedTimer::nsecsElapsed()/100).
    void writeFrame(ID3D11Texture2D* tex, ID3D11Device* dev,
                    ID3D11DeviceContext* ctx, qint64 sampleTime100ns);
    // Whether writeFrame() would record a frame of this time. Ask before
    // paying for a copy of a frame the target rate drops anyway.
    bool frameDue(qint64 sampleTime100ns) const;

    // A window that does not change delivers no frames. Record the unchanged
    // picture again so video, audio and segment rolls keep moving together.
    void holdFrame(ID3D11Texture2D* tex, ID3D11Device* dev,
                   ID3D11DeviceContext* ctx, qint64 sampleTime100ns);
    // Call with the old picture before a new one replaces it: when the new
    // frame starts a segment, the closing one must show the old picture up to
    // that moment, or the still stretch comes out short in a saved clip.
    void finishStillPicture(ID3D11Texture2D* tex, ID3D11Device* dev,
                            ID3D11DeviceContext* ctx, qint64 nextTime100ns);
    qint64 frameInterval() const { return m_timeline.frameInterval(); }
    // Time of the newest recorded frame, or -1 before the first.
    qint64 lastFrameTime() const { return m_timeline.lastFrameTime(); }
    // The open segment has no video yet (just started or rolled by a save).
    bool awaitingFirstFrame() const { return m_active && m_timeline.awaitingFirstFrame(); }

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
    void trimRing() { m_ring.trim(); }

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
    bool reusesEncoder() const { return m_reusedVideo.isActive(); }
    // Restored files are not trusted as finalized media until this recording
    // has successfully closed a segment containing video samples.
    bool hasClosedMedia() const;
    bool hasSegmentFailure() const { return m_failedSegmentsInARow != 0; }
    unsigned segmentCount() const { return m_segIndex + (m_writer ? 1 : 0); }
    bool hasAudio() const { return m_audioStream > 0; }
    // Audio was requested but the encoder rejected it, so segments are now
    // video-only. Callers that require audio must treat this as a failure.
    quint64 framesWritten() const { return m_framesWritten; }
    quint64 framesDropped() const { return m_reusedVideo.framesDropped(); }
    qint64 audioDriftMs() const { return m_timeline.audioDriftMs(); }
    bool audioLost() const { return m_audioLost; }

    // Cost of getting frames back from the GPU, for this whole recording.
    using ReadbackTiming = GpuFrameReader::Timing;
    const ReadbackTiming& readbackTiming() const { return m_frames.timing(); }

private:
    friend class TestSegmentRecorder;
    friend class CaptureAcknowledgementTest;
    void fillSilentAudioTail();
    void fillAudioSilence(long long untilPts, bool allowRoll = true);
    void writeAudioAt(const float* samples, unsigned numFrames, bool allowRoll = true);
    // One packet with a sample frame left out (-1) or repeated (1) where that is
    // least audible.
    const float* shiftedByOneFrame(const float* samples, unsigned numFrames, int correction);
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

    // A segment on its way from recording into the ring.
    struct ClosingSegment {
        IMFSinkWriter* writer = nullptr;
        QString     path;
        bool        discard = false;       // drop the file instead of completing it
        bool        writeFailed = false;
        int         videoFrames = 0;
        long long   duration = 0;
        QString     details;               // rest of its log line
        // filled by completeSegment()
        long        result = 0;            // HRESULT of Finalize
        qint64      bytes = 0;
        qint64      completedInMs = 0;
        QStringList expired;               // in: files to delete; out: those deleted
    };

    bool buildWriter(const QString& path, PendingWriter& out, bool wantAudio,
                     bool passthrough) const;
    // buildWriter stages, in call order. All const — they run on the worker OR
    // the prep thread and must not touch mutable recorder state.
    IMFSinkWriter* createSegmentSink(const std::wstring& wpath) const;
    bool addAudioStream(IMFSinkWriter* writer, unsigned long& audioStream) const;
    // Complete the segment that just closed, if any, and build the NEXT one's
    // writer, both on the helper thread.
    void startPrep();
    void joinPrep();                  // wait for the preparation (if running)
    void discardPrep();               // join + release/delete an unused prepared writer
    // Releases a prepared writer that never got a sample and removes its file,
    // whatever m_prepState says. Every path that drops m_prep goes through it.
    void releasePrep();
    bool openSegment();
    void closeSegment();              // returns once the file is complete
    ClosingSegment detachSegment();   // everything but completing the file
    static void completeSegment(ClosingSegment& segment);   // any thread; may block
    void segmentClosed(const ClosingSegment& segment);      // its file is complete or gone
    void collectClosed();             // take over what the helper completed; never waits
    void finishClosing();             // the same, waiting for it
    bool helperNeedsMoreTime() const;
    bool stopAfterTooManyFailures();
    void recordFrame(ID3D11Texture2D* tex, ID3D11Device* dev,
                     ID3D11DeviceContext* ctx, long long gpts);
    void frameArrived(IMFSample* sample, long long gpts, bool nv12);   // from m_frames
    void encoderFailed(const QString& why);
    // SegmentVideoSink: the open segment, for the video backends
    bool takesVideo() const override;
    long long segmentStart() const override { return m_timeline.segmentStart(); }
    void writeVideo(const char* what, IMFSample* sample) override;

    SegmentVideoFormat m_format;
    SegmentTimeline    m_timeline;
    SegmentRing        m_ring;
    GpuFrameReader     m_frames;
    SinkWriterVideo    m_segmentVideo;       // used while m_reusedVideo is not active
    ReusedEncoderVideo m_reusedVideo;
    CacheHistory m_cacheHistory = CacheHistory::Restore;
    bool      m_keepRing = false;

    // audio params (Step 7)
    unsigned  m_audioRate     = 0;
    unsigned  m_audioChannels = 0;
    unsigned  m_audioBitrate  = 192000;       // 192 kbps AAC
    bool      m_audioLost     = false;
    std::vector<float> m_shiftedAudio;

    QString     m_curPath;                   // current in-flight segment file
    bool        m_discardCurrentSegment = false;
    // A failed sample write leaves a hole the segment can never recover from
    // (missing video, or audio that drifts out of sync). The segment is
    // poisoned: the next roll comes at once and discards it, so it never
    // reaches a clip. Write and finalization failures share a retry budget.
    // Only successfully closing new video restores readiness.
    static constexpr int kMaxFailedSegmentsInARow = 3;
    // An encoder whose driver hung is replaced by a new one, but not endlessly:
    // each one left behind may keep a processor core busy until GameHQ closes.
    static constexpr int kMaxEncoderRestarts = 3;
    int         m_encoderRestarts = 0;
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

    // per-segment stats for the diagnostics log
    int m_segVideoFrames = 0;
    int m_segAudioPackets = 0;

    // next-segment writer prepared off-thread (see PendingWriter)
    // 0=idle 1=building 2=ready 3=failed
    std::atomic<int> m_prepState{0};
    PendingWriter    m_prep;
    bool m_lastOpenUsedPrep = false;

    // The segment the helper completes. Between Running and Completed it is the
    // helper's; the capture thread keeps off.
    enum class Closing { None, Waiting, Running, Completed };
    std::atomic<Closing> m_closingState{Closing::None};
    ClosingSegment       m_closing;
    // How much longer than planned a segment may get while the helper is still
    // busy. The audio track of a segment has room for two seconds.
    static constexpr qint64 kMaxRollDelayMs = 1500;
    QElapsedTimer        m_segmentAge;

    quint64 m_framesWritten = 0;
    static std::atomic<bool> s_encoderReuse;

    bool m_active = false;
    bool m_mfOwned = false;                  // this instance holds an MFStartup ref

    // The helper: one thread for the whole recording. A std::thread per segment
    // cost about 1 KB each time, because Qt never frees what it keeps for a
    // foreign thread. Last member, so that it is gone before what it works on.
    QThreadPool m_prepPool;
};
