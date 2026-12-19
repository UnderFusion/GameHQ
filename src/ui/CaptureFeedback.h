#pragma once

#include "ui/CaptureLibraryService.h"
#include <QQueue>

namespace CaptureFeedback {
struct CommitFeedback {
    bool indexed;
    bool notify;
    QString sound;
};

inline CommitFeedback decide(CaptureCommitOutcome outcome, bool enabled, bool successes,
                              bool playReplaySound)
{
    const bool indexed = outcome == CaptureCommitOutcome::Indexed;
    return {indexed, enabled && (!indexed || successes),
            !indexed ? QStringLiteral("error")
                     : playReplaySound ? QStringLiteral("replay_saved") : QString()};
}

// Request ids are shared by capture services. Zero denotes a legacy call
// without an identity. Keep a bounded history for out-of-order callbacks.
class Outcomes {
public:
    bool complete(quint64 id)
    {
        if (!id)
            return true;
        if (m_recent.contains(id))
            return false;
        if (m_recent.size() == 128)
            m_recent.dequeue();
        m_recent.enqueue(id);
        return true;
    }
private:
    QQueue<quint64> m_recent;
};
}
