#include "capture/SegmentRecorder.h"
#include "capture/CaptureUtil.h"
#include "core/ThreadName.h"

#include <windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <codecapi.h>

#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>
#include <vector>
#include <string>

namespace {

// --- MFStartup ref-count (worker-thread-local; single thread, no atomics needed).
int g_mfRefs = 0;
bool mfAddRef()
{
    if (g_mfRefs == 0) {
        const HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
        if (FAILED(hr)) {
            qWarning().nospace() << "SegmentRecorder: MFStartup failed hr=0x"
                                 << Qt::hex << quint32(hr);
            return false;
        }
    }
    ++g_mfRefs;
    return true;
}
void mfRelease()
{
    if (g_mfRefs > 0 && --g_mfRefs == 0)
        MFShutdown();
}

inline bool ok(const char* what, HRESULT hr)
{
    return CaptureUtil::ok("SegmentRecorder", what, hr);
}

QString uniqueSegmentPath(const QString& cacheDir)
{
    // Include milliseconds because snapshotForSave() closes one segment and
    // opens the next immediately; second-resolution names can collide and
    // overwrite the segment the exporter is about to read.
    return CaptureUtil::uniqueTimestampedPath(
        cacheDir, QStringLiteral("yyyy-MM-dd_HH-mm-ss-zzz"), QStringLiteral("_clip.mp4"));
}

} // namespace

std::atomic<bool> SegmentRecorder::s_encoderReuse{true};

void SegmentRecorder::setEncoderReuseEnabled(bool enabled)
{
    s_encoderReuse.store(enabled, std::memory_order_relaxed);
}

bool SegmentRecorder::encoderReuseEnabled()
{
    return s_encoderReuse.load(std::memory_order_relaxed);
}

SegmentRecorder::SegmentRecorder()
{
    m_prepPool.setMaxThreadCount(1);
    m_prepPool.setExpiryTimeout(-1);   // kept until end()
    // Not the raised priority of the capture worker that starts it.
    m_prepPool.setThreadPriority(QThread::NormalPriority);
}

SegmentRecorder::~SegmentRecorder()
{
    end();
}

bool SegmentRecorder::begin(int sourceWidth, int sourceHeight, int encodeWidth, int encodeHeight,
                            int fps, int bitrateMbps, int segmentSeconds, int lengthSeconds,
                            const QString& cacheDir, ID3D11Device* dev, ID3D11DeviceContext* ctx,
                            unsigned audioRateHz, unsigned audioChannels, CacheHistory history,
                            const FinalizedRing& known)
{
    if (m_active)
        return true;
    if (sourceWidth < 2 || sourceHeight < 2 || encodeWidth < 2 || encodeHeight < 2) {
        qWarning() << "SegmentRecorder: refusing to start, bad size"
                   << sourceWidth << sourceHeight << "->" << encodeWidth << encodeHeight;
        return false;
    }

    m_format.srcW    = unsigned(sourceWidth)  & ~1u;
    m_format.srcH    = unsigned(sourceHeight) & ~1u;
    m_format.w       = unsigned(encodeWidth)  & ~1u;      // H.264 wants even dimensions
    m_format.h       = unsigned(encodeHeight) & ~1u;
    m_format.fps     = fps > 0 ? fps : 30;
    m_format.bitrate = unsigned((bitrateMbps > 0 ? bitrateMbps : 12)) * 1000000u;
    m_format.frameInterval = 10000000LL / m_format.fps;
    m_frames.attach(dev, ctx, [this](IMFSample* sample, long long gpts, bool nv12) {
        frameArrived(sample, gpts, nv12);
    });

    // MF first: encoder enumeration and restoreRing() both need it, and
    // holding one ref across the whole sweep replaces a MFStartup/MFShutdown
    // pair per probed segment (issue #39).
    if (!mfAddRef())
        return false;
    m_mfOwned = true;

    // Encoder reuse (#39) needs the GPU BGRA -> NV12 conversion and a
    // hardware encoder; otherwise each segment builds its own encoder.
    if (s_encoderReuse.load(std::memory_order_relaxed)) {
        QString why;
        if (!m_frames.hasDevice())
            why = QStringLiteral("no D3D device");
        if (!m_frames.hasDevice() || !m_reusedVideo.start(m_format, m_frames, dev, &why)) {
            qWarning().noquote() << QStringLiteral(
                "SegmentRecorder: hardware encoder reuse unavailable (%1) - "
                "using a new encoder for every segment").arg(why);
        }
    }
    if (!m_reusedVideo.isActive())
        m_segmentVideo.start(m_format, m_frames);
    const int segS = segmentSeconds > 0 ? segmentSeconds : 5;
    const int lenS = lengthSeconds  > 0 ? lengthSeconds  : 300;
    m_timeline.start(segS * 10000000LL, m_format.frameInterval);
    m_ring.start(cacheDir, std::max(1, (lenS + segS - 1) / segS), segS);   // ceil(length / segment)
    m_audioRate     = audioRateHz;
    m_audioChannels = audioChannels;
    m_audioLost     = false;
    m_curPath.clear();
    m_discardCurrentSegment = false;
    m_segmentWriteFailed = false;
    m_failedSegmentsInARow = 0;
    m_encoderRestarts = 0;
    m_cacheHistory = history;
    m_segIndex = 0;
    m_framesWritten = 0;
    m_reusedVideo.resetCounters();
    m_frames.resetTiming();

    QDir().mkpath(cacheDir);

    if (m_cacheHistory == CacheHistory::SessionOnly)
        m_ring.adopt(known);
    else
        m_ring.restore(known, m_cacheHistory == CacheHistory::ResumeLiveWindow
                                  ? SegmentRing::StaleFiles::Keep : SegmentRing::StaleFiles::Remove);

    if (!openSegment()) {
        end();   // closes the encoder, scaler and MF ref taken above
        return false;
    }

    m_active = true;
    qInfo().noquote() << QStringLiteral(
        "SegmentRecorder: started %1x%2 -> %3x%4 (%5) @%6fps %7Mbps seg=%8s audio=%9Hz/%10ch -> %11")
        .arg(m_format.srcW).arg(m_format.srcH).arg(m_format.w).arg(m_format.h)
        .arg(m_reusedVideo.isActive() ? QStringLiteral("GPU NV12, reused encoder")
             : m_segmentVideo.scalesOnGpu() ? QStringLiteral("GPU scale")
             : m_format.scaled() ? QStringLiteral("CPU scale")
                                 : QStringLiteral("no scale"))
        .arg(m_format.fps).arg(bitrateMbps)
        .arg(m_timeline.segmentTicks() / 10000000LL)
        .arg(m_audioRate).arg(m_audioChannels)
        .arg(m_ring.cacheDir());
    return true;
}

