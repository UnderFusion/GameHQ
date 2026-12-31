#include "ui/WindowChrome.h"

#include <QCoreApplication>
#include <QFile>
#include <QGuiApplication>
#include <QPlatformSurfaceEvent>
#include <QtEndian>

#include <shellapi.h>
#include <windowsx.h>

namespace {

constexpr wchar_t kChromeProperty[] = L"GameHQ.WindowChrome";

// The invisible resize border Windows adds around a sizable window, which is
// also how far a maximized window reaches past its monitor.
int resizeBorder(HWND hwnd)
{
    const UINT dpi = GetDpiForWindow(hwnd);
    return GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi)
         + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

// The pointer size chosen in Windows settings; 32 is the normal one.
int pointerBaseSize()
{
    DWORD size = 0;
    DWORD bytes = sizeof(size);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", L"CursorBaseSize",
                     RRF_RT_REG_DWORD, nullptr, &size, &bytes) != ERROR_SUCCESS)
        return 32;
    return qBound(32, int(size), 256);
}

// Loads the frame of a .cur file closest above `size` and scales it to exactly
// that, like Windows does for its own pointers.
HCURSOR loadCursor(const QString& path, int size)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return nullptr;
    const QByteArray data = file.readAll();
    constexpr qsizetype kHeader = 6;
    constexpr qsizetype kEntry = 16;
    if (data.size() < kHeader)
        return nullptr;
    const auto* bytes = reinterpret_cast<const uchar*>(data.constData());
    const int count = qFromLittleEndian<quint16>(bytes + 4);
    if (data.size() < kHeader + count * kEntry)
        return nullptr;
    const uchar* best = nullptr;
    int bestWidth = 0;
    for (int i = 0; i < count; ++i) {
        const uchar* entry = bytes + kHeader + i * kEntry;
        const int width = entry[0] == 0 ? 256 : entry[0];
        const bool better = !best || (bestWidth < size ? width > bestWidth
                                                       : width >= size && width < bestWidth);
        if (better) {
            best = entry;
            bestWidth = width;
        }
    }
    if (!best)
        return nullptr;
    const quint32 length = qFromLittleEndian<quint32>(best + 8);
    const quint32 offset = qFromLittleEndian<quint32>(best + 12);
    if (quint64(offset) + length > quint64(data.size()))
        return nullptr;
    // A cursor resource is the image with its hotspot in front.
    QByteArray resource(reinterpret_cast<const char*>(best + 4), 4);
    resource.append(data.constData() + offset, length);
    return static_cast<HCURSOR>(CreateIconFromResourceEx(
        reinterpret_cast<PBYTE>(resource.data()), DWORD(resource.size()), FALSE, 0x00030000,
        size, size, LR_DEFAULTCOLOR));
}

// An auto-hidden taskbar only slides in while a maximized window leaves its
// edge of the monitor free.
void leaveRoomForHiddenTaskbar(HWND hwnd, RECT& client)
{
    APPBARDATA state{};
    state.cbSize = sizeof(state);
    if (!(SHAppBarMessage(ABM_GETSTATE, &state) & ABS_AUTOHIDE))
        return;
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor))
        return;
    const auto hiddenAt = [&monitor](UINT edge) {
        APPBARDATA bar{};
        bar.cbSize = sizeof(bar);
        bar.uEdge = edge;
        bar.rc = monitor.rcMonitor;
        return SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &bar) != 0;
    };
    constexpr LONG kGap = 2;
    if (hiddenAt(ABE_TOP))
        client.top += kGap;
    if (hiddenAt(ABE_BOTTOM))
        client.bottom -= kGap;
    if (hiddenAt(ABE_LEFT))
        client.left += kGap;
    if (hiddenAt(ABE_RIGHT))
        client.right -= kGap;
}

// Minimize, maximize and restore also show a hidden window. One that was still
// queued when the window went to the tray would bring it back behind Qt's back:
// Qt keeps taking it for hidden, and the gallery stays empty.
bool showsWindow(WPARAM command)
{
    switch (command & 0xFFF0) {   // Windows uses the low four bits itself
    case SC_MINIMIZE:
    case SC_MAXIMIZE:
    case SC_RESTORE:
        return true;
    default:
        return false;
    }
}

