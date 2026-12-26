#include "capture/GpuFrameReader.h"
#include "capture/CaptureUtil.h"

#include <windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>

#include <QDebug>
#include <QElapsedTimer>

#include <algorithm>
#include <cstring>
#include <utility>

namespace {

inline bool ok(const char* what, HRESULT hr)
{
    return CaptureUtil::ok("SegmentRecorder", what, hr);
}

} // namespace

void GpuFrameReader::attach(ID3D11Device* dev, ID3D11DeviceContext* ctx, Deliver deliver)
{
    m_dev = dev;
    m_ctx = ctx;
    m_deliver = std::move(deliver);
}

void GpuFrameReader::detach()
{
    release();
    m_dev = nullptr;
    m_ctx = nullptr;
}

void GpuFrameReader::release()
{
    releaseStaging();
    closeScaler();
}

// Build the D3D11 VideoProcessor that downscales source frames to the encode
// size on the GPU, or converts them to NV12 at that size.
bool GpuFrameReader::openScaler(unsigned srcW, unsigned srcH, unsigned w, unsigned h, bool nv12)
{
    if (FAILED(m_dev->QueryInterface(__uuidof(ID3D11VideoDevice),
                                   reinterpret_cast<void**>(&m_vdev)))
        || FAILED(m_ctx->QueryInterface(__uuidof(ID3D11VideoContext),
                                      reinterpret_cast<void**>(&m_vctx)))) {
        qInfo() << "SegmentRecorder: D3D11 video interfaces unavailable — CPU scaling";
        closeScaler();
        return false;
    }

    D3D11_VIDEO_PROCESSOR_CONTENT_DESC cd{};
    cd.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    cd.InputWidth   = srcW;
    cd.InputHeight  = srcH;
    cd.OutputWidth  = w;
    cd.OutputHeight = h;
    cd.Usage        = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
    if (!ok("CreateVideoProcessorEnumerator",
            m_vdev->CreateVideoProcessorEnumerator(&cd, &m_vpEnum))
        || !ok("CreateVideoProcessor", m_vdev->CreateVideoProcessor(m_vpEnum, 0, &m_vp))) {
        closeScaler();
        return false;
    }
    if (nv12) {
        UINT support = 0;
        if (FAILED(m_vpEnum->CheckVideoProcessorFormat(DXGI_FORMAT_NV12, &support))
            || !(support & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT)) {
            closeScaler();
            return false;
        }
        // Match the Color Converter MFT the per-segment path uses. Measured on
        // its output: limited 16-235 range from full-range RGB, BT.709 above
        // 576 lines and BT.601 at or below (width does not matter). Driver
        // "enhancements" stay off so the conversion stays faithful.
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE in{};
        in.RGB_Range = 0;                  // 0-255
        m_vctx->VideoProcessorSetStreamColorSpace(m_vp, 0, &in);
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE out{};
        out.YCbCr_Matrix  = h > 576 ? 1 : 0;   // 1 = BT.709, 0 = BT.601
        out.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
        m_vctx->VideoProcessorSetOutputColorSpace(m_vp, &out);
        m_vctx->VideoProcessorSetStreamAutoProcessingMode(m_vp, 0, FALSE);
    }

    D3D11_TEXTURE2D_DESC td{};
    td.Width            = w;
    td.Height           = h;
    td.MipLevels        = 1;
    td.ArraySize        = 1;
    td.Format           = nv12 ? DXGI_FORMAT_NV12 : DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage            = D3D11_USAGE_DEFAULT;
    td.BindFlags        = D3D11_BIND_RENDER_TARGET;
    if (!ok("CreateTexture2D(scaled)", m_dev->CreateTexture2D(&td, nullptr, &m_scaled))) {
        closeScaler();
        return false;
    }

    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovd{};
    ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    ovd.Texture2D.MipSlice = 0;
    if (!ok("CreateVideoProcessorOutputView",
            m_vdev->CreateVideoProcessorOutputView(m_scaled, m_vpEnum, &ovd, &m_vpOut))) {
        closeScaler();
        return false;
    }

    qInfo().noquote() << QStringLiteral(
        "SegmentRecorder: GPU %1 active %2x%3 -> %4x%5")
        .arg(nv12 ? QStringLiteral("BGRA->NV12 conversion") : QStringLiteral("downscale"))
        .arg(srcW).arg(srcH).arg(w).arg(h);
    return true;
}

