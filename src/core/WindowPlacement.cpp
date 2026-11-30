#include "core/WindowPlacement.h"

#include <QtGlobal>

namespace {

// A stored size of 0 (or a negative one from a hand-edited config) means "no
// usable size"; anything smaller than the window's minimum would open a window
// the layout cannot draw.
QSize resolveSize(const WindowPlacement::Saved& saved, const QSize& defaultSize,
                  const QSize& minimumSize)
{
    const QSize size(saved.width > 0 ? saved.width : defaultSize.width(),
                     saved.height > 0 ? saved.height : defaultSize.height());
    return size.expandedTo(minimumSize);
}

}  // namespace

bool WindowPlacement::scaleIsStale(const Display& display)
{
    // Scales are DPI / 96; anything within 1 % is the same scale.
    return display.qtScale > 0 && display.nativeScale > 0
        && qAbs(display.qtScale - display.nativeScale) > 0.01;
}

bool WindowPlacement::isReachable(const QRect& rect, const QList<QRect>& screens)
{
    for (const QRect& screen : screens) {
        const QRect visible = rect.intersected(screen);
        if (visible.width() >= kMinVisibleWidth && visible.height() >= kMinVisibleHeight)
            return true;
    }
    return false;
}

QRect WindowPlacement::restore(const Saved& saved, const QList<QRect>& screens,
                               const QRect& fallbackScreen, const QSize& defaultSize,
                               const QSize& minimumSize)
{
    const QSize size = resolveSize(saved, defaultSize, minimumSize);

    if (saved.x != kUnsetCoordinate && saved.y != kUnsetCoordinate) {
        const QRect restored(QPoint(saved.x, saved.y), size);
        // Partly off the edge is still the user's own window: only a rectangle
        // that no screen can show is moved.
        if (isReachable(restored, screens))
            return restored;
    }

    if (!fallbackScreen.isValid())
        return QRect(QPoint(0, 0), size);   // headless / no screens: nothing to centre on

    // Recovery: centre on the fallback screen. The saved size survives unless
    // the screen is too small for it, in which case filling the screen beats
    // opening with edges nobody can reach.
    const QSize recovered = size.boundedTo(fallbackScreen.size());
    const int x = fallbackScreen.x() + (fallbackScreen.width() - recovered.width()) / 2;
    const int y = fallbackScreen.y() + (fallbackScreen.height() - recovered.height()) / 2;
    return QRect(QPoint(x, y), recovered);
}

QPoint WindowPlacement::nativeToLogical(const QPoint& nativePoint, const QRect& nativeMonitor,
                                       const QRect& logicalScreen)
{
    if (nativeMonitor.width() <= 0 || nativeMonitor.height() <= 0 || logicalScreen.isEmpty())
        return nativePoint;
    const QPoint offset = nativePoint - nativeMonitor.topLeft();
    const qint64 x = qint64(offset.x()) * logicalScreen.width() / nativeMonitor.width();
    const qint64 y = qint64(offset.y()) * logicalScreen.height() / nativeMonitor.height();
    const QPoint mapped = logicalScreen.topLeft() + QPoint(int(x), int(y));
    // A point on the monitor's last pixel row stays on the screen.
    return QPoint(qBound(logicalScreen.left(), mapped.x(), logicalScreen.right()),
                  qBound(logicalScreen.top(), mapped.y(), logicalScreen.bottom()));
}

std::optional<QPoint> WindowPlacement::popupPoint(const QPoint& nativePoint,
                                                 const QList<ScreenMapping>& screens)
{
    const ScreenMapping* nearest = nullptr;
    qint64 nearestDistance = std::numeric_limits<qint64>::max();
    QPoint nearestPoint;
    for (const ScreenMapping& screen : screens) {
        if (screen.nativeMonitor.isEmpty() || screen.logicalScreen.isEmpty())
            continue;
        const QRect& monitor = screen.nativeMonitor;
        const QPoint clamped(qBound(monitor.left(), nativePoint.x(), monitor.right()),
                             qBound(monitor.top(), nativePoint.y(), monitor.bottom()));
        const qint64 dx = clamped.x() - nativePoint.x();
        const qint64 dy = clamped.y() - nativePoint.y();
        const qint64 distance = dx * dx + dy * dy;
        if (distance < nearestDistance) {
            nearest = &screen;
            nearestDistance = distance;
            nearestPoint = clamped;
        }
    }
    if (!nearest)
        return std::nullopt;
    return nativeToLogical(nearestPoint, nearest->nativeMonitor, nearest->logicalScreen);
}

