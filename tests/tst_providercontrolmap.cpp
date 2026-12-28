#include "input/SonyHidReaderPolicy.h"
// cpo-c01 / cpo-c02: one physical controller, three APIs, one canonical
// control per button.
//
// The reported defect: a wired DualSense stays detected, but pressing *some*
// buttons made the configured action stop matching. The cause was that each
// legacy backend normalized the same physical button to a different canonical
// control -- the Sony HID and XInput views published gamepad.trigger_left for
// L2 while the WinMM view published the unnamed gamepad.button.0, and
// gamepad.button.0 simultaneously meant "left stick click" over XInput. A
// binding therefore resolved or failed depending on which API happened to
// deliver that particular edge.
//
// This fixture drives the three pure normalizers directly, so it fails on a
// mapping-table regression without needing a physical pad.

#include "input/DualSenseDevice.h"
#include "input/Gamepad.h"
#include "input/HidJoystick.h"
#include "input/WinMMDevice.h"
#include "input/XInputDevice.h"

#include <windows.h>
#include <xinput.h>

#include <QSet>
#include <QtTest>

namespace {

// Canonical controls a raw backend button mask resolves to.
QSet<QString> canonicalControls(quint32 mask)
{
    QSet<QString> controls;
    for (int b = 0; b < Gamepad::MaxButtons; ++b) {
        if (!(mask & (1u << b)))
            continue;
        const QString id = Gamepad::controlIdFor(b);
        if (!id.isEmpty())
            controls.insert(id);
    }
    return controls;
}

QSet<QString> fromWinMMSony(quint32 rawButtons)
{
    return canonicalControls(WinMMDevice::mapDigitalButtons(rawButtons, true));
}

QSet<QString> fromWinMMXbox(quint32 rawButtons)
{
    return canonicalControls(WinMMDevice::mapDigitalButtons(rawButtons, false));
}

QSet<QString> fromXInput(quint16 buttons, quint8 lt = 0, quint8 rt = 0)
{
    return canonicalControls(XInputDevice::mapDigitalButtons(buttons, lt, rt));
}

// Minimal USB DualSense input report: report id 0x01, button block at base 8.
QSet<QString> fromSonyHid(quint8 b0, quint8 b1, quint8 b2)
{
    unsigned char report[16] = {};
    report[0] = 0x01;
    report[8] = static_cast<unsigned char>(b0 | 0x08);  // hat 8 == neutral
    report[9] = b1;
    report[10] = b2;
    return canonicalControls(DualSenseDevice::decodeButtons(report, 8));
}

} // namespace

class TestProviderControlMap : public QObject
{
    Q_OBJECT

private slots:
    void sonyHidBuildDefaultAndOverrides()
    {
        using SonyHidReaderPolicy::resolve;
        QVERIFY(!resolve(QByteArray{}, false).enabled);
        QVERIFY(resolve(QByteArray{}, true).enabled);
        QVERIFY(!resolve("0", true).enabled);
        QVERIFY(resolve("1", false).enabled);
        QVERIFY(!resolve("invalid", false).enabled);
        QVERIFY(resolve("invalid", true).enabled);
        QCOMPARE(QByteArray(resolve("0", true).reason), QByteArray("environment override"));
        QCOMPARE(QByteArray(resolve(QByteArray{}, true).reason), QByteArray("beta build default"));
        QVERIFY(!resolve(QByteArray{}).enabled); // Ordinary fixture compile default stays OFF.
    }

