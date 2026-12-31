// The gallery window's own frame, against real Win32 windows. The windows are
// created but never shown: Windows answers the same messages for them.
#include "ui/WindowChrome.h"

#include <QQuickItem>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QTest>

#include <memory>

namespace {

struct Frame
{
    RECT window{};
    RECT client{};   // in screen coordinates
};

Frame frameOf(HWND hwnd)
{
    Frame frame;
    GetWindowRect(hwnd, &frame.window);
    GetClientRect(hwnd, &frame.client);
    MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&frame.client), 2);
    return frame;
}

int resizeBorder(HWND hwnd)
{
    const UINT dpi = GetDpiForWindow(hwnd);
    return GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi)
         + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

}  // namespace

class WindowChromeTest : public QObject
{
    Q_OBJECT
    std::unique_ptr<QQuickWindow> m_window;
    std::unique_ptr<WindowChrome> m_chrome;
    QQuickItem* m_drag = nullptr;
    QQuickItem* m_maximize = nullptr;
    HWND m_hwnd = nullptr;

    static constexpr QRect kSaved{ 200, 200, 900, 600 };

    void open(bool custom)
    {
        m_window = std::make_unique<QQuickWindow>();
        m_window->setFlags(Qt::Window);
        m_window->setGeometry(kSaved);
        m_drag = new QQuickItem(m_window->contentItem());
        m_drag->setSize(QSizeF(900, 60));
        m_maximize = new QQuickItem(m_window->contentItem());
        m_maximize->setPosition(QPointF(800, 20));
        m_maximize->setSize(QSizeF(36, 32));
        m_chrome = std::make_unique<WindowChrome>();
        m_chrome->setProperty("dragAreas", QVariantList{ QVariant::fromValue(m_drag) });
        m_chrome->setProperty("maximizeButton", QVariant::fromValue(m_maximize));
        m_chrome->setCustom(custom);
        m_chrome->setTarget(m_window.get());
        m_window->create();
        m_hwnd = reinterpret_cast<HWND>(m_window->winId());
        QVERIFY(IsWindow(m_hwnd));
        QVERIFY(!IsWindowVisible(m_hwnd));
    }
    // Qt's idea of the content must match what Windows really gives it.
    void verifyQtAgrees()
    {
        QCoreApplication::processEvents();
        const Frame frame = frameOf(m_hwnd);
        const qreal scale = m_window->devicePixelRatio();
        // Qt rounds to whole logical pixels.
        const auto agrees = [scale](int logical, LONG native) {
            return qAbs(logical * scale - native) < scale;
        };
        QVERIFY2(agrees(m_window->width(), frame.client.right - frame.client.left)
                     && agrees(m_window->height(), frame.client.bottom - frame.client.top),
                 qPrintable(QStringLiteral("Qt %1x%2, Windows %3x%4 at %5")
                                .arg(m_window->width()).arg(m_window->height())
                                .arg(frame.client.right - frame.client.left)
                                .arg(frame.client.bottom - frame.client.top).arg(scale)));
    }
    LPARAM at(qreal x, qreal y) const
    {
        const qreal scale = m_window->devicePixelRatio();
        POINT point{ LONG(x * scale), LONG(y * scale) };
        ClientToScreen(m_hwnd, &point);
        return MAKELPARAM(point.x, point.y);
    }
    LRESULT hit(qreal x, qreal y) const { return SendMessageW(m_hwnd, WM_NCHITTEST, 0, at(x, y)); }

private slots:
    void initTestCase()
    {
        if (QGuiApplication::platformName() != QLatin1String("windows"))
            QSKIP("needs the native windows platform");
    }
    void cleanup()
    {
        m_chrome.reset();
        m_window.reset();
    }

    void contentReopensWhereItWasSaved_data()
    {
        QTest::addColumn<bool>("custom");
        QTest::newRow("own frame") << true;
        QTest::newRow("Windows title bar") << false;
    }
    // The saved rectangle is the content's. Without care the window would move
    // up and grow by one title bar on every start.
    void contentReopensWhereItWasSaved()
    {
        QFETCH(bool, custom);
        open(custom);
        verifyQtAgrees();
        QCOMPARE(m_window->geometry(), kSaved);
        const Frame frame = frameOf(m_hwnd);
        QCOMPARE(frame.client.top == frame.window.top, custom);
        // The side borders stay: Windows resizes and shadows the window there.
        QVERIFY(frame.client.left > frame.window.left);
        QVERIFY(frame.client.bottom < frame.window.bottom);
    }

    void switchingLiveKeepsTheOutline()
    {
        open(true);
        const RECT outline = frameOf(m_hwnd).window;
        for (const bool custom : { false, true, false }) {
            m_chrome->setCustom(custom);
            verifyQtAgrees();
            const Frame frame = frameOf(m_hwnd);
            QVERIFY(EqualRect(&frame.window, &outline));
            QCOMPARE(frame.client.top == frame.window.top, custom);
        }
    }

    void windowsLearnsTheTitleBarParts()
    {
        open(true);
        QCOMPARE(hit(300, 40), HTCAPTION);
        QCOMPARE(hit(810, 30), HTMAXBUTTON);   // wins over the drag area under it
        QCOMPARE(hit(300, 300), HTCLIENT);
        QCOMPARE(hit(300, 1), HTTOP);
        QCOMPARE(hit(1, 1), HTTOPLEFT);
        QCOMPARE(hit(899, 1), HTTOPRIGHT);
        QCOMPARE(hit(-3, 300), HTLEFT);
        QCOMPARE(hit(300, 603), HTBOTTOM);
        m_drag->setVisible(false);
        QCOMPARE(hit(300, 40), HTCLIENT);
    }

