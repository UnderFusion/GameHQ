#include "core/WindowPlacement.h"

#include <QTest>

// M11 — window restore on any monitor. WindowPlacement is plain rectangle
// logic, so the whole rule set (negative-coordinate monitors, partly visible
// windows, a display that was unplugged since the last run) is checked here
// without a screen, a window or a QML engine.
class TestWindowPlacement : public QObject
{
    Q_OBJECT

private:
    // A three-monitor desktop: 1920x1080 primary at the origin, a second
    // monitor to its left (negative X) and a third above it (negative Y). The
    // work areas are one taskbar height shorter than the physical screens,
    // which is what QScreen::availableGeometry() reports.
    static QRect primary() { return QRect(0, 0, 1920, 1040); }
    static QRect leftScreen() { return QRect(-1920, 0, 1920, 1040); }
    static QRect topScreen() { return QRect(0, -1080, 1920, 1040); }
    static QList<QRect> desktop() { return { primary(), leftScreen(), topScreen() }; }

    static WindowPlacement::Saved saved(int x, int y, int w = 1280, int h = 760)
    {
        WindowPlacement::Saved s;
        s.x = x;
        s.y = y;
        s.width = w;
        s.height = h;
        return s;
    }

private slots:
    // The whole point of the item: a monitor left of the primary has negative
    // X and must be restored exactly, not centred.
    void restoresMonitorLeftOfPrimary()
    {
        const QRect rect =
            WindowPlacement::restore(saved(-1700, 120), desktop(), primary());
        QCOMPARE(rect, QRect(-1700, 120, 1280, 760));
    }

    // Same for a monitor mounted above the primary.
    void restoresMonitorAbovePrimary()
    {
        const QRect rect =
            WindowPlacement::restore(saved(300, -900), desktop(), primary());
        QCOMPARE(rect, QRect(300, -900, 1280, 760));
    }

    // The ordinary case still has to survive the new logic.
    void restoresPositiveMonitorUnchanged()
    {
        const QRect rect =
            WindowPlacement::restore(saved(320, 140), desktop(), primary());
        QCOMPARE(rect, QRect(320, 140, 1280, 760));
    }

    // Hanging off the right edge is a placement the user chose; as long as the
    // window is easy to grab it is left exactly where it was.
    void keepsReachablePartiallyVisibleWindow()
    {
        const QRect rect =
            WindowPlacement::restore(saved(1500, 900), desktop(), primary());
        QCOMPARE(rect, QRect(1500, 900, 1280, 760));
        QVERIFY(WindowPlacement::isReachable(rect, desktop()));
    }

    // A sliver is not a window the user can get back: 40 px of width is under
    // the reachable minimum even though the rectangle does intersect a screen.
    void recentresSliverThatCannotBeGrabbed()
    {
        const QRect rect =
            WindowPlacement::restore(saved(1880, 400), desktop(), primary());
        QVERIFY(!WindowPlacement::isReachable(QRect(1880, 400, 1280, 760), desktop()));
        QCOMPARE(rect, QRect(320, 140, 1280, 760));
    }

    // Nor is a window whose visible strip is tall but only two pixels wide —
    // the check is on the intersection's dimensions, not its area, so a
    // 2 x 760 strip (1520 px of window on screen) still fails.
    void rejectsTallTwoPixelStrip()
    {
        const QRect strip(1918, 100, 1280, 760);
        QCOMPARE(strip.intersected(primary()).size(), QSize(2, 760));
        QVERIFY(!WindowPlacement::isReachable(strip, desktop()));
    }

    // The monitor the window was on is gone: centre it on what is left, keeping
    // the size the user had.
    void recentresRectangleFromDisconnectedMonitor()
    {
        const QList<QRect> single = { primary() };
        const QRect rect =
            WindowPlacement::restore(saved(-1700, 120, 1400, 900), single, primary());
        QCOMPARE(rect, QRect(260, 70, 1400, 900));
    }

    // First run: nothing has ever been saved, so the default window opens in
    // the middle of the primary screen.
    void centresWhenPositionWasNeverSaved()
    {
        WindowPlacement::Saved never;
        const QRect rect = WindowPlacement::restore(never, desktop(), primary());
        QCOMPARE(rect, QRect(320, 140, 1280, 760));
    }

