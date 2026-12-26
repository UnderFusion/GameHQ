#pragma once
#include "updates/ReleaseInfo.h"

#include <atomic>
#include <functional>
#include <memory>
#include <QByteArray>
#include <QString>

class QObject;

namespace UpdateInstaller
{
// Writes the update transaction, including the signed-manifest evidence the
// helper re-checks before it touches the archive.
bool prepareTransaction(const QString &packageRoot, const QString &dataDir,
                        const VerifiedUpdate &verified, QString &transactionPathOut,
                        QString &errorOut, const std::atomic_bool* cancelled = nullptr);
// Starts the helper and waits up to 15 seconds for it to report ready. Never
// call it on the GUI thread; use launchPreparedAsync().
bool launchPrepared(const QString &packageRoot, const QString &transactionPath,
                    QString &errorOut, const std::atomic_bool *cancelled = nullptr);
// Runs launchPrepared() on the update worker and reports on the receiver's
// thread. Takes over the maintenance marker the caller began: a launch that does
// not commit clears it, even when the attempt was cancelled or the receiver is
// gone. After ok the helper waits for this process to exit.
void launchPreparedAsync(QObject *receiver, std::shared_ptr<std::atomic_bool> cancelled,
                         const QString &packageRoot, const QString &transactionPath,
                         std::function<void(bool ok, const QString &error)> done);
}