// The reused encoder is gone. The in-flight segment is poisoned (its encoded
// frames are incomplete), so the next roll discards it. A hung driver usually
// still opens a new encoder, which then takes over: one encoder per segment
// costs about ten handles per file in NVIDIA's driver. Otherwise, and when the
// new one does not even complete a segment, the rest of this recording uses
// per-segment-encoder writers.
void SegmentRecorder::encoderFailed(const QString& why)
{
    if (!m_reusedVideo.isActive())
        return;
    const bool restart = m_reusedVideo.encoderLost() && m_failedSegmentsInARow == 0
        && m_encoderRestarts < kMaxEncoderRestarts;
    if (m_writer)
        noteWriteFailure("video");
    m_reusedVideo.stop();
    discardPrep();   // it reads, or was built with, the old encoder's stream type
    m_reusedVideo.releaseStreamType();
    m_frames.release();
    QString reason = why;
    if (restart) {
        ++m_encoderRestarts;
        if (m_reusedVideo.start(m_format, m_frames, m_frames.device(), &reason)) {
            qWarning().noquote() << QStringLiteral(
                "SegmentRecorder: hardware encoder replaced (%1)").arg(why);
            return;
        }
        reason = why + QStringLiteral("; ") + reason;
    }
    qWarning().noquote() << QStringLiteral(
        "SegmentRecorder: hardware encoder reuse stopped (%1) - "
        "falling back to a new encoder for every segment").arg(reason);
    m_segmentVideo.start(m_format, m_frames);
}

// Writer attributes: fragmented MP4 (crash-safe within a segment), no
// throttling (we push in real time), low latency, allow a HW encoder MFT.
IMFSinkWriter* SegmentRecorder::createSegmentSink(const std::wstring& wpath) const
{
    IMFAttributes* attrs = nullptr;
    if (!ok("MFCreateAttributes", MFCreateAttributes(&attrs, 4)))
        return nullptr;
    attrs->SetGUID  (MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_FMPEG4);
    attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
    attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    attrs->SetUINT32(MF_LOW_LATENCY, TRUE);

    IMFSinkWriter* writer = nullptr;
    const HRESULT hr = MFCreateSinkWriterFromURL(wpath.c_str(), nullptr, attrs, &writer);
    attrs->Release();
    if (!ok("MFCreateSinkWriterFromURL", hr))
        return nullptr;
    return writer;
}

