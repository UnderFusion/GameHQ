#include "input/HidJoystick.h"

#include <algorithm>
#include <utility>

#include <windows.h>
#include <cfgmgr32.h>
// MinGW's HID headers ship without extern "C" guards (see RawInputApi.cpp).
extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}

namespace {
constexpr USAGE kPageGeneric = 0x01;
constexpr USAGE kPageButton = 0x09;
constexpr USAGE kUsageJoystick = 0x04;
constexpr USAGE kUsageGamepad = 0x05;
constexpr USAGE kUsageMultiAxis = 0x08;
constexpr USAGE kUsageX = 0x30;
constexpr USAGE kUsageY = 0x31;
constexpr USAGE kUsageHat = 0x39;

// Reports Windows keeps for us between two polls, and the most one poll takes.
// An 8000 Hz pad produces more; the oldest are then dropped, never the newest.
constexpr ULONG kReportQueue = 64;

struct FileHandle {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~FileHandle()
    {
        if (value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
    }
};

struct Preparsed {
    PHIDP_PREPARSED_DATA value = nullptr;
    ~Preparsed()
    {
        if (value)
            HidD_FreePreparsedData(value);
    }
};

bool isGameController(const HIDP_CAPS& caps)
{
    return caps.UsagePage == kPageGeneric
        && (caps.Usage == kUsageGamepad || caps.Usage == kUsageJoystick
            || caps.Usage == kUsageMultiAxis);
}

bool openCollection(const wchar_t* path, DWORD access, DWORD flags, FileHandle& file,
                    Preparsed& preparsed, HIDP_CAPS& caps)
{
    file.value = CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                             OPEN_EXISTING, flags, nullptr);
    return file.value != INVALID_HANDLE_VALUE
        && HidD_GetPreparsedData(file.value, &preparsed.value)
        && HidP_GetCaps(preparsed.value, &caps) == HIDP_STATUS_SUCCESS
        && isGameController(caps);
}

// The descriptor stores a full-width unsigned maximum as a negative number, and
// a field with a negative minimum is a signed one.
struct Range {
    qint64 value = 0;
    qint64 min = 0;
    qint64 max = 0;
};

Range fieldRange(quint32 raw, int bits, qint32 min, qint32 max)
{
    bits = std::clamp(bits, 1, 32);
    Range range{qint64(raw), min, max};
    if (max <= min) {
        range.min = std::max(min, 0);
        range.max = (qint64(1) << bits) - 1;
        if (range.min >= range.max)
            range.min = 0;
    } else if (min < 0 && raw >= (quint64(1) << (bits - 1))) {
        range.value -= qint64(1) << bits;
    }
    return range;
}
} // namespace

int HidJoystick::axisPosition(quint32 raw, int bits, qint32 min, qint32 max)
{
    const Range range = fieldRange(raw, bits, min, max);
    const qint64 value = std::clamp(range.value, range.min, range.max);
    return int((value - range.min) * kAxisMax / (range.max - range.min));
}

int HidJoystick::hatAngle(quint32 raw, int bits, qint32 min, qint32 max)
{
    const Range range = fieldRange(raw, bits, min, max);
    // Outside its range means "not pressed"; that is how HID describes a hat.
    if (range.value < range.min || range.value > range.max)
        return kHatCentered;
    return int((range.value - range.min) * 36000 / (range.max - range.min + 1));
}

void HidJoystick::sortCandidates(std::vector<Candidate>& list)
{
    std::stable_sort(list.begin(), list.end(), [](const Candidate& a, const Candidate& b) {
        if (a.xinput != b.xinput)
            return !a.xinput;
        return a.gamepad && !b.gamepad;
    });
}

