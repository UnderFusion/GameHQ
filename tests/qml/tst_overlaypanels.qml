import QtQuick
import QtTest
import "../../src/ui/qml"
import "../../src/ui/qml/components" as Viewers

TestCase {
    id: fixture
    name: "OverlayPanels"

    property var window
    property int hideRequests
    property string sharedPath
    property bool playbackActive
    // Stub deletion bookkeeping: no real media is touched.
    property var deleteRequests: []
    property var fileIdentities: ({})

    function identityFor(path) {
        return fileIdentities[path] !== undefined ? fileIdentities[path] : "v1:" + path
    }

    QtObject {
        id: app
        property bool currentGameAvailable: false
        property int currentGameId: -1
        property var games: []
        property string version: "test"
        signal configChanged(string key, var value)
        signal configGroupReset(string prefix)
        signal currentGameChanged()
        property var navigation: ({
            rememberOverlayCategory: function(gameId, category) {},
            overlayCategory: function(gameId) { return "all" }
        })
        function config(key, fallback) { return fallback }
        function setConfig(key, value) {}
        function overlayCategory(gameId) { return "all" }
        function deleteCaptureFrom(model, row) {
            const rec = model.get(row)
            fixture.deleteRequests.push({ row: row, file: rec ? rec.filePath : "" })
        }
        function deleteConfirmedCaptures(targets) {}
    }

    ListModel {
        id: overlayGallery
        property string category: "all"
        property int gameId: -1
        function setFilter(category, gameId) {
            overlayGallery.category = category
            overlayGallery.gameId = gameId
        }
        function rowOf(path) {
            for (let i = 0; i < overlayGallery.count; ++i) {
                if (overlayGallery.get(i).filePath === path)
                    return i
            }
            return -1
        }
        function rowForCapture(id) {
            for (let i = 0; i < overlayGallery.count; ++i)
                if (overlayGallery.get(i).captureId === id)
                    return i
            return -1
        }
        // Same contract as GalleryModel::deletionTargets()/confirmedRows():
        // id, path and MediaIdentity are frozen, and the current row only
        // matches while all three still present it.
        function deletionTargets(rows) {
            const targets = []
            for (let i = 0; i < rows.length; ++i) {
                const row = rows[i]
                if (row < 0 || row >= overlayGallery.count)
                    continue
                const rec = overlayGallery.get(row)
                targets.push({ id: rec.captureId, file: rec.filePath,
                               identity: fixture.identityFor(rec.filePath) })
            }
            return targets
        }
        function confirmedRows(targets) {
            const rows = []
            for (let t = 0; t < targets.length; ++t) {
                const target = targets[t]
                for (let i = 0; i < overlayGallery.count; ++i) {
                    const rec = overlayGallery.get(i)
                    if (rec.captureId === target.id && rec.filePath === target.file
                            && fixture.identityFor(rec.filePath) === target.identity) {
                        rows.push(i)
                        break
                    }
                }
            }
            return rows
        }
        ListElement {
            captureId: 1
            filePath: "example.png"
            fileUrl: ""
            thumbnail: ""
            captureType: "image"
            gameName: "Fixture"
            dateText: "Fixture date"
            favorite: false
        }
    }

    QtObject {
        id: overlay
        property bool closing: false
        property bool foregroundAcquired: true
        property bool internalPanelsEnabled: false
        function hide() {
            fixture.hideRequests += 1
            fixture.window.hide()
        }
    }

    QtObject {
        id: input
        signal overlayNavigate(int direction)
        signal overlayNavigateVertical(int direction)
        signal overlayConfirm()
        signal overlayFavorite()
        signal overlayMenu()
        signal overlayGameStep(int direction)
        signal overlayHideRequested()
        signal playbackPlayPause()
        signal playbackSeek(int direction)
        signal frameGrabRequested()
        function setPlaybackActive(active) { fixture.playbackActive = active }
        function handleKeyPressed(key, modifiers, repeat) { return false }
        function handleKeyReleased(key, modifiers) { return false }
    }

    QtObject {
        id: sounds
        function play(name) {}
    }

    QtObject {
        id: languageManager
        property int layoutDirection: Qt.LeftToRight
        property int translationRevision: 0
        function formatDuration(ms) { return String(ms) }
    }

    QtObject {
        id: shareService
        property bool busy: false
        property string fileName: ""
        signal targetsChanged()
        signal finished(var result)
        function providers() { return [] }
        function open(path, gameName) {
            fixture.sharedPath = path
            return true
        }
        function close() {}
    }

    Component {
        id: overlayComponent
        OverlayWindow { width: 1200; height: 800 }
    }
    Component {
        id: desktopViewerComponent
        Viewers.Lightbox { galleryModel: overlayGallery; parentWindow: fixture.window }
    }

    function openOverlay(enabled) {
        overlay.internalPanelsEnabled = enabled
        window = createTemporaryObject(overlayComponent, null)
        verify(window)
        window.show()
        tryCompare(window, "visible", true)
    }

    function child(name) { return findChild(window.contentItem, name) }

    function enterTestPanel() {
        input.overlayNavigateVertical(-1)
        input.overlayConfirm()
        verify(!window.galleryActive)
        verify(child("internalTestPanel"))
    }

    function init() {
        hideRequests = 0
        sharedPath = ""
        playbackActive = false
        deleteRequests = []
        fileIdentities = ({})
        overlay.closing = false
        app.currentGameAvailable = false
        app.currentGameId = -1
        app.games = []
        setCaptures(["example.png"])
        overlayGallery.setProperty(0, "captureType", "image")
        overlayGallery.setProperty(0, "favorite", false)
        overlayGallery.setProperty(0, "fileUrl", "")
        overlayGallery.setProperty(0, "thumbnail", "")
    }

    function captureRow(path) {
        return {
            captureId: overlayGallery.count + 1,
            filePath: path,
            fileUrl: "",
            thumbnail: "",
            captureType: "image",
            gameName: "Fixture",
            dateText: "Fixture date",
            favorite: false
        }
    }

    function setCaptures(paths) {
        overlayGallery.clear()
        for (let i = 0; i < paths.length; ++i)
            overlayGallery.append(captureRow(paths[i]))
    }

    // The sidebar only records its row key once its index changes.
    function settleSelectionKey() {
        input.overlayNavigateVertical(1)
        input.overlayNavigateVertical(-1)
    }

    function openViewerOnRow(row) {
        input.overlayConfirm()
        const viewer = child("overlayViewer")
        verify(viewer.open)
        for (let i = 0; i < row; ++i)
            input.overlayNavigate(1)
        compare(viewer.index, row)
        return viewer
    }

    function activateWindow() {
        window.requestActivate()
        tryVerify(() => window.activeFocusItem !== null)
    }

    // The menu starts on Share; Delete is two rows down.
    function openMenuDelete() {
        input.overlayMenu()
        input.overlayNavigateVertical(1)
        input.overlayNavigateVertical(1)
        input.overlayConfirm()
    }

    function waitForDeleteDialog() {
        const dialog = child("overlayDeleteDialog")
        tryVerify(() => dialog.visible && dialog.focusedItem() !== null)
        return dialog
    }

    // Cancel is the landing button, so one Right moves to Delete.
    function confirmDeleteDialog(dialog) {
        input.overlayNavigate(1)
        input.overlayConfirm()
        tryVerify(() => !dialog.visible)
    }

    function cleanup() {
        if (window)
            window.hide()
        window = null
    }

    function test_viewerFollowsGallery_data() {
        return [{ tag: "desktop", desktop: true }, { tag: "overlay", desktop: false }]
    }

    function test_viewerFollowsGallery(data) {
        setCaptures(["a.png", "b.png", "c.png", "d.png", "e.png"])
        openOverlay(false)
        const viewer = data.desktop ? createTemporaryObject(desktopViewerComponent, null)
                                    : child("overlayViewer")
        verify(viewer)
        viewer.openAt(2)
        compare(viewer.current.filePath, "c.png")
        overlayGallery.insert(0, captureRow("new.png"))
        compare(viewer.index, 3)
        compare(viewer.current.filePath, "c.png")
        overlayGallery.remove(0)
        compare(viewer.index, 2)
        overlayGallery.move(2, 0, 1)
        compare(viewer.index, 0)
        overlayGallery.move(0, 2, 1)
        compare(viewer.index, 2)
        overlayGallery.setProperty(2, "favorite", true)
        verify(viewer.current.favorite)
        overlayGallery.remove(1, 2)
        compare(viewer.index, 1)
        compare(viewer.current.filePath, "d.png")
        overlayGallery.remove(1)
        compare(viewer.current.filePath, "e.png")
        overlayGallery.remove(1)
        compare(viewer.current.filePath, "a.png")
        overlayGallery.clear()
        compare(viewer.index, -1)
        verify(!viewer.visible)
        overlayGallery.append(captureRow("next.png"))
        compare(viewer.index, -1)
    }

    function test_defaultOffKeepsGalleryNavigation() {
        openOverlay(false)
        compare(child("internalPanelHostLoader").item, null)
        verify(child("overlayGalleryBody").visible)
        input.overlayNavigateVertical(-1)
        input.overlayConfirm()
        verify(window.galleryActive)
        compare(child("internalTestPanelEntry"), null)
        input.overlayHideRequested()
        input.overlayHideRequested()
        compare(hideRequests, 1)
    }

    function test_controllerSwitchAndRelease() {
        openOverlay(true)
        verify(child("internalTestPanelEntry"))
        compare(child("internalTestPanel"), null)
        const gallery = child("overlayGalleryBody")
        window.requestActivate()
        tryVerify(() => window.activeFocusItem !== null)
        const focus = window.activeFocusItem
        for (let i = 0; i < 30; ++i) {
            enterTestPanel()
            verify(!gallery.visible)
            verify(!playbackActive)
            compare(window.activeFocusItem, focus)
            input.overlayNavigate(1)
            input.overlayMenu()
            input.overlayFavorite()
            verify(!window.galleryActive)
            input.overlayHideRequested()
            verify(gallery.visible)
            compare(window.activeFocusItem, focus)
            tryVerify(() => child("internalTestPanel") === null)
        }
        input.overlayHideRequested()
        compare(hideRequests, 1)
        tryCompare(child("internalPanelHostLoader"), "item", null)
    }

    function test_hidingDestroysTestPanelAndStartsInGallery() {
        openOverlay(true)
        enterTestPanel()
        overlay.closing = true
        input.overlayHideRequested()
        verify(!window.galleryActive)
        window.hide()
        tryCompare(child("internalPanelHostLoader"), "item", null)
        tryVerify(() => child("internalTestPanel") === null)
        overlay.closing = false
        window.show()
        tryVerify(() => window.galleryActive && child("internalTestPanelEntry"))
        compare(hideRequests, 0)
    }

    function test_shutdownWhileTestPanelIsActive() {
        openOverlay(true)
        enterTestPanel()
        window.destroy()
        tryVerify(() => !window)
        compare(hideRequests, 0)
    }

    function test_existingShareAndModalPriority() {
        openOverlay(true)
        input.overlayMenu()
        input.overlayConfirm()
        compare(sharedPath, "example.png")
        const share = child("overlayCaptureShareDialog")
        verify(share.isOpen)
        window.openTestPanel()
        verify(window.galleryActive)
        input.overlayHideRequested()
        verify(!share.isOpen)
        enterTestPanel()
        share.openFor("second.png", "Other fixture")
        input.overlayHideRequested()
        verify(!share.isOpen)
        verify(!window.galleryActive)

        const deletion = child("overlayDeleteDialog")
        deletion.open()
        input.overlayConfirm()
        verify(!window.galleryActive)
        input.overlayHideRequested()
        verify(!deletion.visible)
        verify(!window.galleryActive)
        input.overlayHideRequested()
        verify(window.galleryActive)
        compare(hideRequests, 0)
    }

    // 2079 pixels wide: larger than the preview, as captures are.
    readonly property int largeWidth: 2079

    function useLargeCapture() {
        overlayGallery.setProperty(0, "fileUrl",
            String(Qt.resolvedUrl("../../docs/assets/gamehq-gallery.png")))
    }

    function test_previewDecodesOnlyWhatItShows() {
        useLargeCapture()
        openOverlay(false)
        const preview = child("overlayPreview")
        const media = child("previewMedia")
        tryVerify(() => media.sourceWidth > 0)
        verify(media.sourceWidth < largeWidth, "decoded " + media.sourceWidth)
        const drawn = preview.paintedWidth * Screen.devicePixelRatio
        verify(media.sourceWidth >= drawn * preview.mapToItem(null, 1, 0).x
               - drawn * preview.mapToItem(null, 0, 0).x - 2, "sharp enough: " + media.sourceWidth)
        fuzzyCompare(media.sourceWidth / media.sourceHeight, 2079 / 1389, 0.01)

        // A larger preview gets a larger image, still not the whole one.
        const before = media.sourceWidth
        window.width = 1900
        window.height = 1200
        tryVerify(() => media.sourceWidth > before)
        verify(media.sourceWidth < largeWidth)

        // Full screen shows every pixel, from the first moment on something.
        window.width = 1200
        window.height = 800
        input.overlayConfirm()
        const viewer = child("overlayViewer")
        verify(viewer.open)
        verify(child("viewerMedia").sourceWidth > 0)
        tryCompare(child("viewerMedia"), "sourceWidth", largeWidth)
        input.overlayHideRequested()
        verify(!viewer.open)
    }

    function test_hiddenOverlayKeepsNoCapture() {
        useLargeCapture()
        openOverlay(false)
        const preview = child("overlayPreview")
        const media = child("previewMedia")
        tryVerify(() => media.sourceWidth > 0)
        input.overlayConfirm()
        tryCompare(child("viewerMedia"), "sourceWidth", largeWidth)
        window.hide()
        compare(media.sourceWidth, 0)
        compare(String(media.committedUrl), "")
        compare(child("viewerMedia").sourceWidth, 0)

        // The thumbnail stands in until the capture is there again, also when
        // that is still in the image cache.
        overlayGallery.setProperty(0, "thumbnail",
            String(Qt.resolvedUrl("../../assets/installer/wizard-large.png")).replace("file:///", ""))
        window.show()
        verify(media.sourceWidth > 0)
        compare(preview.displayedIndex, 0)
        tryVerify(() => media.committedUrl == overlayGallery.get(0).fileUrl)
        verify(media.sourceWidth > 0 && media.sourceWidth < largeWidth)
    }

    function test_modalsKeepTheKeyFocus() {
        openOverlay(false)
        window.requestActivate()
        tryVerify(() => window.activeFocusItem !== null)
        const focus = window.activeFocusItem
        const share = child("overlayCaptureShareDialog")
        share.openFor("example.png", "Fixture")
        keyClick(Qt.Key_Tab)
        compare(window.activeFocusItem, focus)
        share.close()

        const deletion = child("overlayDeleteDialog")
        deletion.open()
        tryVerify(() => window.activeFocusItem !== focus)
        input.overlayHideRequested()
        verify(!deletion.visible)
        compare(window.activeFocusItem, focus)
    }

    function test_switchReleasesPlaybackRouting() {
        overlayGallery.setProperty(0, "captureType", "video")
        openOverlay(true)
        input.overlayConfirm()
        verify(playbackActive)
        enterTestPanel()
        verify(!playbackActive)
        input.frameGrabRequested()
        input.playbackPlayPause()
        verify(!playbackActive)
        input.overlayHideRequested()
        verify(window.galleryActive)
        verify(!playbackActive)
    }

    function gameRow(id) { return { id: id, name: "Game " + id, iconPath: "", pinned: false } }

    function gameRows(count) {
        const rows = []
        for (let i = 0; i < count; ++i)
            rows.push(gameRow(100 + i))
        return rows
    }

    function highlightedGame() {
        const list = child("overlayGameList")
        for (let i = 0; i < list.count; ++i) {
            const item = list.itemAtIndex(i)
            if (item && item.active)
                return item
        }
        return null
    }

    function verifyInsideList(item) {
        const list = child("overlayGameList")
        verify(item)
        const y = item.mapToItem(list, 0, 0).y
        verify(y >= -1 && y + item.height <= list.height + 1, "row at " + y + " of " + list.height)
    }

    // Categories, games, options, mode: the pad order, with every game row
    // brought into view although the list is longer than the panel.
    function test_longGameListFollowsThePad() {
        app.games = gameRows(40)
        openOverlay(false)
        const list = child("overlayGameList")
        const options = child("overlayOptionsButton")
        verify(list.contentHeight > list.height)
        verify(list.mapToItem(window.contentItem, 0, list.height).y
               <= options.mapToItem(window.contentItem, 0, 0).y)
        let categories = 0
        while (overlayGallery.gameId === -1 && categories < 20) {
            input.overlayNavigateVertical(1)
            ++categories
        }
        compare(overlayGallery.gameId, 100)
        for (let i = 1; i < 40; ++i) {
            input.overlayNavigateVertical(1)
            compare(overlayGallery.gameId, 100 + i)
        }
        tryVerify(() => highlightedGame() !== null)
        compare(highlightedGame().label, "Game 139")
        verifyInsideList(highlightedGame())
        input.overlayNavigateVertical(1)
        verify(options.sidebarHovered)
        input.overlayNavigateVertical(1)
        verify(child("overlaySidebarModeButton").padHovered)
        input.overlayNavigateVertical(1)
        compare(overlayGallery.gameId, -1)
        compare(overlayGallery.category, "all")
    }

    function test_longGameListScrollsWithTheWheel() {
        app.games = gameRows(40)
        openOverlay(false)
        const list = child("overlayGameList")
        tryVerify(() => {
            mouseWheel(list, list.width / 2, list.height / 2, 0, -240)
            return list.contentY > 0
        })
        tryVerify(() => !list.moving)
        let row = null
        tryVerify(() => (row = list.itemAt(20, list.contentY + 60)
                               || list.itemAt(20, list.contentY + 70)) !== null)
        mouseClick(row, 40, row.height / 2)
        compare(highlightedGame().label, "Game " + overlayGallery.gameId)
        compare(row.label, highlightedGame().label)
    }

    // The highlight names the game whose captures are shown, whatever happens
    // to the order of the list, on screen or behind a hidden overlay.
    function test_highlightFollowsTheGame() {
        const rows = gameRows(5)
        app.games = rows
        openOverlay(false)
        const list = child("overlayGameList")
        tryVerify(() => list.itemAtIndex(2) !== null)
        mouseClick(list.itemAtIndex(2), 40, 10)
        compare(overlayGallery.gameId, 102)
        compare(highlightedGame().label, "Game 102")

        app.games = [rows[2], rows[0], rows[1], rows[3], rows[4]]
        compare(overlayGallery.gameId, 102)
        tryVerify(() => highlightedGame() && highlightedGame().label === "Game 102")
        input.overlayNavigateVertical(1)
        compare(overlayGallery.gameId, 100)

        window.hide()
        app.games = [rows[4], rows[3], rows[1], rows[0], rows[2]]
        window.show()
        tryVerify(() => highlightedGame() && highlightedGame().label === "Game 100")
        compare(overlayGallery.gameId, 100)

        // The game is gone: the shown filter changes with the highlight.
        app.games = [rows[1]]
        compare(highlightedGame(), null)
        compare(overlayGallery.gameId, -1)
        compare(overlayGallery.category, "all")
    }

    function find(item, test) {
        if (test(item))
            return item
        for (let i = 0; i < item.children.length; ++i) {
            const found = find(item.children[i], test)
            if (found)
                return found
        }
        return null
    }

    function named(role, name) {
        let item = null
        tryVerify(() => (item = find(window.contentItem, entry => entry.visible
            && entry.Accessible.role === role && entry.Accessible.name === name)) !== null,
            5000, "nothing visible announces " + name)
        return item
    }

    // What a screen reader is told about controls that show only a glyph.
    function test_overlayControlsAnnounceThemselves() {
        overlayGallery.setProperty(0, "captureType", "video")
        overlayGallery.setProperty(0, "favorite", true)
        openOverlay(false)
        const tile = named(Accessible.ListItem, "gamehq.gallery.capture_caption")
        verify(tile.Accessible.selected)
        compare(tile.Accessible.description, "gamehq.navigation.category.favorites")
        verify(named(Accessible.Button, "gamehq.action.desktop.favorite.label").Accessible.checked)
        // Shown only while the mouse is on the tile.
        for (const name of ["gamehq.action.delete", "gamehq.gallery.action.show_in_folder",
                            "gamehq.gallery.action.share"])
            verify(find(tile, entry => entry.Accessible.role === Accessible.Button
                                       && entry.Accessible.name === name), name)

        input.overlayMenu()
        const entry = named(Accessible.MenuItem, "gamehq.action.delete")
        verify(!entry.Accessible.focused)
        verify(named(Accessible.MenuItem, "gamehq.gallery.action.share").Accessible.focused)
        input.overlayMenu()

        input.overlayConfirm()
        tryVerify(() => playbackActive)
        for (const name of ["seek_back", "play_pause", "seek_forward"])
            named(Accessible.Button, "gamehq.action.playback." + name + ".label")
    }

    // Alt+F4 or a close from the taskbar must run the normal hide route.
    function test_nativeCloseHidesTheOverlay() {
        overlayGallery.setProperty(0, "captureType", "video")
        openOverlay(false)
        input.overlayConfirm()
        verify(playbackActive)
        window.close()
        compare(hideRequests, 1)
        compare(window.visible, false)
        verify(!playbackActive)
    }

    // Controller/keyboard: choosing Delete in the action menu asks first, then
    // deletes exactly the capture the dialog confirmed.
    function test_deleteMenuConfirmsDisplayedCapture() {
        openOverlay(false)
        activateWindow()
        openMenuDelete()
        const dialog = waitForDeleteDialog()
        compare(deleteRequests.length, 0)
        compare(window.pendingDeletePath.length, 1)
        compare(window.pendingDeletePath[0].file, "example.png")
        confirmDeleteDialog(dialog)
        compare(deleteRequests.length, 1)
        compare(deleteRequests[0].file, "example.png")
        compare(window.pendingDeletePath.length, 0)
    }

    // Mouse: the strip delete icon goes through the same confirmation and
    // only deletes after the dialog is accepted.
    function test_deleteStripRequestUsesSameConfirmation() {
        openOverlay(false)
        activateWindow()
        const strip = child("overlayCaptureStrip")
        verify(strip)
        strip.deleteRequested(0)
        const dialog = waitForDeleteDialog()
        compare(deleteRequests.length, 0)
        compare(window.pendingDeletePath.length, 1)
        confirmDeleteDialog(dialog)
        compare(deleteRequests.length, 1)
        compare(deleteRequests[0].file, "example.png")
        compare(window.pendingDeletePath.length, 0)
    }

    // Cancel and hiding the overlay both drop the pending request without
    // deleting anything.
    function test_deleteDialogCancelAndHideClearRequest() {
        openOverlay(false)
        activateWindow()
        const strip = child("overlayCaptureStrip")
        strip.deleteRequested(0)
        const dialog = waitForDeleteDialog()
        // The dialog lands on Cancel, so Cross cancels instead of deleting.
        input.overlayConfirm()
        tryVerify(() => !dialog.visible)
        compare(deleteRequests.length, 0)
        compare(window.pendingDeletePath.length, 0)

        strip.deleteRequested(0)
        const reopened = waitForDeleteDialog()
        overlay.hide()
        tryVerify(() => !window.visible)
        verify(!reopened.visible)
        compare(window.pendingDeletePath.length, 0)
        compare(deleteRequests.length, 0)
    }

    // A newer capture arriving while the menu is open must not retarget the
    // Delete the user picked: the snapshot binds the displayed capture.
    function test_deleteMenuSnapshotSurvivesRowInsertion() {
        openOverlay(false)
        activateWindow()
        input.overlayMenu()
        overlayGallery.insert(0, {
            captureId: 2, filePath: "newer.png", fileUrl: "", thumbnail: "",
            captureType: "image", gameName: "Fixture", dateText: "Fixture date",
            favorite: false
        })
        input.overlayNavigateVertical(1)
        input.overlayNavigateVertical(1)
        input.overlayConfirm()
        const dialog = waitForDeleteDialog()
        confirmDeleteDialog(dialog)
        compare(deleteRequests.length, 1)
        compare(deleteRequests[0].file, "example.png")
        compare(deleteRequests[0].row, 1)
    }

    // The same binding holds for the strip path when a row arrives while the
    // dialog is open.
    function test_deleteDialogSnapshotSurvivesRowInsertion() {
        openOverlay(false)
        activateWindow()
        child("overlayCaptureStrip").deleteRequested(0)
        const dialog = waitForDeleteDialog()
        overlayGallery.insert(0, {
            captureId: 2, filePath: "newer.png", fileUrl: "", thumbnail: "",
            captureType: "image", gameName: "Fixture", dateText: "Fixture date",
            favorite: false
        })
        confirmDeleteDialog(dialog)
        compare(deleteRequests.length, 1)
        compare(deleteRequests[0].file, "example.png")
        compare(deleteRequests[0].row, 1)
    }

    // A different file at the confirmed path is a different capture: the
    // identity check refuses it even after the user confirms.
    function test_deleteDialogSnapshotRejectsReplacedFile() {
        openOverlay(false)
        activateWindow()
        child("overlayCaptureStrip").deleteRequested(0)
        const dialog = waitForDeleteDialog()
        fileIdentities["example.png"] = "v2:example.png"
        confirmDeleteDialog(dialog)
        compare(deleteRequests.length, 0)
        compare(window.pendingDeletePath.length, 0)
    }

    // The viewer reports the capture it ended on as it closes, so hiding the
    // overlay while full screen must remember that capture, not the one the
    // strip was on before the viewer opened.
    function test_reopeningReturnsToLastViewedCapture() {
        setCaptures(["a.png", "b.png", "c.png"])
        openOverlay(false)
        settleSelectionKey()
        openViewerOnRow(1)
        window.hide()
        compare(window.visible, false)
        compare(child("overlayViewer").open, false)
        compare(child("overlayPreview").currentIndex, 1)
        window.show()
        tryCompare(window, "visible", true)
        tryCompare(child("overlayPreview"), "currentIndex", 1)
    }

    function test_nativeCloseReopensOnLastViewedCapture() {
        setCaptures(["a.png", "b.png", "c.png"])
        openOverlay(false)
        settleSelectionKey()
        openViewerOnRow(1)
        window.close()
        compare(hideRequests, 1)
        compare(window.visible, false)
        window.show()
        tryCompare(window, "visible", true)
        tryCompare(child("overlayPreview"), "currentIndex", 1)
    }

    // A capture made while the overlay was hidden still wins over the old one.
    function test_reopeningPrefersANewCapture() {
        setCaptures(["a.png", "b.png"])
        openOverlay(false)
        settleSelectionKey()
        openViewerOnRow(1)
        window.hide()
        overlayGallery.insert(0, captureRow("new.png"))
        window.show()
        tryCompare(window, "visible", true)
        compare(child("overlayPreview").currentIndex, 0)
        compare(overlayGallery.get(0).filePath, "new.png")
    }

    // The capture that was being viewed no longer exists when the overlay
    // comes back, so the newest remaining one is shown.
    function test_reopeningAfterDeletedCaptureFallsBack() {
        setCaptures(["a.png", "b.png", "c.png"])
        openOverlay(false)
        settleSelectionKey()
        openViewerOnRow(1)
        window.hide()
        overlayGallery.remove(1)
        window.show()
        tryCompare(window, "visible", true)
        compare(child("overlayPreview").currentIndex, 0)
        compare(overlayGallery.get(0).filePath, "a.png")
    }

    // Changing the foreground game drops the saved capture for the old game's
    // gallery and starts on the new game's newest capture.
    function test_reopeningAfterGameSwitchForgetsCapture() {
        app.games = [gameRow(5), gameRow(6)]
        app.currentGameAvailable = true
        app.currentGameId = 5
        setCaptures(["a.png", "b.png"])
        openOverlay(false)
        settleSelectionKey()
        openViewerOnRow(1)
        window.hide()
        app.currentGameId = 6
        window.show()
        tryCompare(window, "visible", true)
        compare(child("overlayPreview").currentIndex, 0)
        compare(overlayGallery.gameId, 6)
    }
}