// AAC output stream + PCM-16 input type — Step 7. Returns true only when the
// audio stream is fully wired (AddStream AND SetInputMediaType accepted); any
// rejection leaves audioStream == 0 and the caller rebuilds video-only.
bool SegmentRecorder::addAudioStream(IMFSinkWriter* writer, unsigned long& audioStream) const
{
    audioStream = 0;
    IMFMediaType* aOutType = nullptr;
    if (!ok("MFCreateMediaType(audio out)", MFCreateMediaType(&aOutType)))
        return false;
    aOutType->SetGUID  (MF_MT_MAJOR_TYPE,   MFMediaType_Audio);
    aOutType->SetGUID  (MF_MT_SUBTYPE,      MFAudioFormat_AAC);
    aOutType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    aOutType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, m_audioRate);
    aOutType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS,       m_audioChannels);
    aOutType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, m_audioBitrate / 8);
    aOutType->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29); // AAC-LC
    HRESULT hr = writer->AddStream(aOutType, &audioStream);
    aOutType->Release();
    if (!ok("AddStream(audio)", hr)) {
        audioStream = 0;
        return false;
    }

    // INPUT: PCM-16 (the AAC encoder MFT accepts it natively; WASAPI's
    // float32 is converted to int16 in writeAudio before reaching here).
    IMFMediaType* aInType = nullptr;
    if (!ok("MFCreateMediaType(audio in)", MFCreateMediaType(&aInType))) {
        audioStream = 0;
        return false;
    }
    aInType->SetGUID  (MF_MT_MAJOR_TYPE,   MFMediaType_Audio);
    aInType->SetGUID  (MF_MT_SUBTYPE,      MFAudioFormat_PCM);  // AAC encoder wants PCM-16
    aInType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    aInType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, m_audioRate);
    aInType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS,       m_audioChannels);

    IMFAttributes* aEncParams = nullptr;
    if (SUCCEEDED(MFCreateAttributes(&aEncParams, 1)))
        aEncParams->SetUINT32(CODECAPI_AVEncCommonRealTime, TRUE);
    hr = writer->SetInputMediaType(audioStream, aInType, aEncParams);
    aInType->Release();
    if (aEncParams) aEncParams->Release();
    if (!ok("SetInputMediaType(audio)", hr)) {
        qWarning() << "SegmentRecorder: audio input rejected, video-only";
        audioStream = 0;
        return false;
    }
    return true;
}

// Build one segment's sink writer at `path`: fMP4 container, H.264 stream
// (+ optional AAC), input types set, BeginWriting done. Runs on the worker
// OR the prep thread, so it must not touch mutable recorder state; on AAC
// input rejection it retries video-only and returns out.audioStream == 0.
bool SegmentRecorder::buildWriter(const QString& path, PendingWriter& out, bool wantAudio,
                                  bool passthrough) const
{
    IMFSinkWriter* writer = createSegmentSink(path.toStdWString());
    if (!writer)
        return false;

    unsigned long videoStream = 0;
    unsigned long audioStream = 0;
    if (passthrough ? !m_reusedVideo.addStream(writer, videoStream)
                    : !m_segmentVideo.addStream(writer, videoStream)) {
        writer->Release();
        QFile::remove(path);
        return false;
    }

    // If audio was requested but rejected, the sink writer may already have a
    // dangling audio OUTPUT stream (added via AddStream but never given an
    // input media type). That produces a malformed fragmented-MP4 the export
    // reader cannot open, breaking EVERY clip save. Rebuild as pure video-only
    // so each segment stays well-formed; the caller sees audioStream == 0 and
    // disables audio for the rest of this recorder.
    if (wantAudio && !addAudioStream(writer, audioStream)) {
        qWarning() << "SegmentRecorder: audio rejected — rebuilding segment video-only";
        writer->Release();
        QFile::remove(path);             // discard the empty/poisoned file
        return buildWriter(path, out, false, passthrough);
    }

    const HRESULT hr = writer->BeginWriting();
    if (!ok("BeginWriting", hr)) { writer->Release(); QFile::remove(path); return false; }

    out.writer      = writer;
    out.videoStream = videoStream;
    out.audioStream = audioStream;
    out.path        = path;
    out.passthrough = passthrough;
    return true;
}

void SegmentRecorder::startPrep()
{
    if (m_prepState.load(std::memory_order_relaxed) != 0)
        return;

    const QString cacheDir = m_ring.cacheDir();
    const bool wantAudio = (m_audioRate > 0 && m_audioChannels > 0);
    const bool passthrough = m_reusedVideo.isActive();
    releasePrep();
    m_prepState.store(1, std::memory_order_relaxed);
    const bool closing = m_closingState.load(std::memory_order_relaxed) == Closing::Waiting;
    if (closing)
        m_closingState.store(Closing::Running, std::memory_order_relaxed);
    // MF stays started for this recorder's whole lifetime (worker holds the
    // ref), so the prep thread only needs its own COM apartment.
    m_prepPool.start([this, cacheDir, wantAudio, passthrough, closing] {
        nameCurrentThread(L"GameHQ segment prep");
        const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        // First, so that there are never more encoders open than the recording
        // one and one more.
        if (closing) {
            completeSegment(m_closing);
            m_closingState.store(Closing::Completed, std::memory_order_release);
            m_closingState.notify_one();
        }
        PendingWriter pw;
        const bool built = buildWriter(uniqueSegmentPath(cacheDir), pw, wantAudio, passthrough);
        m_prep = pw;
        m_prepState.store(built ? 2 : 3, std::memory_order_release);
        m_prepState.notify_one();
        if (SUCCEEDED(hrCo))
            CoUninitialize();
    });
}

