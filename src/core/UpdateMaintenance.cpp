#include "core/UpdateMaintenance.h"
#include "core/DurableFile.h"
#include "core/UpdateLayout.h"

#include <fstream>
#include <windows.h>

namespace
{
std::filesystem::path markerPath(const std::filesystem::path &root)
{
    return update_layout::updateDir(root) / L"maintenance.lock";
}

std::string readPhase(const std::filesystem::path &updateDir)
{
    std::ifstream input(updateDir / L"transaction.phase", std::ios::binary);
    std::string phase;
    std::getline(input, phase);
    if (!phase.empty() && phase.back() == '\r')
        phase.pop_back();
    return input.peek() == std::char_traits<char>::eof() && !input.bad() ? phase : std::string{};
}

std::filesystem::file_type artifactType(const std::filesystem::path &path)
{
    std::error_code ec;
    const auto type = std::filesystem::symlink_status(path, ec).type();
    if (ec == std::errc::no_such_file_or_directory)
        return std::filesystem::file_type::not_found;
    return ec ? std::filesystem::file_type::unknown : type;
}

bool updaterHelperActive()
{
    HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\GameHQUpdaterActive");
    if (!mutex)
        return false;
    CloseHandle(mutex);
    return true;
}

bool completedPhase(const std::string &phase)
{
    return phase == "healthy" || phase == "rolled_back";
}
}

