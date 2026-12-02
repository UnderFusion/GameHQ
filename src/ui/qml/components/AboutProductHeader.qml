import QtQuick
import QtQuick.Layouts
import GameHQ

RowLayout {
    id: header

    required property bool postUpdateGreeting
    required property string version
    required property bool portableMode

    Layout.fillWidth: true
    Layout.rightMargin: Theme.s48
    spacing: Theme.s16

    Image {
        source: "qrc:/icons/gamehq.svg"
        Layout.preferredWidth: Theme.s48
        Layout.preferredHeight: Theme.s48
        sourceSize.width: Theme.s48
        sourceSize.height: Theme.s48
    }

    ColumnLayout {
        Layout.fillWidth: true
        spacing: Theme.s4

        Text {
            text: {
                if (header.postUpdateGreeting) {
                    //% "%1 updated"
                    return qsTrId("gamehq.about.product_updated").arg(Brand.name)
                }
                return Brand.name
            }
            color: Theme.text
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontTitle
            font.weight: Font.DemiBold
        }

        RowLayout {
            spacing: Theme.s8

            Text {
                //% "Version %1"
                text: qsTrId("gamehq.about.version").arg(header.version)
                color: Theme.textMuted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontBody
            }

            Rectangle {
                implicitWidth: modeText.implicitWidth + Theme.s12
                implicitHeight: 22
                radius: Theme.radiusPill
                color: Theme.hoverTint
                border.width: Theme.borderWidthHairline
                border.color: Theme.borderLight
                Text {
                    id: modeText
                    anchors.centerIn: parent
                    text: {
                        if (header.portableMode) {
                            //% "Portable"
                            return qsTrId("gamehq.about.mode.portable")
                        }
                        //% "Installed"
                        return qsTrId("gamehq.about.mode.installed")
                    }
                    color: Theme.textMuted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontCaption
                }
            }
        }
    }
}
