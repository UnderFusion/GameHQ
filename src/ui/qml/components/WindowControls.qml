import QtQuick
import GameHQ

// Minimize, maximize/restore and close for the window styles GameHQ draws
// itself (theme.window_style). Mouse-only, like the buttons Windows draws:
// they never take the keyboard or controller cursor.
Item {
    id: root

    property bool maximized: false
    // Windows owns the pointer over the maximize button so it can offer its
    // snap menu; WindowChrome reports the hover and press instead.
    property bool maximizeHovered: false
    property bool maximizePressed: false
    // Hairline towards the actions these buttons share a row with.
    property bool separated: false
    readonly property alias maximizeButton: maximizeControl

    signal minimizeClicked()
    signal maximizeClicked()
    signal closeClicked()

    implicitWidth: buttons.width + (separated ? Theme.s12 + Theme.borderWidthHairline : 0)
    implicitHeight: Theme.windowButtonHeight

    component ControlButton: Rectangle {
        id: button
        property string glyph
        property string name
        property bool danger: false
        // Set for the button whose pointer Windows owns.
        property bool nativeHovered: false
        property bool nativePressed: false
        readonly property bool hovered: area.containsMouse || nativeHovered
        signal clicked()

        width: Theme.windowButtonWidth
        height: Theme.windowButtonHeight
        radius: Theme.radiusS
        color: !button.hovered ? "transparent"
             : button.danger ? Theme.danger : Theme.surfaceAlt
        opacity: area.pressed || button.nativePressed ? 0.7 : 1
        Behavior on color { ColorAnimation { duration: Theme.durFast } }
        Accessible.role: Accessible.Button
        Accessible.name: button.name
        Accessible.onPressAction: button.clicked()

        Text {
            anchors.centerIn: parent
            text: button.glyph
            color: !button.hovered ? Theme.textMuted
                 : button.danger ? Theme.badgeGlyph : Theme.text
            // The caption glyphs, present in Windows 10 and 11.
            font.family: "Segoe MDL2 Assets"
            font.pixelSize: Theme.fontWindowGlyph
        }
        MouseArea {
            id: area
            anchors.fill: parent
            hoverEnabled: true
            onClicked: button.clicked()
        }
    }

    Rectangle {
        visible: root.separated
        anchors.left: parent.left
        anchors.verticalCenter: parent.verticalCenter
        width: Theme.borderWidthHairline
        height: Theme.s24
        color: Theme.divider
    }

    Row {
        id: buttons
        anchors.right: parent.right
        spacing: Theme.s4

        ControlButton {
            objectName: "windowMinimize"
            glyph: "\uE921"
            //% "Minimize"
            name: qsTrId("gamehq.window.minimize")
            onClicked: root.minimizeClicked()
        }
        ControlButton {
            id: maximizeControl
            objectName: "windowMaximize"
            glyph: root.maximized ? "\uE923" : "\uE922"
            name: {
                if (root.maximized) {
                    //% "Restore"
                    return qsTrId("gamehq.window.restore")
                }
                //% "Maximize"
                return qsTrId("gamehq.window.maximize")
            }
            nativeHovered: root.maximizeHovered
            nativePressed: root.maximizePressed
            onClicked: root.maximizeClicked()
        }
        ControlButton {
            objectName: "windowClose"
            glyph: "\uE8BB"
            danger: true
            //% "Close"
            name: qsTrId("gamehq.common.action.close")
            onClicked: root.closeClicked()
        }
    }
}