bool holds(const QQuickItem* item, const QPointF& scenePosition)
{
    return item && item->isVisible() && item->isEnabled()
        && item->contains(item->mapFromScene(scenePosition));
}

}  // namespace

WindowChrome::WindowChrome(QObject* parent) : QObject(parent)
{
    QCoreApplication::instance()->installNativeEventFilter(this);
}

WindowChrome::~WindowChrome()
{
    if (auto* application = QCoreApplication::instance())
        application->removeNativeEventFilter(this);
    detach();
    dropHands();
}

void WindowChrome::setTarget(QWindow* target)
{
    if (m_target == target)
        return;
    if (m_target)
        m_target->removeEventFilter(this);
    detach();
    m_target = target;
    if (m_target) {
        m_target->installEventFilter(this);
        if (m_target->handle())
            attach();
    }
    emit targetChanged();
}

void WindowChrome::setCustom(bool custom)
{
    if (m_custom == custom)
        return;
    m_custom = custom;
    setMaximizeState(false, false);
    // Switching live keeps the window's outline where it is.
    applyFrame(Keep::WindowRect);
    emit customChanged();
}

void WindowChrome::minimize()
{
    if (m_hwnd)
        PostMessageW(m_hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
}

void WindowChrome::showAsLeft(QWindow* window)
{
    if (window->windowStates() & Qt::WindowMaximized)
        window->showMaximized();
    else
        window->show();
}

bool WindowChrome::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_target && event->type() == QEvent::PlatformSurface) {
        const auto type = static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType();
        if (type == QPlatformSurfaceEvent::SurfaceCreated)
            attach();
        else
            detach();
    }
    return QObject::eventFilter(watched, event);
}

void WindowChrome::attach()
{
    // Other platforms (the offscreen test one) have no native frame at all.
    if (QGuiApplication::platformName() != QLatin1String("windows"))
        return;
    m_hwnd = reinterpret_cast<HWND>(m_target->winId());
    m_zoomed = IsZoomed(m_hwnd);
    SetPropW(m_hwnd, kChromeProperty, this);
    m_qtProcedure = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
        m_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&WindowChrome::windowProcedure)));
    // Qt just placed the content at the saved position with a title bar above
    // it. The content stays there, or the window would creep up and grow by
    // the height of a title bar on every start.
    if (m_custom)
        applyFrame(Keep::ClientRect);
}

void WindowChrome::detach()
{
    if (m_hwnd && m_qtProcedure) {
        SetWindowLongPtrW(m_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(m_qtProcedure));
        RemovePropW(m_hwnd, kChromeProperty);
    }
    m_qtProcedure = nullptr;
    m_hwnd = nullptr;
}

void WindowChrome::applyFrame(Keep keep)
{
    if (!m_hwnd)
        return;
    m_zoomed = IsZoomed(m_hwnd);
    constexpr UINT kFlags = SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE;
    POINT before{};
    ClientToScreen(m_hwnd, &before);
    SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0,
                 kFlags | SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
    if (keep == Keep::ClientRect && !IsZoomed(m_hwnd) && !IsIconic(m_hwnd)) {
        POINT after{};
        ClientToScreen(m_hwnd, &after);
        RECT rect{};
        GetWindowRect(m_hwnd, &rect);
        rect.top += before.y - after.y;
        SetWindowPos(m_hwnd, nullptr, rect.left, rect.top, rect.right - rect.left,
                     rect.bottom - rect.top, kFlags);
    }
    remeasure();
}

// Qt measures the content against the frame it knew before a change and reads
// the new frame only afterwards; measuring once more settles it.
void WindowChrome::remeasure()
{
    if (!m_hwnd || IsIconic(m_hwnd))
        return;   // restoring it measures it again
    RECT client{};
    GetClientRect(m_hwnd, &client);
    SendMessageW(m_hwnd, WM_SIZE, IsZoomed(m_hwnd) ? SIZE_MAXIMIZED : SIZE_RESTORED,
                 MAKELPARAM(client.right, client.bottom));
}

