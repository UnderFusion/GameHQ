.pragma library

// For a laid-out grid, the ideal tile width sets the column count. The grid
// then fills its width with exactly that many columns.
function columnCount(width, zoomLevel) {
    return Math.max(1, Math.round(width / zoomLevel))
}

// Step to the exact width for one fewer or one more column so that no click
// is wasted inside a rounding band. Null means the grid is already at a limit
// (or hasn't been laid out yet).
function zoomInLevel(width, zoomLevel) {
    if (width <= 0)
        return null
    const columns = columnCount(width, zoomLevel)
    if (columns <= Math.max(1, Math.floor(width / 480)))
        return null
    return Math.round(width / (columns - 1))
}

function zoomOutLevel(width, zoomLevel) {
    if (width <= 0)
        return null
    const columns = columnCount(width, zoomLevel)
    if (columns >= Math.max(1, Math.floor(width / 160)))
        return null
    return Math.round(width / (columns + 1))
}
