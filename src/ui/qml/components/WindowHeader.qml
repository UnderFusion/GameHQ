import QtQuick
import GameHQ

// Header of the "seamless" and "raised" window styles: brand and version on
// the left, room for WindowControls (placed by Main.qml) on the right. The
// raised look adds a bar in the surface color.
Rectangle {
    id: root

    property bool raised: false
    property bool updateAvailable: false
    property string availableVersion: ""
    property real controlsWidth: 0
    // Everything but the version pill moves the window.
    readonly property var dragAreas: [brandArea, freeArea]
    signal aboutRequested()

    implicitHeight: raised ? Theme.windowHeaderRaisedHeight : Theme.windowHeaderHeight
    color: raised ? Theme.surface : "transparent"

    Item {
        id: brandArea
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: brandRow.width + Theme.s16 + Theme.s4 + Theme.s8

        Row {
            id: brandRow
            anchors.left: parent.left
            anchors.leftMargin: Theme.s16 + Theme.s4
            anchors.verticalCenter: parent.verticalCenter
            spacing: Theme.s8

            Image {
                anchors.verticalCenter: parent.verticalCenter
                source: "qrc:/icons/gamehq.svg"
                fillMode: Image.PreserveAspectFit
                width: Theme.fontTitle
                height: Theme.fontTitle
                sourceSize.width: Theme.fontTitle
                sourceSize.height: Theme.fontTitle
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: Brand.name
                color: Theme.text
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontH3
                font.weight: Font.DemiBold
            }
        }
    }

    VersionPill {
        id: pill
        anchors.left: brandArea.right
        anchors.verticalCenter: parent.verticalCenter
        updateAvailable: root.updateAvailable
        availableVersion: root.availableVersion
        onClicked: root.aboutRequested()
    }

    Item {
        id: freeArea
        anchors.left: pill.right
        anchors.leftMargin: Theme.s8
        anchors.right: parent.right
        anchors.rightMargin: root.controlsWidth
        anchors.top: parent.top
        anchors.bottom: parent.bottom
    }

    Rectangle {
        visible: root.raised
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: Theme.borderWidthHairline
        color: Theme.divider
    }
}