    // A missing or hand-edited size falls back to the default one, never below
    // the window's minimum.
    void repairsInvalidSize()
    {
        const QRect rect = WindowPlacement::restore(saved(200, 100, 0, -5), desktop(), primary());
        QCOMPARE(rect.size(), QSize(1280, 760));
        const QRect tiny = WindowPlacement::restore(saved(200, 100, 300, 200), desktop(), primary());
        QCOMPARE(tiny.size(), QSize(1024, 640));
    }

    // Recovery onto a screen smaller than the saved size: filling that screen
    // beats opening with edges nobody can reach.
    void clampsOversizedWindowOnRecovery()
    {
        const QRect small(0, 0, 1280, 720);
        const QRect rect =
            WindowPlacement::restore(saved(-9000, -9000, 2560, 1400), { small }, small);
        QCOMPARE(rect, QRect(0, 0, 1280, 720));
    }

    // A reachable window is never resized, even when it is bigger than the
    // screen it sits on.
    void keepsOversizedWindowThatIsStillReachable()
    {
        const QRect small(0, 0, 1280, 720);
        const QRect rect = WindowPlacement::restore(saved(0, 0, 2560, 1400), { small }, small);
        QCOMPARE(rect, QRect(0, 0, 2560, 1400));
    }

    // No screens at all (a headless session): produce a sane rectangle instead
    // of an invalid one.
    // Runtime repair: a window Windows squeezed below the minimum grows back in
    // place, and one already big enough is left exactly where the user put it.
    void repairLeavesHealthyWindowAlone()
    {
        const QRect rect(-1700, 120, 1280, 760);
        QCOMPARE(WindowPlacement::repair(rect, desktop(), leftScreen()), rect);
    }

    void repairGrowsShrunkWindowInPlace()
    {
        const QRect rect = WindowPlacement::repair(QRect(100, 100, 460, 230), desktop(), primary());
        QCOMPARE(rect, QRect(100, 100, 1024, 640));
    }

    void repairPullsGrownWindowBackOnScreen()
    {
        // Growing at the bottom-right corner would push it off the edge.
        const QRect rect = WindowPlacement::repair(QRect(1700, 900, 400, 200), desktop(), primary());
        QCOMPARE(rect, QRect(1920 - 1024, 1040 - 640, 1024, 640));
    }

    void repairCapsToSmallScreen()
    {
        const QRect small(0, 0, 800, 600);
        QCOMPARE(WindowPlacement::repair(QRect(10, 10, 300, 200), { small }, small),
                 QRect(0, 0, 800, 600));
    }

private:
    // t61: the owner's desktop from the 2026-11-28 log. A 4K TV at 175 %
    // (logical 2194x1186 work area at the origin) and a 1920x1080 BenQ at
    // 100 % whose logical origin keeps its native position (3840,522).
    static constexpr quintptr kTv = 0x10001;
    static constexpr quintptr kBenq = 0x10002;
    static WindowPlacement::Display tv()
    {
        return { kTv, QStringLiteral("\\\\.\\DISPLAY1"), QRect(0, 0, 2194, 1186) };
    }
    static WindowPlacement::Display benq()
    {
        return { kBenq, QStringLiteral("\\\\.\\DISPLAY2"), QRect(3840, 522, 1920, 1032) };
    }
    static WindowPlacement::NativeWindow onMonitor(quintptr monitor, const QString& name)
    {
        WindowPlacement::NativeWindow native;
        native.monitor = monitor;
        native.monitorName = name;
        native.nearestMonitor = monitor;
        native.nearestName = name;
        return native;
    }

private slots:
    // The jump back: after the TV reconnected in HDR mode Qt no longer listed
    // it, so the window the owner dragged onto the TV looked unreachable and was
    // clamped onto the BenQ, five times. Now it stays where the owner put it.
    void tvMissingFromQtNeverMovesTheWindow()
    {
        const QRect onTv(4, 44, 3832, 2112);   // as Qt reported it in the log
        const auto result = WindowPlacement::settle(
            onTv, { benq() }, onMonitor(kTv, QStringLiteral("\\\\.\\DISPLAY1")), 0);
        QCOMPARE(int(result.action), int(WindowPlacement::Settle::RefreshScreens));
        QCOMPARE(result.geometry, onTv);
        QCOMPARE(result.display, -1);
        // The old repair moved exactly this rectangle onto the BenQ.
        QCOMPARE(WindowPlacement::repair(onTv, { benq().workArea }, benq().workArea),
                 QRect(3840, 522, 1920, 1032));
    }

