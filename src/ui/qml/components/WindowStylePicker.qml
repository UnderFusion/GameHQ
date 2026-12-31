import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic as QC
import GameHQ

// Chooser for theme.window_style: one small drawing of the gallery window per
// style, painted with the active theme, so the choice is seen before it is
// made. A click applies it at once.
ColumnLayout {
    id: root

    property string currentValue: "compact"
    readonly property var options: [
        {
            value: "compact",
            //% "No header"
            label: qsTrId("gamehq.settings.general.window_style.compact.label"),
            //% "The window buttons sit next to the page title, which leaves the most room for captures. Drag the title or the top edge to move the window."
            description: qsTrId("gamehq.settings.general.window_style.compact.description")
        },
        {
            value: "seamless",
            //% "Blended header"
            label: qsTrId("gamehq.settings.general.window_style.seamless.label"),
            //% "The logo and window buttons share a header that blends into the window."
            description: qsTrId("gamehq.settings.general.window_style.seamless.description")
        },
        {
            value: "raised",
            //% "Header bar"
            label: qsTrId("gamehq.settings.general.window_style.raised.label"),
            //% "The logo and window buttons sit on a separate bar in the theme's colors."
            description: qsTrId("gamehq.settings.general.window_style.raised.description")
        },
        {
            value: "classic",
            //% "Windows title bar"
            label: qsTrId("gamehq.settings.general.window_style.classic.label"),
            //% "The standard title bar drawn by Windows."
            description: qsTrId("gamehq.settings.general.window_style.classic.description")
        }
    ]

    function refresh() {
        const saved = String(app.config("theme.window_style", "compact"))
        root.currentValue = root.options.some(option => option.value === saved) ? saved : "compact"
    }
    function choose(value) {
        if (value === root.currentValue)
            return
        root.currentValue = value
        app.setConfig("theme.window_style", value)
        sounds.play("nav_tick")
    }
    Component.onCompleted: root.refresh()
    Connections {
        target: app
        function onConfigChanged(key, value) {
            if (key === "theme.window_style")
                root.refresh()
        }
        function onConfigGroupReset(prefix) { root.refresh() }
    }

    Layout.fillWidth: true
    Layout.minimumWidth: 0
    Layout.bottomMargin: Theme.s12
    spacing: Theme.s4

    // The three window buttons in a drawing.
    component PreviewButtons: Row {
        id: dots
        property color tint: Theme.text
        property real unit: 4
        spacing: Math.max(2, Math.round(dots.unit * 0.8))
        Repeater {
            model: 3
            Rectangle {
                width: Math.max(3, Math.round(dots.unit * 1.1))
                height: width
                radius: width / 2
                color: dots.tint
            }
        }
    }

    // A drawing, not a control: everything scales with the tile width.
    component Preview: Item {
        id: preview
        property string style
        readonly property bool ownHeader: style === "seamless" || style === "raised"
        readonly property real unit: width / 40
        readonly property real pad: Math.round(unit * 1.4)
        readonly property real headerHeight: style === "compact" ? 0 : Math.round(unit * 3.4)
        implicitHeight: Math.round(width * 0.6)

        Rectangle {
            anchors.fill: parent
            radius: Theme.radiusS
            gradient: Gradient {
                GradientStop { position: 0; color: Theme.backdropStyle === "flat" ? Theme.bg1 : Theme.backdropTop }
                GradientStop { position: 1; color: Theme.backdropStyle === "flat" ? Theme.bg0 : Theme.backdropBottom }
            }
        }
        Rectangle {
            visible: preview.style === "raised" || preview.style === "classic"
            width: parent.width
            height: preview.headerHeight
            topLeftRadius: Theme.radiusS
            topRightRadius: Theme.radiusS
            color: preview.style === "classic" ? Theme.nativeTitleBar : Theme.surface
            Rectangle {   // the divider the real bar has
                visible: preview.style === "raised"
                anchors.bottom: parent.bottom
                width: parent.width
                height: Theme.borderWidthHairline
                color: Theme.stroke
            }
        }
        // Brand mark: in the header, or in the sidebar without one.
        Rectangle {
            width: Math.max(4, Math.round(preview.unit * 1.6))
            height: width
            radius: Theme.radiusMicro
            color: Theme.accent
            z: 1
            x: preview.headerHeight > 0 ? preview.pad : panel.x + preview.pad
            y: preview.headerHeight > 0 ? Math.round((preview.headerHeight - height) / 2)
                                        : panel.y + preview.pad
        }
        PreviewButtons {
            visible: preview.headerHeight > 0
            unit: preview.unit
            tint: preview.style === "classic" ? Theme.nativeTitleBarText : Theme.text
            anchors.right: parent.right
            anchors.rightMargin: preview.pad
            y: Math.round((preview.headerHeight - height) / 2)
        }
        Rectangle {
            id: panel
            x: preview.pad
            y: preview.headerHeight + (preview.style === "seamless" ? 0 : preview.pad)
            width: Math.round(parent.width * 0.22)
            height: parent.height - y - preview.pad
            radius: Theme.radiusBar
            color: Theme.surface
            border.width: Theme.borderWidthHairline
            border.color: Theme.stroke
            Column {
                x: preview.pad
                // Below the brand row where the sidebar keeps it.
                y: preview.pad + (preview.ownHeader ? 0 : Math.round(preview.unit * 3))
                spacing: Math.max(2, Math.round(preview.unit))
                Repeater {
                    model: 4
                    Rectangle {
                        required property int index
                        width: panel.width - preview.pad * 2
                        height: Math.max(2, Math.round(preview.unit * 0.7))
                        radius: Theme.radiusMicro
                        color: index === 0 ? Theme.textMuted : Theme.textFaint
                        opacity: 0.7
                    }
                }
            }
        }
        Item {
            id: content
            anchors.left: panel.right
            anchors.leftMargin: preview.pad
            anchors.right: parent.right
            anchors.rightMargin: preview.pad
            anchors.top: panel.top
            anchors.bottom: panel.bottom
            clip: true

            Rectangle {   // page title
                y: Math.round(preview.unit * 0.4)
                width: Math.round(parent.width * 0.2)
                height: Math.max(3, Math.round(preview.unit * 1.2))
                radius: Theme.radiusMicro
                color: Theme.text
            }
            PreviewButtons {
                id: titleButtons
                visible: preview.style === "compact"
                unit: preview.unit
                anchors.right: parent.right
                y: Math.round(preview.unit * 0.5)
            }
            Rectangle {   // Bulk select
                anchors.right: parent.right
                anchors.rightMargin: preview.style === "compact" ? titleButtons.width + preview.pad : 0
                width: Math.round(preview.unit * 4.5)
                height: Math.max(4, Math.round(preview.unit * 2))
                radius: Theme.radiusXS
                color: Theme.surfaceAlt
            }
            Grid {
                id: tiles
                y: Math.round(preview.unit * 3.2)
                columns: 3
                spacing: Math.max(2, Math.round(preview.unit * 0.8))
                Repeater {
                    model: 9
                    Rectangle {
                        required property int index
                        width: Math.floor((content.width - tiles.spacing * 2) / 3)
                        height: Math.round(width * 0.62)
                        radius: Theme.radiusXS
                        color: index % 4 === 0 ? Theme.accentSoft : Theme.surfaceAlt
                        border.width: Theme.borderWidthHairline
                        border.color: Theme.stroke
                    }
                }
            }
        }
        Rectangle {
            anchors.fill: parent
            radius: Theme.radiusS
            color: "transparent"
            border.width: Theme.borderWidthHairline
            border.color: Theme.stroke
        }
    }

    SettingsRow {
        //% "Window style"
        label: qsTrId("gamehq.settings.general.window_style.label")
        description: root.options.find(option => option.value === root.currentValue).description
        showDivider: false
    }

    GridLayout {
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        columns: width < Theme.windowStyleTileMinWidth * 4 + columnSpacing * 3 ? 2 : 4
        columnSpacing: Theme.s12
        rowSpacing: Theme.s12
        uniformCellWidths: true

        Repeater {
            model: root.options
            delegate: QC.AbstractButton {
                id: tile
                required property var modelData
                readonly property bool selected: root.currentValue === modelData.value
                readonly property bool showsFocus: activeFocus && Theme.focusVisible(tile.Window.window)
                objectName: "windowStyle_" + modelData.value
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                implicitWidth: Theme.windowStyleTileMinWidth
                implicitHeight: body.implicitHeight + Theme.s8 * 2
                focusPolicy: Qt.StrongFocus
                Accessible.name: modelData.label
                Accessible.description: modelData.description
                Accessible.role: Accessible.RadioButton
                Accessible.checked: selected
                onClicked: root.choose(modelData.value)

                HoverHandler { cursorShape: Qt.PointingHandCursor }
                background: Rectangle {
                    radius: Theme.radiusM
                    color: tile.selected ? Theme.accentSoft
                         : tile.hovered || tile.showsFocus ? Theme.surfaceHover : "transparent"
                    border.width: tile.selected || tile.showsFocus ? Theme.borderWidthStrong
                                                                   : Theme.borderWidthHairline
                    border.color: tile.showsFocus ? Theme.focusRing
                                : tile.selected ? Theme.accent : Theme.stroke
                }
                contentItem: Item {
                    Column {
                        id: body
                        x: Theme.s8
                        y: Theme.s8
                        width: parent.width - Theme.s8 * 2
                        spacing: Theme.s8
                        Preview {
                            width: parent.width
                            style: tile.modelData.value
                        }
                        Text {
                            width: parent.width
                            text: tile.modelData.label
                            color: tile.selected ? Theme.text : Theme.textMuted
                            font.family: Theme.fontFamily
                            font.pixelSize: Theme.fontCaption
                            font.weight: tile.selected ? Font.DemiBold : Font.Normal
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }
        }
    }
}
