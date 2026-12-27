import QtQuick
import GameHQ
import "../components"

SettingsPage {
    id: replayPage
    property var sample: ({})
    property int recoverable: 0
    property double recoveryScan: 0
    property int lengthSeconds: 300
    property int preset: 0
    // Resolved in C++ so labels, storage estimate and recording agree.
    function presetProfile(index) {
        return typeof framePump.replayPreset === "function"
            ? framePump.replayPreset(index)
            : ({ fps: 0, bitrateMbps: 0 })
    }
    function effectiveQuality(profile) {
        return typeof framePump.replayQuality === "function"
            ? framePump.replayQuality(profile)
            : ({ fps: 0, bitrateMbps: 0 })
    }
    property var quality: effectiveQuality(0)
    readonly property var balancedPreset: presetProfile(1)
    readonly property var highPreset: presetProfile(2)
    readonly property var stats: framePump.metrics || ({})
    readonly property bool failed: framePump.bufferState === ReplayBufferState.Failed
    readonly property bool paused: framePump.capturePaused === true

    function readSettings() {
        lengthSeconds = app.config("replay.length_seconds", 300)
        preset = framePump.profileKey ? app.config(framePump.profileKey, 0) : 0
        quality = effectiveQuality(preset)
    }
    function refresh() {
        recoveryScan = 0
        recoverable = 0
        if (!visible) return
        readSettings()
        sample = framePump.resourceSnapshot()
        recoveryScan = framePump.scanRecoverableClips()
    }
    Component.onCompleted: refresh()
    onVisibleChanged: refresh()
    Connections {
        target: app
        function onConfigChanged(key, value) {
            if (key.startsWith("replay.")) replayPage.readSettings()
        }
        function onConfigGroupReset(prefix) { replayPage.readSettings() }
        function onCaptureLocationsChanged() { replayPage.refresh() }
    }
    Connections {
        target: framePump
        function onRecoverableClipsScanned(count, root, generation) {
            if (replayPage.visible && generation === replayPage.recoveryScan && root === app.clipsRoot)
                replayPage.recoverable = count
        }
    }
    Timer {
        interval: 3000
        running: replayPage.visible && replayPage.Window.window && replayPage.Window.window.visible
        repeat: true
        onTriggered: replayPage.sample = framePump.resourceSnapshot()
    }

    //% "Replay"
    pageTitle: qsTrId("gamehq.settings.replay.title")
    //% "Manage the rolling buffer used for instant replay clips."
    pageDescription: qsTrId("gamehq.settings.replay.description")

    SettingsSection {
        //% "Current status"
        eyebrow: qsTrId("gamehq.settings.replay.status.eyebrow")
        //% "Replay buffer"
        title: qsTrId("gamehq.settings.replay.status.title")
        variant: "status"
        statusColor: replayPage.failed ? Theme.danger
                   : replayPage.paused || replayPage.stats.impaired ? Theme.warning
                   : app.replayBufferActive ? Theme.success : Theme.accent
        status: {
            if (replayPage.failed)
                //% "Replay failed"
                return qsTrId("gamehq.notification.replay_failed.title")
            if (replayPage.paused)
                //% "Paused"
                return qsTrId("gamehq.tray.status.capture.paused")
            if (framePump.bufferState === ReplayBufferState.Starting)
                //% "Starting"
                return qsTrId("gamehq.tray.status.capture.starting")
            if (framePump.bufferState === ReplayBufferState.Ready && !replayPage.stats.impaired)
                //% "Ready"
                return qsTrId("gamehq.tray.status.capture.ready")
            if (app.replayBufferActive) {
                //% "Recording"
                return (replayPage.stats.impaired ? "\u26a0 " : "") + qsTrId("gamehq.settings.replay.status.recording")
            }
            //% "Idle"
            return qsTrId("gamehq.settings.replay.status.idle")
        }
        description: {
            if (replayPage.failed || replayPage.paused || framePump.bufferState === ReplayBufferState.Starting)
                return app.replayBufferGame || ""
            if (app.replayBufferActive) {
                //% "Recording %1; the temporary ring is written only when you save a replay."
                return qsTrId("gamehq.settings.replay.status.active_description").arg(app.replayBufferGame)
            }
            //% "Not recording. The buffer arms automatically when an eligible game is active."
            return qsTrId("gamehq.settings.replay.status.idle_description")
        }
    }

    SettingsSection {
        //% "Buffer"
        eyebrow: qsTrId("gamehq.settings.replay.buffer.eyebrow")
        //% "Automatic recording"
        title: qsTrId("gamehq.settings.replay.buffer.title")
        //% "Recording changes restart an active buffer so new values apply immediately."
        description: qsTrId("gamehq.settings.replay.buffer.description")
        SettingsRow {
            //% "Automatic buffer"
            label: qsTrId("gamehq.settings.replay.buffer.enabled.label")
            //% "Record a rolling buffer whenever an eligible game is active."
            description: qsTrId("gamehq.settings.replay.buffer.enabled.description")
            SettingsToggle { configKey: "replay.auto"; defaultValue: true }
        }
        SettingsRow {
            //% "Show mouse cursor"
            label: qsTrId("gamehq.settings.replay.buffer.cursor.label")
            // Windows before 10 2004 always captures the pointer (#41).
            visible: app.cursorCaptureControlSupported
            //% "Include the Windows mouse pointer in replays. A change applies to newly recorded video. Cursors and crosshairs drawn by the game are always kept."
            description: qsTrId("gamehq.settings.replay.buffer.cursor.description")
            SettingsToggle { configKey: "replay.cursor"; defaultValue: true }
        }
        SettingsRow {
            //% "Replay length"
            label: qsTrId("gamehq.settings.replay.buffer.length")
            showDivider: false
            SettingsCombo {
                configKey: "replay.length_seconds"; defaultValue: 300
                options: [
                    //% "%n second(s)"
                    { label: qsTrId("gamehq.duration.seconds", 30), value: 30 },
                    //% "%n minute(s)"
                    { label: qsTrId("gamehq.duration.minutes", 1), value: 60 },
                    //% "%n minute(s)"
                    { label: qsTrId("gamehq.duration.minutes", 3), value: 180 },
                    //% "%n minute(s)"
                    { label: qsTrId("gamehq.duration.minutes", 5), value: 300 },
                    //% "%n minute(s)"
                    { label: qsTrId("gamehq.duration.minutes", 10), value: 600 },
                    //% "%n minute(s)"
                    { label: qsTrId("gamehq.duration.minutes", 15), value: 900 }
                ]
            }
        }
    }

    SettingsSection {
        //% "Encoding"
        eyebrow: qsTrId("gamehq.settings.replay.encoding.eyebrow")
        //% "Recording quality"
        title: qsTrId("gamehq.settings.replay.encoding.title")
        //% "Balance motion detail, resolution, storage use, and encoder load."
        description: qsTrId("gamehq.settings.replay.encoding.description")
        SettingsRow {
            //% "Frame rate"
            label: qsTrId("gamehq.settings.replay.encoding.frame_rate")
            SettingsCombo {
                configKey: "replay.fps"; defaultValue: 30
                options: [
                    //% "%1 fps"
                    { label: qsTrId("gamehq.format.fps").arg(languageManager.formatInteger(30)), value: 30 },
                    //% "%1 fps"
                    { label: qsTrId("gamehq.format.fps").arg(languageManager.formatInteger(60)), value: 60 }
                ]
            }
        }
        SettingsRow {
            //% "Resolution"
            label: qsTrId("gamehq.settings.replay.encoding.resolution")
            SettingsCombo {
                configKey: "replay.resolution"; defaultValue: "1920x1080"
                options: [
                    { label: "720p", value: "1280x720" },
                    { label: "1080p", value: "1920x1080" },
                    { label: "4K", value: "3840x2160" }
                ]
            }
        }
        SettingsRow {
            //% "Video bitrate"
            label: qsTrId("gamehq.settings.replay.encoding.bitrate")
            //% "Higher values improve motion detail but use more storage and encoder bandwidth."
            description: qsTrId("gamehq.settings.replay.encoding.bitrate_description")
            SettingsCombo {
                configKey: "replay.bitrate_mbps"; defaultValue: 14
                options: [
                    //% "%1 Mbps"
                    { label: qsTrId("gamehq.format.megabits_per_second").arg(languageManager.formatInteger(8)), value: 8 },
                    //% "%1 Mbps"
                    { label: qsTrId("gamehq.format.megabits_per_second").arg(languageManager.formatInteger(14)), value: 14 },
                    //% "%1 Mbps"
                    { label: qsTrId("gamehq.format.megabits_per_second").arg(languageManager.formatInteger(20)), value: 20 },
                    //% "%1 Mbps"
                    { label: qsTrId("gamehq.format.megabits_per_second").arg(languageManager.formatInteger(35)), value: 35 }
                ]
            }
        }
        SettingsRow {
            id: audioSourceRow
            // "auto" and the legacy on/off switch resolve to a concrete choice
            // in C++, so the dropdown always shows what will be recorded.
            property string selection: app.audioSourceSelection()
            readonly property bool gameAudioSupported: app.gameAudioSupported()
            //% "Audio source"
            label: qsTrId("gamehq.settings.replay.encoding.audio_source.label")
            description: {
                if (selection === "off") {
                    //% "Replay clips are saved without sound."
                    return qsTrId("gamehq.settings.replay.encoding.audio_source.off_description")
                }
                if (!gameAudioSupported) {
                    //% "Game audio needs Windows 11. Desktop audio records everything on the default Windows output."
                    return qsTrId("gamehq.settings.replay.encoding.audio_source.unsupported_description")
                }
                if (selection === "desktop") {
                    //% "Records everything on the default Windows output, including chat and music apps."
                    return qsTrId("gamehq.settings.replay.encoding.audio_source.desktop_description")
                }
                //% "Records only the current game, whichever output device it plays on."
                return qsTrId("gamehq.settings.replay.encoding.audio_source.game_description")
            }
            showDivider: false
            SettingsCombo {
                id: audioSourceCombo
                defaultValue: audioSourceRow.selection
                options: [
                    {
                        label: audioSourceRow.gameAudioSupported
                            //% "Game audio"
                            ? qsTrId("gamehq.settings.replay.encoding.audio_source.game")
                            //% "Game audio (needs Windows 11)"
                            : qsTrId("gamehq.settings.replay.encoding.audio_source.game_unsupported"),
                        value: "game"
                    },
                    //% "Desktop audio"
                    { label: qsTrId("gamehq.settings.replay.encoding.audio_source.desktop"), value: "desktop" },
                    //% "Off"
                    { label: qsTrId("gamehq.settings.replay.encoding.audio_source.off"), value: "off" }
                ]
                onValueCommitted: function(value) { app.setConfig("audio.source", value) }

                Connections {
                    target: app
                    function onConfigChanged(key, value) {
                        if (key === "audio.source" || key === "audio.enabled")
                            audioSourceRow.selection = app.audioSourceSelection()
                    }
                    function onConfigGroupReset(prefix) {
                        audioSourceRow.selection = app.audioSourceSelection()
                    }
                }
            }
        }
    }

    SettingsSection {
        //% "Diagnostics"
        eyebrow: qsTrId("gamehq.settings.advanced.diagnostics.eyebrow")
        //% "Replay buffer"
        title: qsTrId("gamehq.settings.replay.status.title")
        description: {
            const m = replayPage.stats
            const s = replayPage.sample
            const fps = m.sourceFps ?? "—"
            const drift = m.audio ? m.driftMs + " ms" : "—"
            return "RAM " + (s.privateMiB ?? "—") + " MiB   ·   " + fps + " fps   ·   A/V Δ " + drift
                 + "   ·   " + (m.written ?? "—") + " ✓   " + (m.dropped ?? "—") + " ×"
        }
        SettingsRow {
            //% "Storage"
            label: qsTrId("gamehq.settings.advanced.overview.storage")
            description: {
                const s = replayPage.sample
                const ring = framePump.estimatedReplayMiB(replayPage.quality.bitrateMbps,
                                                         replayPage.lengthSeconds)
                const used = s.totalMiB ? ((s.totalMiB - s.freeMiB) / 1024).toFixed(1) : "—"
                const total = s.totalMiB ? (s.totalMiB / 1024).toFixed(1) : "—"
                return "≈ " + ring + " MiB   ·   " + used + " / " + total + " GiB"
            }
            AccentButton {
                //% "Copy diagnostic summary"
                label: qsTrId("gamehq.settings.advanced.diagnostics.copy.title")
                quiet: true
                onClicked: { framePump.copyReplayMetrics(); sounds.play("confirm") }
            }
        }
        SettingsRow {
            visible: !!framePump.profileKey
            //% "Recording quality"
            label: qsTrId("gamehq.settings.replay.encoding.title")
            description: framePump.profileName || ""
            SettingsCombo {
                configKey: framePump.profileKey || ""
                defaultValue: 0
                onConfigKeyChanged: {
                    if (options.length) refresh()
                    replayPage.readSettings()
                }
                options: [
                    //% "Use default"
                    { label: qsTrId("gamehq.common.action.use_default"), value: 0 },
                    //% "%1 fps"
                    { label: qsTrId("gamehq.format.fps").arg(languageManager.formatInteger(replayPage.balancedPreset.fps)) + " · "
                          //% "%1 Mbps"
                          + qsTrId("gamehq.format.megabits_per_second").arg(languageManager.formatInteger(replayPage.balancedPreset.bitrateMbps)), value: 1 },
                    //% "%1 fps"
                    { label: qsTrId("gamehq.format.fps").arg(languageManager.formatInteger(replayPage.highPreset.fps)) + " · "
                          //% "%1 Mbps"
                          + qsTrId("gamehq.format.megabits_per_second").arg(languageManager.formatInteger(replayPage.highPreset.bitrateMbps)), value: 2 }
                ]
            }
        }
        SettingsRow {
            visible: replayPage.recoverable > 0
            //% "Recovery"
            label: qsTrId("gamehq.settings.advanced.recovery.eyebrow")
            //% "Replay clips"
            description: qsTrId("gamehq.settings.library.storage.replay_clips") + " (" + replayPage.recoverable + ")"
            AccentButton {
                //% "Restore"
                label: qsTrId("gamehq.action.restore")
                onClicked: {
                    const restored = framePump.recoverClips(true)
                    sounds.play(restored === replayPage.recoverable ? "confirm" : "error")
                    replayPage.refresh()
                }
            }
        }
    }

    SettingsSection {
        //% "Feedback"
        eyebrow: qsTrId("gamehq.settings.replay.feedback.eyebrow")
        //% "After saving a clip"
        title: qsTrId("gamehq.settings.replay.feedback.title")
        //% "Saved replays go to %1. Failures always notify you."
        description: qsTrId("gamehq.settings.replay.feedback.description").arg(app.clipsRoot)
        SettingsRow {
            //% "Clip saved sound"
            label: qsTrId("gamehq.settings.replay.feedback.sound")
            SettingsToggle { configKey: "replay.clip_sound"; defaultValue: true }
        }
        SettingsRow {
            //% "Clip saved notification"
            label: qsTrId("gamehq.settings.replay.feedback.notification")
            showDivider: false
            SettingsToggle { configKey: "replay.clip_notify"; defaultValue: true }
        }
    }
}
