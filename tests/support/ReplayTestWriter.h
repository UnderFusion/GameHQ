#pragma once

#include <QSemaphore>
#include <mfreadwrite.h>

// Stack-owned sink for deterministic segment close and shutdown checks.
struct ReplayTestWriter final : IMFSinkWriter {
    QSemaphore slotReleased;
    bool finalized = false;
    HRESULT finalizeResult = S_OK;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { slotReleased.release(); return 0; }
    HRESULT STDMETHODCALLTYPE Finalize() override { finalized = true; return finalizeResult; }
    HRESULT STDMETHODCALLTYPE AddStream(IMFMediaType*, DWORD*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetInputMediaType(DWORD, IMFMediaType*, IMFAttributes*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE BeginWriting() override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE WriteSample(DWORD, IMFSample*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SendStreamTick(DWORD, LONGLONG) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE PlaceMarker(DWORD, void*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE NotifyEndOfSegment(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Flush(DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetServiceForStream(DWORD, REFGUID, REFIID, void**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetStatistics(DWORD, MF_SINK_WRITER_STATISTICS*) override { return E_NOTIMPL; }
};

// Stands in front of a real writer and completes the file only once told to, or
// reports that it could not.
struct GatedTestWriter final : IMFSinkWriter {
    IMFSinkWriter* real = nullptr;
    QSemaphore waiting;           // released when Finalize begins
    QSemaphore gate;              // Finalize goes on once this is released
    HRESULT failure = S_OK;
    bool timedOut = false;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override
    {
        if (real)
            real->Release();
        real = nullptr;
        return 0;
    }
    HRESULT STDMETHODCALLTYPE Finalize() override
    {
        waiting.release();
        timedOut = !gate.tryAcquire(1, 60000);
        const HRESULT result = real->Finalize();
        return FAILED(failure) ? failure : result;
    }
    HRESULT STDMETHODCALLTYPE AddStream(IMFMediaType* t, DWORD* i) override { return real->AddStream(t, i); }
    HRESULT STDMETHODCALLTYPE SetInputMediaType(DWORD i, IMFMediaType* t, IMFAttributes* a) override { return real->SetInputMediaType(i, t, a); }
    HRESULT STDMETHODCALLTYPE BeginWriting() override { return real->BeginWriting(); }
    HRESULT STDMETHODCALLTYPE WriteSample(DWORD i, IMFSample* s) override { return real->WriteSample(i, s); }
    HRESULT STDMETHODCALLTYPE SendStreamTick(DWORD i, LONGLONG t) override { return real->SendStreamTick(i, t); }
    HRESULT STDMETHODCALLTYPE PlaceMarker(DWORD i, void* c) override { return real->PlaceMarker(i, c); }
    HRESULT STDMETHODCALLTYPE NotifyEndOfSegment(DWORD i) override { return real->NotifyEndOfSegment(i); }
    HRESULT STDMETHODCALLTYPE Flush(DWORD i) override { return real->Flush(i); }
    HRESULT STDMETHODCALLTYPE GetServiceForStream(DWORD i, REFGUID s, REFIID r, void** o) override { return real->GetServiceForStream(i, s, r, o); }
    HRESULT STDMETHODCALLTYPE GetStatistics(DWORD i, MF_SINK_WRITER_STATISTICS* o) override { return real->GetStatistics(i, o); }
};
