// AppController: gallery filter, page and window navigation state.
#include "ui/AppController.h"
#include "config/ConfigKeys.h"
#include "config/ConfigManager.h"
#include "core/WindowPlacement.h"
#include "storage/CaptureDatabase.h"
#include "ui/GalleryModel.h"
#include "ui/NativeDisplays.h"

#include <QDebug>
#include <QGuiApplication>
#include <QScreen>
#include <QTimer>
#include <QWindow>

#include <windows.h>

namespace {

QString monitorDevice(HMONITOR monitor)
{
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfoW(monitor, &info))
        return {};
    return QString::fromWCharArray(info.szDevice);
}


struct PlacementFacts
{
    QList<QScreen*> screens;
    QList<WindowPlacement::Display> displays;
    WindowPlacement::NativeWindow native;
    int qtDisplay = -1;
    WindowPlacement::Settlement settlement;
};

PlacementFacts placementFacts(QWindow* window)
{
    PlacementFacts facts;
    const auto hwnd = reinterpret_cast<HWND>(window->winId());
    const HMONITOR on = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL);
    const HMONITOR nearest = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    facts.native.monitor = reinterpret_cast<quintptr>(on);
    facts.native.monitorName = monitorDevice(on);
    facts.native.nearestMonitor = reinterpret_cast<quintptr>(nearest);
    facts.native.nearestName = monitorDevice(nearest);
    for (QScreen* screen : QGuiApplication::screens()) {
        const quintptr monitor = NativeDisplays::monitorOf(screen);
        facts.screens.append(screen);
        facts.displays.append({ monitor, monitorDevice(reinterpret_cast<HMONITOR>(monitor)),
                                screen->availableGeometry(), NativeDisplays::qtScaleOf(screen),
                                NativeDisplays::nativeScaleOf(monitor) });
        if (screen == window->screen())
            facts.qtDisplay = int(facts.screens.size()) - 1;
    }
    facts.settlement = WindowPlacement::settle(window->geometry(), facts.displays, facts.native,
                                               facts.qtDisplay);
    return facts;
}

QString describeDisplays(const PlacementFacts& facts)
{
    QStringList parts;
    for (int i = 0; i < facts.screens.size(); ++i) {
        const QScreen* screen = facts.screens.at(i);
        const QRect area = facts.displays.at(i).workArea;
        const QString name = facts.displays.at(i).name.isEmpty() ? screen->name()
                                                                 : facts.displays.at(i).name;
        parts << QStringLiteral("%1%2 %3,%4 %5x%6 @%7 (Windows @%8)")
                     .arg(name, i == facts.qtDisplay ? QStringLiteral(" (window)") : QString())
                     .arg(area.x()).arg(area.y()).arg(area.width()).arg(area.height())
                     .arg(screen->devicePixelRatio(), 0, 'f', 2)
                     .arg(facts.displays.at(i).nativeScale, 0, 'f', 2);
    }
    return parts.join(QStringLiteral(", "));
}

}  // namespace

void AppController::applyFilter(const QString& category, int gameId,
                                NavigationState::Persist persist)
{
    m_category = category;
    m_gameId = gameId;
    m_gallery->setFilter(m_category, m_gameId);
    m_navigation->setGalleryFilter(m_category, m_gameId, persist);
    if (persist == NavigationState::Persist::Yes)
        scheduleNavigationSave();
    emit filterChanged();
}

void AppController::setCategory(const QString& category)
{
    applyFilter(category, -1, NavigationState::Persist::Yes);
}

void AppController::setGame(int gameId)
{
    applyFilter(QStringLiteral("all"), gameId, NavigationState::Persist::Yes);
}

void AppController::setGameCategory(const QString& category, int gameId)
{
    applyFilter(category, gameId, NavigationState::Persist::Yes);
}

void AppController::setGameCategoryTransient(const QString& category, int gameId)
{
    applyFilter(category, gameId, NavigationState::Persist::No);
}

QList<int> AppController::knownGameIds() const
{
    QList<int> ids;
    const auto entries = m_db->listGames();
    ids.reserve(entries.size());
    for (const GameEntry& g : entries)
        ids.append(g.id);
    return ids;
}

// The saved filter can only be trusted once the first scan has published the
// library: restoring it earlier would silently drop a valid game id just
// because its row was not read yet.
void AppController::restoreGalleryFilter()
{
    const NavigationState::GalleryFilter saved = m_navigation->galleryFilter(knownGameIds());
    qInfo() << "Navigation: restored view — page" << m_navigation->page()
            << "settings category" << m_navigation->settingsCategory()
            << "gallery filter" << saved.category << "game" << saved.gameId;
    if (saved.category == m_category && saved.gameId == m_gameId)
        return;
    applyFilter(saved.category, saved.gameId, NavigationState::Persist::No);
}

QString AppController::restoredPage() const
{
    return m_navigation->page();
}

QRect AppController::restoredWindowGeometry() const
{
    WindowPlacement::Saved saved;
    saved.x = m_config->value(ConfigKeys::UiWindowX).toInt();
    saved.y = m_config->value(ConfigKeys::UiWindowY).toInt();
    saved.width = m_config->value(ConfigKeys::UiWindowWidth).toInt();
    saved.height = m_config->value(ConfigKeys::UiWindowHeight).toInt();

    // Per-screen work areas, not the virtual bounding box: the bounding box of
    // an L-shaped desktop covers gaps where no monitor exists, and a window
    // "restored" into a gap is invisible.
    QList<QRect> screens;
    const auto available = QGuiApplication::screens();
    screens.reserve(available.size());
    for (const QScreen* screen : available)
        screens.append(screen->availableGeometry());
    const QScreen* primary = QGuiApplication::primaryScreen();
    const QRect fallback = primary ? primary->availableGeometry() : QRect();

    const QRect restored = WindowPlacement::restore(saved, screens, fallback);
    qInfo() << "Window: restored geometry" << restored << "from saved" << saved.x << saved.y
            << saved.width << "x" << saved.height << "screens" << screens;
    return restored;
}