    // Qt lists the TV but ties the window to the BenQ (wrong scale): fix the
    // association before judging the rectangle, and do not move it.
    void staleScreenAssociationIsFixedNotMoved()
    {
        const QRect onTv(676, 326, 2657, 1442);
        const auto result = WindowPlacement::settle(
            onTv, { tv(), benq() }, onMonitor(kTv, QStringLiteral("\\\\.\\DISPLAY1")), 1);
        QCOMPARE(int(result.action), int(WindowPlacement::Settle::FixScreen));
        QCOMPARE(result.display, 0);
        QCOMPARE(result.geometry, onTv);
    }

    // A stale monitor handle with a matching device name is still "Qt does
    // not know this monitor yet", never a reason to move.
    void staleHandleWithKnownNameAsksForRefresh()
    {
        WindowPlacement::Display oldTv = tv();
        oldTv.monitor = 0x9999;
        const auto result = WindowPlacement::settle(
            QRect(100, 100, 1500, 820), { oldTv, benq() },
            onMonitor(kTv, QStringLiteral("\\\\.\\DISPLAY1")), 0);
        QCOMPARE(int(result.action), int(WindowPlacement::Settle::RefreshScreens));
        QCOMPARE(result.display, 0);
    }

    // The overnight case: the TV slept and came back, Qt still lists it with
    // the same handle and ties the window to it, but kept a 100 % scale while
    // Windows uses 175 % again. Every other check passes, so the window was
    // drawn tiny. Now Qt is asked to read the displays again; nothing moves.
    void staleScaleOnTheRightMonitorAsksForRefresh()
    {
        WindowPlacement::Display staleTv = tv();
        staleTv.qtScale = 1.0;
        staleTv.nativeScale = 1.75;
        WindowPlacement::Display benqNow = benq();
        benqNow.qtScale = 1.0;
        benqNow.nativeScale = 1.0;
        const QRect onTv(386, 186, 1518, 824);
        const auto result = WindowPlacement::settle(
            onTv, { staleTv, benqNow }, onMonitor(kTv, QStringLiteral("\\\\.\\DISPLAY1")), 0);
        QCOMPARE(int(result.action), int(WindowPlacement::Settle::RefreshScale));
        QCOMPARE(result.display, 0);
        QCOMPARE(result.geometry, onTv);
        // Once Qt has read 175 % again the same window is kept.
        staleTv.qtScale = 1.75;
        QCOMPARE(int(WindowPlacement::settle(onTv, { staleTv, benqNow },
                                             onMonitor(kTv, QStringLiteral("\\\\.\\DISPLAY1")), 0)
                         .action),
                 int(WindowPlacement::Settle::Keep));
        // A stale scale on the other monitor is not this window's problem.
        WindowPlacement::Display staleBenq = benqNow;
        staleBenq.nativeScale = 1.25;
        QCOMPARE(int(WindowPlacement::settle(onTv, { staleTv, staleBenq },
                                             onMonitor(kTv, QStringLiteral("\\\\.\\DISPLAY1")), 0)
                         .action),
                 int(WindowPlacement::Settle::Keep));
    }

    // The wrong display is fixed first; its scale is judged only after that.
    void wrongDisplayIsFixedBeforeTheScale()
    {
        WindowPlacement::Display staleTv = tv();
        staleTv.qtScale = 1.0;
        staleTv.nativeScale = 1.75;
        const auto result = WindowPlacement::settle(
            QRect(386, 186, 1518, 824), { staleTv, benq() },
            onMonitor(kTv, QStringLiteral("\\\\.\\DISPLAY1")), 1);
        QCOMPARE(int(result.action), int(WindowPlacement::Settle::FixScreen));
    }

    // Unknown scales (a rounding policy or a QT_*SCALE* override, or Windows
    // not answering) and rounding noise never count as stale.
    void unknownOrEqualScalesAreNotStale()
    {
        WindowPlacement::Display display = tv();
        QVERIFY(!WindowPlacement::scaleIsStale(display));
        display.nativeScale = 1.75;
        QVERIFY(!WindowPlacement::scaleIsStale(display));
        display.qtScale = 1.75000001;
        QVERIFY(!WindowPlacement::scaleIsStale(display));
        display.qtScale = 1.5;
        QVERIFY(WindowPlacement::scaleIsStale(display));
        display.nativeScale = 0;
        QVERIFY(!WindowPlacement::scaleIsStale(display));
    }

