#pragma once

#include "capture/EncoderThread.h"
#include "capture/SegmentVideo.h"

#include <QString>

#include <memory>
#include <vector>

class GpuFrameReader;
struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;
struct IMFMediaType;
struct IMFSinkWriter;

// Video backend with one hardware encoder for the whole recording (#39): the
// GPU converts each frame to NV12, HwH264Encoder encodes it, and every
// segment's sink writer stores the H.264 samples unchanged.
class ReusedEncoderVideo
{
public:
    ReusedEncoderVideo() = default;
    ~ReusedEncoderVideo();
    ReusedEncoderVideo(const ReusedEncoderVideo&) = delete;
    ReusedEncoderVideo& operator=(const ReusedEncoderVideo&) = delete;

    // False, with the reason, when the GPU or the encoder cannot do it.
    // captureDevice picks the GPU that encodes.
    bool start(const SegmentVideoFormat& format, GpuFrameReader& reader,
               ID3D11Device* captureDevice, QString* why);
    bool isActive() const { return m_active; }
    // Release the encoder and everything it still holds. The stream type
    // stays: a prep thread may be reading it until it has been joined.
    void stop();
    void releaseStreamType();

    // Encoded H.264 in == out. Also runs on the prep thread.
    bool addStream(IMFSinkWriter* writer, unsigned long& videoStream) const;
    // Start one frame on its way out of the GPU. False: give up reuse (why).
    bool submit(GpuFrameReader& reader, ID3D11Texture2D* tex, ID3D11Device* dev,
                ID3D11DeviceContext* ctx, long long gpts, QString* why) const;
    // Encode a frame that has arrived from the GPU and store whatever encoded
    // samples are ready. Waits for the encoder only while its driver is stuck,
    // and never for long. False: the encoder failed, see failure().
    bool encode(IMFSample* nv12, long long gpts, SegmentVideoSink& sink);
    // Store encoded samples (global times) in the open segment; takes them over.
    void store(std::vector<IMFSample*>& samples, SegmentVideoSink& sink);
    // Segment end: empty the encoder into the segment, or drop its contents.
    // False: the encoder failed, see failure().
    bool drain(bool keep, SegmentVideoSink& sink);
    void releaseHeld();
    QString failure() const;

    // A new segment is open: its first frame is a keyframe, its counters are 0.
    void segmentOpened();
    void resetCounters() { m_framesDropped = 0; }
    quint64 framesDropped() const { return m_framesDropped; }
    unsigned segmentDroppedFrames() const { return m_segDroppedFrames; }
    unsigned segmentInFlightPeak() const { return m_segInFlightPeak; }

    HwH264Encoder* encoder() const { return m_encoder ? m_encoder->encoder() : nullptr; }
    // The driver stopped answering, as opposed to reporting a failure.
    bool encoderLost() const { return m_encoder && !m_encoder->encoder(); }

private:
    void writeHeld(long long nextSegPts, SegmentVideoSink& sink);

    SegmentVideoFormat m_format;
    bool m_active = false;
    bool m_forceKeyframe = false;            // next encoded frame starts a segment
    std::unique_ptr<EncoderThread> m_encoder;
    IMFMediaType* m_streamType = nullptr;    // immutable copy; read by the prep thread
    // The newest encoded sample waits until the next one arrives, so its
    // duration covers the real gap before that frame.
    IMFSample*    m_heldVideo = nullptr;
    long long     m_heldVideoPts = 0;
    quint64       m_framesDropped = 0;
    unsigned      m_segDroppedFrames = 0;
    unsigned      m_segInFlightPeak = 0;     // buffering peak, frames
};
