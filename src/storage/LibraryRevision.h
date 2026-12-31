#pragma once
#include <QtGlobal>

#include <atomic>

// Counts commits to the library database that did not go through
// CaptureDatabase's own connection, so its cached lists know when to be read
// again. SQLite can answer that itself (PRAGMA data_version), but only by
// reading the file: asked on the 1.5 s capture check, a busy disk froze the
// interface for up to 20 seconds. Every other writer inside GameHQ must call
// noteOtherCommit() after its commit.
namespace LibraryRevision
{
inline std::atomic<quint64> g_otherCommits{0};

inline void noteOtherCommit() { g_otherCommits.fetch_add(1, std::memory_order_release); }
inline quint64 otherCommits() { return g_otherCommits.load(std::memory_order_acquire); }
}
