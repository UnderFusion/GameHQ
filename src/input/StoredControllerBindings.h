#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

class CaptureDatabase;

namespace ModernInput {

// One bound controller row as stored, whichever pad or game it is meant for.
struct StoredControllerBinding
{
    QString actionId;
    int slot = 1;
    QStringList controls;   // one control, or both controls of an ordered chord
};

// The one scan of stored controller assignments: every legacy override and
// every mapping preset, whether or not it serves a controller right now.
QVector<StoredControllerBinding> storedControllerBindings(const CaptureDatabase* database);

} // namespace ModernInput