    // Consistent and big enough on the TV: kept, in both directions.
    void consistentWindowStaysOnTheChosenMonitor()
    {
        const auto onTv = WindowPlacement::settle(
            QRect(386, 186, 1518, 824), { tv(), benq() },
            onMonitor(kTv, QStringLiteral("\\\\.\\DISPLAY1")), 0);
        QCOMPARE(int(onTv.action), int(WindowPlacement::Settle::Keep));
        const auto onBenq = WindowPlacement::settle(
            QRect(3900, 600, 1280, 760), { tv(), benq() },
            onMonitor(kBenq, QStringLiteral("\\\\.\\DISPLAY2")), 1);
        QCOMPARE(int(onBenq.action), int(WindowPlacement::Settle::Keep));
        // The display order Qt reports does not matter.
        const auto reordered = WindowPlacement::settle(
            QRect(386, 186, 1518, 824), { benq(), tv() },
            onMonitor(kTv, QStringLiteral("\\\\.\\DISPLAY1")), 1);
        QCOMPARE(int(reordered.action), int(WindowPlacement::Settle::Keep));
    }

    // Shrunk below the minimum on the TV: grown on the TV, never moved off it.
    void shrunkWindowGrowsOnItsOwnMonitor()
    {
        const auto result = WindowPlacement::settle(
            QRect(1900, 1000, 600, 300), { tv(), benq() },
            onMonitor(kTv, QStringLiteral("\\\\.\\DISPLAY1")), 0);
        QCOMPARE(int(result.action), int(WindowPlacement::Settle::Resize));
        QCOMPARE(result.geometry, QRect(2194 - 1024, 1186 - 640, 1024, 640));
        QVERIFY(tv().workArea.contains(result.geometry));
    }

    // Only a window on no monitor moves, to the nearest one Windows names,
    // not the primary.
    void offEveryMonitorMovesToTheNearest()
    {
        WindowPlacement::NativeWindow native;
        native.nearestMonitor = kBenq;
        native.nearestName = QStringLiteral("\\\\.\\DISPLAY2");
        const auto result = WindowPlacement::settle(
            QRect(9000, 3000, 1280, 760), { tv(), benq() }, native, 0);
        QCOMPARE(int(result.action), int(WindowPlacement::Settle::MoveToNearest));
        QCOMPARE(result.display, 1);
        QVERIFY(benq().workArea.contains(result.geometry));
        QCOMPARE(result.geometry.size(), QSize(1280, 760));
        // With nothing usable listed it waits instead of guessing.
        QCOMPARE(int(WindowPlacement::settle(QRect(9000, 3000, 1280, 760), {}, native, -1).action),
                 int(WindowPlacement::Settle::Keep));
    }

    // Repeated moves between the monitors, with each transient state Qt can
    // report on the way, never produce a move to the other monitor.
    void repeatedMovesNeverCrossMonitors()
    {
        const QList<WindowPlacement::Display> both{ tv(), benq() };
        for (int round = 0; round < 10; ++round) {
            const bool toTv = round % 2 == 0;
            const quintptr monitor = toTv ? kTv : kBenq;
            const QString name = toTv ? QStringLiteral("\\\\.\\DISPLAY1")
                                      : QStringLiteral("\\\\.\\DISPLAY2");
            const QRect rect = toTv ? QRect(200, 150, 1518, 824) : QRect(4000, 600, 1518, 824);
            const QRect home = toTv ? tv().workArea : benq().workArea;
            for (const int qtDisplay : { 0, 1, -1 }) {
                for (const auto& listed : { both, QList<WindowPlacement::Display>{ toTv ? benq() : tv() } }) {
                    const auto result = WindowPlacement::settle(rect, listed, onMonitor(monitor, name),
                                                                qtDisplay);
                    if (result.action == WindowPlacement::Settle::Resize
                        || result.action == WindowPlacement::Settle::MoveToNearest)
                        QVERIFY2(home.intersects(result.geometry), "moved to another monitor");
                    else
                        QCOMPARE(result.geometry, rect);
                }
            }
        }
    }

