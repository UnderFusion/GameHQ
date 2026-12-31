import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs
import QtQuick.Window
import GameHQ
import "components"
import "helpers/DesktopGalleryZoom.js" as DesktopGalleryZoom
import "helpers/SidebarCategories.js" as SidebarCategories
import "helpers/UpdateUi.js" as UpdateUi

// Desktop gallery window: dark gradient background,
// thin display type, sidebar → grid → preview.
ApplicationWindow {
    id: window

    // Keep native window geometry separate from the scaled interface.
    readonly property ScaledSurface uiSurface: ScaledSurface {
        id: scaledViewport
        parent: window.contentItem
        anchors.fill: parent
        settings: app
        configKey: "theme.main_scale"
        minimumContentWidth: Theme.minimumUiWidth
        minimumContentHeight: Theme.minimumUiHeight
    }
    Overlay.overlay.transform: uiSurface.scaleTransform
    LayoutMirroring.enabled: languageManager.layoutDirection === Qt.RightToLeft
    LayoutMirroring.childrenInherit: true
    visible: !app.startMinimized
    // Where the window opens, resolved once by WindowPlacement (C++) against the
    // screens that are actually connected: a saved place on a monitor left of or
    // above the primary keeps its negative coordinates, and only a rectangle no
    // screen can show is recentred. See core/WindowPlacement.h.
    readonly property var restoredGeometry: app ? app.windowPlacement.restoredWindowGeometry()
                                                : Qt.rect(0, 0, 1280, 760)
    width: restoredGeometry.width
    height: restoredGeometry.height
    x: restoredGeometry.x
    y: restoredGeometry.y
    // Mirrors WindowPlacement::kMinimumWidth / kMinimumHeight.
    minimumWidth: 1024
    minimumHeight: 640
    title: Brand.name
    // The fill behind ThemeBackdrop, so a resize never flashes the
    // default white.
    color: Theme.bg0

    // Debounce timer for geometry persistence (avoid writing config.json on
    // every pixel of a drag). Fires 500ms after the last resize/move.
    Timer {
        id: persistTimer
        interval: 500
        repeat: false
        onTriggered: window.doPersistGeometry()
    }

    BulkSelection {
        id: bulkSelection
        galleryModel: app.gallery
        onSelectedChanged: app.gallery.cancelDeletionPreview()
    }
    onBulkModeChanged: if (!bulkMode) app.gallery.cancelDeletionPreview()
    onVisibleChanged: if (!visible) app.gallery.cancelDeletionPreview()
    Connections {
        target: app.gallery
        function onDeletionPreviewReady(targets) { window.showBulkPreview(targets) }
    }

    onWidthChanged: window.persistGeometry()
    onHeightChanged: window.persistGeometry()
    onXChanged: window.persistGeometry()
    onYChanged: window.persistGeometry()

    // Who draws the window frame (theme.window_style): compact (no header, the
    // window buttons share the page title row) | seamless | raised | classic
    // (the Windows title bar).
    property string windowStyle: window.normalizedWindowStyle(app.config("theme.window_style", "compact"))
    readonly property bool windowHeaderShown: windowStyle === "seamless" || windowStyle === "raised"
    readonly property bool windowCompact: windowStyle === "compact"
    // The window buttons share the page title row; the controller notice,
    // while shown, sits beside them instead and pushes that row down.
    readonly property bool titleRowShared: windowCompact && controllerBanner.height === 0
    readonly property real windowControlsReserve: windowControls.width + Theme.s12
    function normalizedWindowStyle(value) {
        return ["compact", "seamless", "raised", "classic"].indexOf(value) >= 0 ? value : "compact"
    }
    function refreshWindowStyle() {
        window.windowStyle = window.normalizedWindowStyle(app.config("theme.window_style", "compact"))
    }
    function toggleMaximized() {
        if (window.visibility === Window.Maximized)
            window.showNormal()
        else
            window.showMaximized()
    }
    WindowChrome {
        id: windowChrome
        target: window
        custom: window.windowStyle !== "classic"
        maximizeButton: windowControls.maximizeButton
        dragAreas: {
            // A click beside an open list or menu closes it, so it must reach
            // the page instead of moving the window.
            if (window.menuOpen || window.Overlay.overlay.visible)
                return []
            if (window.windowHeaderShown)
                return windowHeader.dragAreas
            // A dialog can reach up to the title row; the top edge stays free.
            return window.surfaceCovered()
                ? [windowTopEdge]
                : [windowTopEdge, desktopSidebar.dragArea, galleryHeader.titleItem, settingsTitle]
        }
        onMaximizeClicked: window.toggleMaximized()
    }

    property bool settingsOpen: false
    property bool helpOpen: false
    // Last-view memory: the page is remembered as the user moves between the
    // gallery and Settings. Help is deliberately never remembered — it is a
    // dialog you dismiss, not a place to reopen on.
    onSettingsOpenChanged: app.navigation.rememberPage(window.settingsOpen ? "settings" : "gallery")
    property string pendingPostUpdateVersion: app
        ? app.config("internal.updates.pending_post_update_version", "") : ""
    property string whatsNewSeenVersion: app
        ? app.config("internal.ui.whats_new_seen_version", "") : ""

    // After an update restart GameHQ comes back where the user left it: a
    // short toast confirms the new version, and the About row keeps its
    // unread dot until the release notes are actually opened. The About
    // dialog is never opened on its own.
    function maybeShowPostUpdateGreeting() {
        if (!window.visible || pendingPostUpdateVersion === "")
            return
        const version = pendingPostUpdateVersion
        app.setConfig("internal.updates.pending_post_update_version", "")
        pendingPostUpdateVersion = ""
        if (app.config("internal.ui.whats_new_seen_version", "") === version)
            return
        //% "%1 updated"
        notifications.post(qsTrId("gamehq.about.product_updated").arg(Brand.name),
                           //% "Version %1"
                           qsTrId("gamehq.about.version").arg(version), "", "success")
    }

    function acknowledgePostUpdateGreeting() {
        app.setConfig("internal.ui.whats_new_seen_version", pendingPostUpdateVersion)
        app.setConfig("internal.updates.pending_post_update_version", "")
        pendingPostUpdateVersion = ""
    }

    // Flat sidebar rows after the games: tools toggle (T), Settings T+1,
    // Help T+2, About T+3, Support T+4, mode T+5, language T+6.
    function toolsToggleIndex() {
        return window.sidebarCategories.length + app.games.length
    }

    function aboutSidebarIndex() {
        return window.toolsToggleIndex() + 3
    }

    function sidebarModeIndex() {
        return window.toolsToggleIndex() + 5
    }

    property Item aboutReturnItem: null
    function openAbout(asPostUpdateGreeting) {
        if (lightbox.visible || helpDialog.visible)
            return
        window.menuOpen = false
        window.closeSidebarLanguageList()
        window.sidebarFocused = false
        window.aboutReturnItem = window.activeFocusItem
        aboutDialog.open(asPostUpdateGreeting)
        sounds.play("nav_tick")
    }

    function finishAbout() {
        app.setConfig("internal.ui.whats_new_seen_version", app.version)
        if (pendingPostUpdateVersion !== "")
            window.acknowledgePostUpdateGreeting()
        const item = window.aboutReturnItem
        window.aboutReturnItem = null
        Qt.callLater(window.leaveAbout, item)
    }
    // Back to the Settings control the user came from, or to the page.
    function leaveAbout(item) {
        if (window.settingsOpen && !window.surfaceCovered() && item && item.visible && item.enabled
                && settingsView.isInside(item, settingsView))
            item.forceActiveFocus()
        else
            window.focusGalleryOrSidebar()
    }

    function openHelp() {
        if (lightbox.visible || aboutDialog.visible)
            return
        window.menuOpen = false
        window.settingsOpen = false
        window.helpOpen = true
        window.sidebarFocused = false
        helpDialog.open()
        sounds.play("nav_tick")
    }

    function finishHelp() {
        window.helpOpen = false
        window.focusGalleryOrSidebar()
    }

    function openAboutSettings() {
        window.aboutReturnItem = null
        aboutDialog.close()
        window.helpOpen = false
        window.settingsOpen = true
        window.sidebarFocused = false
        settingsView.selectCategory(settingsView.categories.length - 1, true)
    }

    // A pad cloaked by a HID filter (HidHide under DSX/DS4Windows/reWASD) makes
    // every controller shortcut silently dead. Settings shows the full warning;
    // this raises it once per distinct message so it is noticed while in-game.
    property string lastControllerWarningToast: ""
    Connections {
        target: input
        function onControllerWarningChanged() {
            const text = input.controllerWarning
            if (text.length === 0 || text === window.lastControllerWarningToast)
                return
            window.lastControllerWarningToast = text
            if (!app.config("notifications.enabled", true)
                    || !app.config("notifications.controller_hidden", true))
                return
            //% "Controller hidden"
            notifications.post(qsTrId("gamehq.settings.input.hidden.title"), text, "", "warning")
        }
    }

    Connections {
        target: app
        function onConfigChanged(key, value) {
            if (key === "ui.main_sidebar_mode" || key === "ui.main_tools_collapsed")
                window.refreshSidebarPreferences()
            if (key === "theme.window_style")
                window.refreshWindowStyle()
            if (key === "internal.updates.pending_post_update_version") {
                window.pendingPostUpdateVersion = value
                window.maybeShowPostUpdateGreeting()
            } else if (key === "internal.ui.whats_new_seen_version") {
                window.whatsNewSeenVersion = value
            }
        }
        function onConfigGroupReset(prefix) {
            window.refreshSidebarPreferences()
            window.refreshWindowStyle()
        }
    }

    // DualSense support (0.3/0.6 extended to the desktop window): the grid
    // never row-wraps — LEFT at the leftmost column enters the sidebar (left
    // panel), RIGHT at the row edge clamps, and RIGHT from the sidebar
    // returns to the grid. L1/R1 still jump between the two panels as a
    // shortcut (kept for now; may be repurposed later). Inside either region
    // D-pad/stick (or arrow keys) drives the cursor, Up/Down auto-repeats
    // while held.
    // Cross opens the lightbox (grid) or selects the row (sidebar), Circle
    // backs out, Triangle favorites, Square opens the action menu.
    // Pad input only reaches here while this window has real OS focus (see
    // onActiveChanged below) — never steals the pad from a focused game.
    SidebarRows {
        id: sidebarRows
        extraRows: 7  // tools toggle, Settings, Help, About, Support, mode, language
        onRowLost: window.refreshSidebarHoverIndex()
    }
    readonly property alias sidebarCategoryLabels: sidebarRows.labels
    readonly property alias sidebarCategories: sidebarRows.categories
    property bool menuOpen: false
    property int menuIndex: 0
    property bool bulkMode: false
    // Tracks which input source was used last so the footer hint bar can
    // render matching labels (keyboard glyphs vs DualSense button names).
    // Flipped to true on any pad input, false on any key press.
    property bool usingGamepad: false
    // A separate top-level window (currently the desktop lightbox) can emit
    // its close signal before Windows has activated this window again. Keep
    // the restore request alive until activation so QML focus is not assigned
    // to an inactive window and silently lost.
    property bool controllerFocusRestorePending: false

    // One cursor for mouse, keyboard and controller. Its position is the
    // sidebar row or the grid tile below (or the focused Settings control),
    // and a mouse click moves it just like navigation does. Only its ring
    // depends on the input: hidden after a mouse press, shown by the next key
    // or controller command. Components read navCursorVisible through
    // Theme.focusVisible().
    readonly property bool navCursorVisible: navCursor.visible
    NavigationCursor {
        id: navCursor
        target: window
        onClicked: function(x, y) {
            if (!window.settingsOpen || window.sidebarLanguageListOpen()
                    || window.surfaceCovered() || window.bannerAt(x, y))
                return
            const control = settingsView.controlAt(x, y)
            if (control)
                Qt.callLater(window.focusClickedSetting, control)
        }
    }
    // A modal, the share dialog or the viewer owns the click, also when that
    // very click opened it.
    function surfaceCovered() {
        return window.activeModal() !== null || window.activeShareDialog() !== null
                || lightbox.visible
    }
    function bannerAt(x, y) {
        return [updateBanner, controllerBanner].some(
            banner => banner.visible && banner.contains(banner.mapFromItem(null, x, y)))
    }
    function focusClickedSetting(control) {
        if (!window.surfaceCovered())
            settingsView.focusClicked(control)
    }
    function noteNavigationInput() {
        window.usingGamepad = true
        navCursor.show()
    }
    // A button, field or dialog has real key focus and draws its own ring, so
    // the sidebar/grid cursor must not show a second one.
    readonly property bool controlHasFocus: window.activeFocusItem !== null
        && window.activeFocusItem !== grid.keyItem
        && window.activeFocusItem.activeFocusOnTab === true
    readonly property bool surfaceCursorVisible: window.navCursorVisible && !window.controlHasFocus
    onActiveFocusItemChanged: {
        // A click or Tab into Settings takes the cursor out of the sidebar.
        if (window.settingsOpen && window.sidebarFocused && window.activeFocusItem
                && settingsView.isInside(window.activeFocusItem, settingsView))
            window.sidebarFocused = false
    }
    // Sidebar focus region: when true the "cursor" has left the grid (L1 or
    // Left from the pad, or a click on a row) and now lives in the sidebar. UP/DOWN
    // walks the flat sidebar list (categories → games → Settings → Help → About),
    // R1 (or activating an entry, or Esc) returns focus to the grid.
    property bool sidebarFocused: false
    // Flat index into the sidebar list while sidebarFocused. Layout:
    //   0 .. catCount-1                                  → categories
    //   catCount .. catCount+gameCount-1                 → games
    //   catCount+gameCount                               → Settings
    //   catCount+gameCount+1                             → Help
    //   catCount+gameCount+2                             → About / What's New
    //   catCount+gameCount+3                             → Sidebar mode toggle
    // It stays on its row, not on its number, when rows shift (SidebarRows).
    property alias sidebarHoverIndex: sidebarRows.index

    // Sidebar presentation (ui.main_sidebar_mode): expanded (default) | auto |
    // collapsed.
    // Auto shows the icon rail while the grid is in use and opens the full
    // sidebar while the controller cursor is in it, while the mouse is over it
    // and on pages without a gallery (Settings, Help, an empty result). Only
    // the chosen mode is persisted, never Auto's momentary state.
    property string sidebarMode: window.normalizedSidebarMode(app.config("ui.main_sidebar_mode", "expanded"))
    property bool sidebarPointerHold: false
    readonly property bool sidebarExpanded: window.sidebarMode === "expanded"
        || (window.sidebarMode === "auto"
            && ((window.sidebarFocused && window.navCursorVisible) || window.sidebarPointerHold
                || window.settingsOpen || window.helpOpen || grid.count === 0))

    function normalizedSidebarMode(value) {
        return value === "auto" || value === "collapsed" ? value : "expanded"
    }

    function refreshSidebarPreferences() {
        window.sidebarMode = window.normalizedSidebarMode(app.config("ui.main_sidebar_mode", "expanded"))
        const folded = app.config("ui.main_tools_collapsed", false)
        window.toolsCollapsed = folded === true || folded === "true"
        if (window.isFoldedToolRow(window.sidebarHoverIndex))
            window.sidebarHoverIndex = window.toolsToggleIndex()
        if (window.toolsCollapsed && window.sidebarLanguageListOpen())
            window.closeSidebarLanguageList()
    }

    function cycleSidebarMode() {
        const next = nextSidebarMode(window.sidebarMode)
        window.sidebarMode = next
        app.setConfig("ui.main_sidebar_mode", next)
        sounds.play("nav_tick")
    }

    function nextSidebarMode(current) {
        return current === "expanded" ? "auto" : current === "auto" ? "collapsed" : "expanded"
    }

    Timer {
        id: sidebarPointerGrace
        interval: Theme.sidebarHoverGraceMs
        onTriggered: window.sidebarPointerHold = false
    }

    // Gallery zoom target — the *ideal* tile size in px (160 → 480). The actual
    // cellWidth is grid.width / columns so tiles always fill the full width with
    // no right-side gap. +/- step to the exact next column boundary (no dead
    // clicks), the slider maps continuously. Persisted to config.json under
    // "ui.zoom_level" and restored on startup.
    property int zoomLevel: 280

    // Number of columns the grid shows for the given width + current zoom target.
    function gridColumns(w) {
        if (w <= 0)
            return 1
        return DesktopGalleryZoom.columnCount(w, window.zoomLevel)
    }

    function zoomIn() {
        const next = DesktopGalleryZoom.zoomInLevel(grid.width, window.zoomLevel)
        if (next === null)
            return
        window.zoomLevel = next
        sounds.play("nav_tick")
    }

    function zoomOut() {
        const next = DesktopGalleryZoom.zoomOutLevel(grid.width, window.zoomLevel)
        if (next === null)
            return
        window.zoomLevel = next
        sounds.play("nav_tick")
    }

    // Debounced persist of window geometry + zoom to config.json so the app
    // remembers its size/position across restarts.
    function persistGeometry() {
        persistTimer.restart()
    }
    // Idempotent flush of the current view, including the live gallery filter,
    // so a view that was merely restored is durable too.
    function persistNavigation() {
        app.navigation.persistView(window.settingsOpen ? "settings" : "gallery",
                                   app.category, app.gameId)
    }

    function doPersistGeometry() {
        persistTimer.stop()
        // Only a settled normal window is saved: a rectangle measured while Qt
        // ties the window to the wrong display, or while it is maximized,
        // minimized or hidden, would reopen GameHQ in the wrong place or at
        // the wrong size (t61).
        if (!app.windowPlacement.windowPlacementSettled(window)) {
            app.setConfigValues({ "ui.zoom_level": window.zoomLevel })
            return
        }
        // One write for the whole geometry instead of one per value.
        app.setConfigValues({
            "ui.window_width": window.width,
            "ui.window_height": window.height,
            "ui.window_x": window.x,
            "ui.window_y": window.y,
            "ui.zoom_level": window.zoomLevel
        })
    }

    function flushPendingGeometry() {
        if (persistTimer.running)
            window.doPersistGeometry()
    }

    // Mixed monitors (t61): a sleeping or reconnecting display, a DPI change or
    // an HDR switch can leave Qt with a stale view of where the window is. Once
    // the window has settled after a screen change or focus, AppController
    // checks it against the monitor Windows says it is on: it fixes Qt's view
    // or repairs the size on that same monitor, and never moves the window to
    // another monitor while the chosen one is connected.
    property int placementRetries: 0
    Timer {
        id: placementTimer
        interval: 400
        repeat: false
        onTriggered: window.settlePlacement()
    }
    function schedulePlacement() {
        window.placementRetries = 0
        placementTimer.restart()
    }
    function settlePlacement() {
        const outcome = app.windowPlacement.settleWindowPlacement(window)
        if (outcome === 2 && window.placementRetries < 5) {
            window.placementRetries += 1
            placementTimer.restart()
        } else if (outcome === 0) {
            // Settled: save where the user put it (no-op when unchanged).
            window.persistGeometry()
        }
    }
    onScreenChanged: window.schedulePlacement()
    // The window's own monitor can change size or scale without the window
    // changing screens. While the window is in the background that waits for the
    // next focus: a game that switches the resolution for itself switches it
    // back, and the window must not wander meanwhile.
    readonly property size monitorSize: Qt.size(window.Screen.width, window.Screen.height)
    readonly property real monitorScale: window.Screen.devicePixelRatio
    onMonitorSizeChanged: if (window.active) window.schedulePlacement()
    onMonitorScaleChanged: if (window.active) window.schedulePlacement()

    onActiveChanged: {
        input.setDesktopFocused(window.active || lightbox.active)
        if (window.active) {
            window.schedulePlacement()
            Qt.callLater(window.finishControllerFocusRestore)
            Qt.callLater(window.maybeShowPostUpdateGreeting)
        }
    }
    readonly property bool away: visibility === Window.Hidden || visibility === Window.Minimized
    // From leaving the screen until the first frame back. Captures that arrived
    // meanwhile get their tile in that frame, and it must not show them empty.
    property bool returning: app.startMinimized
    Connections {
        target: window
        enabled: window.returning && !window.away
        function onFrameSwapped() { window.returning = false }
    }
    // OS-level minimize (title bar button or taskbar): when enabled, drop
    // straight to the tray instead of leaving a taskbar entry. showWindow()
    // (tray click / gallery open) brings the window back as it was left.
    onVisibilityChanged: function(visibility) {
        if (visibility === Window.Minimized && app.config("tray.minimize_to_tray", false))
            window.hide()
        if (visibility === Window.Hidden || visibility === Window.Minimized) {
            window.returning = true
            window.persistNavigation()
        }
        if (visibility === Window.Windowed || visibility === Window.Maximized)
            window.maybeShowPostUpdateGreeting()
    }
    onClosing: function(close) {
        window.doPersistGeometry()
        window.persistNavigation()
        if (app.config("tray.close_to_tray", true)) {
            close.accepted = false
            window.hide()
        } else {
            close.accepted = true
            app.quitApplication()
        }
    }
    Component.onCompleted: {
        input.setDesktopFocused(window.active)
        // Restore the last normal page. Help never comes back, and the
        // post-update greeting still opens on top of whatever is restored.
        window.settingsOpen = app.navigation.page() === "settings"
        // Restore saved zoom level (if any) from config.json.
        var savedZoom = app.config("ui.zoom_level", 0)
        if (savedZoom >= 160 && savedZoom <= 480)
            window.zoomLevel = savedZoom
        Qt.callLater(window.focusGalleryOrSidebar)
        Qt.callLater(window.maybeShowPostUpdateGreeting)
    }
    onZoomLevelChanged: window.persistGeometry()

    function currentTabIndex() {
        if (app.gameId >= 0) {
            if (app.currentGameAvailable && app.gameId === app.currentGameId) {
                const currentGameKey = app.category === "favorites" ? "game_favorites" : "game"
                const currentGameIdx = window.sidebarCategories.findIndex(c => c.key === currentGameKey)
                return currentGameIdx >= 0 ? currentGameIdx : 0
            }
            const idx = app.games.findIndex(g => g.id === app.gameId)
            return idx >= 0 ? window.sidebarCategories.length + idx : 0
        }
        const idx = window.sidebarCategories.findIndex(c => c.key === app.category)
        return idx >= 0 ? idx : 0
    }

    // The selection algebra lives in BulkSelection.qml; these stay as the window
    // API every caller (grid, header, pad handlers) already binds to.
    function bulkCount() {
        return bulkSelection.count()
    }

    function bulkIsChecked(path) {
        return bulkSelection.isChecked(path)
    }

    function bulkAllSelected() {
        return bulkSelection.allSelected()
    }

    // A delete confirmation owns all input while it is visible: nothing behind
    // it may change the selection, open menus or switch pages.
    function activeConfirmDialog() {
        if (deleteDialog.visible)
            return deleteDialog
        return bulkDeleteDialog.visible ? bulkDeleteDialog : null
    }

    function confirmDialogOpen() {
        return window.activeConfirmDialog() !== null
    }

    // The in-window modal that owns pad input, or null: a delete
    // confirmation, then Help, then About / What's New. Background shortcuts
    // are dropped while one is up. Share and the lightbox are routed before
    // any of this runs (DesktopPadRouter).
    function activeModal() {
        const confirm = window.activeConfirmDialog()
        if (confirm)
            return confirm
        if (helpDialog.visible)
            return helpDialog
        return aboutDialog.visible ? aboutDialog : null
    }

    function bulkToggle(index, extendRange) {
        if (window.confirmDialogOpen())
            return
        if (bulkSelection.toggle(index, extendRange))
            sounds.play("nav_tick")
    }

    function bulkClear() {
        bulkSelection.clear()
    }

    function bulkEnter() {
        if (grid.count === 0)
            return
        window.menuOpen = false
        window.sidebarFocused = false
        window.bulkMode = true
        window.bulkClear()
        grid.forceActiveFocus()
    }

    function bulkExit() {
        window.bulkMode = false
        window.bulkClear()
        window.focusGalleryOrSidebar()
    }

    // Settings from a button rather than the sidebar row: same end state the
    // sidebar produces, minus the sidebar cursor.
    function openSettings() {
        if (window.settingsOpen)
            return
        if (window.bulkMode)
            window.bulkExit()
        window.menuOpen = false
        window.helpOpen = false
        window.settingsOpen = true
        window.sidebarFocused = false
        sounds.play("nav_tick")
    }

    function padBulkToggle() {
        if (window.confirmDialogOpen())
            return
        if (window.bulkMode)
            window.bulkExit()
        else
            window.bulkEnter()
        sounds.play("nav_tick")
    }

    function bulkSelectAll() {
        if (window.confirmDialogOpen())
            return
        sounds.play(bulkSelection.selectAll() ? "nav_tick" : "favorite")
    }

    function bulkRows() {
        return bulkSelection.rows()
    }

    // Freeze database and file identities before displaying the confirmation.
    property var pendingBulkDeletePaths: []

    function bulkAskDelete() {
        if (window.confirmDialogOpen())
            return
        app.gallery.previewDeletion(window.bulkRows())
    }

    function showBulkPreview(paths) {
        if (!window.visible || !window.bulkMode || window.confirmDialogOpen() || window.settingsOpen)
            return
        var n = paths.length
        if (n === 0)
            return
        window.pendingBulkDeletePaths = paths
        //% "%n capture will be moved to the Recycle Bin.\nFiles in watched folders are left untouched."
        bulkDeleteDialog.message = qsTrId("gamehq.gallery.delete_selected.message", n)
        bulkDeleteDialog.open()
    }

    function bulkConfirmDelete() {
        var paths = window.pendingBulkDeletePaths
        window.pendingBulkDeletePaths = []
        if (paths.length === 0) {
            window.bulkExit()
            return
        }
        sounds.play("confirm")
        app.deleteConfirmedCaptures(paths)
        window.bulkExit()
    }

    // ───────────────── Flat sidebar list helpers (sidebarFocused mode) ─────────────────
    function sidebarFlatCount() {
        return window.toolsToggleIndex() + 7  // +tools toggle +Settings +Help +About +Support +mode +language
    }

    // A mouse click on a sidebar row puts the cursor there; the ring stays
    // hidden until a key or the pad continues from it.
    function sidebarRowClicked(i) {
        if (window.bulkMode)
            return   // a selection in progress keeps the cursor in the grid
        window.menuOpen = false
        window.sidebarFocused = true
        window.sidebarHoverIndex = i
        Qt.callLater(window.focusNavigationTarget)
    }

    // Puts real key focus on the surface that owns the cursor. The grid holds
    // the gallery key handlers; with Settings open it is hidden, so the
    // sidebar cursor gets its own key target.
    function focusNavigationTarget() {
        if (window.surfaceCovered())
            return
        if (!window.settingsOpen)
            grid.forceActiveFocus()
        else if (window.sidebarFocused)
            sidebarKeys.forceActiveFocus()
    }

    function refreshSidebarHoverIndex() {
        // Snap the cursor to the row that's currently active so entering the
        // sidebar always lands on the row the user is already looking at.
        if (window.settingsOpen) {
            window.sidebarHoverIndex = window.toolsToggleIndex() + 1
        } else if (window.helpOpen) {
            window.sidebarHoverIndex = window.toolsToggleIndex() + (window.toolsCollapsed ? 0 : 2)
        } else {
            window.sidebarHoverIndex = window.currentTabIndex()
        }
    }

    function focusGalleryOrSidebar() {
        if (aboutDialog.visible || helpDialog.visible || lightbox.visible)
            return
        // Settings replaces the gallery surface. Focusing the hidden grid here
        // wins the same callLater race as SettingsView.activate() and leaves no
        // visible controller cursor after opening or closing a modal.
        if (window.settingsOpen) {
            window.sidebarFocused = false
            settingsView.restoreFocus()
            return
        }
        // An empty gallery has nothing meaningful to focus on. Keep the real
        // key target on the grid (it owns the desktop key handlers), but put
        // the visible controller cursor in the sidebar so the first D-pad
        // movement gives immediate feedback.
        if (!window.settingsOpen && !window.helpOpen && grid.count === 0) {
            window.sidebarFocused = true
            window.refreshSidebarHoverIndex()
        } else {
            window.sidebarFocused = false
        }
        grid.forceActiveFocus()
    }

    function requestControllerFocusRestore() {
        window.controllerFocusRestorePending = true
        app.requestDesktopFocus()
        Qt.callLater(window.finishControllerFocusRestore)
    }

    function finishControllerFocusRestore() {
        if (!window.controllerFocusRestorePending || !window.active)
            return
        window.controllerFocusRestorePending = false
        window.focusGalleryOrSidebar()
    }

    // Triangle on a game row pins/unpins it; the cursor follows the game to
    // its new place in the list.
    function toggleSidebarGamePin(i) {
        const gi = i - window.sidebarCategories.length
        if (gi < 0 || gi >= app.games.length)
            return
        const game = app.games[gi]
        sounds.play("nav_tick")
        app.setGamePinned(game.id, !game.pinned)
        const moved = app.games.findIndex(g => g.id === game.id)
        if (moved >= 0)
            window.sidebarHoverIndex = window.sidebarCategories.length + moved
    }

    function activateSidebarRow(i) {
        const catCount = window.sidebarCategories.length
        const gameCount = app.games.length
        if (i < catCount) {
            window.settingsOpen = false; window.helpOpen = false
            const f = SidebarCategories.resolveFilter(window.sidebarCategories[i].key,
                                                      app.currentGameId)
            app.setGameCategory(f.category, f.gameId)
        } else if (i < catCount + gameCount) {
            window.settingsOpen = false; window.helpOpen = false
            app.setGame(app.games[i - catCount].id)
        } else if (i === catCount + gameCount) {  // Tools toggle: the cursor stays on it.
            window.toggleTools()
            return
        } else if (i === catCount + gameCount + 1) {
            window.helpOpen = false; window.settingsOpen = true
        } else if (i === catCount + gameCount + 2) {
            window.openHelp()
            return
        } else if (i === catCount + gameCount + 3) {  // About / What's New is a modal over the current page.
            window.openAbout(false)
            return
        } else if (i === catCount + gameCount + 4) {  // Support: opens the donation page; the cursor stays.
            sounds.play("confirm")
            desktopSidebar.openSupport()
            return
        } else if (i === catCount + gameCount + 5) {  // Sidebar mode toggle: the cursor stays on it.
            window.cycleSidebarMode()
            return
        } else {  // Language: open its list; the pad walks it until Cross or Circle.
            window.openSidebarLanguageList()
            return
        }
        sounds.play("nav_tick")
        // Gallery pages return to the grid only when it has captures; an empty
        // result keeps the visible controller cursor in the sidebar.
        Qt.callLater(window.focusGalleryOrSidebar)
    }

    // Sidebar language list driven by the pad (see padNavigateVertical,
    // padConfirm and padBack): nothing changes until Cross picks a row.
    function sidebarLanguageListOpen() {
        return desktopSidebar.languageCombo.popup.visible
    }
    function openSidebarLanguageList() {
        const combo = desktopSidebar.languageCombo
        combo.popup.open()
        combo.padBeginHighlight()
        sounds.play("confirm")
    }
    function closeSidebarLanguageList() {
        const combo = desktopSidebar.languageCombo
        combo.padHighlight = -1
        combo.popup.close()
    }

    function sidebarStepVertical(direction) {
        const total = window.sidebarFlatCount()
        if (total <= 0)
            return
        let next = (window.sidebarHoverIndex + direction + total) % total
        // Collapsed tools: Help/About/Support and the language row are hidden.
        while (window.isFoldedToolRow(next))
            next = (next + direction + total) % total
        window.sidebarHoverIndex = next
        sounds.play("nav_tick")
    }

    // Tools group (Help, About, Support, language; Settings stays) collapsed behind the
    // divider toggle; persisted as ui.main_tools_collapsed.
    property bool toolsCollapsed: {
        const v = app.config("ui.main_tools_collapsed", false)
        return v === true || v === "true"
    }
    // Rows the folded tools group hides: Help, About, Support (T+2..T+4) and
    // the language selector (T+6). Settings (T+1) and the mode toggle stay.
    function isFoldedToolRow(i) {
        const t = window.toolsToggleIndex()
        return window.toolsCollapsed && ((i >= t + 2 && i <= t + 4) || i === t + 6)
    }

    function toggleTools() {
        window.toolsCollapsed = !window.toolsCollapsed
        app.setConfig("ui.main_tools_collapsed", window.toolsCollapsed)
        if (window.isFoldedToolRow(window.sidebarHoverIndex))
            window.sidebarHoverIndex = window.toolsToggleIndex()
        if (window.toolsCollapsed && window.sidebarLanguageListOpen())
            window.closeSidebarLanguageList()
        sounds.play("nav_tick")
    }

    // Column count of the visible grid — used to detect column edges so the
    // grid row-wraps (rightmost → next row leftmost, leftmost → prev row rightmost).
    function gridColumnCount() {
        return window.gridColumns(grid.width)
    }

    function padTabStep(direction) {
        if (window.confirmDialogOpen())
            return
        if (window.sidebarLanguageListOpen())
            return
        if (helpDialog.visible)
            return
        if (aboutDialog.visible) {
            aboutDialog.padVertical(direction)
            return
        }
        if (window.settingsOpen) {
            settingsView.padCategoryStep(direction)
            return
        }
        if (window.menuOpen || window.bulkMode || window.helpOpen)
            return
        // L1/R1 no longer cycles tabs inside the sidebar — instead it jumps
        // focus between the two panels: L1 → left panel (sidebar, controller
        // driven via D-pad ↑↓), R1 → right panel (thumbnail grid, works as
        // before). Up/Down already does the right thing per region (see
        // padNavigateVertical), so this just flips which region is "active".
        if (direction < 0) {
            // L1: enter the sidebar (left panel). No-op if already there.
            if (window.sidebarFocused)
                return
            window.sidebarFocused = true
            window.refreshSidebarHoverIndex()
            window.focusNavigationTarget()
        } else {
            // R1: enter the thumbnail grid (right panel). No-op if already there.
            if (grid.count === 0) {
                window.focusGalleryOrSidebar()
                return
            }
            if (!window.sidebarFocused)
                return
            window.sidebarFocused = false
            grid.forceActiveFocus()
        }
        sounds.play("nav_tick")
    }

    function padNavigate(direction) {
        const confirm = window.activeConfirmDialog()
        if (confirm) { confirm.padHorizontal(direction); return }
        if (window.sidebarLanguageListOpen())
            return
        if (helpDialog.visible)
            return
        if (aboutDialog.visible) {
            aboutDialog.padStep(direction)
            return
        }
        // Settings is three panels — sidebar │ categories │ options — and
        // Left/Right walks between them. Right off the sidebar enters the
        // categories; Left past the categories returns to the sidebar.
        if (window.settingsOpen) {
            if (window.sidebarFocused) {
                if (direction > 0) {
                    window.sidebarFocused = false
                    settingsView.enterPanel(settingsView.panelCategories)
                }
                return
            }
            if (!settingsView.padPanelStep(direction)) {
                window.sidebarFocused = true
                window.refreshSidebarHoverIndex()
                window.focusNavigationTarget()
                sounds.play("nav_tick")
            }
            return
        }
        if (window.menuOpen || window.helpOpen)
            return
        window.focusNavigationTarget()
        if (window.sidebarFocused) {
            // RIGHT returns to the grid — the mirror of LEFT-at-the-edge
            // entering the sidebar below. LEFT stays a no-op; L1/R1 still
            // jump panels as a shortcut (see padTabStep).
            if (direction > 0 && grid.count > 0) {
                window.sidebarFocused = false
                grid.forceActiveFocus()
                sounds.play("nav_tick")
            }
            return
        }
        if (grid.count === 0) {
            window.focusGalleryOrSidebar()
            return
        }
        const cols = window.gridColumnCount()
        const col = grid.currentIndex % cols
        if (direction < 0) {
            // LEFT at the leftmost column enters the sidebar; rows never
            // wrap. Bulk mode stays inside the grid (the sidebar has no
            // meaning for a selection in progress), so the edge just clamps.
            if (col === 0) {
                if (window.bulkMode)
                    return
                window.sidebarFocused = true
                window.refreshSidebarHoverIndex()
                sounds.play("nav_tick")
                return
            }
            grid.moveCurrentIndexLeft()
        } else {
            // RIGHT clamps at the row edge and at the last item; rows never
            // wrap.
            if (col === cols - 1 || grid.currentIndex === grid.count - 1)
                return
            grid.moveCurrentIndexRight()
        }
        grid.revealCurrent()
    }

    function padNavigateVertical(direction) {
        const confirm = window.activeConfirmDialog()
        if (confirm) { confirm.padStep(direction); return }
        if (window.sidebarLanguageListOpen()) {
            desktopSidebar.languageCombo.padStep(direction)
            sounds.play("nav_tick")
            return
        }
        if (helpDialog.visible) {
            helpDialog.padScroll(direction)
            return
        }
        if (aboutDialog.visible) {
            aboutDialog.padStep(direction)
            return
        }
        if (window.settingsOpen) {
            // Up/Down moves inside whichever panel is focused, never across.
            if (window.sidebarFocused)
                window.sidebarStepVertical(direction)
            else
                settingsView.padFocusStep(direction)
            return
        }
        if (window.helpOpen)
            return
        window.focusNavigationTarget()
        if (window.menuOpen) {
            const menuCount = padMenu.entries.length
            window.menuIndex = (window.menuIndex + direction + menuCount) % menuCount
            sounds.play("nav_tick")
        } else if (window.sidebarFocused) {
            window.sidebarStepVertical(direction)
        } else if (grid.count === 0) {
            window.focusGalleryOrSidebar()
            window.sidebarStepVertical(direction)
        } else {
            // Explicit boundary clamp so spurious events (or a stuck analog
            // stick reading) can't wrap or jump: no item above the first row,
            // no item below the last row.
            const cols = window.gridColumnCount()
            if (direction < 0) {
                if (grid.currentIndex < cols)
                    return
                grid.moveCurrentIndexUp()
            } else {
                // currentIndex + cols >= count means no item sits directly
                // below (handles partial last rows too).
                if (grid.currentIndex + cols >= grid.count)
                    return
                grid.moveCurrentIndexDown()
            }
            grid.revealCurrent()
        }
    }

    // Right stick: wheel-like scroll of whatever surface is showing. The
    // selection stays put — the next D-pad move snaps the view back to it.
    function padScroll(direction) {
        if (helpDialog.visible) {
            helpDialog.padScroll(direction)
            return
        }
        if (aboutDialog.visible) {
            // Only the full release notes scroll; the compact About card
            // keeps Up/Down as focus steps and has nothing to wheel.
            if (aboutDialog.showFullNotes)
                aboutDialog.padVertical(direction)
            return
        }
        if (window.confirmDialogOpen())
            return
        if (window.settingsOpen) {
            settingsView.padScroll(direction)
            return
        }
        if (window.helpOpen || window.menuOpen)
            return
        if (grid.count > 0)
            grid.scrollBy(direction)
    }

    function padConfirm() {
        const confirm = window.activeConfirmDialog()
        if (confirm) { confirm.padConfirm(); return }
        if (window.sidebarLanguageListOpen()) {
            sounds.play("confirm")
            desktopSidebar.languageCombo.padCommitHighlighted()
            return
        }
        if (helpDialog.visible) { helpDialog.padConfirm(); return }
        if (aboutDialog.visible) { aboutDialog.padConfirm(); return }
        if (window.settingsOpen) {
            // On the sidebar, Cross still activates the sidebar row (it is the
            // app's nav, not a settings control).
            if (window.sidebarFocused)
                window.activateSidebarRow(window.sidebarHoverIndex)
            else
                settingsView.padConfirm()
            return
        }
        if (window.helpOpen)
            return
        if (window.bulkMode) {
            const rec = app.gallery.get(grid.currentIndex)
            if (rec.filePath)
                window.bulkToggle(grid.currentIndex, false)
            return
        }
        if (window.menuOpen) {
            window.padMenuConfirm()
        } else if (window.sidebarFocused) {
            window.activateSidebarRow(window.sidebarHoverIndex)
        } else {
            sounds.play("confirm")
            lightbox.openAt(grid.currentIndex)
        }
    }

    function padFavorite() {
        if (window.activeModal() || window.menuOpen || window.settingsOpen || window.helpOpen)
            return
        if (window.sidebarFocused) {
            window.toggleSidebarGamePin(window.sidebarHoverIndex)
            return  // on other sidebar rows Triangle does nothing
        }
        if (window.bulkMode) {
            window.bulkSelectAll()
            return
        }
        sounds.play("favorite")
        app.toggleFavorite(grid.currentIndex)
    }

    function padToggleMenu() {
        if (window.activeModal() || window.settingsOpen || grid.count === 0)
            return
        if (window.sidebarFocused)
            return  // action menu only acts on a grid tile
        if (window.bulkMode) {
            window.bulkAskDelete()
            return
        }
        window.menuOpen = !window.menuOpen
        if (window.menuOpen)
            window.menuIndex = 0
    }

    function padMenuConfirm() {
        window.runMenuAction(padMenu.currentActionId())
    }

    // Acts on the stable action id of a menu entry, never on its position.
    function runMenuAction(actionId) {
        const row = grid.currentIndex
        const rec = app.gallery.get(row)
        window.menuOpen = false
        switch (actionId) {
        case "share":
            window.openShare(rec)
            return
        case "show_in_folder":
            app.showInFolder(row)
            break
        case "delete":
            window.askDelete(row, rec.gameName, rec.dateText)
            break
        case "bulk_select":
            window.bulkEnter()
            break
        default:
            return
        }
        sounds.play("confirm")
    }

    // Share flow for one capture record ({ filePath, gameName, ... }).
    function openShare(rec) {
        if (!rec || !rec.filePath)
            return
        shareDialog.openFor(rec.filePath, rec.gameName)
    }

    // The Share dialog that currently owns pad input, or null. The lightbox
    // is its own window with its own instance.
    function activeShareDialog() {
        if (lightbox.visible && lightbox.shareOpen)
            return lightbox.shareDialog
        return shareDialog.isOpen ? shareDialog : null
    }

    function padBack() {
        const confirm = window.activeConfirmDialog()
        if (confirm) { confirm.padBack(); return }
        if (window.sidebarLanguageListOpen()) { window.closeSidebarLanguageList(); return }
        if (helpDialog.visible) { helpDialog.close(); return }
        if (aboutDialog.visible) { aboutDialog.close(); return }
        if (window.settingsOpen) {
            // Circle unwinds one step at a time: dropdown → options →
            // categories → out of Settings entirely.
            if (!window.sidebarFocused && settingsView.padBack())
                return
            window.settingsOpen = false
            window.focusGalleryOrSidebar()
        } else if (window.bulkMode) {
            window.bulkExit()
        } else if (window.sidebarFocused) {
            if (grid.count === 0)
                return
            window.sidebarFocused = false
            grid.forceActiveFocus()
        } else if (window.menuOpen) {
            window.menuOpen = false
        } else if (lightbox.visible) {
            lightbox.close()
        }
    }

    // Controller commands: Share, then the lightbox, then the pad* handlers
    // above (see DesktopPadRouter).
    DesktopPadRouter {
        target: input
        host: window
        viewer: lightbox
    }

    Connections {
        target: lightbox
        function onActiveChanged() {
            input.setDesktopFocused(window.active || lightbox.active)
        }
        function onVisibleChanged() {
            input.setPlaybackActive(lightbox.visible
                                    && lightbox.current.captureType === "video")
        }
        function onIndexChanged() {
            input.setPlaybackActive(lightbox.visible
                                    && lightbox.current.captureType === "video")
        }
    }

    // The active skin's background (design-system §1: never flat black). Nothing
    // opaque may be painted between it and the content.
    ThemeBackdrop {
        parent: uiSurface.contentItem
        anchors.fill: parent
        z: -1
    }

    // ─────────────────────── Window frame ───────────────────────
    // Above the dialogs, like the title bar Windows would draw.
    Item {
        id: windowTopEdge
        parent: uiSurface.contentItem
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: Theme.s16
    }
    WindowHeader {
        id: windowHeader
        parent: uiSurface.contentItem
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        visible: window.windowHeaderShown
        height: visible ? implicitHeight : 0
        z: 600
        raised: window.windowStyle === "raised"
        updateAvailable: UpdateUi.releaseVisible(updates)
        availableVersion: updates.latestVersion
        controlsWidth: window.windowControlsReserve
        onAboutRequested: window.openAbout(false)
    }
    WindowControls {
        id: windowControls
        objectName: "windowControls"
        parent: uiSurface.contentItem
        visible: window.windowStyle !== "classic"
        anchors.top: parent.top
        anchors.topMargin: Math.round(window.windowCompact
            ? Theme.s16 + (Theme.windowTitleRowHeight - height) / 2
            : (windowHeader.height - height) / 2)
        anchors.right: parent.right
        anchors.rightMargin: window.windowCompact ? Theme.s16 : Theme.s8
        width: implicitWidth
        height: implicitHeight
        z: 601
        separated: window.titleRowShared && !window.settingsOpen
        maximized: window.visibility === Window.Maximized
        maximizeHovered: windowChrome.maximizeHovered
        maximizePressed: windowChrome.maximizePressed
        onMinimizeClicked: windowChrome.minimize()
        onMaximizeClicked: window.toggleMaximized()
        onCloseClicked: window.close()
    }

    // Key target for the sidebar cursor while Settings hides the grid: same
    // routing as the grid's own key handlers.
    Item {
        id: sidebarKeys
        parent: uiSurface.contentItem
        Keys.onPressed: (event) => {
            window.usingGamepad = false
            event.accepted = input.handleKeyPressed(event.key, event.modifiers,
                                                    event.isAutoRepeat)
        }
        Keys.onReleased: (event) => {
            event.accepted = input.handleKeyReleased(event.key, event.modifiers)
        }
    }

    // ─────────────────────── Controller warning ───────────────────────
    // In-flow above sidebar + content (not floating) so it never covers
    // anything; its height animates to zero when there is nothing to report.
    ControllerWarningBanner {
        id: controllerBanner
        parent: uiSurface.contentItem
        anchors.top: windowHeader.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: Theme.s16
        anchors.topMargin: window.windowStyle === "seamless" ? Theme.s4 : Theme.s16
        anchors.rightMargin: Theme.s16 + (window.windowCompact ? window.windowControlsReserve : 0)
        anchors.bottomMargin: 0
        // Settings > Input already shows the same card in place.
        suppressed: window.settingsOpen
                    && settingsView.categoryKeys[settingsView.currentCategory] === "input"
        onSettingsRequested: {
            if (lightbox.visible)
                lightbox.close()
            window.helpOpen = false
            window.settingsOpen = true
            window.sidebarFocused = false
            settingsView.selectCategory(settingsView.categoryKeys.indexOf("input"), false)
        }
    }

    RowLayout {
        parent: uiSurface.contentItem
        anchors.top: controllerBanner.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: Theme.s16
        anchors.topMargin: controllerBanner.height > 0 ? Theme.s12 : 0
        spacing: Theme.s16

        // ───────────────────────── Sidebar ─────────────────────────
        DesktopSidebar {
            id: desktopSidebar
            brandVisible: !window.windowHeaderShown
            categories: window.sidebarCategories
            settingsOpen: window.settingsOpen
            helpOpen: window.helpOpen
            aboutUnread: window.whatsNewSeenVersion !== app.version
            updateAvailable: UpdateUi.releaseVisible(updates)
            availableVersion: updates.latestVersion
            sidebarFocused: window.sidebarFocused
            sidebarHoverIndex: window.sidebarHoverIndex
            cursorVisible: window.surfaceCursorVisible
            onRowClicked: (index) => window.sidebarRowClicked(index)
            mode: window.sidebarMode
            expanded: window.sidebarExpanded
            toolsCollapsed: window.toolsCollapsed
            onModeCycleRequested: window.cycleSidebarMode()
            onToolsToggleRequested: window.toggleTools()
            onPointerInsideChanged: {
                if (pointerInside) {
                    sidebarPointerGrace.stop()
                    window.sidebarPointerHold = true
                } else {
                    sidebarPointerGrace.restart()
                }
            }
            onPageClosed: {
                window.settingsOpen = false
                window.helpOpen = false
            }
            onSettingsRequested: {
                window.helpOpen = false
                window.settingsOpen = true
                // Settings opens on its own category list, for every input.
                window.sidebarFocused = false
                Qt.callLater(window.focusGalleryOrSidebar)
            }
            onHelpRequested: {
                window.openHelp()
            }
            onAboutRequested: window.openAbout(false)
        }
        // ───────────────────────── Settings ─────────────────────────
        ColumnLayout {
            visible: window.settingsOpen
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.fillHeight: true
            spacing: Theme.s16

            // Without a header the window buttons need a title row here too.
            Text {
                id: settingsTitle
                visible: window.titleRowShared
                //% "Settings"
                text: qsTrId("gamehq.navigation.settings")
                color: Theme.text
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontDisplay
                font.weight: Font.Light
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredHeight: Theme.windowTitleRowHeight
                Layout.rightMargin: window.windowControlsReserve
            }
            SettingsView {
                id: settingsView
                visible: window.settingsOpen
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.fillHeight: true
                onCloseRequested: {
                    window.settingsOpen = false
                    window.focusGalleryOrSidebar()
                }
            }
        }

        // ───────────────────────── Content ─────────────────────────
        ColumnLayout {
            visible: !window.settingsOpen
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.s16

            DesktopGalleryHeader {
                id: galleryHeader
                Layout.preferredHeight: window.windowCompact ? Theme.windowTitleRowHeight : -1
                Layout.rightMargin: window.titleRowShared ? window.windowControlsReserve : 0
                titleText: {
                    if (app.currentGameAvailable && app.gameId === app.currentGameId && app.category === "favorites")
                        return window.sidebarCategoryLabels["game_favorites"]
                    if (app.gameId >= 0) {
                        for (const g of app.games)
                            if (g.id === app.gameId) return g.name
                    }
                    return window.sidebarCategoryLabels[app.category] || app.category
                }
                bulkMode: window.bulkMode
                bulkCount: window.bulkCount()
                bulkAllSelected: window.bulkAllSelected()
                onBulkEnterRequested: window.bulkEnter()
                onBulkSelectAllRequested: window.bulkSelectAll()
                onBulkDeleteRequested: window.bulkAskDelete()
                onBulkExitRequested: window.bulkExit()
            }
            DesktopGalleryGrid {
                id: grid
                loadAtOnce: window.returning
                columns: window.gridColumns(grid.viewWidth)
                zoomLevel: window.zoomLevel
                bulkMode: window.bulkMode
                bulkIsChecked: window.bulkIsChecked
                deleteDialog: deleteDialog
                bulkDeleteDialog: bulkDeleteDialog
                ownsCursor: !window.sidebarFocused
                cursorVisible: window.surfaceCursorVisible
                onTileClicked: window.sidebarFocused = false
                onCaptureActivated: (index) => lightbox.openAt(index)
                onDeleteRequested: (index, gameName, dateText) => window.askDelete(index, gameName, dateText)
                onShareRequested: (index) => window.openShare(app.gallery.get(index))
                inputBlocked: shareDialog.isOpen || window.activeModal() !== null
                onAddFolderRequested: folderDialog.open()
                onKeyboardActivity: window.usingGamepad = false
                onBulkToggleRequested: (index, extendRange) => window.bulkToggle(index, extendRange)
                onBulkDeleteRequested: window.bulkAskDelete()
                onBulkSelectAllRequested: window.bulkSelectAll()
                onCountChanged: {
                    if (count === 0 && !window.settingsOpen && !window.helpOpen
                            && !aboutDialog.visible && !helpDialog.visible
                            && !lightbox.visible)
                        Qt.callLater(window.focusGalleryOrSidebar)
                }
            }

            DesktopGalleryFooter {
                hasCaptures: grid.count > 0
                sidebarFocused: window.sidebarFocused
                bulkMode: window.bulkMode
                usingGamepad: window.usingGamepad
                zoomLevel: window.zoomLevel
                onZoomOutRequested: window.zoomOut()
                onZoomMoved: (value) => window.zoomLevel = value
                onZoomInRequested: window.zoomIn()
            }
        }

    }

    // ───────────────────────── Update banner ─────────────────────────
    // Floats above the content rather than participating in the RowLayout,
    // so it never has to fight the sidebar/settings/help width math. Only
    // ever shown here (the desktop gallery window) — never above the pad
    // overlay or a running game.
    UpdateBanner {
        parent: uiSurface.contentItem
        id: updateBanner
        anchors.top: controllerBanner.height > 0 ? controllerBanner.bottom : windowHeader.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: Theme.s16
        // Below the row that holds the window buttons.
        anchors.topMargin: Theme.s16 + (window.titleRowShared ? Theme.windowTitleRowHeight + Theme.s8 : 0)
        z: 50
        onDetailsRequested: window.openAbout(false)
    }

    FolderDialog {
        id: folderDialog
        //% "Choose a folder to watch"
        title: qsTrId("gamehq.library.folder_dialog.title")
        onAccepted: app.addWatchedFolder(selectedFolder)
    }

    // ───────────────────────── Lightbox viewer ─────────────────────────
    Lightbox {
        id: lightbox
        parentWindow: window
        galleryModel: app.gallery
        onClosed: window.requestControllerFocusRestore()
    }

    // ───────────────────────── Delete confirmation ─────────────────────────
    property var pendingDeletePath: []

    function askDelete(row, name, date) {
        window.pendingDeletePath = app.gallery.deletionTargets([row])
        if (!window.pendingDeletePath.length) return
        //% "%1 · %2\nThe file will be moved to the Recycle Bin. Files in watched folders are left untouched."
        deleteDialog.message = qsTrId("gamehq.gallery.delete_capture.message").arg(name).arg(date)
        deleteDialog.open()
    }

    ConfirmDialog {
        parent: uiSurface.contentItem
        id: deleteDialog
        anchors.fill: parent
        anchors.topMargin: windowHeader.height
        z: 100
        //% "Delete capture?"
        title: qsTrId("gamehq.gallery.delete_capture.title")
        //% "Delete"
        confirmLabel: qsTrId("gamehq.action.delete")
        onConfirmed: {
            sounds.play("confirm")
            const row = app.gallery.confirmedRows(window.pendingDeletePath)[0]
            if (row >= 0)
                app.deleteCapture(row)
            window.pendingDeletePath = []
        }
        onCanceled: window.pendingDeletePath = []
        // The tile that had the focus may be the one that was deleted.
        onVisibleChanged: if (!visible) Qt.callLater(window.focusNavigationTarget)
    }

    ConfirmDialog {
        parent: uiSurface.contentItem
        id: bulkDeleteDialog
        anchors.fill: parent
        anchors.topMargin: windowHeader.height
        z: 100
        //% "Delete selected captures?"
        title: qsTrId("gamehq.gallery.delete_selected.title")
        //% "Delete"
        confirmLabel: qsTrId("gamehq.action.delete")
        onConfirmed: window.bulkConfirmDelete()
        onCanceled: window.pendingBulkDeletePaths = []
        onVisibleChanged: if (!visible) Qt.callLater(window.focusNavigationTarget)
    }

    AboutWhatsNewDialog {
        parent: uiSurface.contentItem
        id: aboutDialog
        anchors.fill: parent
        anchors.topMargin: windowHeader.height
        z: 500
        onVisibleChanged: input.cancelNavigationRepeat()
        onClosed: window.finishAbout()
        onUpdateSettingsRequested: window.openAboutSettings()
        onUpdateDeferred: updateBanner.dismiss()
    }

    HelpDialog {
        parent: uiSurface.contentItem
        id: helpDialog
        anchors.fill: parent
        anchors.topMargin: windowHeader.height
        z: 500
        onClosed: window.finishHelp()
    }

    // ───────────────────────── Pad action menu (Square) ─────────────────────────
    // Share / Show in folder / Delete for the currently pad-selected tile — mouse
    // users already have per-tile hover icons for this; pad users need an
    // equivalent that doesn't require hovering.
    OverlayActionMenu {
        parent: uiSurface.contentItem
        id: padMenu
        z: 90
        // Bulk select is desktop-only, so it is added here rather than in the
        // shared component. padMenuConfirm() maps these by index.
        entries: [
            //% "Share"
            { id: "share", label: qsTrId("gamehq.gallery.action.share") },
            //% "Show in folder"
            { id: "show_in_folder", label: qsTrId("gamehq.gallery.action.show_in_folder") },
            //% "Delete"
            { id: "delete", label: qsTrId("gamehq.action.delete") },
            //% "Bulk select"
            { id: "bulk_select", label: qsTrId("gamehq.gallery.action.bulk_select") }
        ]
        open: window.menuOpen
        currentIndex: window.menuIndex
        onCloseRequested: window.menuOpen = false
        onItemHovered: function(index) { window.menuIndex = index }
        onActionConfirmed: function(actionId) { window.runMenuAction(actionId) }
    }

    // ───────────────────────── Share (docs/share-platform.md) ─────────────────────────
    // Modal: while open it owns all pad input (see activeShareDialog()).
    ShareDialog {
        parent: uiSurface.contentItem
        id: shareDialog
        onClosed: Qt.callLater(window.focusGalleryOrSidebar)
    }
}
