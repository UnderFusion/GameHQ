#pragma once

// One SHA-256 implementation (Windows CNG / BCrypt) for every release-integrity
// check: the signed manifest hash, the artifact check, the downloaded package
// and the updater's re-verification of the staged package. Qt-free so the
// static GameHQUpdater shares it unchanged; it is built into the release trust
// library (CMakeLists.txt: gamehq_add_release_trust_library), so everything
// that links that library gets it.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sha256
{
inline constexpr std::size_t kDigestBytes = 32;
using Digest = std::array<std::uint8_t, kDigestBytes>;

// Incremental hasher. Construction opens the algorithm and the hash object;
// state() says which step failed, so callers can keep their own messages.
class Hasher
{
public:
    enum class State
    {
        Ready,            // accepting update() calls
        ProviderFailed,   // the SHA-256 provider or its properties were unavailable
        HashFailed,       // the provider opened but the hash object did not
        Failed,           // an update() or finish() call failed
        Finished          // finish() succeeded; the hasher is spent
    };

    Hasher();
    ~Hasher();
    Hasher(const Hasher &) = delete;
    Hasher &operator=(const Hasher &) = delete;

    State state() const { return m_state; }
    bool ready() const { return m_state == State::Ready; }

    // Hashes one chunk. A chunk larger than a ULONG is refused (BCrypt's
    // limit); callers stream in smaller pieces. Returns false once failed.
    bool update(const void *data, std::size_t size);
    // Completes the hash into digestOut. Returns false if anything failed.
    bool finish(Digest &digestOut);

private:
    void release();

    void *m_algorithm = nullptr;
    void *m_hash = nullptr;
    std::vector<unsigned char> m_object;   // BCrypt hash object storage
    State m_state = State::ProviderFailed;
};

// Lowercase hex, two characters per byte.
std::string toHex(const Digest &digest);

// One-shot lowercase hex digest of a buffer; empty on any failure.
std::string hexOf(const std::uint8_t *data, std::size_t size);
} // namespace sha256
