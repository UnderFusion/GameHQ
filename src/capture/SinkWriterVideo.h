#pragma once

#include "capture/SegmentVideo.h"

class GpuFrameReader;
struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;
struct IMFSinkWriter;

// Video backend with one encoder per segment: BGRA frames go to the segment's
// sink writer, which converts and encodes them itself.
class SinkWriterVideo
{
public:
    // Downscales on the GPU when the encode size is smaller than the source;
    // falls back to full-size readback (MF scales on the CPU).
    void start(const SegmentVideoFormat& format, GpuFrameReader& reader);
    bool scalesOnGpu() const { return m_scaleOnGpu; }

    // H.264 output stream + RGB32 input type. Also runs on the prep thread.
    bool addStream(IMFSinkWriter* writer, unsigned long& videoStream) const;
    // Start one frame on its way out of the GPU. False: it is not recorded.
    bool submit(GpuFrameReader& reader, ID3D11Texture2D* tex, ID3D11Device* dev,
                ID3D11DeviceContext* ctx, long long gpts) const;
    // Store a frame that has arrived from the GPU.
    void write(IMFSample* bgra, long long gpts, SegmentVideoSink& sink) const;

private:
    SegmentVideoFormat m_format;
    unsigned m_inW = 0, m_inH = 0;           // MF input dims (= encode dims when GPU-scaled)
    bool     m_scaleOnGpu = false;
};
