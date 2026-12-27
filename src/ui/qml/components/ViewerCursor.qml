import QtQuick

// Each viewer owns one cursor. Hosts decide how to navigate and close.
QtObject {
    id: cursor
    required property var galleryModel
    required property bool active
    property int index: -1
    property int revision: 0
    property int beforeReset: -1
    signal emptied()

    readonly property var current: {
        cursor.revision
        return cursor.galleryModel && cursor.index >= 0 && cursor.index < cursor.galleryModel.rowCount()
            ? cursor.galleryModel.get(cursor.index) : ({})
    }

    function follow(row) {
        const count = cursor.galleryModel.rowCount()
        if (count === 0) {
            cursor.emptied()
            return
        }
        cursor.index = Math.min(row, count - 1)
        // The row may have changed contents without changing its number.
        cursor.revision += 1
    }

    readonly property Connections changes: Connections {
        target: cursor.galleryModel
        enabled: cursor.active && cursor.index >= 0
        function onRowsInserted(parent, first, last) {
            cursor.follow(first <= cursor.index ? cursor.index + last - first + 1 : cursor.index)
        }
        function onRowsRemoved(parent, first, last) {
            // If the selection itself disappeared, show the next surviving
            // capture, falling back to the last row at the end of the list.
            cursor.follow(last < cursor.index ? cursor.index - (last - first + 1)
                                               : Math.min(first, cursor.index))
        }
        function onModelAboutToBeReset() {
            cursor.beforeReset = cursor.current.captureId ?? -1
        }
        function onModelReset() {
            const row = cursor.galleryModel.rowForCapture(cursor.beforeReset)
            cursor.beforeReset = -1
            cursor.follow(row >= 0 ? row : cursor.index)
        }
        function onRowsMoved(parent, first, last, destination, to) {
            const size = last - first + 1
            let row = cursor.index
            if (row >= first && row <= last)
                row = (to > last ? to - size : to) + row - first
            else if (row >= to && row < first)
                row += size
            else if (row > last && row < to)
                row -= size
            cursor.follow(row)
        }
        function onDataChanged() { cursor.revision += 1 }
    }
}
