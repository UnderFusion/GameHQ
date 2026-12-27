.pragma library

// Groups of UpdateManager::stateName values shared by every surface that
// reflects the updater (sidebar badge, update banner, About dialog, Settings >
// About). Keep them here so a new state is classified once, not per screen.

// A newer release is known and the updater is acting on it, or failed doing so.
const releaseStates = ["UpdateAvailable", "Downloading", "ReadyToInstall", "PreparingForUpdate",
                       "Quiescent", "Installing", "Failed"]

// The install handshake is running; nothing the user presses can change it.
const installStates = ["PreparingForUpdate", "Quiescent", "Installing"]

function hasRelease(stateName) {
    return releaseStates.includes(stateName)
}

// hasRelease() minus Failed: an update that is still moving forward.
function inProgress(stateName) {
    return stateName !== "Failed" && hasRelease(stateName)
}

function installing(stateName) {
    return installStates.includes(stateName)
}

// `updates` is the UpdateManager context object; reading its properties here
// still registers them as binding dependencies of the caller.
function releaseVisible(updates) {
    return updates.latestVersion !== "" && hasRelease(updates.stateName)
}

// Stable identities for release entries. The requested key remembers the
// release the user chose, not whether an offer is still present: a withdrawn
// or replaced offer falls back without rewriting that explicit selection.
function updateReleaseKey(version) {
    return "update:" + version
}

function bundledReleaseKey(index) {
    return "bundled:" + index
}

function releaseEntryKey(entry) {
    return entry.isUpdate ? updateReleaseKey(entry.version)
                          : bundledReleaseKey(entry.bundledIndex)
}

// The single effective selection: exact requested entry when available, else
// the current bundled release, else the only remaining entry.
function resolveReleaseEntry(entries, requestedKey, fallbackBundledIndex) {
    const exact = entries.find(entry => releaseEntryKey(entry) === requestedKey)
    if (exact)
        return exact
    const fallbackBundled = entries.find(entry =>
        !entry.isUpdate && entry.bundledIndex === fallbackBundledIndex)
    if (fallbackBundled)
        return fallbackBundled
    return entries.find(entry => !entry.isUpdate)
        || entries.find(entry => entry.isUpdate) || null
}
