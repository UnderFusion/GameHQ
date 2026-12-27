#pragma once
#include <QList>
#include <QRect>
#include <QSize>
#include <QString>

#include <limits>
#include <optional>

// Where the desktop window reopens. The saved rectangle is kept whenever the
// user can still see and grab it on *some* connected screen — a monitor left of
// or above the primary has negative coordinates and is just as valid as any
// other — and the window is only recentred when the saved place is gone
// (unset, or a display that was unplugged since the last run).
//
// This lives in core/ and speaks plain QRect on purpose: it needs no QScreen,
// no window and no ConfigManager, so every M11 case is a unit test. AppController
// supplies the real screen list, ConfigManager the stored numbers.
namespace WindowPlacement {

// x/y sentinel for "this profile has never saved a position". A real window can
// never sit here, which is what lets a legitimate negative coordinate stay
// legitimate — the old code read a missing position as -1 and therefore had to
// reject every negative coordinate with it.
inline constexpr int kUnsetCoordinate = std::numeric_limits<int>::min();

// The window's default and smallest size, mirrored by Main.qml's minimumWidth /
// minimumHeight.
inline constexpr int kDefaultWidth = 1280;
inline constexpr int kDefaultHeight = 760;
inline constexpr int kMinimumWidth = 1024;
inline constexpr int kMinimumHeight = 640;

// How much of the window has to land on one screen for the saved position to
// count as reachable: enough title bar to see it and drag it back. Measured as
// intersection *dimensions*, not area, so a 2 px wide full-height sliver does
// not qualify.
inline constexpr int kMinVisibleWidth = 120;
inline constexpr int kMinVisibleHeight = 32;

// The four numbers as stored in config.json (ui.window_*).
struct Saved
{
    int x = kUnsetCoordinate;
    int y = kUnsetCoordinate;
    int width = 0;
    int height = 0;
};

// True when `rect` overlaps one of `screens` by at least kMinVisibleWidth x
// kMinVisibleHeight. Each screen is passed as its own available geometry rather
// than one virtual bounding box, because the bounding box of an L-shaped
// arrangement covers gaps where no display exists.
bool isReachable(const QRect& rect, const QList<QRect>& screens);

// The rectangle the window should open with. Keeps the saved position untouched
// when it is reachable; otherwise centres the saved size on `fallbackScreen`,
// shrinking it only where that screen cannot hold it.
QRect restore(const Saved& saved,
              const QList<QRect>& screens,
              const QRect& fallbackScreen,
              const QSize& defaultSize = QSize(kDefaultWidth, kDefaultHeight),
              const QSize& minimumSize = QSize(kMinimumWidth, kMinimumHeight));

// Runtime repair for a window Windows squeezed below its minimum (a monitor
// sleeping, a DPI or topology change). Returns `current` unchanged when it is
// already at least `minimumSize` and reachable; otherwise grows it back to the
// minimum (never beyond `currentScreen`) and pulls it inside that screen.
QRect repair(const QRect& current,
             const QList<QRect>& screens,
             const QRect& currentScreen,
             const QSize& minimumSize = QSize(kMinimumWidth, kMinimumHeight));

// A point in native (physical) pixels on `nativeMonitor`, expressed in Qt's
// logical coordinates on the screen Qt lists for that monitor
// (`logicalScreen`). Qt on Windows keeps each screen's logical origin at its
// native origin and divides only the offset inside it by the scale, so a
// monitor left of a scaled one keeps its own coordinates (t60).
QPoint nativeToLogical(const QPoint& nativePoint, const QRect& nativeMonitor,
                       const QRect& logicalScreen);

// One screen Qt lists: its monitor in native pixels and its geometry in Qt's
// logical coordinates.
struct ScreenMapping
{
    QRect nativeMonitor;
    QRect logicalScreen;
};

// Where to open a popup for a native (physical pixel) point, in Qt's logical
// coordinates (t60). On a screen Qt lists, the mapped point. On a monitor Qt
// does not list (it missed a reconnect or HDR switch), the nearest point of the
// nearest screen it does list: native pixels are never read as logical ones,
// which put the tray menu on the other monitor. None without a usable screen.
std::optional<QPoint> popupPoint(const QPoint& nativePoint, const QList<ScreenMapping>& screens);

// One display as Qt lists it: the native monitor handle and device name it
// belongs to, and its work area in Qt's logical coordinates. `qtScale` is the
// scale Qt renders that display at and `nativeScale` the one Windows uses for
// it now (1.75 = 175 %); 0 means unknown, which skips the scale check.
struct Display
{
    quintptr monitor = 0;
    QString name;
    QRect workArea;
    qreal qtScale = 0;
    qreal nativeScale = 0;
};

// Whether Qt still renders a display at a scale Windows no longer uses for it.
bool scaleIsStale(const Display& display);

// The native monitor Windows says holds the window (0: none, the window is
// off every monitor) and the nearest one, by handle and device name.
struct NativeWindow
{
    quintptr monitor = 0;
    QString monitorName;
    quintptr nearestMonitor = 0;
    QString nearestName;
};

enum class Settle
{
    Keep,           // nothing to do; the geometry may be saved
    Resize,         // grow or pull it back inside the monitor it is on
    MoveToNearest,  // it is on no monitor at all: centre it on the nearest
    FixScreen,      // Qt ties the window to another display than the one it is on
    RefreshScreens, // Qt does not list the monitor the window is on (yet)
    RefreshScale,   // Qt lists the monitor, but at a scale Windows no longer uses
};

struct Settlement
{
    Settle action = Settle::Keep;
    QRect geometry;    // the rectangle to apply (Resize, MoveToNearest)
    int display = -1;  // index into the display list it concerns
};

// Mixed-monitor placement (t61). Windows, not Qt's screen list, decides which
// monitor the window is on: after a display sleeps, reconnects or switches HDR
// mode Qt can tie the window to the wrong display (wrong scale) or briefly not
// list a monitor at all. A window that is on a connected monitor is never
// moved to another one; only its size is repaired, on that same monitor.
// `qtDisplay` is the index of the display Qt ties the window to (-1: none).
Settlement settle(const QRect& current, const QList<Display>& displays,
                  const NativeWindow& native, int qtDisplay,
                  const QSize& minimumSize = QSize(kMinimumWidth, kMinimumHeight));

}  // namespace WindowPlacement