namespace maintenance
{
bool begin(const std::filesystem::path &packageRoot, std::string &error)
{
    error.clear();
    const std::filesystem::path marker = markerPath(packageRoot);
    std::filesystem::path partial = marker;
    partial += L".partial";
    std::error_code ec;
    std::filesystem::create_directories(marker.parent_path(), ec);
    const durable_file::WriteResult written = ec
        ? durable_file::WriteResult::CreateFailed
        : durable_file::replace(marker, partial, "update\n");
    if (written == durable_file::WriteResult::CreateFailed) {
        error = "could not create the update maintenance marker";
        return false;
    }
    if (written != durable_file::WriteResult::Written) {
        error = "could not publish the update maintenance marker";
        return false;
    }
    return true;
}

void finish(const std::filesystem::path &packageRoot)
{
    std::error_code ec;
    std::filesystem::remove(markerPath(packageRoot), ec);
}

bool recoveryRequired(const std::filesystem::path &packageRoot)
{
    return assessRecovery(packageRoot).action != RecoveryAction::None;
}

RecoveryInfo assessRecovery(const std::filesystem::path &packageRoot)
{
    return assessRecovery(update_layout::updateDir(packageRoot),
                          update_layout::backupDir(packageRoot),
                          update_layout::snapshotDir(packageRoot));
}

RecoveryInfo assessRecovery(const std::filesystem::path &updateDir,
                            const std::filesystem::path &backupDir,
                            const std::filesystem::path &snapshotDir)
{
    using Type = std::filesystem::file_type;
    const Type phaseFile = artifactType(updateDir / L"transaction.phase");
    const std::string phase = phaseFile == Type::regular ? readPhase(updateDir) : std::string{};
    if (completedPhase(phase))
        return {RecoveryAction::None, phase};
    const Type journal = artifactType(updateDir / L"swap.manifest");
    const Type backup = artifactType(backupDir);
    const Type snapshot = artifactType(snapshotDir);
    // Missing metadata is distinct from metadata we cannot read. A backup
    // cannot tell us which files to restore without its write-ahead journal.
    if ((phaseFile != Type::not_found && phase.empty())
        || (journal != Type::not_found && journal != Type::regular)
        || (backup != Type::not_found && backup != Type::directory)
        || (snapshot != Type::not_found && snapshot != Type::directory))
        return {RecoveryAction::Blocked, phase};
    const bool swapped = phase == "swapped" || phase == "validating";
    if (phase == "validating" && (journal == Type::not_found || snapshot == Type::not_found))
        return {RecoveryAction::ConfirmHealth, phase};
    if (journal == Type::not_found && (backup == Type::directory || swapped))
        return {RecoveryAction::Blocked, phase};
    if (snapshot == Type::not_found && (swapped || phase == "data_snapshotted"))
        return {RecoveryAction::Blocked, phase};
    // A snapshot alone could be a half-written copy. Without the phase or
    // swap journal there is no evidence it finished before the interruption.
    if (phase.empty() && journal == Type::not_found && snapshot == Type::directory)
        return {RecoveryAction::Blocked, phase};
    if (!phase.empty() && phase != "staged" && phase != "data_snapshotted"
        && phase != "swapped" && phase != "validating")
        return {RecoveryAction::Blocked, phase};
    if (!phase.empty() || journal == Type::regular)
        return {RecoveryAction::Recover, phase};
    return {RecoveryAction::None, phase};
}

bool cleanupCompleted(const std::filesystem::path &packageRoot, std::string &error)
{
    error.clear();
    const auto update = update_layout::updateDir(packageRoot);
    if (!completedPhase(readPhase(update))) {
        error = "update cleanup requires a completed transaction";
        return false;
    }
    // Stop on the first failure. In particular, never erase the terminal phase
    // while a journal still exists: that would turn a cleanup failure into a
    // spurious interrupted update on the next launch.
    for (const auto &dir : {update_layout::backupDir(packageRoot),
                            update_layout::snapshotDir(packageRoot),
                            update_layout::stagingDir(packageRoot),
                            update_layout::failedNewDir(packageRoot),
                            update_layout::downloadsDir(packageRoot)}) {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        if (ec) {
            error = "could not clean completed update directory: "
                + dir.filename().string() + " (" + ec.message() + ")";
            return false;
        }
    }
    for (const wchar_t *name : {L"swap.manifest", L"healthy.token",
                                 L"transaction.json", L"transaction.phase"}) {
        std::error_code ec;
        std::filesystem::remove(update / name, ec);
        if (ec) {
            error = "could not clean completed update marker: "
                + std::filesystem::path(name).string() + " (" + ec.message() + ")";
            return false;
        }
    }
    return true;
}

Info inspect(const std::filesystem::path &packageRoot, bool helperActive,
             std::filesystem::file_time_type now, std::chrono::seconds staleAfter)
{
    const std::filesystem::path marker = markerPath(packageRoot);
    std::error_code ec;
    const auto markerType = artifactType(marker);
    if (markerType == std::filesystem::file_type::not_found)
        return {};
    if (markerType != std::filesystem::file_type::regular)
        return { State::Active, {} };

    const std::string phase = readPhase(update_layout::updateDir(packageRoot));
    if (helperActive)
        return { State::Active, phase };
    if (completedPhase(phase))
        return { State::Inactive, phase };

    const auto modified = std::filesystem::last_write_time(marker, ec);
    if (ec)
        return { State::Active, phase };
    // The marker's age is only meaningful while the clock that stamped it and
    // the clock reading it agree. A marker dated further ahead than the stale
    // window cannot have been written "just now": the system clock was moved
    // back (or the timestamp was altered), so its age can never be measured
    // and waiting would block every start until the clock catches up. Treat it
    // like an expired marker. That is not permission to start over an update:
    // a live helper was already excluded above, and StaleRecovery sends an
    // incomplete transaction through the updater's own recovery before any
    // normal start. A smaller skew keeps the marker active; it then expires
    // within at most two stale windows of real time.
    const auto age = now - modified;
    if (age > staleAfter || age < -staleAfter)
        return { State::StaleRecovery, phase };
    return { State::Active, phase };
}

Info inspect(const std::filesystem::path &packageRoot)
{
    return inspect(packageRoot, updaterHelperActive(),
                   std::filesystem::file_time_type::clock::now());
}
} // namespace maintenance
