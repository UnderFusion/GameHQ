import QtQuick
import "../helpers/PadNav.js" as PadNav

// Keeps Tab and Shift+Tab inside a modal while it has the focus. The focused
// control would hand Tab to the window's own focus chain, which walks on into
// the page behind the scrim, so the fence takes the keys first and cycles
// through the modal's controls. A control that sets its own KeyNavigation order
// keeps it.
Item {
    id: root

    // The modal, and whether it currently owns the keys.
    required property Item scope
    property bool active: root.scope.activeFocus

    visible: false

    function step(direction) {
        const controls = PadNav.focusables(root.scope)
        if (controls.length === 0)
            return
        const focused = controls.findIndex(control => control.activeFocus)
        const reason = direction > 0 ? Qt.TabFocusReason : Qt.BacktabFocusReason
        if (focused >= 0) {
            const order = controls[focused].KeyNavigation
            const chosen = direction > 0 ? order.tab : order.backtab
            if (controls.includes(chosen)) {
                chosen.forceActiveFocus(reason)
                return
            }
        }
        const next = focused < 0 ? (direction > 0 ? 0 : controls.length - 1)
                                 : (focused + direction + controls.length) % controls.length
        controls[next].forceActiveFocus(reason)
    }

    Shortcut {
        enabled: root.active
        sequence: "Tab"
        onActivated: root.step(1)
    }
    Shortcut {
        enabled: root.active
        sequence: "Shift+Tab"
        onActivated: root.step(-1)
    }
}
