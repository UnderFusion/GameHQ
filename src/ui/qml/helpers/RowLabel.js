.pragma library

// The label of the SettingsRow around `control`, which is what a screen reader
// calls a control that shows no label of its own; "" outside of a row.
function of(control) {
    for (let item = control.parent; item; item = item.parent)
        if (item.controlData !== undefined)
            return item.label
    return ""
}
