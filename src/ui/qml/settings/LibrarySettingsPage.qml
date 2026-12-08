import QtQuick
import QtQuick.Controls.Basic as QC
import QtQuick.Dialogs
import QtQuick.Layouts
import GameHQ
import "../components"

SettingsPage {
    id: root
    property string locationError: ""
    property var cleanupResult: null
    property bool awaitingCleanupPreview: false
    //% "Clean up imports from unwatched folders"
    readonly property string cleanupTitle: qsTrId("gamehq.settings.library.cleanup.title")
    //% "Clean up"
    readonly property string cleanupAction: qsTrId("gamehq.settings.library.cleanup.confirm")
    //% "Original files will not be deleted."
    readonly property string cleanupSafety: qsTrId("gamehq.settings.library.cleanup.safety")
    //% "No imported records to clean up."
    readonly property string cleanupEmpty: qsTrId("gamehq.settings.library.cleanup.empty")
    padOverlay: cleanupDialog.visible ? cleanupDialog : null
    onVisibleChanged: {
        if (!visible) {
            awaitingCleanupPreview = false
            if (cleanupDialog)
                cleanupDialog.close()
        }
    }
    //% "Library"
    pageTitle: qsTrId("gamehq.settings.library.title")
    //% "Review every folder GameHQ manages or scans for media."
    pageDescription: qsTrId("gamehq.settings.library.description")
    pageAction: Component {
        AccentButton {
        //% "Rescan now"
        label: qsTrId("gamehq.settings.library.rescan")
            quiet: true
            onClicked: {
                app.rescan()
                sounds.play("confirm")
            }
        }
    }

    function openFolder(path) {
        Qt.openUrlExternally("file:///" + path.replace(/\\/g, "/"))
    }

    function chooseCaptureFolder(kind) {
        locationError = ""
        captureFolderDialog.captureKind = kind
        captureFolderDialog.open()
    }

    Connections {
        target: app
        function onImportCleanupFinished(result) {
            if (result.ok && result.preview
                    && result.screenshots + result.videos
                       + result.favoriteScreenshots + result.favoriteVideos > 0) {
                if (!root.visible || !root.awaitingCleanupPreview)
                    return
                root.awaitingCleanupPreview = false
                cleanupDialog.preview = result
                includeFavorites.checked = false
                cleanupButton.forceActiveFocus()
                cleanupDialog.present()
                return
            }
            root.awaitingCleanupPreview = false
            root.cleanupResult = result
            sounds.play(result.ok ? "confirm" : "error")
        }
    }

    function cleanupStatusText() {
        if (app.importCleanupBusy) {
            //% "Import cleanup in progress…"
            return qsTrId("gamehq.settings.library.cleanup.working")
        }
        if (!root.cleanupResult)
            return ""
        if (!root.cleanupResult.ok) {
            //% "Import cleanup failed. No library changes were made."
            return qsTrId("gamehq.settings.library.cleanup.failed")
        }
        if (!root.cleanupResult.removed)
            return root.cleanupEmpty
        //% "Library records removed: %1."
        let message = qsTrId("gamehq.settings.library.cleanup.removed")
                          .arg(root.cleanupResult.removed)
        if (root.cleanupResult.cacheFailures > 0) {
            //% "Thumbnail files not removed: %1."
            message += " " + qsTrId("gamehq.settings.library.cleanup.cache_failed")
                              .arg(root.cleanupResult.cacheFailures)
        }
        return message
    }

    SettingsSection {
        //% "Storage"
        eyebrow: qsTrId("gamehq.settings.library.storage.eyebrow")
        //% "Managed locations"
        title: qsTrId("gamehq.settings.library.storage.title")
        //% "2 active"
        badge: qsTrId("gamehq.settings.library.storage.active_count")
        //% "Current output folders and earlier roots remain scanned so past media stays visible."
        description: qsTrId("gamehq.settings.library.storage.description")

        SettingsPathRow {
            //% "Screenshots"
            label: qsTrId("gamehq.settings.library.storage.screenshots")
            path: app.screenshotsRoot
            showChange: true
            onChangeRequested: root.chooseCaptureFolder("screenshots")
            onOpenRequested: root.openFolder(app.screenshotsRoot)
        }
        SettingsPathRow {
            //% "Replay clips"
            label: qsTrId("gamehq.settings.library.storage.replay_clips")
            path: app.clipsRoot
            showChange: true
            onChangeRequested: root.chooseCaptureFolder("clips")
            onOpenRequested: root.openFolder(app.clipsRoot)
        }
        Text {
            visible: root.locationError.length > 0
            text: root.locationError
            color: Theme.danger
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        Repeater {
            model: app.managedRoots.filter(function(path) {
                return path !== app.screenshotsRoot && path !== app.clipsRoot
                       && path !== app.capturesRoot
            })
            delegate: SettingsPathRow {
                required property string modelData
                //% "Previous location"
                label: qsTrId("gamehq.settings.library.storage.previous_location")
                path: modelData
                showDivider: index < app.managedRoots.length - 1
                onOpenRequested: root.openFolder(modelData)
            }
        }
    }

    SettingsSection {
        //% "Imports"
        eyebrow: qsTrId("gamehq.settings.library.imports.eyebrow")
        //% "Watched folders"
        title: qsTrId("gamehq.settings.library.imports.title")
        //% "%n watched folder(s)"
        badge: qsTrId("gamehq.settings.library.imports.count", app.watchedFolders.length)
        //% "External folders are scanned read-only and never become GameHQ output locations."
        description: qsTrId("gamehq.settings.library.imports.description")

        SettingsEmptyState {
            visible: app.watchedFolders.length === 0
            icon: "\uFF0B"
            //% "No watched folders yet"
            title: qsTrId("gamehq.settings.library.imports.empty.title")
            //% "Add folders created by Steam, OBS, Xbox Game Bar, or another capture tool."
            description: qsTrId("gamehq.settings.library.imports.empty.description")
            AccentButton {
                //% "Add watched folder"
                label: qsTrId("gamehq.settings.library.imports.add")
                primary: true
                enabled: !app.importCleanupBusy
                onClicked: watchedFolderDialog.open()
            }
        }

        Repeater {
            model: app.watchedFolders
            delegate: SettingsRow {
                required property string modelData
                icon: "\u25A4"
                //% "Watched folder"
                label: qsTrId("gamehq.settings.library.imports.folder")
                description: modelData
                controlWidth: Theme.s48 * 5
                AccentButton {
                    //% "Open"
                    label: qsTrId("gamehq.common.action.open")
                    quiet: true
                    onClicked: root.openFolder(modelData)
                }
                AccentButton {
                    //% "Remove"
                    label: qsTrId("gamehq.action.remove")
                    quiet: true
                    enabled: !app.importCleanupBusy
                    labelColor: Theme.danger
                    borderColor: Theme.danger
                    onClicked: app.removeWatchedFolder(modelData)
                }
            }
        }

        AccentButton {
            visible: app.watchedFolders.length > 0
            //% "Add watched folder"
            label: qsTrId("gamehq.settings.library.imports.add")
            quiet: true
            enabled: !app.importCleanupBusy
            onClicked: watchedFolderDialog.open()
        }

        SettingsRow {
            id: cleanupToggleRow
            //% "Automatically remove imports when unwatching a folder"
            label: qsTrId("gamehq.settings.library.cleanup.automatic")
            showDivider: false
            SettingsToggle {
                configKey: "library.auto_remove_imports"
                Accessible.name: cleanupToggleRow.label
                enabled: !app.importCleanupBusy
                function padActivate() {
                    if (enabled) {
                        checked = !checked
                        clicked()
                    }
                }
            }
        }
        SettingsRow {
            label: root.cleanupTitle
            showDivider: false
            AccentButton {
                id: cleanupButton
                objectName: "cleanupButton"
                label: root.cleanupAction
                Accessible.name: root.cleanupTitle
                quiet: true
                enabled: !app.importCleanupBusy
                onClicked: {
                    root.cleanupResult = null
                    root.awaitingCleanupPreview = true
                    app.previewImportCleanup()
                }
            }
        }
        Text {
            Layout.fillWidth: true
            visible: text.length > 0
            text: root.cleanupStatusText()
            textFormat: Text.PlainText
            color: root.cleanupResult && !root.cleanupResult.ok ? Theme.danger : Theme.textMuted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.WordWrap
        }
    }

    SettingsSection {
        //% "Last scan"
        eyebrow: qsTrId("gamehq.settings.library.scan.eyebrow")
        title: {
            if (!app.lastScanAvailable) {
                //% "Not scanned this session"
                return qsTrId("gamehq.settings.library.scan.not_scanned")
            }
            if (app.lastScanAdded === 0) {
                //% "Library is up to date"
                return qsTrId("gamehq.settings.library.scan.up_to_date")
            }
            //% "%n new capture(s) added"
            return qsTrId("gamehq.settings.library.scan.added", app.lastScanAdded)
        }
        variant: "compact"
        //% "Rescan checks current, previous, and watched locations for media missing from the library."
        description: qsTrId("gamehq.settings.library.scan.description")
    }

    component CleanupText: Text {
        color: Theme.textMuted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontBody
        wrapMode: Text.WordWrap
    }

    DialogShell {
        id: cleanupDialog
        objectName: "cleanupDialog"
        parent: root
        anchors.fill: parent
        z: 1
        cardWidth: Math.max(0, Math.min(Theme.dialogWidth, width - Theme.s24 * 2))
        landingItem: cancelCleanup
        escapeCancels: true
        property var preview: ({ screenshots: 0, videos: 0, favoriteScreenshots: 0, favoriteVideos: 0 })
        readonly property int favoriteCount: preview.favoriteScreenshots + preview.favoriteVideos
        readonly property int screenshots: preview.screenshots
                                           + (includeFavorites.checked ? preview.favoriteScreenshots : 0)
        readonly property int videos: preview.videos
                                      + (includeFavorites.checked ? preview.favoriteVideos : 0)

        function padConfirm() {
            const active = focusedItem()
            if (active === includeFavorites)
                includeFavorites.checked = !includeFavorites.checked
            else if (active && active.enabled && active.clicked)
                active.clicked()
        }

        CleanupText {
            width: parent.width
            text: root.cleanupTitle
            color: Theme.text
            font.pixelSize: Theme.fontTitle
            font.weight: Font.DemiBold
        }
        CleanupText {
            width: parent.width
            text: root.cleanupSafety
        }
        CleanupText {
            width: parent.width
            visible: cleanupDialog.preview.changed === true
            //% "The library changed. Review the updated counts."
            text: qsTrId("gamehq.settings.library.cleanup.preview_changed")
        }
        GridLayout {
            width: parent.width
            columns: 2
            columnSpacing: Theme.s16
            rowSpacing: Theme.s4

            CleanupText {
                Layout.fillWidth: true
                //% "Screenshots"
                text: qsTrId("gamehq.settings.library.storage.screenshots")
            }
            CleanupText { text: Number(cleanupDialog.screenshots).toLocaleString(Qt.locale(), "f", 0) }
            CleanupText {
                Layout.fillWidth: true
                //% "Replay clips"
                text: qsTrId("gamehq.settings.library.storage.replay_clips")
            }
            CleanupText { text: Number(cleanupDialog.videos).toLocaleString(Qt.locale(), "f", 0) }
            CleanupText {
                Layout.fillWidth: true
                //% "Favorites kept"
                text: qsTrId("gamehq.settings.library.cleanup.favorites_kept")
            }
            CleanupText {
                text: Number(includeFavorites.checked ? 0 : cleanupDialog.favoriteCount)
                      .toLocaleString(Qt.locale(), "f", 0)
            }
        }
        QC.CheckBox {
            id: includeFavorites
            objectName: "includeFavorites"
            width: parent.width
            visible: cleanupDialog.favoriteCount > 0
            //% "Include favorite captures"
            text: qsTrId("gamehq.settings.library.cleanup.include_favorites")
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontBody
            palette.windowText: Theme.text
            palette.text: Theme.text
            palette.base: Theme.surfaceAlt
            palette.highlight: Theme.accent
            contentItem: CleanupText {
                text: includeFavorites.text
                color: includeFavorites.palette.windowText
                verticalAlignment: Text.AlignVCenter
                wrapMode: Text.Wrap
                leftPadding: includeFavorites.mirrored ? 0
                    : includeFavorites.indicator.width + includeFavorites.spacing
                rightPadding: includeFavorites.mirrored
                    ? includeFavorites.indicator.width + includeFavorites.spacing : 0
            }
            focusPolicy: Qt.StrongFocus
            KeyNavigation.tab: confirmCleanup.enabled ? confirmCleanup : cancelCleanup
            KeyNavigation.backtab: cancelCleanup
        }
        Row {
            anchors.right: parent.right
            spacing: Theme.s12
            AccentButton {
                id: cancelCleanup
                objectName: "cancelCleanup"
                //% "Cancel"
                label: qsTrId("gamehq.action.cancel")
                KeyNavigation.tab: includeFavorites.visible ? includeFavorites : confirmCleanup
                KeyNavigation.backtab: confirmCleanup.enabled ? confirmCleanup : includeFavorites
                onClicked: cleanupDialog.cancel()
            }
            AccentButton {
                id: confirmCleanup
                objectName: "confirmCleanup"
                label: root.cleanupAction
                primary: true
                enabled: cleanupDialog.screenshots + cleanupDialog.videos > 0
                KeyNavigation.tab: cancelCleanup
                KeyNavigation.backtab: includeFavorites.visible ? includeFavorites : cancelCleanup
                onClicked: {
                    root.cleanupResult = null
                    root.awaitingCleanupPreview = true
                    const include = includeFavorites.checked
                    cleanupDialog.close()
                    app.cleanUpImports(include)
                }
            }
        }
    }

    FolderDialog {
        id: captureFolderDialog
        property string captureKind: "screenshots"
        title: {
            if (captureKind === "screenshots") {
                //% "Choose the screenshots folder"
                return qsTrId("gamehq.settings.capture.storage.choose_screenshots")
            }
            //% "Choose the clips folder"
            return qsTrId("gamehq.settings.capture.storage.choose_clips")
        }
        onAccepted: {
            root.locationError = app.setCaptureRoot(captureKind, selectedFolder)
            sounds.play(root.locationError.length > 0 ? "error" : "confirm")
        }
    }

    FolderDialog {
        id: watchedFolderDialog
        //% "Choose a folder to watch"
        title: qsTrId("gamehq.library.folder_dialog.title")
        onAccepted: app.addWatchedFolder(selectedFolder)
    }
}
