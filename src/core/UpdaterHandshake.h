#pragma once

#include <memory>
#include <string>
#include <windows.h>

namespace handshake
{
enum class Decision { Committed, HelperExited, TimedOut, Failed };

// Each launch has fresh events. The helper can only open them and signal READY.
// Only the caller can publish the decision that authorises this helper to apply.
class Attempt
{
public:
    bool createForCaller(const std::wstring &id);
    bool openForHelper(const std::wstring &id);
    Decision waitAndDecide(HANDLE helperProcess, DWORD timeoutMs);
    bool signalReadyAndAwaitCommit(HANDLE callerProcess);

private:
    struct HandleCloser {
        void operator()(HANDLE handle) const { CloseHandle(handle); }
    };
    using Handle = std::unique_ptr<void, HandleCloser>;
    Handle m_ready;
    Handle m_commit;
    Handle m_cancel;
};
} // namespace handshake
