#include "capture/ReusedEncoderVideo.h"
#include "capture/CaptureUtil.h"
#include "capture/GpuFrameReader.h"

#include <windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <QDebug>

#include <algorithm>
#include <utility>

namespace {

inline bool ok(const char* what, HRESULT hr)
{
    return CaptureUtil::ok("SegmentRecorder", what, hr);
}

} // namespace

ReusedEncoderVideo::~ReusedEncoderVideo()
{
    stop();
    releaseStreamType();
}

// Encoder reuse setup (#39): GPU NV12 converter + one hardware encoder, and an
// immutable copy of its output type for the pass-through segment writers.
bool ReusedEncoderVideo::start(const SegmentVideoFormat& format, GpuFrameReader& reader,
                               ID3D11Device* captureDevice, QString* why)
{
    if (!reader.openScaler(format.srcW, format.srcH, format.w, format.h, true)) {
        *why = QStringLiteral("GPU video processor cannot produce NV12");
        return false;
    }
    auto encoder = std::make_unique<EncoderThread>();
    HwH264Encoder::Settings settings;
    settings.width = format.w;
    settings.height = format.h;
    settings.fps = unsigned(format.fps);
    settings.bitrate = format.bitrate;
    if (!encoder->open(settings, why, captureDevice)) {
        reader.release();
        return false;
    }
    IMFMediaType* copy = nullptr;
    if (FAILED(MFCreateMediaType(&copy)) || FAILED(encoder->encoder()->outputType()->CopyAllItems(copy))) {
        if (copy) copy->Release();
        *why = QStringLiteral("could not copy the encoder output type");
        reader.release();
        return false;
    }
    m_format = format;
    m_streamType = copy;
    m_encoder = std::move(encoder);
    m_forceKeyframe = true;
    m_active = true;
    qInfo().noquote() << QStringLiteral(
        "SegmentRecorder: reusing one hardware encoder (%1) for every segment, queue up to %2 frames")
        .arg(this->encoder()->description()).arg(this->encoder()->queueLimit());
    return true;
}

void ReusedEncoderVideo::stop()
{
    m_active = false;
    releaseHeld();
    if (m_encoder) { m_encoder->close(); m_encoder.reset(); }
}

void ReusedEncoderVideo::releaseStreamType()
{
    if (m_streamType) { m_streamType->Release(); m_streamType = nullptr; }
}

QString ReusedEncoderVideo::failure() const
{
    return m_encoder ? m_encoder->failure() : QString();
}

void ReusedEncoderVideo::segmentOpened()
{
    m_segDroppedFrames = 0;
    m_segInFlightPeak = 0;
    m_forceKeyframe = true;   // the next frame is this segment's IDR
}

// Encoded H.264 in == out: the sink writer stores the reused encoder's
// samples without any transform. The type carries the encoder's SPS/PPS.
bool ReusedEncoderVideo::addStream(IMFSinkWriter* writer, unsigned long& videoStream) const
{
    if (!m_streamType)
        return false;
    HRESULT hr = writer->AddStream(m_streamType, &videoStream);
    if (!ok("AddStream(video passthrough)", hr)) return false;
    hr = writer->SetInputMediaType(videoStream, m_streamType, nullptr);
    return ok("SetInputMediaType(video passthrough)", hr);
}

bool ReusedEncoderVideo::submit(GpuFrameReader& reader, ID3D11Texture2D* tex, ID3D11Device* dev,
                                ID3D11DeviceContext* ctx, long long gpts, QString* why) const
{
    if (!reader.scale(tex)) {
        *why = QStringLiteral("BGRA->NV12 conversion failed");
        return false;
    }
    if (!reader.queue(reader.scaled(), dev, ctx, m_format.w, m_format.h, int(DXGI_FORMAT_NV12), gpts)) {
        *why = QStringLiteral("NV12 staging texture unavailable");
        return false;
    }
    return true;
}

// Reused-encoder video path (#39): hand the NV12 frame to the encoder and
// store whatever encoded samples are ready.
bool ReusedEncoderVideo::encode(IMFSample* sample, long long gpts, SegmentVideoSink& sink)
{
    if (!m_encoder)
        return true;
    if (!this->encoder())
        return false;
    // The encoder sees the global timeline (monotonic across segments);
    // store() rebases each sample onto its segment.
    sample->SetSampleTime(gpts);
    sample->SetSampleDuration(m_format.frameInterval);
    const unsigned droppedBefore = this->encoder()->droppedFrames();
    const bool key = m_forceKeyframe;
    m_forceKeyframe = false;
    std::vector<IMFSample*> encoded;
    const bool encoding = m_encoder->encode(sample, key, encoded);
    if (!this->encoder())
        return false;
    const auto dropped = this->encoder()->droppedFrames() - droppedBefore;
    m_segDroppedFrames += dropped;
    m_framesDropped += dropped;
    m_segInFlightPeak = std::max(m_segInFlightPeak, this->encoder()->framesInFlight());

    store(encoded, sink);
    return encoding;
}

void ReusedEncoderVideo::store(std::vector<IMFSample*>& samples, SegmentVideoSink& sink)
{
    for (IMFSample* s : samples) {
        LONGLONG t = 0;
        s->GetSampleTime(&t);
        const long long segPts = t - sink.segmentStart();
        // Drained at every boundary, so nothing older than this segment
        // should arrive; never write a sample before t=0 if one does.
        if (segPts >= 0 && sink.takesVideo()) {
            HwH264Encoder::shiftSampleTime(s, -sink.segmentStart());
            // The pass-through MP4 sink lays samples out by their durations.
            // A nominal duration after a frame gap (static scene, loading
            // screen, WGC sending no frames) collapsed the gap: the segment
            // then read shorter than its own duration and every replay
            // spanning it failed to export. Hold each sample until the next
            // one fixes its real duration.
            writeHeld(segPts, sink);
            m_heldVideo = s;
            m_heldVideoPts = segPts;
            continue;
        }
        s->Release();
    }
    samples.clear();
}

void ReusedEncoderVideo::writeHeld(long long nextSegPts, SegmentVideoSink& sink)
{
    if (!m_heldVideo)
        return;
    const long long gap = nextSegPts - m_heldVideoPts;
    m_heldVideo->SetSampleDuration(gap > 0 ? gap : m_format.frameInterval);
    if (sink.takesVideo())
        sink.writeVideo("WriteSample(video passthrough)", m_heldVideo);
    releaseHeld();
}

void ReusedEncoderVideo::releaseHeld()
{
    if (m_heldVideo) {
        m_heldVideo->Release();
        m_heldVideo = nullptr;
    }
}

bool ReusedEncoderVideo::drain(bool keep, SegmentVideoSink& sink)
{
    if (!m_encoder)
        return true;
    std::vector<IMFSample*> encoded;
    // Bounded, unlike the per-segment path's Finalize: long enough for a full
    // queue during a GPU stall (measured ~1.2 s), then fall back.
    const bool drained = m_encoder->drain(encoded, 2000);
    if (keep) {
        store(encoded, sink);
        writeHeld(-1, sink);   // the segment's last frame keeps the nominal duration
    } else {
        for (IMFSample* s : encoded) s->Release();
        releaseHeld();
    }
    return drained;
}