// One GPU blit: source texture -> m_scaled. The input view is per-texture
// (WGC rotates pool textures), but creating it is cheap.
bool GpuFrameReader::scale(ID3D11Texture2D* tex)
{
    if (!m_vdev || !m_vctx || !m_vp || !m_vpOut)
        return false;

    D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivd{};
    ivd.FourCC = 0;
    ivd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
    ivd.Texture2D.MipSlice = 0;
    ivd.Texture2D.ArraySlice = 0;
    ID3D11VideoProcessorInputView* in = nullptr;
    HRESULT hr = m_vdev->CreateVideoProcessorInputView(tex, m_vpEnum, &ivd, &in);
    if (FAILED(hr) || !in) {
        if (!m_scaleFailLogged) {
            m_scaleFailLogged = true;
            qWarning().nospace() << "SegmentRecorder: CreateVideoProcessorInputView failed hr=0x"
                                 << Qt::hex << quint32(hr);
        }
        return false;
    }

    D3D11_VIDEO_PROCESSOR_STREAM stream{};
    stream.Enable = TRUE;
    stream.pInputSurface = in;
    hr = m_vctx->VideoProcessorBlt(m_vp, m_vpOut, 0, 1, &stream);
    in->Release();
    if (FAILED(hr) && !m_scaleFailLogged) {
        m_scaleFailLogged = true;
        qWarning().nospace() << "SegmentRecorder: VideoProcessorBlt failed hr=0x"
                             << Qt::hex << quint32(hr);
    }
    return SUCCEEDED(hr);
}

void GpuFrameReader::closeScaler()
{
    if (m_vpOut)  { m_vpOut->Release();  m_vpOut = nullptr; }
    if (m_scaled) { m_scaled->Release(); m_scaled = nullptr; }
    if (m_vp)     { m_vp->Release();     m_vp = nullptr; }
    if (m_vpEnum) { m_vpEnum->Release(); m_vpEnum = nullptr; }
    if (m_vctx)   { m_vctx->Release();   m_vctx = nullptr; }
    if (m_vdev)   { m_vdev->Release();   m_vdev = nullptr; }
}

bool GpuFrameReader::ensureStaging(ID3D11Device* dev, unsigned w, unsigned h, int dxgiFmt)
{
    if (m_staging.back() && m_stgW == w && m_stgH == h && m_stgFmt == dxgiFmt)
        return true;
    releaseStaging();

    D3D11_TEXTURE2D_DESC sd{};
    sd.Width            = w;
    sd.Height           = h;
    sd.MipLevels        = 1;
    sd.ArraySize        = 1;
    sd.Format           = DXGI_FORMAT(dxgiFmt);   // DXGI_FORMAT_B8G8R8A8_UNORM (87)
    sd.SampleDesc.Count = 1;
    sd.Usage            = D3D11_USAGE_STAGING;
    sd.BindFlags        = 0;
    sd.CPUAccessFlags   = D3D11_CPU_ACCESS_READ;
    sd.MiscFlags        = 0;

    for (ID3D11Texture2D*& texture : m_staging) {
        if (!ok("CreateTexture2D(staging)", dev->CreateTexture2D(&sd, nullptr, &texture))) {
            releaseStaging();
            return false;
        }
    }
    m_stgW = w; m_stgH = h; m_stgFmt = dxgiFmt;
    return true;
}

void GpuFrameReader::releaseStaging()
{
    drop();
    for (ID3D11Texture2D*& texture : m_staging) {
        if (texture) { texture->Release(); texture = nullptr; }
    }
    m_stgW = m_stgH = 0;
    for (IMFMediaBuffer* buffer : m_buffers)
        buffer->Release();
    m_buffers.clear();
}