void SegmentRecorder::joinPrep()
{
    m_prepState.wait(1, std::memory_order_acquire);
}

void SegmentRecorder::discardPrep()
{
    joinPrep();
    releasePrep();
    m_prepState.store(0, std::memory_order_relaxed);
}

// A prepared writer is never adopted past this point: release it and remove
// the file it already created. Judged by the pointer, not by m_prepState: a
// state left at 3 (build failed) or a writer stored before the state flipped
// used to fall through here and keep the sink alive (issue #39).
void SegmentRecorder::releasePrep()
{
    if (m_prep.writer) {
        m_prep.writer->Release();        // never wrote a sample, just drop it
        if (!m_prep.path.isEmpty())
            QFile::remove(m_prep.path);
    }
    m_prep = PendingWriter();
}

// Adopt the pre-built next-segment writer when ready (a segment roll then
// costs ~a millisecond instead of the ~300 ms encoder init that used to
// stall the capture pump and drop frames+audio at every boundary), or build
// one inline as fallback. Always schedules the NEXT prep before returning.
bool SegmentRecorder::openSegment()
{
    PendingWriter pw;
    m_lastOpenUsedPrep = false;

    if (m_prepState.load(std::memory_order_acquire) != 0) {
        joinPrep();                       // rarely blocks: 5 s window vs ~0.3 s build
        // A writer prepared for the other encoder mode (reuse just stopped)
        // cannot take this recorder's samples.
        if (m_prepState.load(std::memory_order_acquire) == 2 && m_prep.writer
            && m_prep.passthrough == m_reusedVideo.isActive()) {
            pw = m_prep;
            m_lastOpenUsedPrep = true;
            m_prep = PendingWriter();      // ownership moved into pw
        } else {
            // Built but unusable (audio rejected, no writer) or failed: drop
            // the sink and its file instead of losing the reference here.
            releasePrep();
        }
        m_prepState.store(0, std::memory_order_relaxed);
    }

    if (!pw.writer) {
        finishClosing();   // may hold the only encoder session
        const QString path = uniqueSegmentPath(m_ring.cacheDir());
        if (!buildWriter(path, pw, m_audioRate > 0 && m_audioChannels > 0, m_reusedVideo.isActive()))
            return false;
    }

    // Audio requested but the writer came back video-only: AAC input was
    // rejected — stay video-only for the rest of this recorder.
    if (m_audioRate > 0 && pw.audioStream == 0) {
        qWarning() << "SegmentRecorder: audio disabled for this session (input rejected)";
        m_audioLost = true;
        m_audioRate = 0;
        m_audioChannels = 0;
    }

    m_writer      = pw.writer;
    m_videoStream = pw.videoStream;
    m_audioStream = pw.audioStream;
    m_curPath     = pw.path;
    m_segVideoFrames  = 0;
    m_segAudioPackets = 0;
    m_segmentAge.start();
    m_frames.segmentOpened();
    m_reusedVideo.segmentOpened();

    qInfo().noquote() << QStringLiteral("SegmentRecorder: opened %1%2%3%4")
        .arg(QDir(m_ring.cacheDir()).relativeFilePath(m_curPath))
        .arg(m_audioStream > 0 ? QStringLiteral(" (+AAC audio)") : QString())
        .arg(m_lastOpenUsedPrep ? QStringLiteral(" [pre-built]") : QString())
        .arg(pw.passthrough ? QStringLiteral(" [reused encoder]") : QString());

    startPrep();
    return true;
}

void SegmentRecorder::closeSegment()
{
    if (!m_writer) {
        finishClosing();
        return;
    }
    ClosingSegment segment = detachSegment();
    // Before waiting for the helper: it may need the encoder this one holds.
    completeSegment(segment);
    finishClosing();   // the segment before this one comes first in the ring
    segmentClosed(segment);
    m_ring.trim();     // keeps the normal window plus leased snapshots
}

