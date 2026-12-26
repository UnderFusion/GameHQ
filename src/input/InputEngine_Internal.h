#pragma once
// Helpers shared by the InputEngine_*.cpp translation units only. Not part of
// the engine's interface; include it from InputEngine implementation files.
#include <QKeySequence>
#include <QString>
#include <QtGlobal>

class Gamepad;

namespace InputEngineInternal {

// cpo-o06e: engine-internal device identities for the held-control tracker. The
// values are never printed - the receipts name canonical control ids only - they
// exist so a legacy backend and a GameInput logical controller can be told apart
// when the device that owns a held control goes away.
// One backend can serve several controllers (XInput slots, Sony pads), so held
// controls are keyed by the controller's fingerprint too; without one the key
// names the backend itself.
inline QString legacyDeviceKey(const Gamepad* pad, const QString& fingerprint = {})
{
    return QStringLiteral("pad:0x%1:%2")
        .arg(QString::number(reinterpret_cast<quintptr>(pad), 16), fingerprint);
}

inline QString gameInputDeviceKey(const QString& logicalId)
{
    return QStringLiteral("gameinput:") + logicalId;
}

inline QString keyboardTrigger(int key, int modifiers)
{
    if (key == Qt::Key_Enter)
        return QStringLiteral("Enter");
    return QKeySequence(key | modifiers).toString(QKeySequence::PortableText);
}

// Throttle for routing snapshots pushed from the press path: a mirrored
// remapper can deliver duplicate events at device rate, and the export needs
// the current state, not one write per dropped event.
constexpr qint64 kRoutingPushThrottleMs = 1000;

}  // namespace InputEngineInternal
