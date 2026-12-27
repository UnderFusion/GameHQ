import QtQuick
import QtQuick.Layouts
import GameHQ

Rectangle {
    id: root
    property string icon: "\u2197"
    property string label: ""
    property string description: ""
    property bool showDivider: true
    signal clicked()
    readonly property bool showsFocus: activeFocus && Theme.focusVisible(root.Window.window)

    Layout.fillWidth: true
    implicitHeight: 54
    Accessible.role: Accessible.Button
    Accessible.name: root.label
    Accessible.description: root.description
    Accessible.onPressAction: root.clicked()
    activeFocusOnTab: true
    radius: Theme.radiusS
    color: mouse.containsMouse || showsFocus ? Theme.surfaceHover : "transparent"
    border.width: showsFocus ? Theme.borderWidthHairline : Theme.borderWidthNone
    border.color: Theme.focusRing
    Keys.onReturnPressed: clicked()
    Keys.onSpacePressed: clicked()

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.s8
        anchors.rightMargin: Theme.s8
        spacing: Theme.s12
        Text {
            text: root.icon
            color: Theme.accent
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontBody
            Layout.preferredWidth: Theme.s24
            horizontalAlignment: Text.AlignHCenter
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2
            Text {
                text: root.label
                color: Theme.text
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontBody
                font.weight: Font.Medium
                Layout.fillWidth: true
            }
            Text {
                visible: root.description.length > 0
                text: root.description
                color: Theme.textMuted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontCaption
                elide: Text.ElideMiddle
                Layout.fillWidth: true
            }
        }
        Text {
            text: languageManager.layoutDirection === Qt.RightToLeft ? "\u2039" : "\u203A"
            color: Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontH3
        }
    }

    Rectangle {
        visible: root.showDivider
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: Theme.divider
    }
    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: root.clicked()
    }
}