SegmentRecorder::ClosingSegment SegmentRecorder::detachSegment()
{
    // Frames still on their way out of the GPU belong to this segment.
    if (m_discardCurrentSegment || m_segmentWriteFailed)
        m_frames.drop();
    else
        m_frames.flush();

    // Reused encoder: everything still inside it belongs to this segment.
    // Drain it now so no frame leaks into the next file; drop it if this
    // segment is being discarded anyway.
    if (m_reusedVideo.isActive()
        && !m_reusedVideo.drain(!m_discardCurrentSegment && !m_segmentWriteFailed, *this)) {
        const QString why = m_reusedVideo.failure();
        encoderFailed(why.isEmpty() ? QStringLiteral("drain failed") : why);
    }
    m_reusedVideo.releaseHeld();   // reuse stopped mid-segment: that segment is discarded

    ClosingSegment segment;
    segment.writer = std::exchange(m_writer, nullptr);
    segment.path = std::exchange(m_curPath, QString());
    segment.writeFailed = std::exchange(m_segmentWriteFailed, false);
    segment.discard = std::exchange(m_discardCurrentSegment, false) || segment.writeFailed;
    segment.videoFrames = m_segVideoFrames;
    segment.duration = m_timeline.lastSegmentPts() + m_timeline.frameInterval();
    if (segment.discard) {
        m_videoStream = 0;
        m_audioStream = 0;
        return segment;
    }

    // Per-segment stats: frames vs the ~expected count at the target fps make
    // capture starvation visible; the span is the segment's video length.
    const long long span = m_timeline.lastSegmentPts();
    const unsigned dropped = m_reusedVideo.segmentDroppedFrames();
    const unsigned inFlightPeak = m_reusedVideo.segmentInFlightPeak();
    const ReadbackTiming& readback = m_frames.segmentTiming();
    segment.details = QStringLiteral("%1 frames / %2 audio pkts, span=%3ms%4%5%6")
        .arg(m_segVideoFrames).arg(m_segAudioPackets)
        .arg(span >= 0 ? span / 10000 : 0)
        .arg(dropped ? QStringLiteral(", %1 frames dropped waiting for the encoder").arg(dropped)
                     : QString())
        .arg(inFlightPeak ? QStringLiteral(", encoder delay peak %1 frames").arg(inFlightPeak)
                          : QString())
        .arg(readback.waits ? QStringLiteral(", waited for the GPU %1x, %2 ms, worst %3 ms")
                                  .arg(readback.waits)
                                  .arg(readback.waitUs / 1000.0, 0, 'f', 1)
                                  .arg(readback.worstUs / 1000.0, 0, 'f', 1)
                            : QString());
    return segment;
}

void SegmentRecorder::completeSegment(ClosingSegment& segment)
{
    QElapsedTimer timer;
    timer.start();
    if (!segment.discard)
        segment.result = segment.writer->Finalize();   // writes final index -> playable
    segment.writer->Release();
    segment.writer = nullptr;
    if (!segment.path.isEmpty()) {
        if (!segment.discard && SUCCEEDED(segment.result) && segment.videoFrames)
            segment.bytes = QFileInfo(segment.path).size();
        else
            QFile::remove(segment.path);
    }
    segment.expired.removeIf([](const QString& path) { return !SegmentLease::removeIfUnleased(path); });
    segment.completedInMs = timer.elapsed();
}

void SegmentRecorder::segmentClosed(const ClosingSegment& segment)
{
    const QString name = QDir(m_ring.cacheDir()).relativeFilePath(segment.path);
    if (segment.discard) {
        if (segment.writeFailed)
            ++m_failedSegmentsInARow;
        qWarning().noquote()
            << QStringLiteral("SegmentRecorder: discarded in-flight segment after %1: %2")
                   .arg(segment.writeFailed ? QStringLiteral("a write failure")
                                            : QStringLiteral("capture discontinuity"))
                   .arg(name);
        return;
    }

    // A static scene may deliver no video. That neither loses footage nor
    // proves recovery from a previous failure. Never append an audio-only file.
    const HRESULT hrFin = segment.result;
    if (FAILED(hrFin) || !segment.videoFrames) {
        if (FAILED(hrFin) && (segment.videoFrames || hrFin != MF_E_SINK_NO_SAMPLES_PROCESSED)) {
            ++m_failedSegmentsInARow;
            qWarning().nospace() << "SegmentRecorder: failed to finalize "
                                 << name << " (hr=0x" << Qt::hex << quint32(hrFin) << ")";
        }
        return;
    }

    m_failedSegmentsInARow = 0;
    if (!segment.path.isEmpty())
        m_ring.add(segment.path, segment.duration, segment.bytes);
    qInfo().noquote() << QStringLiteral("SegmentRecorder: finalized %1 (ring=%2/%3, %4%5)")
        .arg(name).arg(m_ring.segments().size()).arg(m_ring.capacity()).arg(segment.details)
        .arg(segment.completedInMs >= 250
                 ? QStringLiteral(", completing the file took %1 ms").arg(segment.completedInMs)
                 : QString());
}

void SegmentRecorder::collectClosed()
{
    if (m_closingState.load(std::memory_order_acquire) != Closing::Completed)
        return;
    const ClosingSegment segment = std::exchange(m_closing, ClosingSegment());
    m_closingState.store(Closing::None, std::memory_order_relaxed);
    m_ring.forget(segment.expired);
    segmentClosed(segment);
    stopAfterTooManyFailures();
}

void SegmentRecorder::finishClosing()
{
    const Closing state = m_closingState.load(std::memory_order_relaxed);
    if (state == Closing::Waiting) {
        completeSegment(m_closing);
        m_closingState.store(Closing::Completed, std::memory_order_relaxed);
    } else {
        m_closingState.wait(Closing::Running, std::memory_order_acquire);
    }
    collectClosed();
}

