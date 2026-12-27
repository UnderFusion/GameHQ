import QtQuick
import QtTest
import GameHQ
import "../../src/ui/qml/settings" as Settings

TestCase {
    name: "ImportCleanupUi"
    when: windowShown
    visible: true
    // Narrow settings pane inside the 1024x640 desktop minimum.
    width: 536
    height: 600

    QtObject {
        id: app
        property string capturesRoot: "X:/Captures"
        property string screenshotsRoot: capturesRoot
        property string clipsRoot: capturesRoot
        property var managedRoots: [capturesRoot]
        property var watchedFolders: ["Y:/Example"]
        property bool lastScanAvailable: true
        property int lastScanAdded: 0
        property bool importCleanupBusy: false
        property bool cleanupEnabled: false
        property int applied: 0
        property bool lastIncluded: false
        signal importCleanupFinished(var result)
        signal configChanged(string key, var value)
        signal configGroupReset(string prefix)
        function config(key, fallback) {
            return key === "library.auto_remove_imports" ? cleanupEnabled : fallback
        }
        function setConfig(key, value) {
            cleanupEnabled = value
            configChanged(key, value)
        }
        function previewImportCleanup() { importCleanupBusy = true }
        function cleanUpImports(include) {
            ++applied
            lastIncluded = include
            importCleanupBusy = true
        }
        function deliver(preview, favorites, changed) {
            importCleanupBusy = false
            importCleanupFinished({ok: true, preview: preview, changed: changed === true,
                screenshots: preview ? 2 : 0, videos: preview ? 1 : 0,
                favoriteScreenshots: favorites, favoriteVideos: 0,
                removed: preview ? 0 : 3, cacheFailures: 0})
        }
    }

    QtObject {
        id: sounds
        function play(event) {}
    }

    Settings.LibrarySettingsPage {
        id: page
        anchors.fill: parent
    }

    function control(name) {
        const item = findChild(page, name)
        verify(item !== null, name)
        return item
    }

    function init() {
        page.visible = true
        app.importCleanupBusy = false
        app.applied = 0
        app.lastIncluded = false
        page.cleanupResult = null
    }

    function cleanup() {
        page.visible = false
        Theme.activeSkin = "obsidian"
    }

    function openPreview() {
        const button = control("cleanupButton")
        button.forceActiveFocus()
        button.clicked()
        verify(app.importCleanupBusy)
        app.deliver(true, 1)
        const dialog = control("cleanupDialog")
        tryCompare(dialog, "visible", true)
        tryCompare(control("cancelCleanup"), "activeFocus", true)
        return dialog
    }

    function test_controllerToggleAndCancelRestoreFocus() {
        const dialog = openPreview()
        const favorites = control("includeFavorites")
        verify(!favorites.checked)
        dialog.padVertical(-1)
        tryCompare(favorites, "activeFocus", true)
        dialog.padConfirm()
        verify(favorites.checked)
        compare(dialog.screenshots, 3)
        dialog.padBack()
        tryCompare(dialog, "visible", false)
        tryCompare(control("cleanupButton"), "activeFocus", true)
        compare(app.applied, 0)
    }

    function test_keyboardCheckboxAndConfirm() {
        const dialog = openPreview()
        keyClick(Qt.Key_Tab)
        const favorites = control("includeFavorites")
        tryCompare(favorites, "activeFocus", true)
        keyClick(Qt.Key_Space)
        verify(favorites.checked)
        keyClick(Qt.Key_Tab)
        tryCompare(control("confirmCleanup"), "activeFocus", true)
        keyClick(Qt.Key_Return)
        tryCompare(dialog, "visible", false)
        compare(app.applied, 1)
        verify(app.lastIncluded)
        app.deliver(false, 0)
        compare(page.cleanupResult.removed, 3)
    }

    function test_reopeningSettingsDoesNotResurrectAnOldPreview() {
        control("cleanupButton").clicked()
        verify(app.importCleanupBusy)
        page.visible = false
        page.visible = true
        app.deliver(true, 1)
        verify(!control("cleanupDialog").visible)

        const dialog = openPreview()
        control("confirmCleanup").clicked()
        verify(app.importCleanupBusy)
        page.visible = false
        app.deliver(false, 0)
        page.visible = true
        verify(!dialog.visible)
        compare(page.cleanupResult.removed, 3)
    }

    function test_controlsFitInEachTheme() {
        const dialog = openPreview()
        const favorites = control("includeFavorites")
        const button = control("cleanupButton")
        verify(!button.label.startsWith("gamehq."), "Generated Polish translations were not loaded")
        compare(Theme.skinOrder.length, 13)
        for (const skin of Theme.skinOrder) {
            Theme.activeSkin = skin
            wait(0)
            compare(favorites.palette.windowText, Theme.text, skin)
            verify(!favorites.contentItem.truncated, skin + ": checkbox label clipped "
                   + [page.width, dialog.cardWidth, favorites.width, favorites.contentItem.width,
                      favorites.contentItem.implicitWidth, favorites.text].join(" / "))
            verify(button.width <= page.width - Theme.s16 * 2, skin + ": cleanup button clipped")
            verify(dialog.cardX >= 0 && dialog.cardX + dialog.cardWidth <= page.width,
                   skin + ": card outside pane width")
            verify(dialog.cardY >= 0 && dialog.cardY + dialog.cardHeight <= page.height,
                   skin + ": card outside pane height")
        }
    }
}
