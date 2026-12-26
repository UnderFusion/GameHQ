#include "input/SonyHidReader.h"
#include "core/ThreadName.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QVector>

#include <mutex>
#include <thread>

#include <windows.h>
// MinGW's HID headers ship without extern "C" guards (see RawInputApi.cpp).
extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}

namespace
{
constexpr USHORT kUsagePageGeneric = 0x01;
constexpr USHORT kUsageJoystick    = 0x04;
constexpr USHORT kUsageGamepad     = 0x05;
constexpr USHORT kUsageMultiAxis   = 0x08;

// A cancelled HID read normally completes at once. Nobody waits for it (the
// owner hands a still-running worker its Impl and returns), but one that
// takes longer than this is logged: it points at a misbehaving driver.
constexpr qint64 kSlowStopMs = 500;

QString win32Error(const char* what, DWORD code)
{
    return QStringLiteral("%1 failed (error %2)").arg(QLatin1String(what)).arg(code);
}
} // namespace

struct SonyHidReader::Impl {
    HANDLE file = INVALID_HANDLE_VALUE;
    HANDLE stopEvent = nullptr;
    HANDLE readEvent = nullptr;
    int reportLength = 0;
    SonyReportLayout::Family family = SonyReportLayout::Family::DualSense;
    Callbacks callbacks;
    std::thread worker;
    // Lifetime handshake with ~SonyHidReader. When the worker has not
    // finished yet, the owner marks it abandoned and hands it this Impl: the
    // kernel may still own `buffer`/`ov` on the worker's stack, so the thread
    // waits for the cancelled read and frees Impl itself.
    // Callbacks run under the mutex and never once abandoned, so none can
    // reach the owner after its destructor returned.
    std::mutex lifetimeMutex;
    bool finished = false;
    bool abandoned = false;

    ~Impl()
    {
        if (readEvent)
            CloseHandle(readEvent);
        if (stopEvent)
            CloseHandle(stopEvent);
        if (file != INVALID_HANDLE_VALUE)
            CloseHandle(file);
    }

    // Thread entry: run the read loop, then either mark it finished for the
    // owner to join or, when the owner already left, free the abandoned Impl.
    static void threadMain(Impl* self)
    {
        nameCurrentThread(L"GameHQ Sony HID");
        self->run();
        bool selfDelete = false;
        {
            std::lock_guard<std::mutex> lock(self->lifetimeMutex);
            self->finished = true;
            selfDelete = self->abandoned;
        }
        if (selfDelete)
            delete self;
    }

    void run()
    {
        QVector<unsigned char> buffer(reportLength);
        OVERLAPPED ov{};
        ov.hEvent = readEvent;
        QElapsedTimer clock;
        clock.start();
        quint64 lastSignature = 0;
        qint64 lastForwardMs = -kHeartbeatMs;
        QString failure;

        for (;;) {
            ResetEvent(readEvent);
            DWORD got = 0;
            if (!ReadFile(file, buffer.data(), DWORD(reportLength), nullptr, &ov)
                && GetLastError() != ERROR_IO_PENDING) {
                failure = win32Error("ReadFile", GetLastError());
                break;
            }
            const HANDLE waits[2] = {stopEvent, readEvent};
            const DWORD woke = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
            if (woke == WAIT_OBJECT_0) {
                // Requested stop: cancel exactly our read and wait for the
                // kernel to finish with the buffer before it goes away.
                QElapsedTimer cancel;
                cancel.start();
                CancelIoEx(file, &ov);
                GetOverlappedResult(file, &ov, &got, TRUE);
                if (cancel.elapsed() > kSlowStopMs)
                    qWarning() << "Gamepad: direct HID reader took" << cancel.elapsed()
                               << "ms to cancel its read after a stop";
                return;
            }
            if (woke != WAIT_OBJECT_0 + 1) {
                failure = win32Error("WaitForMultipleObjects", GetLastError());
                CancelIoEx(file, &ov);
                GetOverlappedResult(file, &ov, &got, TRUE);
                break;
            }
            if (!GetOverlappedResult(file, &ov, &got, FALSE)) {
                // ERROR_DEVICE_NOT_CONNECTED on unplug / Bluetooth drop.
                failure = win32Error("ReadFile completion", GetLastError());
                break;
            }
            if (got == 0)
                continue;

            const quint64 sig = SonyReportLayout::controlSignature(
                buffer.constData(), int(got), family);
            if (sig == 0)
                continue;   // not a state report we decode (feature/aux ids)
            const qint64 now = clock.elapsed();
            if (sig == lastSignature && now - lastForwardMs < kHeartbeatMs)
                continue;
            lastSignature = sig;
            lastForwardMs = now;
            std::lock_guard<std::mutex> lock(lifetimeMutex);
            if (abandoned)
                return;
            callbacks.report(QByteArray(reinterpret_cast<const char*>(buffer.constData()),
                                        int(got)));
        }
        std::lock_guard<std::mutex> lock(lifetimeMutex);
        if (callbacks.failed && !abandoned)
            callbacks.failed(failure);
    }
};

