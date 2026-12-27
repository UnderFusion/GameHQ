#include "capture/SinkWriterVideo.h"
#include "capture/CaptureUtil.h"
#include "capture/GpuFrameReader.h"

#include <windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <codecapi.h>

namespace {

inline bool ok(const char* what, HRESULT hr)
{
    return CaptureUtil::ok("SegmentRecorder", what, hr);
}

} // namespace

void SinkWriterVideo::start(const SegmentVideoFormat& format, GpuFrameReader& reader)
{
    m_format = format;
    // When the encode cap is smaller than the source, scale on the GPU so the
    // CPU only ever touches encode-size frames.
    m_scaleOnGpu = format.scaled() && reader.hasDevice()
        && reader.openScaler(format.srcW, format.srcH, format.w, format.h, false);
    m_inW = m_scaleOnGpu ? format.w : format.srcW;
    m_inH = m_scaleOnGpu ? format.h : format.srcH;
}

// H.264 output stream + RGB32 input type on the video stream.
bool SinkWriterVideo::addStream(IMFSinkWriter* writer, unsigned long& videoStream) const
{
    // OUTPUT: H.264.
    IMFMediaType* outType = nullptr;
    if (!ok("MFCreateMediaType(out)", MFCreateMediaType(&outType)))
        return false;
    outType->SetGUID  (MF_MT_MAJOR_TYPE,      MFMediaType_Video);
    outType->SetGUID  (MF_MT_SUBTYPE,         MFVideoFormat_H264);
    outType->SetUINT32(MF_MT_AVG_BITRATE,     m_format.bitrate);
    outType->SetUINT32(MF_MT_INTERLACE_MODE,  MFVideoInterlace_Progressive);
    outType->SetUINT32(MF_MT_MPEG2_PROFILE,   eAVEncH264VProfile_High);
    MFSetAttributeSize (outType, MF_MT_FRAME_SIZE,         m_format.w, m_format.h);
    MFSetAttributeRatio(outType, MF_MT_FRAME_RATE,         UINT32(m_format.fps), 1);
    MFSetAttributeRatio(outType, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    HRESULT hr = writer->AddStream(outType, &videoStream);
    outType->Release();
    if (!ok("AddStream(video)", hr)) return false;

    // INPUT: RGB32 (== BGRA), top-down (positive default stride == the flip fix).
    IMFMediaType* inType = nullptr;
    if (!ok("MFCreateMediaType(in)", MFCreateMediaType(&inType)))
        return false;
    inType->SetGUID  (MF_MT_MAJOR_TYPE,      MFMediaType_Video);
    inType->SetGUID  (MF_MT_SUBTYPE,         MFVideoFormat_RGB32);
    inType->SetUINT32(MF_MT_INTERLACE_MODE,  MFVideoInterlace_Progressive);
    inType->SetUINT32(MF_MT_DEFAULT_STRIDE,  UINT32(m_inW * 4));   // +stride => top-down
    MFSetAttributeSize (inType, MF_MT_FRAME_SIZE,         m_inW, m_inH);
    MFSetAttributeRatio(inType, MF_MT_FRAME_RATE,         UINT32(m_format.fps), 1);
    MFSetAttributeRatio(inType, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

    // Real-time encoder hint (best-effort).
    IMFAttributes* encParams = nullptr;
    if (SUCCEEDED(MFCreateAttributes(&encParams, 1)))
        encParams->SetUINT32(CODECAPI_AVEncCommonRealTime, TRUE);
    hr = writer->SetInputMediaType(videoStream, inType, encParams);
    inType->Release();
    if (encParams) encParams->Release();
    if (!ok("SetInputMediaType(video)", hr)) return false;
    return true;
}

bool SinkWriterVideo::submit(GpuFrameReader& reader, ID3D11Texture2D* tex, ID3D11Device* dev,
                             ID3D11DeviceContext* ctx, long long gpts) const
{
    if (m_scaleOnGpu) {
        // MF input type is encode-size; can't feed the raw frame
        return reader.scale(tex)
            && reader.queue(reader.scaled(), dev, ctx, m_format.w, m_format.h,
                            int(DXGI_FORMAT_B8G8R8A8_UNORM), gpts);
    }
    // The declared frame is the even part of the source: an odd last
    // column or row stays behind, or every row would be read one pixel
    // further to the side than the last.
    D3D11_TEXTURE2D_DESC src{};
    tex->GetDesc(&src);
    return src.Width >= m_inW && src.Height >= m_inH
        && reader.queue(tex, dev, ctx, m_inW, m_inH, int(src.Format), gpts);
}

void SinkWriterVideo::write(IMFSample* sample, long long gpts, SegmentVideoSink& sink) const
{
    sample->SetSampleTime(gpts - sink.segmentStart());
    // Nominal duration, never "time since the previous frame": after a
    // capture gap (worker stall, loading screen, WGC sending no frames)
    // the H.264 encoder already holds the previous frame across the gap
    // in its timestamps. Stamping the next frame with the gap length as
    // well made it count the gap twice, so the segment's video ran longer
    // than real time and drifted behind the audio until the next roll.
    sample->SetSampleDuration(m_format.frameInterval);
    sink.writeVideo("WriteSample(video)", sample);
}
