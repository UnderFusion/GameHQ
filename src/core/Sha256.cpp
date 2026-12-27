#include "core/Sha256.h"

#include <limits>
#include <windows.h>
#include <bcrypt.h>

namespace sha256
{
Hasher::Hasher()
{
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    DWORD objectBytes = 0;
    DWORD digestBytes = 0;
    DWORD written = 0;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM,
                                                    nullptr, 0)))
        return;
    m_algorithm = algorithm;
    if (!BCRYPT_SUCCESS(BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
                                          reinterpret_cast<PUCHAR>(&objectBytes),
                                          sizeof(objectBytes), &written, 0))
        || !BCRYPT_SUCCESS(BCryptGetProperty(algorithm, BCRYPT_HASH_LENGTH,
                                             reinterpret_cast<PUCHAR>(&digestBytes),
                                             sizeof(digestBytes), &written, 0))
        || digestBytes != kDigestBytes) {
        release();
        return;
    }
    m_object.resize(objectBytes);
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (!BCRYPT_SUCCESS(BCryptCreateHash(algorithm, &hash,
                                         m_object.data(),
                                         objectBytes, nullptr, 0, 0))) {
        release();
        m_state = State::HashFailed;
        return;
    }
    m_hash = hash;
    m_state = State::Ready;
}

Hasher::~Hasher()
{
    release();
}

void Hasher::release()
{
    if (m_hash) {
        BCryptDestroyHash(static_cast<BCRYPT_HASH_HANDLE>(m_hash));
        m_hash = nullptr;
    }
    if (m_algorithm) {
        BCryptCloseAlgorithmProvider(static_cast<BCRYPT_ALG_HANDLE>(m_algorithm), 0);
        m_algorithm = nullptr;
    }
}

bool Hasher::update(const void *data, std::size_t size)
{
    if (m_state != State::Ready)
        return false;
    if (size > static_cast<std::size_t>(std::numeric_limits<ULONG>::max())
        || !BCRYPT_SUCCESS(BCryptHashData(static_cast<BCRYPT_HASH_HANDLE>(m_hash),
                                          static_cast<PUCHAR>(const_cast<void *>(data)),
                                          static_cast<ULONG>(size), 0))) {
        m_state = State::Failed;
        return false;
    }
    return true;
}

bool Hasher::finish(Digest &digestOut)
{
    if (m_state != State::Ready)
        return false;
    if (!BCRYPT_SUCCESS(BCryptFinishHash(static_cast<BCRYPT_HASH_HANDLE>(m_hash),
                                         digestOut.data(),
                                         static_cast<ULONG>(digestOut.size()), 0))) {
        m_state = State::Failed;
        return false;
    }
    m_state = State::Finished;
    release();
    return true;
}

std::string toHex(const Digest &digest)
{
    constexpr char hex[] = "0123456789abcdef";
    std::string result(digest.size() * 2, '0');
    for (std::size_t i = 0; i < digest.size(); ++i) {
        result[i * 2] = hex[digest[i] >> 4];
        result[i * 2 + 1] = hex[digest[i] & 15];
    }
    return result;
}

std::string hexOf(const std::uint8_t *data, std::size_t size)
{
    Hasher hasher;
    Digest digest{};
    if (!hasher.update(data, size) || !hasher.finish(digest))
        return {};
    return toHex(digest);
}
} // namespace sha256