namespace {

int displayFor(const QList<WindowPlacement::Display>& displays, quintptr monitor)
{
    if (monitor == 0)
        return -1;
    for (int i = 0; i < displays.size(); ++i) {
        if (displays.at(i).monitor == monitor)
            return i;
    }
    return -1;
}

int displayNamed(const QList<WindowPlacement::Display>& displays, const QString& name)
{
    if (name.isEmpty())
        return -1;
    for (int i = 0; i < displays.size(); ++i) {
        if (displays.at(i).name.compare(name, Qt::CaseInsensitive) == 0)
            return i;
    }
    return -1;
}

}  // namespace

WindowPlacement::Settlement WindowPlacement::settle(const QRect& current,
                                                    const QList<Display>& displays,
                                                    const NativeWindow& native, int qtDisplay,
                                                    const QSize& minimumSize)
{
    Settlement result;
    result.geometry = current;
    if (native.monitor != 0) {
        const int on = displayFor(displays, native.monitor);
        if (on < 0) {
            // Qt lists no display with this handle: the monitor was just
            // (re)connected, or Qt kept a stale handle for it. Its rectangles
            // cannot be trusted; leave the window where the user put it.
            result.action = Settle::RefreshScreens;
            result.display = displayNamed(displays, native.monitorName);
            return result;
        }
        result.display = on;
        if (qtDisplay != on) {
            // Geometry and scale are measured against the wrong display until
            // Qt ties the window to the one it is on.
            result.action = Settle::FixScreen;
            return result;
        }
        if (scaleIsStale(displays.at(on))) {
            // The monitor came back (sleep, reconnect, HDR switch) and Qt kept
            // the scale it read on the way: everything is drawn at the wrong
            // size and measured in the wrong units until Qt reads it again.
            result.action = Settle::RefreshScale;
            return result;
        }
        const QRect work = displays.at(on).workArea;
        const bool tooSmall = current.width() < minimumSize.width()
            || current.height() < minimumSize.height();
        if (!tooSmall && isReachable(current, { work }))
            return result;
        // Repair on the monitor it is on, never on another one.
        const QRect repaired = repair(current, { work }, work, minimumSize);
        if (repaired == current)
            return result;
        result.action = Settle::Resize;
        result.geometry = repaired;
        return result;
    }

    // On no monitor at all: the only case that moves the window, and to the
    // nearest monitor, not the primary or the last saved one.
    int nearest = displayFor(displays, native.nearestMonitor);
    if (nearest < 0)
        nearest = displayNamed(displays, native.nearestName);
    if (nearest < 0)
        return result;   // Qt lists nothing usable yet; wait for it
    const QRect work = displays.at(nearest).workArea;
    Saved unset;
    unset.width = current.width();
    unset.height = current.height();
    result.action = Settle::MoveToNearest;
    result.display = nearest;
    result.geometry = restore(unset, {}, work, current.size(), minimumSize);
    return result;
}

QRect WindowPlacement::repair(const QRect& current, const QList<QRect>& screens,
                              const QRect& currentScreen, const QSize& minimumSize)
{
    const bool tooSmall = current.width() < minimumSize.width()
        || current.height() < minimumSize.height();
    if (!tooSmall && isReachable(current, screens))
        return current;
    if (!currentScreen.isValid())
        return QRect(current.topLeft(), current.size().expandedTo(minimumSize));

    const QSize size = current.size().expandedTo(minimumSize).boundedTo(currentScreen.size());
    // Keep the user's corner where possible; only slide back far enough that the
    // grown window fits on the screen it is on.
    const int x = qBound(currentScreen.left(), current.x(),
                         currentScreen.x() + currentScreen.width() - size.width());
    const int y = qBound(currentScreen.top(), current.y(),
                         currentScreen.y() + currentScreen.height() - size.height());
    return QRect(QPoint(x, y), size);
}
