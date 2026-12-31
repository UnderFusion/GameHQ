#pragma once

#include <QAbstractNativeEventFilter>
#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QVariantList>
#include <QWindow>

#include <windows.h>

// Lets the gallery window draw its own frame (theme.window_style) while it
// stays an ordinary Windows window.
//
// Only the title bar goes: the client area grows over it, and the window keeps
// its system style, so moving, edge snapping, resizing, the shadow, rounded
// corners and the minimize/maximize animations are still done by Windows. QML
// names the areas that act as the title bar and the maximize button; the hit
// test reports them to Windows, which also brings up the snap menu.
class WindowChrome : public QObject, public QAbstractNativeEventFilter
{
    Q_OBJECT
    Q_PROPERTY(QWindow* target READ target WRITE setTarget NOTIFY targetChanged)
    // True while GameHQ draws the frame, false for the Windows title bar.
    Q_PROPERTY(bool custom READ isCustom WRITE setCustom NOTIFY customChanged)
    // Items that move the window. Controls inside them must be left out.
    Q_PROPERTY(QVariantList dragAreas MEMBER m_dragAreas NOTIFY dragAreasChanged)
    Q_PROPERTY(QQuickItem* maximizeButton MEMBER m_maximizeButton NOTIFY maximizeButtonChanged)
    // Windows owns the pointer over the maximize button (snap menu), so QML
    // gets its hover, press and click from here.
    Q_PROPERTY(bool maximizeHovered READ maximizeHovered NOTIFY maximizeStateChanged)
    Q_PROPERTY(bool maximizePressed READ maximizePressed NOTIFY maximizeStateChanged)
public:
    explicit WindowChrome(QObject* parent = nullptr);
    ~WindowChrome() override;

    QWindow* target() const { return m_target; }
    void setTarget(QWindow* target);
    bool isCustom() const { return m_custom; }
    void setCustom(bool custom);
    bool maximizeHovered() const { return m_maximizeHovered; }
    bool maximizePressed() const { return m_maximizePressed; }

    // Minimizes the way the Windows title bar does. QWindow::showMinimized()
    // forgets that the window was maximized, and shows it again when it is
    // hidden to the tray meanwhile: it then stays in the taskbar while Qt takes
    // it for hidden, and comes back with an empty gallery.
    Q_INVOKABLE void minimize();

    // Shows the window the way it was left. QWindow::show() alone would bring
    // a maximized one back at its normal size.
    static void showAsLeft(QWindow* window);

    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override;

signals:
    void targetChanged();
    void customChanged();
    void dragAreasChanged();
    void maximizeButtonChanged();
    void maximizeStateChanged();
    void maximizeClicked();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum class Keep { WindowRect, ClientRect };
    static LRESULT CALLBACK windowProcedure(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
    // Handles a message of the target window; false leaves it to Qt.
    bool handleMessage(const MSG& msg, LRESULT& result);
    void attach();
    void detach();
    void applyFrame(Keep keep);
    void remeasure();
    LRESULT calculateClientArea(const MSG& msg) const;
    LRESULT hitTest(LPARAM screenPosition) const;
    void showSystemMenu(LPARAM screenPosition) const;
    void setMaximizeState(bool hovered, bool pressed);
    HCURSOR hand(bool closed);
    void dropHands();

    QPointer<QWindow> m_target;
    QVariantList m_dragAreas;
    QPointer<QQuickItem> m_maximizeButton;
    HWND m_hwnd = nullptr;
    WNDPROC m_qtProcedure = nullptr;
    HCURSOR m_openHand = nullptr;
    HCURSOR m_closedHand = nullptr;
    UINT m_handDpi = 0;
    bool m_custom = false;
    bool m_moving = false;
    bool m_zoomed = false;
    bool m_maximizeHovered = false;
    bool m_maximizePressed = false;
};
