import QtQuick
import QtMultimedia
import GameHQ

// Double-buffered still/clip stage shared by Lightbox.qml and OverlayPreview.qml.
//
// The double buffer: `loader` async-decodes `targetUrl` off the UI thread and
// promotes it to `committedUrl` — the source of the visible `still` — only once
// it reaches Image.Ready. The previously committed still stays painted until
// then, so stepping between captures never flashes an empty stage.
//
// Both callers paint a clip's thumbnail on the still layer and let the video
// surface — which sits above it — cover that once the player has a frame, so the
// stage never blanks between captures. They still differ in WHEN the video takes
// over (the Lightbox plays a clip as soon as it is selected, the overlay waits
// for playback to be focused), so those rules are set by the caller; this
// component owns what is identical — the decode-then-promote handoff and the
// player/end-of-media wiring.
Item {
    id: root

    // What the hidden loader decodes. "" means "nothing to decode".
    property url targetUrl: ""
    // Whether the committed still paints (callers hide it behind a clip).
    property bool stillVisible: true
    // What the player plays. "" means "no clip selected".
    property url videoSource: ""
    property bool videoVisible: false

    // Stop the player when its source clears. The overlay leaves the player
    // alone instead and re-sources it when playback is focused.
    property bool stopOnEmptySource: false

    // The box stills are decoded to fit, in pixels; by default the full image,
    // which a zoomed view needs. A 4K still takes about 33 MB decoded.
    property size decodeSize: Qt.size(-1, -1)

    // The already-decoded still on screen. Writable so a caller can commit a
    // capture eagerly (Lightbox.openAt) or drop it on close.
    property url committedUrl: ""
    // The box `committedUrl` was decoded for.
    property size _committedSize: Qt.size(-1, -1)

    // True once the current clip source has advanced past its first frame.
    property bool _videoStarted: false

    readonly property alias player: clipPlayer
    // The video surface's sink holds the live frame — callers hand this to
    // AppController.saveVideoFrame to grab a still of the clip on screen.
    readonly property alias videoSink: videoSurface.videoSink
    readonly property real sourceWidth: still.implicitWidth
    readonly property real sourceHeight: still.implicitHeight

    // A freshly decoded still was just promoted.
    signal committed(url source)
    // targetUrl went empty and the stage has nothing left to paint.
    signal cleared()
    // Playback lifecycle — callers drive their own PlayerControls from these.
    signal playbackStarted()
    signal playbackEnded()

    // Paints `url` as decoded for `size` at once: from the image cache when
    // some view already shows it like that, otherwise decoded here and now.
    function commitNow(url, size) {
        // Emptied in between, so the outgoing still is not decoded once more
        // just to change its size.
        if (root._committedSize != size)
            root.committedUrl = ""
        root._committedSize = size
        root.committedUrl = url
    }
    // Promotes what the loader holds, if it is done.
    function commitLoaded() {
        if (loader.status !== Image.Ready || loader.source.toString() === "")
            return
        root.commitNow(loader.source, root.decodeSize)
        root.committed(loader.source)
    }

    Image {
        id: still
        // Fitted by its own size: with PreserveAspectFit, sourceSize would be
        // the least to decode rather than the most, and small stills would be
        // enlarged to it. The loader must decode alike to share the cache.
        readonly property real fit: implicitWidth > 0 && implicitHeight > 0
            ? Math.min(root.width / implicitWidth, root.height / implicitHeight) : 0
        anchors.centerIn: parent
        width: implicitWidth * fit
        height: implicitHeight * fit
        // Stays up under a starting clip until the player has produced its
        // first frame; hiding it earlier flashed an empty stage on play.
        visible: root.stillVisible || (root.videoVisible && !root._videoStarted)
        source: root.committedUrl
        sourceSize: root._committedSize
        cache: true
    }

    Image {
        id: loader
        anchors.fill: parent
        visible: false
        source: root.targetUrl
        sourceSize: root.decodeSize
        asynchronous: true
        cache: true
        // An empty targetUrl means there is genuinely nothing to paint, so the
        // committed still goes with it. Callers keep the stage populated across
        // a capture step by pointing targetUrl at something decodable (a clip
        // points at its thumbnail) — never by leaving it empty.
        onSourceChanged: {
            if (source.toString() === "") {
                root.committedUrl = ""
                root.cleared()
            }
        }
        onStatusChanged: root.commitLoaded()
        // An image that is in the cache at the new size never leaves Ready.
        onSourceSizeChanged: Qt.callLater(root.commitLoaded)
    }

    // QML Image can't decode video — clips play through the player rather than
    // failing to decode the raw .mp4 as a still frame.
    MediaPlayer {
        id: clipPlayer
        source: root.videoSource
        audioOutput: AudioOutput {}
        videoOutput: videoSurface
        onPositionChanged: {
            if (position > 0)
                root._videoStarted = true
        }
        onSourceChanged: {
            root._videoStarted = false
            if (source.toString() !== "") {
                play()
                root.playbackStarted()
            } else if (root.stopOnEmptySource) {
                stop()
            }
        }
        onMediaStatusChanged: {
            if (mediaStatus === MediaPlayer.EndOfMedia) {
                pause()
                if (duration > 0)
                    position = duration
                root.playbackEnded()
            }
        }
    }

    VideoOutput {
        id: videoSurface
        anchors.fill: parent
        visible: root.videoVisible
        fillMode: VideoOutput.PreserveAspectFit
    }
}
