#include "core/UpdaterHandshake.h"

#include <algorithm>

namespace handshake
{
namespace
{
bool validId(const std::wstring &id)
{
    return id.size() == 32 && id.find_first_not_of(L"0123456789abcdef") == std::wstring::npos;
}

HANDLE createFreshEvent(const std::wstring &name)
{
    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, name.c_str());
    if (event && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(event);
        return nullptr;
    }
    return event;
}
} // namespace

bool Attempt::createForCaller(const std::wstring &id)
{
    if (!validId(id))
        return false;
    const auto prefix = L"Local\\GameHQUpdater-" + id;
    m_ready.reset(createFreshEvent(prefix + L"-ready"));
    m_commit.reset(createFreshEvent(prefix + L"-commit"));
    m_cancel.reset(createFreshEvent(prefix + L"-cancel"));
    return m_ready && m_commit && m_cancel;
}

bool Attempt::openForHelper(const std::wstring &id)
{
    if (!validId(id))
        return false;
    const auto prefix = L"Local\\GameHQUpdater-" + id;
    m_ready.reset(OpenEventW(EVENT_MODIFY_STATE, FALSE, (prefix + L"-ready").c_str()));
    m_commit.reset(OpenEventW(SYNCHRONIZE, FALSE, (prefix + L"-commit").c_str()));
    m_cancel.reset(OpenEventW(SYNCHRONIZE, FALSE, (prefix + L"-cancel").c_str()));
    return m_ready && m_commit && m_cancel;
}

Decision Attempt::waitAndDecide(HANDLE helperProcess, DWORD timeoutMs,
                                const std::atomic_bool *cancelled)
{
    HANDLE handles[] = {helperProcess, m_ready.get()};
    const auto abandoned = [cancelled] { return cancelled && cancelled->load(); };
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    DWORD result = WAIT_FAILED;
    for (DWORD remaining = timeoutMs; helperProcess;) {
        result = WaitForMultipleObjects(2, handles, FALSE,
                                        cancelled ? std::min<DWORD>(remaining, 100) : remaining);
        const ULONGLONG now = GetTickCount64();
        if (result != WAIT_TIMEOUT || abandoned() || now >= deadline)
            break;
        remaining = static_cast<DWORD>(deadline - now);
    }
    if (!abandoned() && result == WAIT_OBJECT_0 + 1 && SetEvent(m_commit.get()))
        return Decision::Committed;
    SetEvent(m_cancel.get());
    if (result == WAIT_TIMEOUT)
        return Decision::TimedOut;
    return result == WAIT_OBJECT_0 ? Decision::HelperExited : Decision::Failed;
}

bool Attempt::signalReadyAndAwaitCommit(HANDLE callerProcess)
{
    if (!callerProcess || !SetEvent(m_ready.get()))
        return false;
    // COMMIT wins if the authorising caller exits immediately after signalling it.
    HANDLE handles[] = {m_commit.get(), m_cancel.get(), callerProcess};
    return WaitForMultipleObjects(3, handles, FALSE, INFINITE) == WAIT_OBJECT_0;
}
} // namespace handshake
