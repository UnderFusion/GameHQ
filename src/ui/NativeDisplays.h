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

// True when Qt lists exactly the monitors Windows has.
inline bool qtMatchesWindows()
{
    QSet<quintptr> qt;
    for (const QScreen* screen : QGuiApplication::screens())
        qt.insert(monitorOf(screen));
    const QSet<quintptr> native = windowsMonitors();
    return !native.isEmpty() && qt == native;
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
            SendMessageW(window, WM_DISPLAYCHANGE, search->depth, search->size);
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
            SendMessageW(reinterpret_cast<HWND>(qtWindow->winId()), WM_DISPLAYCHANGE, depth, size);
            return true;
        }
    }
    return false;
}

// A native (physical pixel) point as a logical point on the Qt screen for its
// monitor, so Qt places a popup on the monitor the point is on. Without a
// matching Qt screen the point is returned unchanged.
inline QPoint logicalFromNative(const QPoint& nativePoint)
{
    const HMONITOR monitor = MonitorFromPoint(POINT{ nativePoint.x(), nativePoint.y() },
                                              MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    const QScreen* screen = screenFor(monitor);
    if (!screen || !GetMonitorInfoW(monitor, &info))
        return nativePoint;
    const QRect nativeMonitor(QPoint(info.rcMonitor.left, info.rcMonitor.top),
                              QPoint(info.rcMonitor.right - 1, info.rcMonitor.bottom - 1));
    return WindowPlacement::nativeToLogical(nativePoint, nativeMonitor, screen->geometry());
}

}  // namespace NativeDisplays
