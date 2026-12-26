import QtQuick
import QtQuick.Layouts
import GameHQ

Rectangle {
    id: root

    //% "Close"
    Accessible.name: qsTrId("gamehq.common.action.close")
    Accessible.role: Accessible.Button

    signal clicked()
    readonly property bool showsFocus: activeFocus && Theme.focusVisible(root.Window.window)

    implicitWidth: 44
    implicitHeight: 44
    Layout.preferredWidth: implicitWidth
    Layout.preferredHeight: implicitHeight
    radius: Theme.radiusS
    color: mouse.containsMouse || root.showsFocus ? Theme.hoverTint : "transparent"
    border.width: Theme.borderWidthNone

    activeFocusOnTab: true
    Keys.onReturnPressed: root.clicked()
    Keys.onSpacePressed: root.clicked()

    Text {
        anchors.centerIn: parent
        text: "X"
        color: mouse.containsMouse || root.showsFocus ? Theme.accent : Theme.textMuted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontGlyph
        font.weight: Font.Light
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }
}