    // The regression the reporter hit: L2/R2 over WinMM used to be
    // gamepad.button.0/1 while every other backend called them
    // gamepad.trigger_left/right.
    void triggersAgreeAcrossProviders()
    {
        const QSet<QString> expected{QStringLiteral("gamepad.trigger_left")};

        QCOMPARE(fromWinMMSony(0x0040), expected);                     // DI button 6
        QCOMPARE(fromXInput(0, XINPUT_GAMEPAD_TRIGGER_THRESHOLD + 1), expected);
        QCOMPARE(fromSonyHid(0x00, 0x04, 0x00), expected);             // b1 bit 2

        const QSet<QString> right{QStringLiteral("gamepad.trigger_right")};
        QCOMPARE(fromWinMMSony(0x0080), right);                        // DI button 7
        QCOMPARE(fromXInput(0, 0, XINPUT_GAMEPAD_TRIGGER_THRESHOLD + 1), right);
        QCOMPARE(fromSonyHid(0x00, 0x08, 0x00), right);                // b1 bit 3
    }

    // The collision that made gamepad.button.0 ambiguous: it meant L2 over
    // WinMM and left stick click over XInput, for the very same pad.
    void thumbClicksAgreeAndAreNamed()
    {
        const QSet<QString> left{QStringLiteral("gamepad.thumb_left")};
        QCOMPARE(fromWinMMSony(0x0400), left);                         // DI button 10
        QCOMPARE(fromWinMMXbox(0x0100), left);                         // DI button 8
        QCOMPARE(fromXInput(XINPUT_GAMEPAD_LEFT_THUMB), left);

        const QSet<QString> right{QStringLiteral("gamepad.thumb_right")};
        QCOMPARE(fromWinMMSony(0x0800), right);                        // DI button 11
        QCOMPARE(fromWinMMXbox(0x0200), right);                        // DI button 9
        QCOMPARE(fromXInput(XINPUT_GAMEPAD_RIGHT_THUMB), right);
    }

    // Face buttons and shoulders always agreed; assert it so a future layout
    // edit cannot silently break the part that already worked.
    void faceAndShoulderButtonsAgreeAcrossProviders()
    {
        const QSet<QString> south{QStringLiteral("gamepad.face_south")};
        QCOMPARE(fromWinMMSony(0x0002), south);                        // Cross
        QCOMPARE(fromWinMMXbox(0x0001), south);                        // A
        QCOMPARE(fromXInput(XINPUT_GAMEPAD_A), south);
        QCOMPARE(fromSonyHid(0x20, 0x00, 0x00), south);

        const QSet<QString> west{QStringLiteral("gamepad.face_west")};
        QCOMPARE(fromWinMMSony(0x0001), west);                         // Square
        QCOMPARE(fromWinMMXbox(0x0004), west);                         // X
        QCOMPARE(fromXInput(XINPUT_GAMEPAD_X), west);
        QCOMPARE(fromSonyHid(0x10, 0x00, 0x00), west);

        const QSet<QString> shoulder{QStringLiteral("gamepad.shoulder_left")};
        QCOMPARE(fromWinMMSony(0x0010), shoulder);
        QCOMPARE(fromWinMMXbox(0x0010), shoulder);
        QCOMPARE(fromXInput(XINPUT_GAMEPAD_LEFT_SHOULDER), shoulder);
        QCOMPARE(fromSonyHid(0x00, 0x01, 0x00), shoulder);
    }

    // Share/Create and Guide are capability-routed, but their canonical
    // identity must still be provider-independent on a Sony pad.
    void systemButtonsKeepOneCanonicalIdentity()
    {
        const QSet<QString> capture{QStringLiteral("gamepad.capture")};
        QCOMPARE(fromWinMMSony(0x0100), capture);                      // DI button 8
        QCOMPARE(fromSonyHid(0x00, 0x10, 0x00), capture);

        const QSet<QString> guide{QStringLiteral("gamepad.guide")};
        QCOMPARE(fromWinMMSony(0x1000), guide);                        // DI button 12
        QCOMPARE(fromSonyHid(0x00, 0x00, 0x01), guide);
    }

