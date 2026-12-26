import QtQuick
import QtQuick.Controls.Basic
import GameHQ

// The games section of both sidebars. Only this section scrolls: the list
// grows with the library while the rows above and below stay pinned. The
// scrollbar appears only once the rows no longer fit.
ListView {
    id: root

    // The game whose captures are shown, or -1.
    property var activeGameId: -1
    // The list row the cursor is on, or -1: kept in view while it moves.
    property int cursorRow: -1
    property bool cursorShown: false
    property bool compact: false
    property bool pinnable: false

    signal gamePointerClicked(int row)
    signal gameClicked(int row, var gameId)
    signal pinToggled(var gameId, bool pinned)

    // app.games as a ListModel updated with move/insert/remove, so the view
    // can animate a pinned game sliding to its new place. Order and indexes
    // stay identical to app.games, which controller navigation relies on.
    ListModel { id: gamesModel }
    function syncGames() {
        const games = app.games
        for (let i = 0; i < games.length; ++i) {
            const g = games[i]
            let j = i
            while (j < gamesModel.count && gamesModel.get(j).gameId !== g.id) ++j
            const row = { gameId: g.id, name: g.name, iconPath: g.iconPath || "", pinned: g.pinned === true }
            if (j >= gamesModel.count) {
                gamesModel.insert(i, row)
            } else {
                if (j !== i) gamesModel.move(j, i, 1)
                gamesModel.set(i, row)
            }
        }
        if (gamesModel.count > games.length)
            gamesModel.remove(games.length, gamesModel.count - games.length)
    }
    // Assigned once filled, so the first rows appear without the add fade.
    Component.onCompleted: {
        syncGames()
        root.model = gamesModel
    }
    Connections {
        target: app
        function onGamesChanged() { root.syncGames() }
    }

    // Deferred, so that a reorder has reached the model first.
    function revealCursor() {
        if (root.cursorRow >= 0 && root.cursorRow < root.count)
            root.positionViewAtIndex(root.cursorRow, ListView.Contain)
    }
    onCursorRowChanged: Qt.callLater(root.revealCursor)
    onHeightChanged: Qt.callLater(root.revealCursor)

    clip: true
    spacing: Theme.s4
    boundsBehavior: Flickable.StopAtBounds
    // Pinning moves a row: slide it and the rows it displaces
    // instead of snapping the whole list.
    move: Transition {
        NumberAnimation { properties: "y"; duration: Theme.durNormal; easing.type: Easing.OutCubic }
    }
    moveDisplaced: Transition {
        NumberAnimation { properties: "y"; duration: Theme.durNormal; easing.type: Easing.OutCubic }
    }
    add: Transition {
        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.durFast }
    }
    addDisplaced: Transition {
        NumberAnimation { properties: "y"; duration: Theme.durNormal; easing.type: Easing.OutCubic }
    }
    removeDisplaced: Transition {
        NumberAnimation { properties: "y"; duration: Theme.durNormal; easing.type: Easing.OutCubic }
    }
    ScrollBar.vertical: AppScrollBar {
        id: gamesScrollBar
        anchors.right: parent.right
    }
    delegate: SidebarItem {
        width: ListView.view.width
                - (gamesScrollBar.visible && gamesScrollBar.size < 1
                   ? gamesScrollBar.width + Theme.s4 : 0)
        label: model.name
        iconSource: model.iconPath ? ("file:///" + model.iconPath.replace(/\\/g, "/")) : ""
        active: root.activeGameId === model.gameId
        sidebarHovered: root.cursorShown && root.cursorRow === index
        compact: root.compact
        pinnable: root.pinnable
        pinned: model.pinned
        onPointerClicked: root.gamePointerClicked(index)
        onClicked: root.gameClicked(index, model.gameId)
        onPinToggled: root.pinToggled(model.gameId, model.pinned)
    }
}
