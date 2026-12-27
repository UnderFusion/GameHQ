#pragma once

#include <QRect>

namespace WindowCaptureGeometry
{
// Both rectangles are in physical screen pixels. The capture texture starts
// at the visible frame's origin, which can be outside the monitor.
//
// A window that draws its own title bar can report a client rectangle larger
// than its visible frame: maximized, Paint.NET's client area also covers the
// invisible resize borders past the monitor edge. WGC only delivers the
// visible frame, so the crop is the part of the client inside it. Every pixel
// returned is still client area; a client that only partly overlaps the frame
// in some other way is rejected as inconsistent geometry (#37).
inline QRect clientCrop(const QRect& frame, const QRect& client, const QSize& content)
{
    if (frame.size() != content || client.width() < 2 || client.height() < 2)
        return {};
    if (frame.contains(client))
        return client.translated(-frame.topLeft());
    if (client.contains(frame))
        return QRect(QPoint(0, 0), frame.size());
    return {};
}
}
