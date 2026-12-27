#pragma once
#include <QString>

namespace UpdatePreflight
{
// Clears what the last completed (healthy or rolled back) update left in
// .update, including its old download, so a new one can follow in the same
// session. An update that still needs recovery is left alone and refused by
// check(). Run on UpdateFileWork's single worker before a new download.
void retireCompletedUpdate(const QString &packageRoot);
// Called only after a subsequent healthy start. Shares preflight's worker
// and rechecks the phase there, even when the startup timer has already fired.
void queueCompletedCleanup(const QString &packageRoot);
// Walks the installed files and writes a probe file: run it on a worker.
bool check(const QString &packageRoot, qint64 downloadBytes, QString &errorOut);
}
