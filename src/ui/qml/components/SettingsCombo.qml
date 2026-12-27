import QtQuick
import QtQuick.Controls.Basic as QC
import QtQuick.Effects
import GameHQ
import "../helpers/RowLabel.js" as RowLabel

// Reusable Settings dropdown bound to a config.json key.
//
// `options` is an array of { label, value }. The stored config value is
// matched on load and every selection is persisted through app.setConfig —
// including selections made through the custom popup's delegate, which does
// NOT route through the ComboBox activate() path (the dev.52 pitfall that
// originally broke the replay-length dropdown).
QC.ComboBox {
    id: combo

    property var options: []
    property string configKey: ""
    property var defaultValue: undefined
    property bool frameVisible: true
    // Icon-only presentation (the collapsed sidebar rail): the closed control
    // shows `iconText` centred instead of the value, and the list still opens
    // at `popupMinimumWidth` so its entries stay readable.
    property bool iconOnly: false
    property string iconText: ""
    property real popupMinimumWidth: 0
    // Controller cursor on a frameless combo (the sidebar language selector),
    // which has no focus frame of its own to light.
    property bool padFocused: false
    readonly property bool showsFocus: activeFocus && Theme.focusVisible(combo.Window.window)
    signal valueCommitted(var value)

    model: options
    textRole: "label"
    implicitWidth: Theme.s48 * 3 + Theme.s16
    font.family: Theme.fontFamily
    font.pixelSize: Theme.fontBody
    Accessible.name: RowLabel.of(combo)
    Accessible.description: displayText

    function commit(index) {
        // Close first: committing the language selector retranslates the live
        // UI and can replace this delegate before a later close() is reached.
        popup.close()
        padHighlight = -1
        currentIndex = index
        if (configKey.length > 0)
            app.setConfig(configKey, options[index].value)
        valueCommitted(options[index].value)
    }

    function refresh() {
        var cur = configKey.length > 0 ? app.config(configKey, defaultValue) : defaultValue
        for (var i = 0; i < options.length; ++i)
            if (options[i].value === cur) { currentIndex = i; break }
    }

    // ── Pad-driven dropdown ──
    // ComboBox.highlightedIndex is read-only and only tracks the mouse/keys, so
    // a gamepad cannot move it. This mirrors it: while padHighlight is >= 0 the
    // popup highlights that row instead, and nothing is written to config until
    // Cross commits — so Circle can back out without changing the setting.
    property int padHighlight: -1
    function padBeginHighlight() { padHighlight = currentIndex }
    function padStep(direction) {
        if (options.length === 0)
            return
        // A list opened with the mouse has no pad highlight yet: start on the
        // current value.
        const from = padHighlight < 0 ? currentIndex : padHighlight
        padHighlight = (from + direction + options.length) % options.length
    }
    function padCommitHighlighted() {
        if (padHighlight >= 0 && padHighlight < options.length)
            commit(padHighlight)
        padHighlight = -1
    }
    // ComboBox opens its list with Space only; Enter does the same here. With
    // the list open, Enter stays with ComboBox, which picks the row. Like
    // Space it acts on release: ComboBox closes an open list there.
    property bool _enterHeld: false
    function pressEnter(event) {
        event.accepted = !popup.visible
        if (event.accepted && !event.isAutoRepeat)
            _enterHeld = true
    }
    Keys.onReturnPressed: (event) => combo.pressEnter(event)
    Keys.onEnterPressed: (event) => combo.pressEnter(event)
    Keys.onReleased: function(event) {
        const enter = event.key === Qt.Key_Return || event.key === Qt.Key_Enter
        event.accepted = enter && _enterHeld
        if (!event.accepted || event.isAutoRepeat)
            return
        _enterHeld = false
        popup.open()
    }
    onActiveFocusChanged: if (!activeFocus) _enterHeld = false

    onVisibleChanged: if (!visible) padHighlight = -1
    Component.onCompleted: refresh()
    onOptionsChanged: refresh()
    onDefaultValueChanged: refresh()
    onActivated: commit(currentIndex)

    Connections {
        target: app
        function onConfigChanged(key, value) {
            if (key === combo.configKey) combo.refresh()
        }
        function onConfigGroupReset(prefix) {
            if (prefix.length === 0 || combo.configKey.startsWith(prefix + ".")) combo.refresh()
        }
    }

    contentItem: Text {
        text: combo.iconOnly ? combo.iconText : combo.displayText
        color: combo.iconOnly && !(combo.hovered || combo.popup.visible) ? Theme.textMuted : Theme.text
        font: combo.font
        verticalAlignment: Text.AlignVCenter
        horizontalAlignment: combo.iconOnly ? Text.AlignHCenter : Text.AlignLeft
        leftPadding: combo.iconOnly ? 0 : Theme.s12
        rightPadding: combo.iconOnly ? 0 : Theme.s24
        elide: combo.iconOnly ? Text.ElideNone : Text.ElideRight
    }
    background: Rectangle {
        implicitHeight: Theme.fontBody + Theme.s16
        radius: Theme.radiusM
        color: Theme.surfaceAlt
        border.width: combo.frameVisible
                      ? (combo.showsFocus ? Theme.borderWidth + 1 : Theme.borderWidth)
                      : (combo.padFocused || combo.popup.visible ? Theme.borderWidth + 1 : 0)
        // activeFocus matters as much as pressed/open: a pad or Tab lands here
        // without ever pressing it, and an unlit control reads as unreachable.
        border.color: (combo.pressed || combo.popup.visible || combo.showsFocus || combo.padFocused)
                      ? Theme.accent : Theme.stroke
        Behavior on border.color { ColorAnimation { duration: Theme.durFast } }
    }
    indicator: Text {
        visible: !combo.iconOnly
        x: combo.width - width - Theme.s12
        y: (combo.height - height) / 2
        text: "▾"
        color: Theme.textMuted
        font.pixelSize: Theme.fontBody
    }
    popup: QC.Popup {
        y: combo.height + Theme.s4
        width: Math.max(combo.width, combo.popupMinimumWidth)
        implicitHeight: Math.min(contentItem.implicitHeight, Theme.s48 * 6)
        padding: 1
        // `clip: true` on the ListView only clips to the plain bounding box — it
        // does not respect the background's `radius`, so a highlighted row at
        // either end painted its square corners over the rounded ones. Mask the
        // list's rendered output to the same rounded shape (the CaptureTile
        // idiom), inset by the background's border so that border stays visible.
        contentItem: Item {
            implicitHeight: list.contentHeight

            Item {
                id: listLayer
                anchors.fill: parent
                layer.enabled: true
                layer.effect: MultiEffect {
                    maskEnabled: true
                    maskSource: listMask
                }

                ListView {
                    id: list
                    anchors.fill: parent
                    clip: true
                    model: combo.popup.visible ? combo.delegateModel : null
                    // Follow the pad's highlight when it is driving, so the list
                    // scrolls to the row the user is on.
                    currentIndex: combo.padHighlight >= 0 ? combo.padHighlight
                                  : combo.highlightedIndex >= 0 ? combo.highlightedIndex
                                  : combo.currentIndex
                }
            }

            Rectangle {
                id: listMask
                anchors.fill: listLayer
                radius: Math.max(0, Theme.radiusM - 1)   // popup radius less its border
                visible: false
                layer.enabled: true   // visible:false alone skips the scene graph,
                                      // leaving the mask empty (masks everything away)
            }
        }
        background: Rectangle {
            radius: Theme.radiusM
            color: Theme.surface
            border.width: Theme.borderWidthHairline
            border.color: Theme.stroke
        }
    }
    delegate: QC.ItemDelegate {
        id: optionDelegate
        width: combo.popup.width - 2
        Accessible.name: modelData.label
        Accessible.selectable: true
        Accessible.selected: checked
        checked: combo.currentIndex === index
        highlighted: combo.padHighlight >= 0 ? combo.padHighlight === index
                                             : combo.highlightedIndex === index
        contentItem: Item {
            implicitHeight: optionLabel.implicitHeight

            Text {
                id: optionLabel
                anchors.left: parent.left
                anchors.right: selectedCheck.left
                anchors.rightMargin: Theme.s8
                anchors.verticalCenter: parent.verticalCenter
                text: modelData.label
                color: optionDelegate.checked ? Theme.accent : Theme.text
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontBody
                elide: Text.ElideRight
            }

            Text {
                id: selectedCheck
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                visible: optionDelegate.checked
                text: "\u2713"
                color: Theme.accent
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontBody
                font.weight: Font.DemiBold
            }
        }
        background: Rectangle {
            color: optionDelegate.highlighted ? Theme.surfaceHover
                                               : optionDelegate.checked ? Theme.accentSoft
                                                                        : "transparent"
        }
        // The custom popup's ListView doesn't route clicks through the
        // ComboBox's activate() path, so persist the choice here.
        onClicked: combo.commit(index)
    }
}