    // No canonical control may be reachable through a generic index any more:
    // a generic code is index-scoped, so sharing one across providers is what
    // made a single binding mean two different physical buttons.
    void noNamedPositionIsPublishedAsAGenericButton()
    {
        const quint32 masks[] = {
            WinMMDevice::mapDigitalButtons(0x3FFF, true),
            WinMMDevice::mapDigitalButtons(0x03FF, false),
            XInputDevice::mapDigitalButtons(0xFFFF, 255, 255),
        };
        for (quint32 mask : masks) {
            for (int b = Gamepad::GenericButtonBase; b < Gamepad::MaxButtons; ++b) {
                if (!(mask & (1u << b)))
                    continue;
                // Only the DualSense touchpad click survives as generic: no
                // other backend exposes it, so it cannot collide.
                QCOMPARE(b, Gamepad::GenericButtonBase + 4);
            }
        }
    }

    // The touchpad click keeps its historic generic index so an existing
    // binding to it is not silently orphaned by this correction.
    void touchpadClickKeepsItsHistoricGenericIndex()
    {
        const QSet<QString> touchpad = fromWinMMSony(0x2000);
        QCOMPARE(touchpad.size(), 1);
        QVERIFY(touchpad.contains(QStringLiteral("gamepad.button.4")));
    }
    // aud3-f8: the WinMM worker only resends a state when it CHANGES, so the
    // bounded hand-off queue must never drop the newest reading. Before the
    // fix a full queue silently discarded it, a release landing in a GUI
    // stall was never delivered and the control stayed held.
    void winmmFullQueueStillDeliversTheLatestRelease()
    {
        using Sample = WinMMDevice::Sample;
        constexpr size_t kCap = 4;
        std::vector<Sample> queue;
        const quint32 cross = 1u << Gamepad::Cross;
        WinMMDevice::enqueueSample(queue, {false, 0}, kCap);       // baseline
        for (int i = 0; i < 3; ++i)                                          // fill
            WinMMDevice::enqueueSample(queue, {false, (i % 2) ? 0u : cross}, kCap);
        WinMMDevice::enqueueSample(queue, {false, cross}, kCap);   // press, full
        WinMMDevice::enqueueSample(queue, {false, 0}, kCap);       // release, full
        QCOMPARE(queue.size(), kCap);   // still bounded
        QCOMPARE(queue.back().state, 0u);   // the GUI ends on "released"
        QCOMPARE(queue.front().state, 0u);  // the baseline is never touched

        // An unplug always gets through, and nothing overwrites it.
        WinMMDevice::enqueueSample(queue, {true, 0}, kCap);
        QCOMPARE(queue.size(), kCap + 1);
        QVERIFY(queue.back().unplugged);
        WinMMDevice::enqueueSample(queue, {false, cross}, kCap);
        QVERIFY(queue.at(kCap).unplugged);
    }
    // aud3-p4: stopSampler() no longer waits for the worker, so a reading (or
    // an unplug) the worker queues for a stopped sampler must not be applied
    // to the next connection; only the live generation's samples are.
    void winmmStaleGenerationSamplesAreDropped()
    {
        using Sample = WinMMDevice::Sample;
        constexpr size_t kCap = 4;
        const quint32 cross = 1u << Gamepad::Cross;
        std::vector<Sample> queue;
        WinMMDevice::enqueueSample(queue, {false, cross, 1}, kCap);   // old slot
        WinMMDevice::enqueueSample(queue, {true, 0, 1}, kCap);     // old unplug
        WinMMDevice::enqueueSample(queue, {false, 0, 3}, kCap);       // new baseline
        WinMMDevice::enqueueSample(queue, {false, cross, 3}, kCap);   // new press
        const std::vector<Sample> live = WinMMDevice::samplesOfGeneration(queue, 3);
        QCOMPARE(live.size(), size_t(2));
        QCOMPARE(live.at(0).state, 0u);
        QCOMPARE(live.at(1).state, cross);
        QVERIFY(!live.at(1).unplugged);
        // A stop generation (no sampler) applies nothing.
        QVERIFY(WinMMDevice::samplesOfGeneration(queue, 2).empty());
        // Coalescing a full queue keeps the newer reading's generation.
        std::vector<Sample> full(kCap, Sample{false, 0, 1});
        WinMMDevice::enqueueSample(full, {false, cross, 3}, kCap);
        QCOMPARE(full.size(), kCap);
        QCOMPARE(WinMMDevice::samplesOfGeneration(full, 3).size(), size_t(1));
    }
    // The fallback reader decodes HID reports itself; these are the descriptor
    // shapes real pads use.
    void hidAxesCoverTheirWholeRange()
    {
        using J = HidJoystick;
        // DualShock 4: 8 bits, 0..255.
        QCOMPARE(J::axisPosition(0, 8, 0, 255), 0);
        QCOMPARE(J::axisPosition(255, 8, 0, 255), J::kAxisMax);
        QVERIFY(qAbs(J::axisPosition(128, 8, 0, 255) - J::kAxisMax / 2) < 200);
        // Xbox pads: a 16-bit unsigned maximum arrives as -1.
        QCOMPARE(J::axisPosition(0xFFFF, 16, 0, -1), J::kAxisMax);
        QCOMPARE(J::axisPosition(0x8000, 16, 0, -1), 0x8000);
        // Signed fields, sign-extended from their own width.
        QCOMPARE(J::axisPosition(0x8000, 16, -32768, 32767), 0);
        QCOMPARE(J::axisPosition(0x7FFF, 16, -32768, 32767), J::kAxisMax);
        QCOMPARE(J::axisPosition(0x81, 8, -127, 127), 0);
        QCOMPARE(J::axisPosition(0, 8, -127, 127), J::kAxisMax / 2);
        // A reading outside the promised range is held at its end.
        QCOMPARE(J::axisPosition(1023, 16, 0, 255), J::kAxisMax);
        // A broken descriptor must not divide by zero.
        QCOMPARE(J::axisPosition(1, 1, 5, 5), J::kAxisMax);
        QCOMPARE(J::axisPosition(0, 0, 0, 0), 0);
        QCOMPARE(J::axisPosition(0xFFFFFFFF, 32, 0, 0), J::kAxisMax);
    }

