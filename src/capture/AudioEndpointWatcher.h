#pragma once

#include <QString>
#include <QtGlobal>

#include <memory>
#include <optional>

struct IMMDeviceEnumerator;

// Follows the Windows default output device. Windows reports a switch on a
// thread of its own and often several times; the capture worker asks for the
// settled result and moves desktop audio over once.
//
// start() and stop() run on the same COM-initialised thread.
class AudioEndpointWatcher
{
public:
    static constexpr qint64 kSettleMs = 1000;

    AudioEndpointWatcher();
    ~AudioEndpointWatcher();
    AudioEndpointWatcher(const AudioEndpointWatcher&) = delete;
    AudioEndpointWatcher& operator=(const AudioEndpointWatcher&) = delete;

    bool start();
    void stop();

    // The current default device id, once per change and only after it has
    // been quiet for kSettleMs. Empty when Windows has no output left.
    std::optional<QString> takeChange(qint64 nowMs);
    // Any thread. Windows calls it through the notification client.
    void noteDefault(const QString& deviceId, qint64 nowMs);

private:
    struct State;
    class Client;
    std::shared_ptr<State> m_state;   // outlives a callback still running at stop()
    IMMDeviceEnumerator* m_enumerator = nullptr;
    Client* m_client = nullptr;
};
