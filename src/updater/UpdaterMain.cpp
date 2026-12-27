#include "updater/UpdaterTransaction.h"
#include "updater/UpdaterStaging.h"
#include "updater/UpdaterHealth.h"
#include "updater/UpdaterRecovery.h"
#include "core/UpdaterHandshake.h"
#include "core/DllSearchPolicy.h"
#include "core/UpdateMaintenance.h"
#include "security/ReleaseTrust.h"
#include "security/ReleaseManifest.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <windows.h>

namespace
{
struct HandleCloser { void operator()(void *handle) const { if (handle) CloseHandle(handle); } };
using UniqueHandle = std::unique_ptr<void, HandleCloser>;

// The helper usually runs detached, so cout/cerr are invisible; mirror every
// outcome into .update/updater.log. Never opened for --dry-run, which
// promises not to write anything.
std::ofstream g_log;

void openLog(const std::filesystem::path &transactionPath)
{
    g_log.open(transactionPath.parent_path() / L"updater.log",
               std::ios::app | std::ios::binary);
}

std::string timestamp()
{
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char buffer[24];
    std::snprintf(buffer, sizeof(buffer), "%04u-%02u-%02u %02u:%02u:%02u",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buffer;
}

void note(const std::string &line)
{
    std::cout << line << '\n';
    if (g_log) {
        g_log << timestamp() << ' ' << line << '\n';
        g_log.flush();
    }
}

int failWith(const std::string &error, int code)
{
    std::cerr << "ERROR: " << error << '\n';
    if (g_log) {
        g_log << timestamp() << " ERROR: " << error << " (exit " << code << ")\n";
        g_log.flush();
    }
    return code;
}

std::wstring mutexNameFor(const std::filesystem::path &transactionPath)
{
    std::wstring normalized = std::filesystem::absolute(transactionPath).lexically_normal().wstring();
    std::transform(normalized.begin(), normalized.end(), normalized.begin(), towlower);
    std::uint64_t hash = 1469598103934665603ULL;
    for (wchar_t ch : normalized) {
        hash ^= static_cast<std::uint64_t>(ch);
        hash *= 1099511628211ULL;
    }
    return L"Local\\GameHQUpdater-" + std::to_wstring(hash);
}

// Who may run each mode (aud3-f4). Every mode runs as the same user as the
// app with no elevation, so this is not a privilege boundary: a same-user
// process can already rewrite the program folder. The guards stop a stale,
// duplicated or accidental helper run from damaging a live installation.
//   --dry-run          writes nothing.
//   --stage            needs schema 2 and the re-verified signed manifest; it only
//                      creates .update/staging from the hash-pinned package and
//                      refuses when staging already exists. Live files untouched.
//   --apply            the only installing mode: exact caller (pid + creation
//                      time), per-attempt READY/COMMIT handshake, observed caller
//                      exit, then a fresh extract+validate, snapshot, journalled
//                      swap and health check under the phase marker.
//   --recover,
//   --confirm-health   driven only by the on-disk phase marker, swap journal
//                      and snapshot; they restore or confirm what an interrupted
//                      --apply left behind and never install new content, so the
//                      downloaded package and its signature are not needed.
// The former step modes (--snapshot-data, --restore-data, --swap and
// --wait-health) had no production caller and bypassed the caller proof, the
// phase marker and staged-content validation, so they are not accepted.
int runTransaction(const std::filesystem::path &transactionPath, const std::wstring &mode,
                   const std::wstring &attemptId)
{
    if (mode != L"--dry-run")
        openLog(transactionPath);
    UniqueHandle activeMutex(CreateMutexW(nullptr, TRUE, L"Local\\GameHQUpdaterActive"));
    if (!activeMutex || GetLastError() == ERROR_ALREADY_EXISTS)
        return failWith("another updater helper is already active", 4);
    const std::wstring mutexName = mutexNameFor(transactionPath);
    UniqueHandle mutex(CreateMutexW(nullptr, TRUE, mutexName.c_str()));
    if (!mutex)
        return failWith("could not create updater transaction mutex", 3);
    if (GetLastError() == ERROR_ALREADY_EXISTS)
        return failWith("another updater is already processing this transaction", 4);

    updater::Transaction transaction;
    std::string error;
    const bool recoveryMode = mode == L"--recover" || mode == L"--confirm-health";
    if (!(recoveryMode ? updater::loadTransactionForRestore(transactionPath, transaction, error)
                       : updater::loadAndValidateTransaction(transactionPath, transaction, error)))
        return failWith(error, 2);
    // Schema 1 identified the caller by process id alone. Recovery only
    // restores what is already on disk and needs no caller identity, but every
    // mode that installs or moves files does.
    if (transaction.schemaVersion < 2 && mode != L"--dry-run" && !recoveryMode)
        return failWith("this update was prepared by an older GameHQ; run the update again", 2);
    // Refuse before the --apply handshake signals READY, so the app keeps
    // running and reports the rejection instead of shutting down for nothing.
    if (!recoveryMode && mode != L"--dry-run" && !updater::helperMeetsSignedMinimum(transaction, error))
        return failWith(error, 5);
    if (mode != L"--dry-run")
        note("GameHQUpdater " GAMEHQ_UPDATER_VERSION " starting mode "
             + std::string(mode.begin(), mode.end()) + " for version "
             + transaction.expectedVersion);
    if (mode == L"--dry-run") {
        std::cout << "DRY RUN - no files will be changed\n";
        std::cout << "TRANSACTION version=" << transaction.expectedVersion
                  << " phase=" << transaction.phase << '\n';
        int index = 1;
        for (const std::string &operation : updater::plannedOperations(transaction))
            std::cout << "PLAN " << index++ << ": " << operation << '\n';
        return 0;
    }
    if (mode == L"--apply") {
        // The app owns the maintenance marker until it commits. A late helper
        // from an abandoned attempt must never clear a retry's marker.
        bool callerAlreadyExited = false;
        UniqueHandle caller(updater::openAuthorisingCaller(transaction, callerAlreadyExited, error));
        if (!caller)
            return failWith(callerAlreadyExited ? "caller exited before authorising the update" : error, 12);
        handshake::Attempt attempt;
        if (!attempt.openForHelper(attemptId) || !attempt.signalReadyAndAwaitCommit(caller.get()))
            return failWith("update handoff was not committed", 12);

        const DWORD waited = WaitForSingleObject(caller.get(), 60000);
        if (waited != WAIT_OBJECT_0) {
            maintenance::finish(transaction.packageRoot);
            return failWith(waited == WAIT_TIMEOUT
                ? "the running application did not exit before the update"
                : "the wait for the running application failed", 12);
        }
        if (!updater::applyUpdate(transaction, updater::kHealthTimeoutMs, error))
            return failWith(error, 10);
        note("UPDATE APPLIED AND HEALTHY");
        return 0;
    }
    if (recoveryMode) {
        if (!updater::recoverInterruptedUpdate(transaction, error, mode == L"--confirm-health"))
            return failWith(error, 11);
        note("UPDATE RECOVERY COMPLETE");
        return 0;
    }
    if (!updater::extractAndValidatePackage(transaction, error))
        return failWith(error, 5);
    note("STAGED AND VALIDATED version=" + transaction.expectedVersion);
    return 0;
}
} // namespace

int wmain(int argc, wchar_t **argv)
{
    dll_search::restrictSearchPath();
    const std::wstring mode = argc >= 2 ? std::wstring(argv[1]) : std::wstring();
    if (argc == 2 && mode == L"--self-test") {
        std::cout << "GameHQUpdater " GAMEHQ_UPDATER_VERSION " ready\n";
        return 0;
    }
    if (argc == 2 && mode == L"--release-trust-self-test") {
        std::string error;
        if (!release_trust::runBuiltInSelfTest(error)) {
            std::cerr << "ERROR: release trust self-test failed: " << error << '\n';
            return 13;
        }
        // Report the compiled trust table so release evidence records exactly
        // which keys this binary would accept (t48 flips this to production).
        const auto &keys = release_manifest::trustedKeys();
        if (keys.empty()) {
            std::cerr << "ERROR: this build trusts no release signing key\n";
            return 13;
        }
        for (const auto &key : keys)
            std::cout << "TRUSTED KEY " << key.keyId << '\n';
        std::cout << "TRUST TABLE "
                  << (release_manifest::trustTableIsTestOnly() ? "test-only" : "production") << '\n';
        std::cout << "GameHQUpdater release trust self-test passed\n";
        return 0;
    }
    if (argc != (mode == L"--apply" ? 4 : 3) || (mode != L"--dry-run" && mode != L"--stage"
                      && mode != L"--apply" && mode != L"--recover" && mode != L"--confirm-health")) {
        std::cerr << "Usage: GameHQUpdater.exe <mode> <transaction.json> [apply-attempt-id]\n";
        return 1;
    }
    // The launcher exits before recovery so the helper can replace its image.
    // Carry its localized failure dialog across that handoff, once only.
    wchar_t recoveryMessage[512]{};
    const DWORD messageLength = GetEnvironmentVariableW(L"GAMEHQ_LAUNCHER_RECOVERY_ERROR",
                                                        recoveryMessage, 512);
    SetEnvironmentVariableW(L"GAMEHQ_LAUNCHER_RECOVERY_ERROR", nullptr);
    const int result = runTransaction(std::filesystem::path(argv[2]), mode, argc == 4 ? argv[3] : L"");
    if (result != 0 && (mode == L"--recover" || mode == L"--confirm-health")
        && messageLength > 0 && messageLength < 512)
        MessageBoxW(nullptr, recoveryMessage, L"GameHQ", MB_ICONERROR);
    return result;
}
