#pragma once

#include <QObject>
#include <QPointF>
#include <QPointer>

// Whether the gallery window shows its keyboard/controller cursor ring.
//
// The ring belongs to keyboard and controller navigation. A mouse or touch
// press hides it; the next key press or controller command shows it again.
// Watching the window itself covers keys a focused control consumes (Tab) and
// presses that child items accept, neither of which QML handlers see reliably.
// Events are only observed, never consumed.
class NavigationCursor : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QObject* target READ target WRITE setTarget NOTIFY targetChanged)
    Q_PROPERTY(bool visible READ isVisible NOTIFY visibleChanged)
public:
    explicit NavigationCursor(QObject* parent = nullptr);

    QObject* target() const { return m_target; }
    void setTarget(QObject* target);
    bool isVisible() const { return m_visible; }

    // A controller command reached the window (it never arrives as a Qt event).
    Q_INVOKABLE void show() { setVisible(true); }

signals:
    void targetChanged();
    void visibleChanged();
    // A press released in place, in scene coordinates. Emitted before the
    // window delivers the release, so the layout is still the clicked one.
    void clicked(qreal x, qreal y);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void setVisible(bool visible);

    QPointer<QObject> m_target;
    QPointF m_pressPosition;
    bool m_pressed = false;
    bool m_visible = false;
};