bool GpuFrameReader::queue(ID3D11Texture2D* src, ID3D11Device* dev, ID3D11DeviceContext* ctx,
                           unsigned w, unsigned h, int dxgiFmt, long long gpts)
{
    if (!ensureStaging(dev, w, h, dxgiFmt))
        return false;
    // Every slot still on the GPU: now waiting is the only way to keep order.
    if (m_readCount == kSlots)
        readOldest(true);
    if (m_readCount == kSlots || !m_staging.back())
        return false;
    const unsigned slot = (m_readHead + m_readCount) % kSlots;
    const D3D11_BOX box{0, 0, 0, w, h, 1};
    ctx->CopySubresourceRegion(m_staging[slot], 0, 0, 0, 0, src, 0,
                               dxgiFmt == int(DXGI_FORMAT_NV12) ? nullptr : &box);
    ctx->Flush();   // start now, not when the next command happens to flush
    m_readPts[slot] = gpts;
    ++m_readCount;
    return true;
}

bool GpuFrameReader::readOldest(bool wait)
{
    if (!m_readCount || !m_ctx)
        return false;
    const unsigned slot = m_readHead;
    ID3D11Texture2D* const staging = m_staging[slot];
    D3D11_MAPPED_SUBRESOURCE mapped{};
    HRESULT hr = m_ctx->Map(staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
        if (!wait)
            return false;
        QElapsedTimer timer;
        timer.start();
        hr = m_ctx->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
        const qint64 us = timer.nsecsElapsed() / 1000;
        for (Timing* timing : {&m_timing, &m_segTiming}) {
            ++timing->waits;
            timing->waitUs += us;
            timing->worstUs = std::max(timing->worstUs, us);
        }
    }
    m_readHead = (m_readHead + 1) % kSlots;
    --m_readCount;
    if (!ok("Map(staging)", hr))
        return true;   // this frame is lost; the next ones may still arrive
    ++m_timing.frames;
    ++m_segTiming.frames;

    // Tight, top-down rows; RowPitch may exceed the row. The NV12 layout is the
    // Y rows, then the interleaved UV plane at RowPitch * Height.
    const bool nv12 = m_stgFmt == int(DXGI_FORMAT_NV12);
    const DWORD rowBytes = nv12 ? m_stgW : m_stgW * 4;
    const DWORD rows = nv12 ? m_stgH + m_stgH / 2 : m_stgH;
    const DWORD bufLen = rowBytes * rows;
    IMFSample* sample = nullptr;
    IMFMediaBuffer* buffer = takeBuffer(bufLen);
    bool built = false;
    BYTE* dst = nullptr;
    if (buffer && ok("MFCreateSample", MFCreateSample(&sample))
        && ok("buffer->Lock", buffer->Lock(&dst, nullptr, nullptr))) {
        const BYTE* src = static_cast<const BYTE*>(mapped.pData);
        for (UINT y = 0; y < rows; ++y)
            memcpy(dst + size_t(y) * rowBytes, src + size_t(y) * mapped.RowPitch, rowBytes);
        buffer->Unlock();
        buffer->SetCurrentLength(bufLen);
        built = SUCCEEDED(sample->AddBuffer(buffer));
    }
    m_ctx->Unmap(staging, 0);
    if (buffer) buffer->Release();
    if (built)
        m_deliver(sample, m_readPts[slot], nv12);
    if (sample) sample->Release();
    return true;
}

void GpuFrameReader::flush()
{
    while (m_readCount && readOldest(true)) {}
    drop();
}

IMFMediaBuffer* GpuFrameReader::takeBuffer(unsigned long bytes)
{
    if (m_bufferBytes != bytes) {
        for (IMFMediaBuffer* buffer : m_buffers)
            buffer->Release();
        m_buffers.clear();
        m_bufferBytes = bytes;
    }
    for (IMFMediaBuffer* buffer : m_buffers) {
        // AddRef returns the new count: 2 means nobody but the pool had it.
        if (buffer->AddRef() == 2)
            return buffer;
        buffer->Release();
    }
    IMFMediaBuffer* buffer = nullptr;
    if (!ok("MFCreateMemoryBuffer", MFCreateMemoryBuffer(bytes, &buffer)))
        return nullptr;
    if (m_buffers.size() < kPooledBuffers) {
        buffer->AddRef();
        m_buffers.push_back(buffer);
    }
    return buffer;
}
