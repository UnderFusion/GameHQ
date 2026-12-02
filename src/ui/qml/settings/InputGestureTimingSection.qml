import QtQuick
import GameHQ
import "../components"

SettingsSection {
    //% "Gestures"
    eyebrow: qsTrId("gamehq.settings.input.gestures.eyebrow")
    //% "Gesture timing"
    title: qsTrId("gamehq.settings.input.gestures.title")
    //% "How long GameHQ waits before it decides what a button press meant."
    description: qsTrId("gamehq.settings.input.gestures.description")
    SettingsRow {
        //% "Hold time"
        label: qsTrId("gamehq.settings.input.gestures.hold_time")
        //% "How long a button must be held for a hold action. A completed hold consumes the tap."
        description: qsTrId("gamehq.settings.input.gestures.hold_time_description")
        SettingsCombo {
            configKey: "input.default_hold_ms"; defaultValue: 2000
            options: [
                //% "%1 seconds"
                { label: qsTrId("gamehq.duration.decimal_seconds").arg(languageManager.formatDecimal(1.0, 1)), value: 1000 },
                //% "%1 seconds"
                { label: qsTrId("gamehq.duration.decimal_seconds").arg(languageManager.formatDecimal(1.5, 1)), value: 1500 },
                //% "%1 seconds"
                { label: qsTrId("gamehq.duration.decimal_seconds").arg(languageManager.formatDecimal(2.0, 1)), value: 2000 },
                //% "%1 seconds"
                { label: qsTrId("gamehq.duration.decimal_seconds").arg(languageManager.formatDecimal(3.0, 1)), value: 3000 }
            ]
        }
    }
    SettingsRow {
        //% "Multi-tap interval"
        label: qsTrId("gamehq.settings.input.gestures.multi_tap")
        //% "How long a single tap waits when the same button also has a double or triple tap."
        description: qsTrId("gamehq.settings.input.gestures.multi_tap_description")
        SettingsCombo {
            configKey: "input.multi_tap_interval_ms"; defaultValue: 300
            options: [
                //% "%1 ms (fast)"
                { label: qsTrId("gamehq.duration.milliseconds.fast").arg(languageManager.formatInteger(200)), value: 200 },
                //% "%1 ms"
                { label: qsTrId("gamehq.duration.milliseconds").arg(languageManager.formatInteger(300)), value: 300 },
                //% "%1 ms"
                { label: qsTrId("gamehq.duration.milliseconds").arg(languageManager.formatInteger(400)), value: 400 },
                //% "%1 ms (relaxed)"
                { label: qsTrId("gamehq.duration.milliseconds.relaxed").arg(languageManager.formatInteger(500)), value: 500 }
            ]
        }
    }
    SettingsRow {
        //% "Combination window"
        label: qsTrId("gamehq.settings.input.gestures.combination_window")
        //% "How long the first button of a combination waits for the second one."
        description: qsTrId("gamehq.settings.input.gestures.combination_window_description")
        SettingsCombo {
            configKey: "input.chord_window_ms"; defaultValue: 300
            options: [
                //% "%1 ms (fast)"
                { label: qsTrId("gamehq.duration.milliseconds.fast").arg(languageManager.formatInteger(200)), value: 200 },
                //% "%1 ms"
                { label: qsTrId("gamehq.duration.milliseconds").arg(languageManager.formatInteger(300)), value: 300 },
                //% "%1 ms"
                { label: qsTrId("gamehq.duration.milliseconds").arg(languageManager.formatInteger(400)), value: 400 },
                //% "%1 ms (relaxed)"
                { label: qsTrId("gamehq.duration.milliseconds.relaxed").arg(languageManager.formatInteger(500)), value: 500 }
            ]
        }
    }
}
