#include "core/ApplicationMutex.h"

ApplicationMutex::ApplicationMutex()
    : ApplicationMutex(Name)
{
}

ApplicationMutex::ApplicationMutex(const wchar_t *name)
{
    SetLastError(ERROR_SUCCESS);
    m_handle = CreateMutexW(nullptr, FALSE, name);
    m_firstOwner = m_handle != nullptr && GetLastError() != ERROR_ALREADY_EXISTS;
}

ApplicationMutex::~ApplicationMutex()
{
    if (m_handle)
        CloseHandle(m_handle);
}

bool ApplicationMutex::isHeld()
{
    return isHeld(Name);
}

bool ApplicationMutex::isHeld(const wchar_t *name)
{
    HANDLE handle = OpenMutexW(SYNCHRONIZE, FALSE, name);
    if (!handle)
        return false;
    CloseHandle(handle);
    return true;
}