    void hidHatsReportDirectionsAndRest()
    {
        using J = HidJoystick;
        QCOMPARE(J::hatAngle(0, 4, 0, 7), 0);          // Sony: 0..7, rest is 8
        QCOMPARE(J::hatAngle(2, 4, 0, 7), 9000);
        QCOMPARE(J::hatAngle(7, 4, 0, 7), 31500);
        QCOMPARE(J::hatAngle(8, 4, 0, 7), J::kHatCentered);
        QCOMPARE(J::hatAngle(15, 4, 0, 7), J::kHatCentered);
        QCOMPARE(J::hatAngle(1, 4, 1, 8), 0);          // Xbox: 1..8, rest is 0
        QCOMPARE(J::hatAngle(5, 4, 1, 8), 18000);
        QCOMPARE(J::hatAngle(0, 4, 1, 8), J::kHatCentered);
        QCOMPARE(J::hatAngle(3, 4, 0, 3), 27000);      // four-way
    }

    // An idle wheel or the second view of an Xbox pad must not take the place
    // of the generic pad this backend exists for.
    void hidCandidatesPreferThePadNobodyElseReads()
    {
        using C = HidJoystick::Candidate;
        std::vector<C> list{
            C{QStringLiteral("xbox"), 0x045e, 0x028e, true, true},
            C{QStringLiteral("wheel"), 0x046d, 0xc268, false, false},
            C{QStringLiteral("pad1"), 0x2dc8, 0x6001, true, false},
            C{QStringLiteral("pad2"), 0x2dc8, 0x6001, true, false},
        };
        HidJoystick::sortCandidates(list);
        QStringList order;
        for (const C& candidate : list)
            order << candidate.path;
        QCOMPARE(order, (QStringList{"pad1", "pad2", "wheel", "xbox"}));
    }
};

QTEST_APPLESS_MAIN(TestProviderControlMap)
#include "tst_providercontrolmap.moc"