QRect AppController::repairedWindowGeometry(const QRectF& current) const
{
    const QRect rect = current.toRect();
    QList<QRect> screens;
    const auto available = QGuiApplication::screens();
    screens.reserve(available.size());
    for (const QScreen* screen : available)
        screens.append(screen->availableGeometry());
    const QScreen* screen = QGuiApplication::screenAt(rect.center());
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    const QRect work = screen ? screen->availableGeometry() : QRect();

    const QRect repaired = WindowPlacement::repair(rect, screens, work);
    if (repaired != rect)
        qInfo() << "Window: repaired shrunk geometry" << rect << "->" << repaired
                << "on screen" << work;
    return repaired;
}

int AppController::settleWindowPlacement(QWindow* window)
{
    if (!window || !window->isVisible() || window->visibility() != QWindow::Windowed)
        return 0;
    const PlacementFacts facts = placementFacts(window);
    const WindowPlacement::Settlement& settled = facts.settlement;
    const auto hwnd = reinterpret_cast<HWND>(window->winId());
    const QString where = QStringLiteral("on %1 (DPI %2); Qt: %3")
                              .arg(facts.native.monitorName.isEmpty() ? QStringLiteral("no monitor")
                                                                       : facts.native.monitorName)
                              .arg(GetDpiForWindow(hwnd))
                              .arg(describeDisplays(facts));
    // One line per distinct situation: focus changes re-settle often.
    const auto logOnce = [this](const QString& line) {
        if (line == m_lastPlacementLog)
            return;
        m_lastPlacementLog = line;
        qInfo().noquote() << line;
    };
    switch (settled.action) {
    case WindowPlacement::Settle::Keep:
        m_lastPlacementLog.clear();
        return 0;
    case WindowPlacement::Settle::Resize:
    case WindowPlacement::Settle::MoveToNearest:
        logOnce(QStringLiteral("Window: %1 %2 -> %3 %4")
                    .arg(settled.action == WindowPlacement::Settle::Resize
                             ? QStringLiteral("repaired geometry on its monitor")
                             : QStringLiteral("moved to the nearest monitor"))
                    .arg(QStringLiteral("%1,%2 %3x%4").arg(window->x()).arg(window->y())
                             .arg(window->width()).arg(window->height()))
                    .arg(QStringLiteral("%1,%2 %3x%4").arg(settled.geometry.x()).arg(settled.geometry.y())
                             .arg(settled.geometry.width()).arg(settled.geometry.height()))
                    .arg(where));
        // One call, so no intermediate rectangle lands on another monitor.
        window->setGeometry(settled.geometry);
        return 1;
    case WindowPlacement::Settle::FixScreen: {
        QScreen* target = facts.screens.value(settled.display);
        if (!target)
            return 0;
        logOnce(QStringLiteral("Window: Qt tied the window to another display; using %1 %2")
                    .arg(target->name(), where));
        window->setScreen(target);
        // Let Qt re-read the native rectangle against the right scale.
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        return 2;
    }
    case WindowPlacement::Settle::RefreshScreens:
    case WindowPlacement::Settle::RefreshScale:
        logOnce(settled.action == WindowPlacement::Settle::RefreshScale
                    ? QStringLiteral("Window: Qt draws the window's monitor at an outdated "
                                     "scale; reading the displays again %1").arg(where)
                    : QStringLiteral("Window: Qt does not list the window's monitor yet; "
                                     "leaving the window in place %1").arg(where));
        // Qt re-enumerates the monitors on WM_DISPLAYCHANGE. After a display
        // reconnects (sleep, HDR switch) it can miss the monitor; ask it
        // again, at most every few seconds, through our own window only.
        if (!m_displayRefreshAsked.isValid() || m_displayRefreshAsked.hasExpired(3000)) {
            m_displayRefreshAsked.start();
            NativeDisplays::askQtToReadDisplays();
        }
        return 2;
    }
    return 0;
}

bool AppController::windowPlacementSettled(QWindow* window) const
{
    if (!window || !window->isVisible() || window->visibility() != QWindow::Windowed)
        return false;
    return placementFacts(window).settlement.action == WindowPlacement::Settle::Keep;
}

void AppController::setPage(const QString& page)
{
    m_navigation->setPage(page);
    scheduleNavigationSave();
}

void AppController::scheduleNavigationSave()
{
    m_navigationSaveTimer->start();
}

QString AppController::settingsCategory() const
{
    return m_navigation->settingsCategory();
}

void AppController::setSettingsCategory(const QString& category)
{
    m_navigation->setSettingsCategory(category);
    scheduleNavigationSave();
}

QString AppController::overlayCategory(int gameId) const
{
    return m_navigation->overlayCategory(gameId);
}

void AppController::setOverlayCategory(int gameId, const QString& category)
{
    m_navigation->setOverlayCategory(gameId, category);
    scheduleNavigationSave();
}

void AppController::persistNavigationState(const QString& page)
{
    m_navigation->flush(page, m_navigation->settingsCategory(), m_category, m_gameId);
    m_navigationSaveTimer->stop();
    m_config->save();
}
