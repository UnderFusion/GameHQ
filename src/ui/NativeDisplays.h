#pragma once
// Windows' own view of the monitors, checked against Qt's (t60, t61).
//
// After a display sleeps, reconnects or switches HDR mode, Qt can miss the
// change and keep a screen list without that monitor: the owner's log shows Qt
// listing only the BenQ while the TV was the primary display. Everything Qt
// then converts between native and logical coordinates on that monitor uses
// the wrong screen, which put the tray menu on the other monitor and tied the
// main window to the wrong scale. These helpers notice that and make Qt read
// the displays again, through GameHQ's own windows only.
#include "core/WindowPlacement.h"

#include <QGuiApplication>
#include <QList>
#include <QPoint>
#include <QScreen>
#include <QSet>
#include <QWindow>
#include <QtGui/qscreen_platform.h>

#include <cwchar>
#include <iterator>

#include <windows.h>
#include <shellscalingapi.h>

namespace NativeDisplays {

inline quintptr monitorOf(const QScreen* screen)
{
    const auto* native = screen ? screen->nativeInterface<QNativeInterface::QWindowsScreen>() : nullptr;
    return native ? reinterpret_cast<quintptr>(native->handle()) : 0;
}

inline QScreen* screenFor(HMONITOR monitor)
{
    if (!monitor)
        return nullptr;
    for (QScreen* screen : QGuiApplication::screens()) {
        if (monitorOf(screen) == reinterpret_cast<quintptr>(monitor))
            return screen;
    }
    return nullptr;
}

inline QSet<quintptr> windowsMonitors()
{
    QSet<quintptr> monitors;
    EnumDisplayMonitors(nullptr, nullptr,
                        [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
                            reinterpret_cast<QSet<quintptr>*>(data)->insert(
                                reinterpret_cast<quintptr>(monitor));
                            return TRUE;
                        },
                        reinterpret_cast<LPARAM>(&monitors));
    return monitors;
}

// The scale Windows uses for a monitor now (1.75 = 175 %); 0 when unknown.
inline qreal nativeScaleOf(quintptr monitor)
{
    UINT dpiX = 0;
    UINT dpiY = 0;
    if (!monitor
        || FAILED(GetDpiForMonitor(reinterpret_cast<HMONITOR>(monitor), MDT_EFFECTIVE_DPI,
                                   &dpiX, &dpiY))
        || dpiX == 0)
        return 0;
    return qreal(dpiX) / 96.0;
}

// The scale Qt renders a screen at, when it is meant to equal Windows' own:
// with a rounding policy or a QT_*SCALE* override Qt deliberately differs, so
// there is nothing to compare (0).
inline qreal qtScaleOf(const QScreen* screen)
{
    if (!screen
        || QGuiApplication::highDpiScaleFactorRoundingPolicy()
               != Qt::HighDpiScaleFactorRoundingPolicy::PassThrough
        || qEnvironmentVariableIsSet("QT_SCALE_FACTOR")
        || qEnvironmentVariableIsSet("QT_SCREEN_SCALE_FACTORS")
        || qEnvironmentVariableIsSet("QT_ENABLE_HIGHDPI_SCALING")
        || qEnvironmentVariableIsSet("QT_USE_PHYSICAL_DPI"))
        return 0;
    return screen->devicePixelRatio();
}

// True when Qt lists exactly the monitors Windows has, each at the scale
// Windows uses for it now. A monitor that comes back from sleep can keep the
// handle Qt knows but not the scale Qt read on the way (wrong-size window).
inline bool qtMatchesWindows()
{
    QSet<quintptr> qt;
    for (const QScreen* screen : QGuiApplication::screens()) {
        const quintptr monitor = monitorOf(screen);
        qt.insert(monitor);
        const qreal qtScale = qtScaleOf(screen);
        const qreal nativeScale = nativeScaleOf(monitor);
        if (qtScale > 0 && nativeScale > 0 && qAbs(qtScale - nativeScale) > 0.01)
            return false;
    }
    const QSet<quintptr> native = windowsMonitors();
    return !native.isEmpty() && qt == native;
}

// Delivers WM_DISPLAYCHANGE without risking a hang. Qt creates these windows
// on the GUI thread, which is also the caller, so Windows runs the window
// procedure directly and no timeout applies. Should one ever belong to
// another thread, a plain SendMessageW would block the GUI thread for as long
// as that thread does not pump messages (aud3-p4); this gives up instead.
inline void sendDisplayChange(HWND window, WPARAM depth, LPARAM size)
{
    DWORD_PTR ignored = 0;
    SendMessageTimeoutW(window, WM_DISPLAYCHANGE, depth, size,
                        SMTO_NORMAL | SMTO_ABORTIFHUNG, 500, &ignored);
}

// Qt re-enumerates the monitors when its display observer receives
// WM_DISPLAYCHANGE. Sends it to this process's own Qt windows only, never to
// other programs. Returns whether a window was found.
inline bool askQtToReadDisplays()
{
    const DWORD self = GetCurrentProcessId();
    const HDC dc = GetDC(nullptr);
    const WPARAM depth = WPARAM(dc ? GetDeviceCaps(dc, BITSPIXEL) : 32);
    if (dc)
        ReleaseDC(nullptr, dc);
    const LPARAM size = MAKELPARAM(GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    // Qt's screen manager listens on a hidden top-level
    // "Qt<version>ScreenChangeObserverWindow", which is how the WM_DISPLAYCHANGE
    // broadcast reaches it.
    struct Search { DWORD self; WPARAM depth; LPARAM size; bool sent; } search{ self, depth, size, false };
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto* search = reinterpret_cast<Search*>(data);
        DWORD owner = 0;
        GetWindowThreadProcessId(window, &owner);
        if (owner != search->self)
            return TRUE;
        wchar_t name[128]{};
        GetClassNameW(window, name, int(std::size(name)));
        if (wcsstr(name, L"ScreenChangeObserverWindow")) {
            sendDisplayChange(window, search->depth, search->size);
            search->sent = true;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    const bool sent = search.sent;
    if (sent)
        return true;
    // Older layouts: every Qt window procedure handles it.
    for (QWindow* qtWindow : QGuiApplication::topLevelWindows()) {
        if (qtWindow->handle()) {
            sendDisplayChange(reinterpret_cast<HWND>(qtWindow->winId()), depth, size);
            return true;
        }
    }
    return false;
}

// Every screen Qt lists whose monitor Windows still knows, in native pixels
// (from Windows) and logical coordinates (from Qt).
inline QList<WindowPlacement::ScreenMapping> qtScreenMappings()
{
    QList<WindowPlacement::ScreenMapping> mappings;
    for (const QScreen* screen : QGuiApplication::screens()) {
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        const auto monitor = reinterpret_cast<HMONITOR>(monitorOf(screen));
        if (!monitor || !GetMonitorInfoW(monitor, &info))
            continue;
        mappings.append({ QRect(QPoint(info.rcMonitor.left, info.rcMonitor.top),
                                QPoint(info.rcMonitor.right - 1, info.rcMonitor.bottom - 1)),
                          screen->geometry() });
    }
    return mappings;
}

// Whether Qt lists the monitor a native point is on.
inline bool qtListsMonitorAt(const QPoint& nativePoint)
{
    return screenFor(MonitorFromPoint(POINT{ nativePoint.x(), nativePoint.y() },
                                      MONITOR_DEFAULTTONULL)) != nullptr;
}

// A native (physical pixel) point as a logical point Qt can place a popup at:
// on the point's own monitor when Qt lists it, otherwise at the nearest edge
// of the nearest screen Qt lists. None when Qt lists no usable screen.
inline std::optional<QPoint> logicalFromNative(const QPoint& nativePoint)
{
    return WindowPlacement::popupPoint(nativePoint, qtScreenMappings());
}

}  // namespace NativeDisplays