    // t60: the tray on the TV's taskbar (native 3840x2160 at the origin,
    // logical 2194x1234). Qt keeps each screen's origin and scales only the
    // offset, so the click maps onto the TV, not the BenQ at (3840,522).
    void trayClickOnTheTvMapsOntoTheTv()
    {
        const QRect tvNative(0, 0, 3840, 2160);
        const QRect tvLogical(0, 0, 2194, 1234);
        const QPoint mapped = WindowPlacement::nativeToLogical(QPoint(3700, 2140), tvNative, tvLogical);
        QCOMPARE(mapped, QPoint(2114, 1222));
        QVERIFY(tvLogical.contains(mapped));
        // Without conversion the point lies on no logical screen, which is how
        // the menu ended up at the BenQ's bottom-left corner.
        QVERIFY(!tvLogical.contains(QPoint(3700, 2140)));
        QVERIFY(!QRect(3840, 522, 1920, 1080).contains(QPoint(3700, 2140)));
    }

    // A 100 % monitor right of the TV maps one to one, and a scaled monitor
    // left of the primary (negative origin) keeps its own origin.
    void unscaledAndNegativeMonitorsMapExactly()
    {
        const QRect benq(3840, 522, 1920, 1080);
        QCOMPARE(WindowPlacement::nativeToLogical(QPoint(5700, 1590), benq, benq), QPoint(5700, 1590));
        const QRect leftNative(-2880, 0, 2880, 1620);
        const QRect leftLogical(-2880, 0, 1920, 1080);   // 150 %
        QCOMPARE(WindowPlacement::nativeToLogical(QPoint(-30, 1600), leftNative, leftLogical),
                 QPoint(-2880 + 1900, 1066));
        // The last pixel row and column stay on the screen.
        QVERIFY(leftLogical.contains(
            WindowPlacement::nativeToLogical(QPoint(-1, 1619), leftNative, leftLogical)));
    }

    // Reviewer, Beta 9 (t60): Qt still lists only the BenQ after the TV
    // switched HDR mode, and a re-read did not bring the TV back. The click
    // on the TV's taskbar must open on the BenQ edge nearest to it, never at
    // the TV's native pixels read as logical coordinates.
    void trayClickOnAMonitorQtMissesStaysOnAListedScreen()
    {
        const QPoint click(3700, 2140);                    // the TV's tray, native
        const QRect benq(3840, 522, 1920, 1080);           // 100 %: native == logical
        const QList<WindowPlacement::ScreenMapping> onlyBenq{ { benq, benq } };
        const auto point = WindowPlacement::popupPoint(click, onlyBenq);
        QVERIFY(point);
        QVERIFY(benq.contains(*point));
        QCOMPARE(*point, QPoint(3840, 1601));             // its bottom-left edge, nearest the TV
        QVERIFY(*point != click);

        // With the TV listed again the click maps onto the TV.
        const WindowPlacement::ScreenMapping tv{ QRect(0, 0, 3840, 2160), QRect(0, 0, 2194, 1234) };
        QCOMPARE(*WindowPlacement::popupPoint(click, { { benq, benq }, tv }), QPoint(2114, 1222));
        // A scaled screen that is the nearest one still converts.
        const auto scaled = WindowPlacement::popupPoint(QPoint(-100, 500), { tv });
        QVERIFY(scaled);
        QCOMPARE(*scaled, QPoint(0, 285));

        // Unusable entries are skipped; nothing usable means no point at all,
        // and the caller falls back to Qt's own cursor position.
        QVERIFY(!WindowPlacement::popupPoint(click, {}));
        QVERIFY(!WindowPlacement::popupPoint(click, { { QRect(), benq }, { benq, QRect() } }));
        QCOMPARE(*WindowPlacement::popupPoint(click, { { QRect(), QRect(0, 0, 10, 10) }, { benq, benq } }),
                 QPoint(3840, 1601));
    }

    void survivesWithoutScreens()
    {
        const QRect rect = WindowPlacement::restore(saved(200, 100), {}, QRect());
        QCOMPARE(rect, QRect(0, 0, 1280, 760));
    }
};

QTEST_MAIN(TestWindowPlacement)
#include "tst_windowplacement.moc"
