#pragma once
#include <QString>
#include <QStringList>

#include <cstddef>
#include <windows.h>

// Local crash dumps. install() registers an unhandled-exception filter, a
// handler for heap corruption (which Windows does not pass to that filter) and
// a std::terminate handler. They write two files into the logs folder:
//   gamehq-crash-YYYYMMDD-HHMMSS-<pid>.txt  what crashed, on which thread, and
//                                           that thread's call stack
//   gamehq-crash-YYYYMMDD-HHMMSS-<pid>.dmp  a small minidump
// The text comes first and needs no lock the crash may have left taken, so it
// exists even when the minidump cannot be made. Neither leaves the machine; the
// user attaches them to a bug report by hand if they choose to.
//
// Dumps are size-capped (stacks, thread info and the memory they reference,
// never full process memory) and retention-capped: the files of at most
// kRetainedDumps crashes are kept, oldest deleted first.
namespace CrashDump
{
    inline constexpr int kRetainedDumps = 5;

    // Call once the logs directory is known and owned by this process. Prunes
    // old dumps, loads dbghelp.dll from System32 and installs the handlers.
    // Everything the crash path needs is prepared here, so the filter itself
    // does no Qt or heap work. Installing again is a no-op. `version` goes into
    // the text file: call stacks only mean something for a known build.
    void install(const QString& logsDir, const QString& version = {});

    // Writes "gamehq-crash-YYYYMMDD-HHMMSS-<pid>" + extension into out without
    // any allocation (crash-path safe). False if capacity is too small.
    bool formatFileName(wchar_t* out, std::size_t capacity, const SYSTEMTIME& time,
                        DWORD processId, const wchar_t* extension = L".dmp");

    // True only for minidump names formatFileName() produces.
    bool isDumpFileName(const QString& name);

    // The crash files (of the names given) to delete so that those of at most
    // `keep` crashes remain, newest kept; returned newest first, so keep == 0
    // lists every crash file in age order. All other names are ignored.
    QStringList namesToPrune(const QStringList& names, int keep);
}
