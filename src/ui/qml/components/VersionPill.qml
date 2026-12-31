import QtQuick
import GameHQ

// Version pill that doubles as the About launcher; it turns green and gains an
// arrow once an update is known, and the same About dialog then opens on the
// update release with its install action.
Rectangle {
    id: versionPill

    property bool updateAvailable: false
    property string availableVersion: ""
    signal clicked()

    //% "v%1"
    readonly property string versionLabel: qsTrId("gamehq.format.version_short").arg(app.version)
    // Reuse the reviewed update-status string shipped by every locale.
    // Each call keeps its own source comment so extraction stays exact.
    //% "Update available"
    readonly property string updateStatusLabel: qsTrId("gamehq.update.status.update_available")
    //% "v%1"
    readonly property string availableVersionLabel: qsTrId("gamehq.format.version_short").arg(versionPill.availableVersion)
    readonly property string updateLabel: updateStatusLabel + " · " + availableVersionLabel
    //% "About"
    readonly property string aboutLabel: qsTrId("gamehq.navigation.about")

    implicitWidth: headerVersionRow.implicitWidth + Theme.s8 * 2
    implicitHeight: Theme.s24 - Theme.s4
    radius: Theme.radiusPill
    color: versionPill.updateAvailable
           ? (versionPillHover.hovered ? Theme.success : Theme.successSoft)
           : (versionPillHover.hovered
              ? Qt.tint(Theme.surfaceElevated, Theme.hoverTint)
              : Theme.surfaceElevated)
    border.width: versionPill.updateAvailable ? Theme.borderWidth : Theme.borderWidthNone
    border.color: Theme.success
    Behavior on color { ColorAnimation { duration: Theme.durFast } }

    Row {
        id: headerVersionRow
        anchors.centerIn: parent
        spacing: Theme.s4

        Text {
            visible: versionPill.updateAvailable
            text: "\u2191"
            color: versionPillHover.hovered ? Theme.bg0 : Theme.success
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontCaption
            font.weight: Font.Bold
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            id: headerVersionText
            text: versionPill.versionLabel
            color: versionPill.updateAvailable
                   ? (versionPillHover.hovered ? Theme.bg0 : Theme.success)
                   : Theme.textFaint
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontCaption
            font.weight: versionPill.updateAvailable ? Font.DemiBold : Font.Normal
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    Accessible.role: Accessible.Button
    Accessible.name: versionPill.updateAvailable ? versionPill.updateLabel : versionPill.aboutLabel

    // Keep hover observation separate from click handling. A MouseArea can
    // briefly lose containsMouse during pointer-grab transitions even while
    // the cursor remains inside the pill.
    HoverHandler {
        id: versionPillHover
        cursorShape: Qt.PointingHandCursor
    }

    TapHandler {
        onTapped: versionPill.clicked()
    }
}
