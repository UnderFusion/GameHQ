#pragma once

struct IMFSample;

// What both video backends of a recording need to know about its picture.
struct SegmentVideoFormat {
    unsigned  srcW = 0, srcH = 0;            // even input dims
    unsigned  w = 0, h = 0;                  // even encode dims
    int       fps = 30;
    unsigned  bitrate = 12000000;
    long long frameInterval = 333333;        // 1e7 / fps, 100-ns ticks

    bool scaled() const { return w != srcW || h != srcH; }
};

// The open segment as a video backend sees it. SegmentRecorder implements it.
class SegmentVideoSink
{
public:
    // A segment is open and none of its writes has failed.
    virtual bool takesVideo() const = 0;
    // Start of the open segment on the recording's timeline.
    virtual long long segmentStart() const = 0;
    // Store one sample whose time and duration are set. The caller keeps its
    // reference; what names the write in the log if it fails.
    virtual void writeVideo(const char* what, IMFSample* sample) = 0;

protected:
    ~SegmentVideoSink() = default;
};