bool SegmentRecorder::stopAfterTooManyFailures()
{
    if (m_failedSegmentsInARow < kMaxFailedSegmentsInARow)
        return false;
    if (m_active)
        qCritical().noquote() << QStringLiteral(
            "SegmentRecorder: %1 segments in a row failed to write or finalize - stopping the replay buffer")
            .arg(m_failedSegmentsInARow);
    m_active = false;
    return true;
}

// A segment is due to close while the helper still works on the one before it.
// Recording on in the open segment loses nothing; waiting would. Only for a
// segment that really took its time: frames fed faster than real time (tests)
// have to wait.
bool SegmentRecorder::helperNeedsMoreTime() const
{
    if (m_prepState.load(std::memory_order_acquire) != 1)
        return false;
    const qint64 planned = m_timeline.segmentTicks() / 10000;
    const qint64 age = m_segmentAge.elapsed();
    return age > planned / 2 && age < planned + kMaxRollDelayMs;
}

SegmentLease SegmentRecorder::snapshotForSave()
{
    if (!m_active || !m_writer)
        return {};
    // Finalize the in-flight segment so its frames are on disk + in the ring,
    // snapshot the whole ring, then reopen a new segment to keep recording.
    // A poisoned segment is discarded by closeSegment() and never in the clip.
    if (!m_segmentWriteFailed)
        fillSilentAudioTail();
    QElapsedTimer rollTimer;
    rollTimer.start();
    closeSegment();
    // Acquire before reopening/returning to the worker event loop.
    SegmentLease clip;
    if (!hasSegmentFailure())
        clip = m_ring.lease();
    if (stopAfterTooManyFailures())
        return clip;
    ++m_segIndex;
    if (!openSegment()) { m_active = false; return clip; }
    m_timeline.segmentReopened();
    qInfo().noquote() << QStringLiteral("SegmentRecorder: snapshot roll took %1 ms (%2)")
        .arg(rollTimer.elapsed())
        .arg(m_lastOpenUsedPrep ? QStringLiteral("pre-built") : QStringLiteral("built inline"));
    return clip;
}

void SegmentRecorder::rollIfDue()
{
    collectClosed();
    if (!m_active || !m_writer)
        return;
    // A poisoned segment rolls at once instead of waiting out its window.
    if (!m_segmentWriteFailed && (!m_timeline.rollDue() || helperNeedsMoreTime()))
        return;
    if (!m_segmentWriteFailed)
        fillSilentAudioTail();
    QElapsedTimer rollTimer;
    rollTimer.start();
    if (m_prepState.load(std::memory_order_acquire) == 2) {
        // The usual case: the next file is ready and the helper is free to
        // complete this one, so recording goes on without waiting for either.
        collectClosed();
        ClosingSegment segment = detachSegment();
        if (segment.discard) {
            completeSegment(segment);
            segmentClosed(segment);
        } else {
            segment.expired = m_ring.expired();
            m_closing = std::move(segment);
            m_closingState.store(Closing::Waiting, std::memory_order_relaxed);
        }
    } else {
        closeSegment();
    }
    if (stopAfterTooManyFailures()) {
        finishClosing();
        return;
    }
    ++m_segIndex;
    if (!openSegment()) {
        finishClosing();
        m_active = false;
        return;
    }
    m_timeline.segmentReopened();
    // The roll used to cost ~300 ms (inline encoder init) and dropped frames
    // + audio at every boundary; with the pre-built writer it should be ~1 ms.
    qInfo().noquote() << QStringLiteral("SegmentRecorder: segment roll took %1 ms (%2)")
        .arg(rollTimer.elapsed())
        .arg(m_lastOpenUsedPrep ? QStringLiteral("pre-built") : QStringLiteral("built inline"));
}

bool SegmentRecorder::frameDue(qint64 sampleTime100ns) const
{
    return m_active && m_writer && m_timeline.frameDue(sampleTime100ns);
}

void SegmentRecorder::writeFrame(ID3D11Texture2D* tex, ID3D11Device* dev,
                                 ID3D11DeviceContext* ctx, qint64 sampleTime100ns)
{
    if (!tex || !dev || !ctx || !frameDue(sampleTime100ns))
        return;

    const long long gpts = m_timeline.acceptFrame(sampleTime100ns);

    // --- roll first so this frame becomes the new segment's t=0 IDR keyframe ---
    rollIfDue();
    if (!m_writer) return;   // roll failed
    m_timeline.rebaseSegment(gpts);
    recordFrame(tex, dev, ctx, gpts);
}

