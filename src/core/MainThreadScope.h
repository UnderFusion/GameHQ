#pragma once

#include <chrono>

// Names a piece of periodic main-thread work, so EventLoopStallMonitor can say
// what was running when the event loop stalled:
//
//     const MainThreadScope scope("capture check");
//
// Costs two clock reads and one comparison. The label must be a string literal
// (only the pointer is kept) and must not hold game names or paths. State is
// per thread, so a scope reached from a worker never shows up in the report.
class MainThreadScope
{
public:
    struct Work
    {
        const char* label = nullptr;
        std::chrono::steady_clock::duration time{};
    };

    explicit MainThreadScope(const char* label)
        : m_label(label), m_started(std::chrono::steady_clock::now()) {}
    ~MainThreadScope()
    {
        const auto time = std::chrono::steady_clock::now() - m_started;
        if (time > longest().time)
            longest() = {m_label, time};
    }
    MainThreadScope(const MainThreadScope&) = delete;
    MainThreadScope& operator=(const MainThreadScope&) = delete;

    // The longest scope that ended on this thread since the previous call.
    static Work takeLongest()
    {
        const Work work = longest();
        longest() = {};
        return work;
    }

private:
    static Work& longest()
    {
        static thread_local Work work;
        return work;
    }

    const char* m_label;
    std::chrono::steady_clock::time_point m_started;
};
