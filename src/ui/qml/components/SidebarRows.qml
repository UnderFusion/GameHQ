import QtQml
import "../helpers/SidebarCategories.js" as SidebarCategories

// The rows of a sidebar and the cursor in them, shared by the gallery window
// and the overlay. Controller order: the categories, the games, then the
// host's own rows (`extraRows`, for example Settings and Help).
//
// Rows move under the cursor when a game starts or quits and when games are
// reordered, added or pinned, so the cursor is remembered as a row key and
// `index` follows that row to its new place.
QtObject {
    id: root

    readonly property var labels: ({
        //% "All"
        "all": qsTrId("gamehq.navigation.category.all"),
        //% "Recent"
        "recent": qsTrId("gamehq.navigation.category.recent"),
        //% "Favorites"
        "favorites": qsTrId("gamehq.navigation.category.favorites"),
        //% "Screenshots"
        "screenshots": qsTrId("gamehq.navigation.category.screenshots"),
        //% "Clips"
        "clips": qsTrId("gamehq.navigation.category.clips"),
        //% "Game"
        "game": qsTrId("gamehq.navigation.category.game"),
        //% "Game favorites"
        "game_favorites": qsTrId("gamehq.navigation.category.game_favorites")
    })
    readonly property var categories: SidebarCategories.categories(app.currentGameAvailable)
        .map(function (category) {
            return {
                key: category.key,
                label: root.labels[category.key],
                glyph: category.glyph
            }
        })
    readonly property var games: app.games
    property int extraRows: 0
    readonly property int firstExtraRow: root.categories.length + root.games.length

    property int index: 0
    property string key: ""
    // The game the cursor is on, or -1.
    readonly property var gameId: {
        const game = root.games[root.index - root.categories.length]
        return game ? game.id : -1
    }

    // The row the cursor was on is gone; the host picks another one.
    signal rowLost()

    onIndexChanged: root.key = root.keyAt(root.index)
    onCategoriesChanged: root.keepRow()
    onGamesChanged: root.keepRow()

    // Counts the rows itself: `firstExtraRow` may still hold the old length
    // while a changed list is being handled.
    function keyAt(row) {
        const games = root.categories.length
        if (row < games)
            return "category:" + root.categories[row].key
        if (row < games + root.games.length)
            return "game:" + root.games[row - games].id
        return "extra:" + (row - games - root.games.length)
    }

    // The row with this key, or -1.
    function rowOf(key) {
        const rows = root.categories.length + root.games.length + root.extraRows
        for (let row = 0; row < rows; ++row)
            if (root.keyAt(row) === key)
                return row
        return -1
    }

    function keepRow() {
        const row = root.rowOf(root.key)
        if (row >= 0)
            root.index = row
        else
            root.rowLost()
        root.key = root.keyAt(root.index)
    }
}