LRESULT WindowChrome::calculateClientArea(const MSG& msg) const
{
    // Windows takes off the borders and the title bar; only the title bar is
    // given back.
    RECT& client = reinterpret_cast<NCCALCSIZE_PARAMS*>(msg.lParam)->rgrc[0];
    const LONG top = client.top;
    if (const LRESULT result = DefWindowProcW(msg.hwnd, msg.message, msg.wParam, msg.lParam))
        return result;
    client.top = top;
    if (IsZoomed(msg.hwnd)) {
        client.top += resizeBorder(msg.hwnd);
        leaveRoomForHiddenTaskbar(msg.hwnd, client);
    }
    return 0;
}

LRESULT WindowChrome::hitTest(LPARAM screenPosition) const
{
    POINT point{ GET_X_LPARAM(screenPosition), GET_Y_LPARAM(screenPosition) };
    ScreenToClient(m_hwnd, &point);
    RECT client{};
    GetClientRect(m_hwnd, &client);
    if (!PtInRect(&client, point))
        return DefWindowProcW(m_hwnd, WM_NCHITTEST, 0, screenPosition);

    // The top resize edge sat in the title bar; the other three are outside
    // the content as before.
    if (!IsZoomed(m_hwnd)) {
        const int border = resizeBorder(m_hwnd);
        if (point.y < border) {
            if (point.x < border)
                return HTTOPLEFT;
            return point.x >= client.right - border ? HTTOPRIGHT : HTTOP;
        }
    }
    const QPointF position = QPointF(point.x, point.y) / m_target->devicePixelRatio();
    if (holds(m_maximizeButton, position))
        return HTMAXBUTTON;
    for (const QVariant& area : m_dragAreas) {
        if (holds(area.value<QQuickItem*>(), position))
            return HTCAPTION;
    }
    return HTCLIENT;
}

void WindowChrome::showSystemMenu(LPARAM screenPosition) const
{
    const HMENU menu = GetSystemMenu(m_hwnd, FALSE);
    if (!menu)
        return;
    const bool zoomed = IsZoomed(m_hwnd);
    const auto enable = [menu](UINT command, bool enabled) {
        EnableMenuItem(menu, command, MF_BYCOMMAND | (enabled ? MF_ENABLED : MF_GRAYED));
    };
    enable(SC_RESTORE, zoomed);
    enable(SC_MOVE, !zoomed);
    enable(SC_SIZE, !zoomed);
    enable(SC_MINIMIZE, true);
    enable(SC_MAXIMIZE, !zoomed);
    enable(SC_CLOSE, true);
    SetMenuDefaultItem(menu, zoomed ? SC_RESTORE : SC_MAXIMIZE, FALSE);
    const UINT command = UINT(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                             GET_X_LPARAM(screenPosition),
                                             GET_Y_LPARAM(screenPosition), 0, m_hwnd, nullptr));
    if (command != 0)
        PostMessageW(m_hwnd, WM_SYSCOMMAND, command, 0);
}

void WindowChrome::setMaximizeState(bool hovered, bool pressed)
{
    if (m_maximizeHovered == hovered && m_maximizePressed == pressed)
        return;
    m_maximizeHovered = hovered;
    m_maximizePressed = pressed;
    emit maximizeStateChanged();
}

HCURSOR WindowChrome::hand(bool closed)
{
    const UINT dpi = GetDpiForWindow(m_hwnd);
    if (dpi != m_handDpi) {
        dropHands();
        const int size = MulDiv(pointerBaseSize(), int(dpi), 96);
        m_openHand = loadCursor(QStringLiteral(":/cursors/grab.cur"), size);
        m_closedHand = loadCursor(QStringLiteral(":/cursors/grabbing.cur"), size);
        m_handDpi = dpi;
    }
    return closed ? m_closedHand : m_openHand;
}

void WindowChrome::dropHands()
{
    for (HCURSOR* cursor : { &m_openHand, &m_closedHand }) {
        if (*cursor)
            DestroyCursor(*cursor);
        *cursor = nullptr;
    }
    m_handDpi = 0;
}

// The frame size goes through Qt's filter, because Qt reads the new margins from
// the answer it gets there.
bool WindowChrome::nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result)
{
    if (!m_custom || !m_hwnd || eventType != "windows_generic_MSG")
        return false;
    const MSG& msg = *static_cast<MSG*>(message);
    if (msg.hwnd != m_hwnd || msg.message != WM_NCCALCSIZE || !msg.wParam)
        return false;
    *result = calculateClientArea(msg);
    return true;
}