std::vector<HidJoystick::Candidate> HidJoystick::candidates()
{
    std::vector<Candidate> found;
    GUID hid;
    HidD_GetHidGuid(&hid);
    std::vector<wchar_t> paths;
    CONFIGRET result = CR_BUFFER_SMALL;
    // The list can grow between the two calls while a device arrives.
    for (int attempt = 0; attempt < 3 && result == CR_BUFFER_SMALL; ++attempt) {
        ULONG chars = 0;
        if (CM_Get_Device_Interface_List_SizeW(&chars, &hid, nullptr,
                                               CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS)
            return found;
        paths.assign(std::max<ULONG>(chars, 1), L'\0');
        result = CM_Get_Device_Interface_ListW(&hid, nullptr, paths.data(), ULONG(paths.size()),
                                               CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    }
    if (result != CR_SUCCESS)
        return found;

    for (const wchar_t* path = paths.data(); *path; path += wcslen(path) + 1) {
        FileHandle file;
        Preparsed preparsed;
        HIDP_CAPS caps{};
        HIDD_ATTRIBUTES attributes{};
        attributes.Size = sizeof(attributes);
        // No access rights: enough for the descriptor, and it works while
        // another program holds the device.
        if (!openCollection(path, 0, 0, file, preparsed, caps)
            || !HidD_GetAttributes(file.value, &attributes))
            continue;
        Candidate candidate;
        candidate.path = QString::fromWCharArray(path);
        candidate.vendorId = attributes.VendorID;
        candidate.productId = attributes.ProductID;
        candidate.gamepad = caps.Usage == kUsageGamepad;
        candidate.xinput = candidate.path.contains(QLatin1String("IG_"), Qt::CaseInsensitive);
        found.push_back(std::move(candidate));
    }
    sortCandidates(found);
    return found;
}

struct HidJoystick::Impl {
    struct Field {
        bool present = false;
        USAGE usage = 0;
        int bits = 0;
        qint32 min = 0;
        qint32 max = 0;
    };

    FileHandle file;
    Preparsed preparsed;
    HANDLE event = nullptr;
    OVERLAPPED read{};
    bool pending = false;
    std::vector<char> report;
    std::vector<USAGE> pressed;
    Field x, y, hat;
    State state;

    ~Impl()
    {
        if (pending) {
            // The kernel owns the buffer until the read has really ended.
            CancelIoEx(file.value, &read);
            DWORD got = 0;
            GetOverlappedResult(file.value, &read, &got, TRUE);
        }
        if (event)
            CloseHandle(event);
    }

    Field field(USAGE usage) const
    {
        HIDP_VALUE_CAPS caps{};
        USHORT count = 1;
        const NTSTATUS status = HidP_GetSpecificValueCaps(HidP_Input, kPageGeneric, 0, usage,
                                                          &caps, &count, preparsed.value);
        // Several matching fields are fine: the first one is the main stick.
        if ((status != HIDP_STATUS_SUCCESS && status != HIDP_STATUS_BUFFER_TOO_SMALL) || !count)
            return {};
        return {true, usage, caps.BitSize, caps.LogicalMin, caps.LogicalMax};
    }

    // False when this report does not carry the field: its last value stands.
    bool value(const Field& from, ULONG& out)
    {
        return from.present
            && HidP_GetUsageValue(HidP_Input, kPageGeneric, 0, from.usage, &out, preparsed.value,
                                  report.data(), ULONG(report.size())) == HIDP_STATUS_SUCCESS;
    }

    // False for a report that carries none of the controls (battery, motion).
    bool decode()
    {
        bool any = false;
        ULONG count = ULONG(pressed.size());
        if (count
            && HidP_GetUsages(HidP_Input, kPageButton, 0, pressed.data(), &count, preparsed.value,
                              report.data(), ULONG(report.size())) == HIDP_STATUS_SUCCESS) {
            state.buttons = 0;
            for (ULONG i = 0; i < count; ++i) {
                if (pressed[i] >= 1 && pressed[i] <= 32)
                    state.buttons |= 1u << (pressed[i] - 1);
            }
            any = true;
        }
        ULONG raw = 0;
        if (value(x, raw)) {
            state.x = axisPosition(raw, x.bits, x.min, x.max);
            any = true;
        }
        if (value(y, raw)) {
            state.y = axisPosition(raw, y.bits, y.min, y.max);
            any = true;
        }
        if (value(hat, raw)) {
            state.hat = hatAngle(raw, hat.bits, hat.min, hat.max);
            any = true;
        }
        return any;
    }

    bool startRead()
    {
        std::fill(report.begin(), report.end(), '\0');
        ResetEvent(event);
        read = {};
        read.hEvent = event;
        pending = ReadFile(file.value, report.data(), DWORD(report.size()), nullptr, &read)
            || GetLastError() == ERROR_IO_PENDING;
        return pending;
    }
};

std::unique_ptr<HidJoystick> HidJoystick::open(const QString& path)
{
    auto impl = std::make_unique<Impl>();
    HIDP_CAPS caps{};
    if (!openCollection(reinterpret_cast<const wchar_t*>(path.utf16()), GENERIC_READ,
                        FILE_FLAG_OVERLAPPED, impl->file, impl->preparsed, caps)
        || caps.InputReportByteLength < 2)
        return {};
    impl->event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!impl->event)
        return {};
    HidD_SetNumInputBuffers(impl->file.value, kReportQueue);
    impl->report.resize(caps.InputReportByteLength);
    impl->pressed.resize(HidP_MaxUsageListLength(HidP_Input, kPageButton, impl->preparsed.value));
    impl->x = impl->field(kUsageX);
    impl->y = impl->field(kUsageY);
    impl->hat = impl->field(kUsageHat);
    return std::unique_ptr<HidJoystick>(new HidJoystick(std::move(impl)));
}

HidJoystick::HidJoystick(std::unique_ptr<Impl> impl)
    : d(std::move(impl))
{
}

HidJoystick::~HidJoystick() = default;

bool HidJoystick::poll(const std::function<void(const State&)>& received)
{
    for (ULONG taken = 0; taken < kReportQueue; ++taken) {
        if (!d->pending && !d->startRead())
            return false;
        DWORD got = 0;
        if (!GetOverlappedResult(d->file.value, &d->read, &got, FALSE)) {
            if (GetLastError() == ERROR_IO_INCOMPLETE)
                return true;
            d->pending = false;
            return false;
        }
        d->pending = false;
        if (got && d->decode())
            received(d->state);
    }
    return true;
}
