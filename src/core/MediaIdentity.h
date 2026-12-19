#pragma once

#include <QString>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

// Snapshot a regular Windows file without following a final reparse point.
// Zero requested access allows metadata inspection even under a write lock.
namespace MediaIdentity {
inline QString snapshot(const QString& path)
{
#ifdef Q_OS_WIN
    const auto handle = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), 0,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return {};
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok = GetFileInformationByHandle(handle, &info);
    CloseHandle(handle);
    if (!ok || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
        || (!info.nFileIndexHigh && !info.nFileIndexLow))
        return {};
    QString result;
    for (DWORD word : {info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow,
                       info.ftCreationTime.dwHighDateTime, info.ftCreationTime.dwLowDateTime,
                       info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime,
                       info.nFileSizeHigh, info.nFileSizeLow})
        result += QString::number(word) + QLatin1Char('/');
    return result;
#else
    Q_UNUSED(path)
    return {};
#endif
}
}
