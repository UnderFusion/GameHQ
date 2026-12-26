#include "input/XInputDevice.h"

#include <QSignalSpy>
#include <QTimer>
#include <QtTest>

class TestXInputDevice final : public XInputDevice
{
public:
    using XInputDevice::setSlotState;
};

class XInputIdentityTest : public QObject
{
    Q_OBJECT

private slots:
    void everyEdgeCarriesItsActualSlotIdentity()
    {
        TestXInputDevice pad;
        QSignalSpy pressed(&pad, &Gamepad::controlPressed);
        QSignalSpy released(&pad, &Gamepad::controlReleased);

        pad.setSlotState(0, 0, true);
        pad.setSlotState(1, 0, true);
        pad.setSlotState(1, 1u << Gamepad::Cross, true);
        pad.setSlotState(1, 0, true);

        QCOMPARE(pressed.size(), 1);
        QCOMPARE(released.size(), 1);
        QCOMPARE(pressed.at(0).at(0).toString(), ControlId::FaceSouth);
        QCOMPARE(pressed.at(0).at(3).toString(), QStringLiteral("xinput.slot1"));
        QCOMPARE(released.at(0).at(3).toString(), QStringLiteral("xinput.slot1"));
        QVERIFY(pressed.at(0).at(3).toString() != QStringLiteral("xinput.slot0"));
    }

    void endpointIdentityDoesNotCollapseTwoSlots()
    {
        TestXInputDevice pad;
        pad.setKnownDeviceIdentity(0, QStringLiteral("hid.endpoint.pad-a"),
                                   QStringLiteral("045e:0b12"));
        pad.setKnownDeviceIdentity(1, QStringLiteral("hid.endpoint.pad-b"),
                                   QStringLiteral("045e:0b12"));
        QSignalSpy pressed(&pad, &Gamepad::controlPressed);

        pad.setSlotState(0, 0, true);
        pad.setSlotState(1, 0, true);
        pad.setSlotState(0, 1u << Gamepad::Cross, true);
        pad.setSlotState(1, 1u << Gamepad::Circle, true);

        QCOMPARE(pressed.size(), 2);
        QCOMPARE(pressed.at(0).at(3).toString(), QStringLiteral("xinput.slot0"));
        QCOMPARE(pressed.at(1).at(3).toString(), QStringLiteral("xinput.slot1"));
        QCOMPARE(pad.profileForSlot(0).endpointId, QStringLiteral("hid.endpoint.pad-a"));
        QCOMPARE(pad.profileForSlot(1).endpointId, QStringLiteral("hid.endpoint.pad-b"));
    }

    void anUnplugIsAnnouncedBeforeItsReleases()
    {
        TestXInputDevice pad;
        pad.setSlotState(0, 1u << Gamepad::PS, true);
        QStringList order;
        connect(&pad, &Gamepad::inputInterrupted, &pad,
                [&](const QString& id) { order << QStringLiteral("lost ") + id; });
        connect(&pad, &Gamepad::controlReleased, &pad,
                [&](const QString& control) { order << control; });
        connect(&pad, &Gamepad::connected, &pad, [&] { order << QStringLiteral("disconnected"); });
        pad.setSlotState(0, 0, false);
        QCOMPARE(order, (QStringList{QStringLiteral("lost xinput.slot0"), ControlId::Guide,
                                     QStringLiteral("disconnected")}));
    }

    void emptySlotScansSlowDownUntilAPadMayArrive()
    {
        QTimer timer;
        RescanCadence cadence(&timer, 2000);
        const auto quietDown = [&] {
            for (int i = 0; i < RescanCadence::kQuickScans; ++i) {
                QCOMPARE(timer.interval(), 2000);
                cadence.scanned();
            }
            QCOMPARE(timer.interval(), RescanCadence::kIdleIntervalMs);
            cadence.scanned();
            QCOMPARE(timer.interval(), RescanCadence::kIdleIntervalMs);
        };
        quietDown();
        cadence.expectArrival();
        quietDown();

        // The backend itself: slow after unanswered ticks, quick again on a
        // topology hint and after a disconnect.
        TestXInputDevice pad;
        QTimer* rescan = nullptr;
        for (QTimer* t : pad.findChildren<QTimer*>()) {
            if (t->interval() >= 1000)
                rescan = t;
        }
        QVERIFY(rescan);
        const int quick = rescan->interval();
        const auto idle = [&] {
            for (int i = 0; i < RescanCadence::kQuickScans; ++i)
                QVERIFY(QMetaObject::invokeMethod(rescan, "timeout"));
            QCOMPARE(rescan->interval(), RescanCadence::kIdleIntervalMs);
        };
        idle();
        pad.rescan();
        QCOMPARE(rescan->interval(), quick);
        idle();
        pad.setSlotState(0, 0, true);
        pad.setSlotState(0, 0, false);
        QCOMPARE(rescan->interval(), quick);
    }
};

QTEST_MAIN(XInputIdentityTest)
#include "tst_xinputidentity.moc"
