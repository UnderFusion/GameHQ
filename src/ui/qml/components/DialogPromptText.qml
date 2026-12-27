import QtQuick
import GameHQ

// Title + message block shared by the standard confirmation and the binding
// decision prompts built on DialogShell. Each dialog keeps its own buttons,
// signals and focus defaults; only this repeated text styling lives here.
// Title colour stays a per-dialog choice (Theme.text / warning / danger).
Column {
    id: root

    property string title: ""
    property string message: ""
    property color titleColor: Theme.text

    width: parent ? parent.width : 0
    spacing: Theme.s16

    Text {
        objectName: "promptTitleText"
        width: parent.width
        text: root.title
        color: root.titleColor
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontTitle
        font.weight: Font.DemiBold
        wrapMode: Text.WordWrap
    }
    Text {
        objectName: "promptMessageText"
        width: parent.width
        visible: root.message !== ""
        text: root.message
        color: Theme.textMuted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontBody
        wrapMode: Text.WordWrap
    }
}