void SegmentRecorder::holdFrame(ID3D11Texture2D* tex, ID3D11Device* dev,
                                ID3D11DeviceContext* ctx, qint64 sampleTime100ns)
{
    finishStillPicture(tex, dev, ctx, sampleTime100ns);
    writeFrame(tex, dev, ctx, sampleTime100ns);
}

void SegmentRecorder::finishStillPicture(ID3D11Texture2D* tex, ID3D11Device* dev,
                                         ID3D11DeviceContext* ctx, qint64 nextTime100ns)
{
    if (!m_active || !m_writer || !tex || !dev || !ctx || m_segmentWriteFailed)
        return;
    if (const std::optional<long long> last = m_timeline.stillPictureEnd(nextTime100ns))
        recordFrame(tex, dev, ctx, *last);
}

// Start one frame on its way out of the GPU and record the ones before it.
void SegmentRecorder::recordFrame(ID3D11Texture2D* tex, ID3D11Device* dev,
                                  ID3D11DeviceContext* ctx, long long gpts)
{
    // The copy and the row memcpy run at ENCODE size when the GPU scales, and
    // for the reused encoder (#39) in NV12 - that is the whole performance
    // point: a 4K source encoded at 1080p reads back ~8 MB/frame (~3 MB as
    // NV12) instead of ~33 MB.
    if (m_reusedVideo.isActive()) {
        QString why;
        const int restarts = m_encoderRestarts;
        if (!m_reusedVideo.submit(m_frames, tex, dev, ctx, gpts, &why)) {
            // Making room for this frame handed an older one to the encoder. If
            // that got it replaced, this frame is lost with the segment.
            if (m_encoderRestarts == restarts)
                encoderFailed(why);
            return;
        }
    } else if (!m_segmentVideo.submit(m_frames, tex, dev, ctx, gpts)) {
        return;
    }

    m_timeline.frameRecorded(gpts);
    while (m_frames.queued() > 1 && m_frames.readOldest(false)) {}
}

void SegmentRecorder::frameArrived(IMFSample* sample, long long gpts, bool nv12)
{
    if (!nv12)
        m_segmentVideo.write(sample, gpts, *this);
    else if (!m_reusedVideo.encode(sample, gpts, *this))
        encoderFailed(m_reusedVideo.failure());
}

bool SegmentRecorder::takesVideo() const
{
    return m_writer && !m_segmentWriteFailed;
}

void SegmentRecorder::writeVideo(const char* what, IMFSample* sample)
{
    if (ok(what, writeSample(m_videoStream, sample))) {
        ++m_segVideoFrames;
        ++m_framesWritten;
    } else {
        noteWriteFailure("video");
    }
}

void SegmentRecorder::writeAudio(const float* samples, unsigned numFrames, qint64 audioTime100ns)
{
    if (!m_active || !m_writer || m_audioStream == 0 || !samples || numFrames == 0)
        return;
    if (m_audioRate == 0 || m_audioChannels == 0)
        return;

    long long silenceUntil = -1;
    if (!m_timeline.audioArrived(audioTime100ns, &silenceUntil))
        return;
    if (silenceUntil >= 0)
        fillAudioSilence(silenceUntil);
    // One frame of a usual 10 ms packet changes the pitch by 0.2 percent.
    constexpr unsigned kMinCorrectedFrames = 240;
    const int correction = numFrames >= kMinCorrectedFrames
        ? m_timeline.audioCorrection(audioTime100ns) : 0;
    if (correction != 0) {
        samples = shiftedByOneFrame(samples, numFrames, correction);
        numFrames += correction;
    }
    writeAudioAt(samples, numFrames);
}

const float* SegmentRecorder::shiftedByOneFrame(const float* samples, unsigned numFrames,
                                                int correction)
{
    const unsigned ch = m_audioChannels;
    // Where the neighbours of a frame are closest to each other.
    unsigned best = 1;
    float bestStep = std::numeric_limits<float>::max();
    for (unsigned i = 1; i + 1 < numFrames; ++i) {
        float step = 0.0f;
        for (unsigned c = 0; c < ch; ++c)
            step += std::fabs(samples[(i + 1) * ch + c] - samples[(i - 1) * ch + c]);
        if (step < bestStep) {
            bestStep = step;
            best = i;
        }
    }
    const float* const end = samples + size_t(numFrames) * ch;
    m_shiftedAudio.assign(samples, samples + size_t(correction < 0 ? best : best + 1) * ch);
    m_shiftedAudio.insert(m_shiftedAudio.end(),
                          samples + size_t(correction < 0 ? best + 1 : best) * ch, end);
    return m_shiftedAudio.data();
}

void SegmentRecorder::padAudioSilence(qint64 audioTime100ns)
{
    if (!m_active || !m_writer || m_audioStream == 0 || m_audioRate == 0)
        return;
    if (const std::optional<long long> until = m_timeline.silencePadding(audioTime100ns))
        fillAudioSilence(*until);
}

