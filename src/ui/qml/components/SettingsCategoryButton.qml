import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic as QC
import GameHQ

QC.ItemDelegate {
    id: root
    property string glyph: ""
    property string label: ""
    property bool selected: false
    readonly property bool showsFocus: activeFocus && Theme.focusVisible(root.Window.window)
    implicitHeight: Theme.s48
    focusPolicy: Qt.StrongFocus
    Accessible.name: root.label
    Accessible.selectable: true
    Accessible.selected: root.selected

    contentItem: RowLayout {
        spacing: Theme.s8
        Text {
            visible: root.glyph.length > 0
            text: root.glyph
            color: root.selected || root.showsFocus ? Theme.accent : Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontBody
            font.weight: Font.DemiBold
            Layout.preferredWidth: Theme.s24
            horizontalAlignment: Text.AlignHCenter
        }
        Text {
            text: root.label
            color: root.selected || root.showsFocus ? Theme.text : Theme.textMuted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontBody
            font.weight: root.selected ? Font.DemiBold : Font.Normal
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            Layout.fillWidth: true
        }
    }

    background: Rectangle {
        radius: Theme.radiusM
        color: root.selected ? Theme.surfaceElevated
                             : (root.hovered || root.showsFocus ? Theme.surfaceHover : "transparent")
        border.width: root.showsFocus ? Theme.borderWidthHairline : Theme.borderWidthNone
        border.color: Theme.focusRing
        Rectangle {
            visible: root.selected
            width: Theme.s4
            height: parent.height - Theme.s16
            radius: Theme.radiusPill
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            color: Theme.accent
        }
    }
}
