// Child process for tst_crashdump: installs CrashDump into argv[1], then dies
// the way argv[2] says. Windows' crash dialog is suppressed so the test never
// shows UI.
//   av         access violation
//   terminate  an uncaught C++ exception
//   heap       a damaged heap block is freed
//   heaplock   access violation while the process heap is locked, so nothing in
//              this process can allocate any more
#include "core/ThreadName.h"
#include "diagnostics/CrashDump.h"

#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <windows.h>

int main(int argc, char** argv)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (argc < 3)
        return 2;
    CrashDump::install(QString::fromLocal8Bit(argv[1]), QStringLiteral("1.2.3"));
    SetThreadDescription(GetCurrentThread(), L"crashing thread");
    volatile int* nowhere = nullptr;
    if (std::strcmp(argv[2], "av") == 0) {
        *nowhere = 42;
    } else if (std::strcmp(argv[2], "heaplock") == 0) {
        Sleep(500);   // let the writer thread start, as it long has in GameHQ
        HeapLock(GetProcessHeap());
        *nowhere = 42;
    } else if (std::strcmp(argv[2], "heap") == 0) {
        auto* const block = static_cast<unsigned char*>(HeapAlloc(GetProcessHeap(), 0, 4000));
        volatile unsigned char* const header = block - 16;
        for (int i = 0; i < 16; ++i)
            header[i] = 0xA5;
        HeapFree(GetProcessHeap(), 0, block);
    } else if (std::strcmp(argv[2], "terminate") == 0) {
        throw std::runtime_error("crashdump fixture");
    }
    return 3;
}
