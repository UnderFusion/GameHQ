import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import GameHQ

Item {
    id: root
    Layout.fillWidth: true
    Layout.fillHeight: true

    // The grid is told what to show and asks for what it wants done; it does
    // not reach into the window it happens to be parented to. Everything the
    // host used to expose arrives as a property, every host call leaves as a
    // signal. Signal handlers run synchronously, so the emit order below IS
    // the old call order — that matters on the key path, where the
    // usingGamepad write has to land before input.handleKeyPressed() runs.
    property int columns: 1
    property real zoomLevel: 0
    property bool bulkMode: false
    // The window is about to be seen again: new tiles come with their picture.
    property bool loadAtOnce: false
    // Predicate, not a window: (filePath) -> bool. Kept callable rather than
    // turned into a signal so the delegate's `checked` stays a real binding
    // that re-evaluates when the selection changes.
    property var bulkIsChecked: (filePath) => false
    property var deleteDialog
    property var bulkDeleteDialog
    // True while a modal (Share) owns input: grid-local shortcuts stay inert.
    property bool inputBlocked: false
    property alias currentIndex: galleryGrid.currentIndex
    property alias count: galleryGrid.count
    property alias cellWidth: galleryGrid.cellWidth
    // The view is inset from this Item, so the host cannot derive the column
    // count from root.width — it needs the width the cells actually divide.
    property alias viewWidth: galleryGrid.width
    // The item that owns the gallery's key handlers.
    readonly property Item keyItem: galleryGrid
    // The cursor is in the grid (not in the sidebar), and whether its ring is
    // shown. Hovering never moves it: it stays on the last clicked or
    // navigated tile, so keys and the pad always continue from there.
    property bool ownsCursor: true
    property bool cursorVisible: true

    // A tile or one of its buttons was clicked.
    signal tileClicked(int index)
    signal captureActivated(int index)
    signal deleteRequested(int index, string gameName, string dateText)
    signal shareRequested(int index)
    signal addFolderRequested()
    signal keyboardActivity()
    signal bulkToggleRequested(int index, bool extendRange)
    signal bulkDeleteRequested()
    signal bulkSelectAllRequested()

    function selectClicked(index) {
        galleryGrid.currentIndex = index
        galleryGrid.forceActiveFocus()
        root.tileClicked(index)
    }

    function forceActiveFocus() { galleryGrid.forceActiveFocus() }
    function moveCurrentIndexLeft() { galleryGrid.moveCurrentIndexLeft() }
    function moveCurrentIndexRight() { galleryGrid.moveCurrentIndexRight() }
    function moveCurrentIndexUp() { galleryGrid.moveCurrentIndexUp() }
    function moveCurrentIndexDown() { galleryGrid.moveCurrentIndexDown() }

    // Called after every pad/keyboard selection move: guarantees the selected
    // tile is fully on screen even when the view was wheel-scrolled away from
    // the selection beforehand.
    function revealCurrent() {
        if (galleryGrid.currentIndex >= 0)
            galleryGrid.positionViewAtIndex(galleryGrid.currentIndex, GridView.Contain)
    }

    // Wheel-like pad scroll (right stick): moves the viewport, not the
    // selection. Same step feel as HelpView.scrollBy.
    function scrollBy(direction) {
        const maximum = Math.max(0, galleryGrid.contentHeight - galleryGrid.height)
        galleryGrid.contentY = Math.max(0, Math.min(maximum,
            galleryGrid.contentY + direction * Math.max(80, galleryGrid.height * 0.28)))
    }

    GridView {
        id: galleryGrid
        cacheBuffer: 0
        anchors.fill: parent
        anchors.leftMargin: -Theme.s8
        anchors.rightMargin: Theme.s12
        clip: true
        model: app.gallery

        cellWidth: galleryGrid.width > 0
            ? galleryGrid.width / root.columns
            : root.zoomLevel
        cellHeight: galleryGrid.cellWidth * 9 / 16 + Theme.s32
        focus: true
        keyNavigationEnabled: false
        onCurrentIndexChanged: {
            if (root.visible && !root.inputBlocked)
                sounds.play("nav_tick")
        }

        delegate: Item {
            width: galleryGrid.cellWidth
            height: galleryGrid.cellHeight

            CaptureTile {
                fastScroll: Math.abs(galleryGrid.verticalVelocity) > 900
                keepLoaded: true
                loadAtOnce: root.loadAtOnce
                anchors.fill: parent
                anchors.margins: Theme.s8
                thumbnail: model.thumbnail
                captureType: model.captureType
                gameName: model.gameName
                dateText: model.dateText
                favorite: model.favorite
                selected: root.ownsCursor && galleryGrid.currentIndex === index
                cursorVisible: root.cursorVisible
                bulkMode: root.bulkMode
                checked: root.bulkIsChecked(model.filePath)
                onActivated: {
                    root.selectClicked(index)
                    root.captureActivated(index)
                }
                onCheckToggled: function(extendRange) {
                    root.selectClicked(index)
                    root.bulkToggleRequested(index, extendRange)
                }
                onOpenRequested: {
                    sounds.play("confirm")
                    app.openCapture(index)
                }
                onRequestOpenFolder: {
                    root.selectClicked(index)
                    app.showInFolder(index)
                }
                onToggleFavoriteRequested: {
                    root.selectClicked(index)
                    sounds.play("favorite")
                    app.toggleFavorite(index)
                }
                onRequestDelete: {
                    root.selectClicked(index)
                    root.deleteRequested(index, model.gameName, model.dateText)
                }
                onRequestShare: {
                    root.selectClicked(index)
                    root.shareRequested(index)
                }
            }
        }

        Keys.onPressed: (event) => {
            root.keyboardActivity()
            if (input.handleKeyPressed(event.key, event.modifiers,
                                       event.isAutoRepeat)) {
                event.accepted = true
                return
            }
            if (root.inputBlocked) {
                event.accepted = true
                return
            }

            if (root.bulkMode && !root.bulkDeleteDialog.visible) {
                if (event.key === Qt.Key_Space) {
                    const rec = app.gallery.get(currentIndex)
                    if (rec.filePath)
                        root.bulkToggleRequested(currentIndex,
                                                 !!(event.modifiers & Qt.ShiftModifier))
                    event.accepted = true
                    return
                } else if (event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace) {
                    root.bulkDeleteRequested()
                    event.accepted = true
                    return
                } else if (event.key === Qt.Key_A && (event.modifiers & Qt.ControlModifier)) {
                    root.bulkSelectAllRequested()
                    event.accepted = true
                    return
                }
            }

            if (!root.bulkMode && event.key === Qt.Key_E) {
                app.showInFolder(currentIndex)
                event.accepted = true
            }
        }

        Keys.onReleased: (event) => {
            event.accepted = input.handleKeyReleased(event.key, event.modifiers)
        }

        DesktopEmptyState {
            visible: galleryGrid.count === 0
            onAddFolderRequested: root.addFolderRequested()
        }
    }

    ScrollBar {
        id: gridScroll
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        orientation: Qt.Vertical
        policy: ScrollBar.AlwaysOn
        size: galleryGrid.visibleArea.heightRatio
        Binding on position {
            value: galleryGrid.visibleArea.yPosition
            when: !gridScroll.pressed
            restoreMode: Binding.RestoreBinding
        }
        onPositionChanged: {
            if (gridScroll.pressed)
                // ScrollBar.position is a fraction of the whole content,
                // with its maximum at 1 - size, not at 1.
                galleryGrid.contentY = galleryGrid.originY
                    + gridScroll.position * galleryGrid.contentHeight
        }
        interactive: true
        contentItem: Rectangle {
            implicitWidth: 6
            implicitHeight: 64
            radius: Theme.radiusBar
            color: gridScroll.hovered || gridScroll.pressed
                ? Theme.accent : Theme.textFaint
            opacity: gridScroll.pressed ? 1.0 : gridScroll.hovered ? 0.85 : 0.5
            Behavior on color {
                ColorAnimation { duration: Theme.durFast }
            }
            Behavior on opacity {
                NumberAnimation { duration: Theme.durFast }
            }
        }
        background: Rectangle {
            implicitWidth: 6
            color: "transparent"
            radius: Theme.radiusBar
        }
        padding: 0
    }
}
