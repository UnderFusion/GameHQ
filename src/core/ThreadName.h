#pragma once

#include <windows.h>

// The MinGW headers lack this Windows 10 1607 declaration; its import library
// has the function.
extern "C" __declspec(dllimport) HRESULT WINAPI SetThreadDescription(HANDLE, PCWSTR);

// Names the calling native thread for debuggers, crash dumps and process
// tools. Qt's own threads and pools take their name from setObjectName().
inline void nameCurrentThread(const wchar_t* name)
{
    SetThreadDescription(GetCurrentThread(), name);
}
