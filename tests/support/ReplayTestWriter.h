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
