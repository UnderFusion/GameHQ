#pragma once

#include "capture/HwH264Encoder.h"

#include <QString>

#include <functional>
#include <memory>
#include <thread>
#include <vector>

// HwH264Encoder on a thread of its own, with a time limit on every call.
//
// The encoder runs inside the graphics driver, and a driver can stop answering:
// an eight-hour recording test caught NVIDIA's encoder spinning for good while
// it held the lock every other call needs (driver 617.42, December 2026).
// Called directly, that froze the capture worker for good: no more recording,
// no error, and GameHQ could not even close. Here the caller gives up after a
// few seconds, reports the encoder as failed, so recording goes on with another
// one, and leaves the thread behind. Should the driver ever return, that thread
// cleans up after itself.
//
// Every call waits for its result, so this keeps HwH264Encoder's single-thread
// contract: create, feed and close it on the capture worker.
class EncoderThread
{
public:
    EncoderThread() = default;
    ~EncoderThread() { close(); }
    EncoderThread(const EncoderThread&) = delete;
    EncoderThread& operator=(const EncoderThread&) = delete;

    bool open(const HwH264Encoder::Settings& settings, QString* why, ID3D11Device* captureDevice);
    void close();

    // Queue one frame and take over whatever encoded samples are ready.
    // False once the encoder failed or stopped answering, see failure().
    bool encode(IMFSample* nv12, bool forceKeyframe, std::vector<IMFSample*>& out);
    // As HwH264Encoder::drain(). out also gets what was encoded before a failure.
    bool drain(std::vector<IMFSample*>& out, int timeoutMs);

    // The encoder, for reading its state between calls; null once it stopped
    // answering, when only its own thread may touch it.
    HwH264Encoder* encoder() const;
    QString failure() const;

    // Tests: how long a call may take before the encoder counts as lost.
    static void setAnswerLimitForTests(int ms);
    static constexpr int kAnswerLimitMs = 5000;

private:
    struct Shared;
    bool run(std::function<void(Shared&)> job, int limitMs);
    static void serve(std::shared_ptr<Shared> shared);

    std::shared_ptr<Shared> m_shared;
    std::thread m_thread;      // joinable: the encoder answers
    QString m_lost;            // why it was given up
};
