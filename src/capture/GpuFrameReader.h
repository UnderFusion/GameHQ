#pragma once

#include <QtGlobal>

#include <array>
#include <cstddef>
#include <functional>
#include <vector>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;
struct ID3D11VideoContext;
struct ID3D11VideoDevice;
struct ID3D11VideoProcessor;
struct ID3D11VideoProcessorEnumerator;
struct ID3D11VideoProcessorOutputView;
struct IMFMediaBuffer;
struct IMFSample;

// Gets frames off the GPU for both video backends: an optional D3D11
// VideoProcessor pass (downscale, BGRA -> NV12), then a short queue of staging
// copies. Frames leave the GPU one frame late, in order: queue() starts a
// copy, readOldest() takes the oldest one off the queue and delivers it.
//
// Single-thread affinity: the worker that owns the D3D immediate context.
class GpuFrameReader
{
public:
    // Cost of getting frames back from the GPU.
    struct Timing {
        quint64 frames = 0;
        quint64 waits = 0;       // reads that had to wait for the GPU
        qint64  waitUs = 0;
        qint64  worstUs = 0;
    };
    // The sample is borrowed. The receiver may release() this reader.
    using Deliver = std::function<void(IMFSample* sample, long long gpts, bool nv12)>;
    static constexpr unsigned kSlots = 3;

    GpuFrameReader() = default;
    ~GpuFrameReader() { release(); }
    GpuFrameReader(const GpuFrameReader&) = delete;
    GpuFrameReader& operator=(const GpuFrameReader&) = delete;

    // dev and ctx are borrowed until detach().
    void attach(ID3D11Device* dev, ID3D11DeviceContext* ctx, Deliver deliver);
    void detach();
    bool hasDevice() const { return m_dev && m_ctx; }
    ID3D11Device* device() const { return m_dev; }

    // Needs a device. On failure no scaler is left open.
    bool openScaler(unsigned srcW, unsigned srcH, unsigned w, unsigned h, bool nv12);
    bool scale(ID3D11Texture2D* tex);        // Blt source -> scaled() (GPU)
    ID3D11Texture2D* scaled() const { return m_scaled; }

    bool queue(ID3D11Texture2D* src, ID3D11Device* dev, ID3D11DeviceContext* ctx,
               unsigned w, unsigned h, int dxgiFmt, long long gpts);
    bool readOldest(bool wait);              // false: the GPU is not done yet
    void flush();
    void drop() { m_readCount = 0; }
    unsigned queued() const { return m_readCount; }
    // Free the scaler, the staging textures and the sample memory.
    void release();

    void resetTiming() { m_timing = m_segTiming = {}; }
    void segmentOpened() { m_segTiming = {}; }
    const Timing& timing() const { return m_timing; }
    const Timing& segmentTiming() const { return m_segTiming; }

private:
    bool ensureStaging(ID3D11Device* dev, unsigned w, unsigned h, int dxgiFmt);
    void releaseStaging();
    void closeScaler();
    IMFMediaBuffer* takeBuffer(unsigned long bytes);   // pooled; caller releases

    ID3D11Device*        m_dev = nullptr;
    ID3D11DeviceContext* m_ctx = nullptr;
    Deliver              m_deliver;

    // Readback queue, oldest first, starting at m_readHead. Reading a texture
    // right after its copy waits for the whole GPU queue; one frame later the
    // copy is normally done. Emptied at every segment boundary, so a frame
    // never crosses into another file.
    std::array<ID3D11Texture2D*, kSlots> m_staging{};
    std::array<long long, kSlots> m_readPts{};
    unsigned m_readHead = 0;
    unsigned m_readCount = 0;
    Timing   m_timing;
    Timing   m_segTiming;
    // Sample memory reused between frames. A buffer is free again once ours is
    // its only reference.
    static constexpr size_t kPooledBuffers = 4;
    std::vector<IMFMediaBuffer*> m_buffers;
    unsigned long m_bufferBytes = 0;
    unsigned m_stgW = 0, m_stgH = 0;
    int      m_stgFmt = 0;

    // D3D11 VideoProcessor; all null without a scaler
    ID3D11VideoDevice*                m_vdev     = nullptr;
    ID3D11VideoContext*               m_vctx     = nullptr;
    ID3D11VideoProcessorEnumerator*   m_vpEnum   = nullptr;
    ID3D11VideoProcessor*             m_vp       = nullptr;
    ID3D11Texture2D*                  m_scaled   = nullptr;   // encode-size render target
    ID3D11VideoProcessorOutputView*   m_vpOut    = nullptr;
    bool m_scaleFailLogged = false;
};
