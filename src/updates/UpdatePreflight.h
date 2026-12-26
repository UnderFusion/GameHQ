#pragma once
#include <QString>

namespace UpdatePreflight
{
// Clears what the last completed (healthy or rolled back) update left in
// .update, including its old download, so a new one can follow in the same
// session. An update that still needs recovery is left alone and refused by
// check(). Call only before a new download starts.
void retireCompletedUpdate(const QString &packageRoot);
// Walks the installed files and writes a probe file: run it on a worker.
bool check(const QString &packageRoot, qint64 downloadBytes, QString &errorOut);
}
