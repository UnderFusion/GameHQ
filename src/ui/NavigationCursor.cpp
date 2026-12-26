#include "ui/NavigationCursor.h"

#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QStyleHints>

namespace {
// Holding a modifier (Shift-click) or taking a Windows screenshot is not
// navigation and must not bring the ring back.
bool isNavigationKey(int key)
{
    switch (key) {
    case Qt::Key_Shift:
    case Qt::Key_Control:
    case Qt::Key_Alt:
    case Qt::Key_AltGr:
    case Qt::Key_Meta:
    case Qt::Key_CapsLock:
    case Qt::Key_NumLock:
    case Qt::Key_Print:
        return false;
    default:
        return true;
    }
}
}

NavigationCursor::NavigationCursor(QObject* parent) : QObject(parent) {}

void NavigationCursor::setTarget(QObject* target)
{
    if (m_target == target)
        return;
    if (m_target)
        m_target->removeEventFilter(this);
    m_target = target;
    m_pressed = false;
    if (m_target)
        m_target->installEventFilter(this);
    emit targetChanged();
}

bool NavigationCursor::eventFilter(QObject* watched, QEvent* event)
{
    if (watched != m_target)
        return false;
    switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick:
        if (static_cast<QMouseEvent*>(event)->button() != Qt::LeftButton)
            break;
        m_pressPosition = static_cast<QMouseEvent*>(event)->scenePosition();
        m_pressed = true;
        setVisible(false);
        break;
    case QEvent::TouchBegin:
        setVisible(false);
        break;
    case QEvent::MouseButtonRelease: {
        if (static_cast<QMouseEvent*>(event)->button() != Qt::LeftButton)
            break;
        const QPointF position = static_cast<QMouseEvent*>(event)->scenePosition();
        const bool inPlace = (position - m_pressPosition).manhattanLength()
                             < QGuiApplication::styleHints()->startDragDistance();
        if (m_pressed && inPlace)
            emit clicked(position.x(), position.y());
        m_pressed = false;
        break;
    }
    // A key that a shortcut takes, like Tab in a dialog, arrives only as this.
    case QEvent::ShortcutOverride:
    case QEvent::KeyPress:
        if (isNavigationKey(static_cast<QKeyEvent*>(event)->key()))
            setVisible(true);
        break;
    default:
        break;
    }
    return false;
}

void NavigationCursor::setVisible(bool visible)
{
    if (m_visible == visible)
        return;
    m_visible = visible;
    emit visibleChanged();
}
