#pragma once
#include <QString>
#include <QtGlobal>

#include <functional>
#include <memory>
#include <vector>

// Read-only access to any HID game controller: buttons, hat and the main stick,
// decoded with the controller's own report descriptor.
//
// It replaces the Windows multimedia joystick API (joyGetPosEx), which runs
// DirectInput and the controller vendors' force-feedback drivers inside GameHQ.
// That code corrupted the process heap after an unplug (six recorded crashes,
// the last one with every call on one thread and a quiet period after each
// unplug), leaked about 21 handles per scan and took ~160 ms to look at empty
// slots. Everything Windows lists as a joystick is a HID game controller, so
// reading HID directly loses nothing.
//
// Never writes: GENERIC_READ, shared with the game and other tools, no output or
// feature reports. Not thread-safe; use one instance from one thread.
class HidJoystick
{
public:
    struct Candidate {
        QString path;
        quint32 vendorId = 0;
        quint32 productId = 0;
        bool gamepad = false;   // otherwise a joystick, wheel or multi-axis device
        bool xinput = false;    // the HID view of a pad the XInput backend reads
    };
    // The game controllers present now, most useful first. Opens every HID
    // interface without read access, so call it off the GUI thread.
    static std::vector<Candidate> candidates();
    // Gamepads before joysticks and wheels, controllers no other backend can
    // read before the XInput ones. Keeps Windows' order otherwise.
    static void sortCandidates(std::vector<Candidate>& list);

    static constexpr int kHatCentered = -1;
    static constexpr int kAxisMax = 65535;
    struct State {
        quint32 buttons = 0;          // bit N is HID button N + 1
        int hat = kHatCentered;       // hundredths of a degree, clockwise from up
        int x = kAxisMax / 2;         // 0..kAxisMax, left to right
        int y = kAxisMax / 2;         // 0..kAxisMax, top to bottom
    };

    // Null when the collection cannot be read (gone, cloaked, opened
    // exclusively by another tool).
    static std::unique_ptr<HidJoystick> open(const QString& path);
    ~HidJoystick();
    HidJoystick(const HidJoystick&) = delete;
    HidJoystick& operator=(const HidJoystick&) = delete;

    // Reports every state received since the last call, oldest first, without
    // waiting. False once the controller is gone.
    bool poll(const std::function<void(const State&)>& received);

    // Descriptor arithmetic, exposed for tests. `raw` is the unsigned bit field;
    // `bits`, `min` and `max` come from the descriptor.
    static int axisPosition(quint32 raw, int bits, qint32 min, qint32 max);
    static int hatAngle(quint32 raw, int bits, qint32 min, qint32 max);

private:
    struct Impl;
    explicit HidJoystick(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> d;
};
