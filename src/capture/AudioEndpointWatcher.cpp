#include "capture/AudioEndpointWatcher.h"
#include "capture/CaptureUtil.h"
#include "capture/wasapi_shims.h"

#include <windows.h>
#include <mmdeviceapi.h>

#include <QDebug>

#include <mutex>

struct AudioEndpointWatcher::State
{
    std::mutex mutex;
    QString deviceId;
    qint64 changedAtMs = 0;
    bool pending = false;

    void note(const QString& id, qint64 nowMs)
    {
        std::lock_guard<std::mutex> lock(mutex);
        deviceId = id;
        changedAtMs = nowMs;
        pending = true;
    }
};

class AudioEndpointWatcher::Client final : public IMMNotificationClient
{
public:
    explicit Client(std::shared_ptr<State> state) : m_state(std::move(state)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override
    {
        if (!out)
            return E_POINTER;
        if (IsEqualGUID(riid, __uuidof(IUnknown)) || IsEqualGUID(riid, __uuidof(IMMNotificationClient))) {
            *out = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&m_refs)); }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const LONG refs = InterlockedDecrement(&m_refs);
        if (refs == 0)
            delete this;
        return ULONG(refs);
    }

    // The console role is the one AudioCapture records.
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR id) override
    {
        if (flow == eRender && role == eConsole)
            m_state->note(id ? QString::fromWCharArray(id) : QString(), CaptureUtil::qpcNow100ns() / 10000);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

private:
    ~Client() = default;
    LONG m_refs = 1;
    std::shared_ptr<State> m_state;
};

AudioEndpointWatcher::AudioEndpointWatcher() : m_state(std::make_shared<State>()) {}

AudioEndpointWatcher::~AudioEndpointWatcher()
{
    stop();
}

bool AudioEndpointWatcher::start()
{
    if (m_client)
        return true;
    if (!CaptureUtil::ok("AudioEndpointWatcher", "CoCreateInstance(MMDeviceEnumerator)",
                         CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                          IID_IMMDeviceEnumerator, reinterpret_cast<void**>(&m_enumerator))))
        return false;
    m_client = new Client(m_state);
    if (CaptureUtil::ok("AudioEndpointWatcher", "RegisterEndpointNotificationCallback",
                        m_enumerator->RegisterEndpointNotificationCallback(m_client)))
        return true;
    m_client->Release();
    m_client = nullptr;
    m_enumerator->Release();
    m_enumerator = nullptr;
    return false;
}

void AudioEndpointWatcher::stop()
{
    if (!m_client)
        return;
    m_enumerator->UnregisterEndpointNotificationCallback(m_client);
    m_client->Release();
    m_client = nullptr;
    m_enumerator->Release();
    m_enumerator = nullptr;
}

std::optional<QString> AudioEndpointWatcher::takeChange(qint64 nowMs)
{
    std::lock_guard<std::mutex> lock(m_state->mutex);
    if (!m_state->pending || nowMs - m_state->changedAtMs < kSettleMs)
        return std::nullopt;
    m_state->pending = false;
    return m_state->deviceId;
}

void AudioEndpointWatcher::noteDefault(const QString& deviceId, qint64 nowMs)
{
    m_state->note(deviceId, nowMs);
}