// During a silent stretch the padded audio trails the video by the latency
// headroom. Fill it up to the segment boundary before closing; written after
// the roll it would count as too late and be dropped, leaving a hole.
void SegmentRecorder::fillSilentAudioTail()
{
    if (m_audioStream == 0 || m_audioRate == 0)
        return;
    if (const std::optional<long long> until = m_timeline.silentTail())
        fillAudioSilence(*until, false);
}

void SegmentRecorder::fillAudioSilence(long long untilPts, bool allowRoll)
{
    if (m_timeline.skipAudioStall(untilPts))
        return;
    constexpr unsigned kChunkFrames = 4800;   // 100 ms at 48 kHz
    std::vector<float> zeros(size_t(kChunkFrames) * m_audioChannels, 0.0f);
    while (m_writer) {
        const long long frames = m_timeline.audioFramesUntil(untilPts, m_audioRate);
        if (frames <= 0)
            break;
        writeAudioAt(zeros.data(), unsigned(std::min<long long>(frames, kChunkFrames)),
                     allowRoll);
    }
}

void SegmentRecorder::writeAudioAt(const float* samples, unsigned numFrames, bool allowRoll)
{
    const long long gpts = m_timeline.advanceAudio(numFrames, m_audioRate);

    if (allowRoll)
        rollIfDue();
    // A roll that could not add an audio stream drops audio for good.
    if (!m_writer || m_audioRate == 0)
        return;

    const std::optional<long long> segPts = m_timeline.audioSegmentPts(gpts);
    if (!segPts)
        return;

    const DWORD numSamples = DWORD(numFrames) * m_audioChannels;
    const DWORD bytes = numSamples * sizeof(short);   // PCM-16 for the AAC encoder
    IMFSample* sample = nullptr;
    IMFMediaBuffer* buffer = nullptr;
    bool built = false;
    if (ok("MFCreateSample(audio)", MFCreateSample(&sample)) &&
        ok("MFCreateMemoryBuffer(audio)", MFCreateMemoryBuffer(bytes, &buffer))) {
        BYTE* dst = nullptr;
        if (ok("audio buffer->Lock", buffer->Lock(&dst, nullptr, nullptr))) {
            // WASAPI loopback gives interleaved float32 [-1,1]; the AAC encoder
            // takes PCM-16, so clip + scale here.
            short* dst16 = reinterpret_cast<short*>(dst);
            for (DWORD i = 0; i < numSamples; ++i) {
                float v = samples[i] * 32767.0f;
                if (v > 32767.0f) v = 32767.0f;
                if (v < -32768.0f) v = -32768.0f;
                dst16[i] = static_cast<short>(v);
            }
            buffer->Unlock();
            buffer->SetCurrentLength(bytes);
            sample->AddBuffer(buffer);
            built = true;
        }
    }

    if (built) {
        const long long dur = (static_cast<long long>(numFrames) * 10000000LL) / m_audioRate;
        sample->SetSampleTime(*segPts);
        sample->SetSampleDuration(dur);
        if (ok("WriteSample(audio)", writeSample(DWORD(m_audioStream), sample)))
            ++m_segAudioPackets;
        else
            noteWriteFailure("audio");
    } else {
        // The audio clock already advanced past this packet: without it the
        // segment's audio is short and drifts against the video.
        noteWriteFailure("audio buffer");
    }

    if (buffer) buffer->Release();
    if (sample) sample->Release();
}

long SegmentRecorder::writeSample(unsigned long stream, IMFSample* sample)
{
    if (m_injectWriteFailures > 0) {
        --m_injectWriteFailures;
        return E_FAIL;
    }
    return m_writer->WriteSample(DWORD(stream), sample);
}

void SegmentRecorder::noteWriteFailure(const char* what)
{
    if (m_segmentWriteFailed)
        return;   // one report per segment
    m_segmentWriteFailed = true;
    qWarning().noquote() << QStringLiteral(
        "SegmentRecorder: %1 write failed - segment %2 will be discarded, not saved")
        .arg(QString::fromLatin1(what))
        .arg(QDir(m_ring.cacheDir()).relativeFilePath(m_curPath));
}

bool SegmentRecorder::hasClosedMedia() const
{
    return !hasSegmentFailure() && m_ring.hasClosedMedia();
}

void SegmentRecorder::end()
{
    // A hardware encoder may have only one available session. Release the
    // active slot before joining the thread preparing its replacement.
    const bool dropRing = m_cacheHistory == CacheHistory::SessionOnly && !m_keepRing;
    if (dropRing)
        discardCurrentSegment();
    if (m_active || m_writer)
        closeSegment();
    finishClosing();
    discardPrep();
    m_prepPool.waitForDone();   // and ends its thread
    if (dropRing)
        m_ring.removeAll();
    m_reusedVideo.stop();
    m_reusedVideo.releaseStreamType();
    m_frames.detach();
    if (m_mfOwned) { mfRelease(); m_mfOwned = false; }
    m_active = false;
}
