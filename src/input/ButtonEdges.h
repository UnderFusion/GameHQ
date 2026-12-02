#pragma once

// The one edge walk every legacy bitmask backend (XInput, Sony HID, WinMM)
// uses to turn "previous mask -> current mask" into canonical control events.
// Edges go out in ascending button-index order, a press for each bit that
// became set and a release for each bit that cleared; unchanged bits emit
// nothing. Header-only: the caller supplies how an edge is published (which
// device profile it carries), so each backend keeps its own publication path.

#include "input/ControlId.h"
#include "input/Gamepad.h"

#include <QString>
#include <QtGlobal>

namespace ButtonEdges
{
// What the logical Gamepad::Share bit stands for on this pad. Sony pads have
// a real Share/Create button (gamepad.capture); Xbox-style pads deliver their
// Back/View button through the same bit, which is gamepad.view_back.
enum class ShareBit
{
    Capture,
    ViewBack
};

inline QString controlIdFor(int button, ShareBit share)
{
    return button == Gamepad::Share && share == ShareBit::ViewBack
        ? ControlId::ViewBack : Gamepad::controlIdFor(button);
}

// Calls publish(controlId, pressed) once per changed bit, lowest index first.
template <typename Publish>
void forEach(quint32 previous, quint32 current, ShareBit share, Publish &&publish)
{
    const quint32 changed = current ^ previous;
    for (int b = 0; changed && b < Gamepad::MaxButtons; ++b) {
        const quint32 mask = 1u << b;
        if (!(changed & mask))
            continue;
        publish(controlIdFor(b, share), (current & mask) != 0);
    }
}
} // namespace ButtonEdges
