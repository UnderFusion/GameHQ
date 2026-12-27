#pragma once

#include <QString>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

// Snapshot a regular Windows file without following a final reparse point.
// Zero requested access allows metadata inspection even under a write lock.
namespace MediaIdentity {
#ifdef Q_OS_WIN
// Reservations need a file identity that survives writes by the encoder.
// Published media also needs a snapshot of its size and last write.
inline QString identity(HANDLE handle, bool includeContent)
{
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok = GetFileInformationByHandle(handle, &info);
    if (!ok || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
        || (!info.nFileIndexHigh && !info.nFileIndexLow))
        return {};
    QString result;
    for (DWORD word : {info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow,
                       info.ftCreationTime.dwHighDateTime, info.ftCreationTime.dwLowDateTime})
        result += QString::number(word) + QLatin1Char('/');
    if (includeContent) {
        for (DWORD word : {info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime,
                           info.nFileSizeHigh, info.nFileSizeLow})
            result += QString::number(word) + QLatin1Char('/');
    }
    return result;
}
#endif

inline QString snapshot(const QString& path, bool includeContent = true)
{
#ifdef Q_OS_WIN
    const auto handle = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), 0,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return {};
    const auto result = identity(handle, includeContent);
    CloseHandle(handle);
    return result;
#else
    Q_UNUSED(path)
    Q_UNUSED(includeContent)
    return {};
#endif
}
}