    void windowsTitleBarIsLeftAlone()
    {
        open(false);
        QCOMPARE(hit(300, 40), HTCLIENT);
        QCOMPARE(hit(300, -12), HTCAPTION);
    }

    // A maximized window reaches past the monitor by its resize border; the
    // content must not.
    void maximizedContentStaysOnTheMonitor()
    {
        open(true);
        SetWindowLongPtrW(m_hwnd, GWL_STYLE, GetWindowLongPtrW(m_hwnd, GWL_STYLE) | WS_MAXIMIZE);
        const Frame before = frameOf(m_hwnd);
        NCCALCSIZE_PARAMS params{};
        params.rgrc[0] = before.window;
        SendMessageW(m_hwnd, WM_NCCALCSIZE, TRUE, reinterpret_cast<LPARAM>(&params));
        const int inset = int(params.rgrc[0].top - before.window.top);
        // An auto-hidden taskbar at the top takes 2 px more.
        QVERIFY2(inset >= resizeBorder(m_hwnd) && inset <= resizeBorder(m_hwnd) + 2,
                 qPrintable(QString::number(inset)));
        QCOMPARE(hit(300, 1), HTCAPTION);   // nothing to resize at the top edge
        SetWindowLongPtrW(m_hwnd, GWL_STYLE, GetWindowLongPtrW(m_hwnd, GWL_STYLE) & ~WS_MAXIMIZE);
    }

    void maximizeButtonClicksOnce()
    {
        open(true);
        QSignalSpy clicks(m_chrome.get(), &WindowChrome::maximizeClicked);
        SendMessageW(m_hwnd, WM_NCMOUSEMOVE, HTMAXBUTTON, at(810, 30));
        QVERIFY(m_chrome->maximizeHovered());
        SendMessageW(m_hwnd, WM_NCLBUTTONDOWN, HTMAXBUTTON, at(810, 30));
        QVERIFY(m_chrome->maximizePressed());
        SendMessageW(m_hwnd, WM_NCLBUTTONUP, HTMAXBUTTON, at(810, 30));
        QCOMPARE(clicks.count(), 1);
        // A release that did not start on the button is not a click.
        SendMessageW(m_hwnd, WM_NCLBUTTONUP, HTMAXBUTTON, at(810, 30));
        QCOMPARE(clicks.count(), 1);
        SendMessageW(m_hwnd, WM_NCMOUSELEAVE, 0, 0);
        QVERIFY(!m_chrome->maximizeHovered());
    }

    // Windows itself has to minimize: hiding to the tray and coming back
    // maximized both depend on it. Taken off the queue, so nothing is shown.
    void minimizeIsLeftToWindows()
    {
        open(true);
        m_chrome->minimize();
        MSG message{};
        QVERIFY(PeekMessageW(&message, m_hwnd, WM_SYSCOMMAND, WM_SYSCOMMAND, PM_REMOVE));
        QCOMPARE(message.wParam, WPARAM(SC_MINIMIZE));
        QVERIFY(!(m_window->windowStates() & Qt::WindowMinimized));
    }

    // A monitor waking up, or another one, can have a different scale.
    void contentFitsAfterAScaleChange()
    {
        open(true);
        const UINT dpi = GetDpiForWindow(m_hwnd);
        for (const UINT other : { dpi == 96 ? 168u : 96u, dpi }) {
            RECT suggested = frameOf(m_hwnd).window;
            suggested.right += 40;
            SendMessageW(m_hwnd, WM_DPICHANGED, MAKEWPARAM(other, other),
                         reinterpret_cast<LPARAM>(&suggested));
            verifyQtAgrees();
        }
    }

    // Commands still queued when the window goes to the tray must not show it
    // again: Qt would go on taking it for hidden, with an empty gallery.
    void lateCommandsLeaveAHiddenWindowHidden()
    {
        for (const bool custom : { true, false }) {
            open(custom);
            for (const WPARAM command : { SC_MINIMIZE, SC_MAXIMIZE, SC_RESTORE }) {
                SendMessageW(m_hwnd, WM_SYSCOMMAND, command, 0);
                QVERIFY(!IsWindowVisible(m_hwnd));
                QVERIFY(!IsIconic(m_hwnd) && !IsZoomed(m_hwnd));
            }
            cleanup();
        }
    }

    // The hand is a pointer, not a picture: the size Windows uses for its own.
    void dragHandIsPointerSized()
    {
        open(true);
        const HCURSOR previous = SetCursor(nullptr);
        QCOMPARE(SendMessageW(m_hwnd, WM_SETCURSOR, reinterpret_cast<WPARAM>(m_hwnd),
                              MAKELPARAM(HTCAPTION, WM_MOUSEMOVE)), LRESULT(TRUE));
        const HCURSOR hand = GetCursor();
        SetCursor(previous);
        QVERIFY(hand);
        ICONINFO info{};
        QVERIFY(GetIconInfo(hand, &info));
        BITMAP bitmap{};
        GetObjectW(info.hbmColor ? info.hbmColor : info.hbmMask, sizeof(bitmap), &bitmap);
        DeleteObject(info.hbmColor);
        DeleteObject(info.hbmMask);
        DWORD base = 32;
        DWORD bytes = sizeof(base);
        RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", L"CursorBaseSize",
                     RRF_RT_REG_DWORD, nullptr, &base, &bytes);
        const int size = MulDiv(qBound(32, int(base), 256), int(GetDpiForWindow(m_hwnd)), 96);
        QCOMPARE(int(bitmap.bmWidth), size);
        // The fingertips' hotspot scales along: 10 of 32.
        QVERIFY(qAbs(int(info.xHotspot) - size * 10 / 32) <= 1);
        QVERIFY(!info.fIcon);
    }
};

QTEST_MAIN(WindowChromeTest)
#include "tst_windowchrome.moc"