std::unique_ptr<SonyHidReader> SonyHidReader::open(const QString& devicePath,
                                                   SonyReportLayout::Family family,
                                                   Callbacks callbacks, QString* error)
{
    auto fail = [error](const QString& why) {
        if (error)
            *error = why;
        return std::unique_ptr<SonyHidReader>();
    };
    if (devicePath.isEmpty() || !callbacks.report)
        return fail(QStringLiteral("no device path"));

    auto impl = std::make_unique<Impl>();
    impl->family = family;
    impl->callbacks = std::move(callbacks);
    // GENERIC_READ only: no write access means no output/feature reports can
    // ever be sent through this handle. Share both ways so the game, Steam or
    // a remapper keep their own handles.
    impl->file = CreateFileW(reinterpret_cast<LPCWSTR>(devicePath.utf16()), GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OVERLAPPED, nullptr);
    if (impl->file == INVALID_HANDLE_VALUE)
        return fail(win32Error("CreateFile", GetLastError()));

    PHIDP_PREPARSED_DATA preparsed = nullptr;
    if (!HidD_GetPreparsedData(impl->file, &preparsed))
        return fail(win32Error("HidD_GetPreparsedData", GetLastError()));
    HIDP_CAPS caps{};
    const NTSTATUS status = HidP_GetCaps(preparsed, &caps);
    HidD_FreePreparsedData(preparsed);
    if (status != HIDP_STATUS_SUCCESS)
        return fail(QStringLiteral("HidP_GetCaps failed"));
    // Same collection filter as the Raw Input classifier: gamepad-class only.
    if (caps.UsagePage != kUsagePageGeneric
        || (caps.Usage != kUsageGamepad && caps.Usage != kUsageJoystick
            && caps.Usage != kUsageMultiAxis))
        return fail(QStringLiteral("not a gamepad collection"));
    if (caps.InputReportByteLength < 2)
        return fail(QStringLiteral("no input reports"));
    impl->reportLength = caps.InputReportByteLength;

    impl->stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    impl->readEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!impl->stopEvent || !impl->readEvent)
        return fail(win32Error("CreateEvent", GetLastError()));

    Impl* raw = impl.get();
    impl->worker = std::thread([raw] { Impl::threadMain(raw); });
    return std::unique_ptr<SonyHidReader>(new SonyHidReader(std::move(impl)));
}

SonyHidReader::SonyHidReader(std::unique_ptr<Impl> impl)
    : d(std::move(impl))
{
}

SonyHidReader::~SonyHidReader()
{
    // Runs on the GUI thread (DualSenseDevice drops readers on unplug, on a
    // source switch and in its destructor). It used to wait up to
    // 500 ms per reader for the worker, which stacked up when several
    // pads went away at once; now it never waits for the cancelled read. The
    // worker cancels it (CancelIoEx) as soon as it sees the stop event.
    SetEvent(d->stopEvent);
    if (!d->worker.joinable())
        return;
    {
        std::lock_guard<std::mutex> lock(d->lifetimeMutex);
        if (!d->finished) {
            // Hand Impl to the worker: the kernel may still own the read
            // buffer on its stack, so it frees Impl itself once the read is
            // done. Callbacks run under this mutex and check `abandoned`, so
            // none can reach the owner after this destructor returns.
            d->abandoned = true;
            d->worker.detach();
            static_cast<void>(d.release());
            return;
        }
    }
    // Already finished (it failed earlier, e.g. on unplug): it only has to
    // return from threadMain, so this join is immediate.
    d->worker.join();
}