// Everything else is taken at the window itself: Qt keeps mouse messages, also
// those of the title bar, away from application-wide filters.
LRESULT CALLBACK WindowChrome::windowProcedure(HWND hwnd, UINT message, WPARAM wParam,
                                               LPARAM lParam)
{
    auto* chrome = static_cast<WindowChrome*>(GetPropW(hwnd, kChromeProperty));
    if (!chrome)
        return DefWindowProcW(hwnd, message, wParam, lParam);
    const WNDPROC qtProcedure = chrome->m_qtProcedure;
    LRESULT result = 0;
    if (message == WM_SYSCOMMAND && showsWindow(wParam) && !IsWindowVisible(hwnd))
        return 0;
    if (chrome->m_custom && chrome->m_target
        && chrome->handleMessage(MSG{ hwnd, message, wParam, lParam, 0, {} }, result))
        return result;
    return CallWindowProcW(qtProcedure, hwnd, message, wParam, lParam);
}

bool WindowChrome::handleMessage(const MSG& msg, LRESULT& result)
{
    switch (msg.message) {
    case WM_NCHITTEST:
        result = hitTest(msg.lParam);
        return true;
    case WM_SIZE:
        // The frame differs between a normal and a maximized window.
        if (msg.wParam != SIZE_MINIMIZED && m_zoomed != (msg.wParam == SIZE_MAXIMIZED)) {
            m_zoomed = !m_zoomed;
            QMetaObject::invokeMethod(this, &WindowChrome::remeasure, Qt::QueuedConnection);
        }
        return false;
    case WM_SETCURSOR:
        if (LOWORD(msg.lParam) != HTCAPTION && !m_moving)
            return false;
        if (const HCURSOR cursor = hand(m_moving)) {
            SetCursor(cursor);
            result = TRUE;
            return true;
        }
        return false;
    case WM_SETTINGCHANGE:
        if (!m_moving)
            dropHands();   // the pointer size may have changed
        return false;
    case WM_NCLBUTTONDOWN:
        if (msg.wParam == HTCAPTION) {
            // Windows moves the window inside this call and returns when the
            // button is released.
            m_moving = true;
            if (const HCURSOR cursor = hand(true))
                SetCursor(cursor);
            const QPointer<WindowChrome> alive(this);
            result = CallWindowProcW(m_qtProcedure, msg.hwnd, msg.message, msg.wParam, msg.lParam);
            if (alive) {
                m_moving = false;
                if (const HCURSOR cursor = m_hwnd ? hand(false) : nullptr)
                    SetCursor(cursor);
            }
            return true;
        }
        [[fallthrough]];
    case WM_NCLBUTTONDBLCLK:
        // Windows would draw its own old-style button here.
        if (msg.wParam != HTMAXBUTTON)
            return false;
        setMaximizeState(true, true);
        result = 0;
        return true;
    case WM_NCLBUTTONUP: {
        if (msg.wParam != HTMAXBUTTON)
            return false;
        const bool clicked = m_maximizePressed;
        setMaximizeState(true, false);
        result = 0;
        if (clicked)
            emit maximizeClicked();
        return true;
    }
    case WM_NCMOUSEMOVE:
        if (msg.wParam == HTMAXBUTTON) {
            TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE | TME_NONCLIENT, m_hwnd, 0 };
            TrackMouseEvent(&track);
            setMaximizeState(true, m_maximizePressed && (GetKeyState(VK_LBUTTON) & 0x8000));
        } else {
            setMaximizeState(false, false);
        }
        return false;
    case WM_NCMOUSELEAVE:
    case WM_MOUSEMOVE:
        setMaximizeState(false, false);
        return false;
    case WM_NCRBUTTONDOWN:
        if (msg.wParam != HTCAPTION)
            return false;
        result = 0;
        return true;
    case WM_NCRBUTTONUP:
        if (msg.wParam != HTCAPTION)
            return false;
        showSystemMenu(msg.lParam);
        result = 0;
        return true;
    default:
        return false;
    }
}
