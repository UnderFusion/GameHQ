#pragma once

// The package-relative update folder layout, shared by the app, the installer
// and the tests. Header-only and Qt-free so the standalone GameHQUpdater and
// GameHQLauncher compile it unchanged.
//
// The downloads folder holds the signed package, manifest and signature that
// UpdateDownloader writes and UpdateInstaller validates. The extraction
// staging folder is the helper's unpack target for the current swap and must
// never be accepted as a download location.

#include <filesystem>

namespace update_layout
{
inline std::filesystem::path updateDir(const std::filesystem::path &packageRoot)
{
    return packageRoot / L".update";
}

inline std::filesystem::path downloadsDir(const std::filesystem::path &packageRoot)
{
    return updateDir(packageRoot) / L"downloads";
}

inline std::filesystem::path stagingDir(const std::filesystem::path &packageRoot)
{
    return updateDir(packageRoot) / L"staging";
}

inline std::filesystem::path backupDir(const std::filesystem::path &packageRoot)
{
    return updateDir(packageRoot) / L"backup";
}

inline std::filesystem::path snapshotDir(const std::filesystem::path &packageRoot)
{
    return updateDir(packageRoot) / L"data-snapshot";
}

inline std::filesystem::path failedNewDir(const std::filesystem::path &packageRoot)
{
    return updateDir(packageRoot) / L"failed-new";
}

// UpdateService receives the downloads location; the package root is the two
// components above it (.update/downloads).
inline std::filesystem::path packageRootFromDownloads(const std::filesystem::path &downloadsDir)
{
    return downloadsDir.parent_path().parent_path();
}
} // namespace update_layout
