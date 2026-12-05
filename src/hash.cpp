#include "hash.h"
#include <bcrypt.h>

namespace cdi {

static const wchar_t* AlgName(HashAlg alg) {
    switch (alg) {
        case HashAlg::Sha1: return BCRYPT_SHA1_ALGORITHM;
        case HashAlg::Sha256: return BCRYPT_SHA256_ALGORITHM;
        default: return BCRYPT_SHA512_ALGORITHM;
    }
}

bool HashBuffer(HashAlg alg, const void* data, size_t size, std::vector<byte>& digest) {
    digest.clear();
    BCRYPT_ALG_HANDLE algHandle = NULL;
    BCRYPT_HASH_HANDLE hashHandle = NULL;
    NTSTATUS st = BCryptOpenAlgorithmProvider(&algHandle, AlgName(alg), NULL, 0);
    if (st < 0) return false;

    DWORD hashLen = 0, result = 0;
    st = BCryptGetProperty(algHandle, BCRYPT_HASH_LENGTH, (PUCHAR)&hashLen,
                           sizeof(hashLen), &result, 0);
    if (st < 0 || hashLen == 0) {
        BCryptCloseAlgorithmProvider(algHandle, 0);
        return false;
    }

    st = BCryptCreateHash(algHandle, &hashHandle, NULL, 0, NULL, 0, 0);
    if (st >= 0) st = BCryptHashData(hashHandle,
                                     (PUCHAR)const_cast<void*>(data), (ULONG)size, 0);
    if (st >= 0) {
        digest.resize(hashLen);
        st = BCryptFinishHash(hashHandle, &digest[0], hashLen, 0);
    }
    if (hashHandle) BCryptDestroyHash(hashHandle);
    BCryptCloseAlgorithmProvider(algHandle, 0);
    if (st < 0) digest.clear();
    return st >= 0;
}

bool HashFile(HashAlg alg, const std::wstring& path, std::vector<byte>& digest,
              HashProgress progress, void* user) {
    digest.clear();
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL));
    if (!file.valid()) return false;

    BCRYPT_ALG_HANDLE algHandle = NULL;
    BCRYPT_HASH_HANDLE hashHandle = NULL;
    NTSTATUS st = BCryptOpenAlgorithmProvider(&algHandle, AlgName(alg), NULL, 0);
    if (st < 0) return false;

    DWORD hashLen = 0, result = 0;
    st = BCryptGetProperty(algHandle, BCRYPT_HASH_LENGTH, (PUCHAR)&hashLen,
                           sizeof(hashLen), &result, 0);
    if (st >= 0 && hashLen > 0)
        st = BCryptCreateHash(algHandle, &hashHandle, NULL, 0, NULL, 0, 0);

    LARGE_INTEGER total;
    GetFileSizeEx(file.Get(), &total);
    uint64_t done = 0;
    std::vector<byte> buf(4 * 1024 * 1024);
    while (st >= 0) {
        DWORD got = 0;
        if (!ReadFile(file.Get(), &buf[0], (DWORD)buf.size(), &got, NULL)) { st = -1; break; }
        if (got == 0) break;
        st = BCryptHashData(hashHandle, &buf[0], got, 0);
        done += got;
        if (progress) progress(done, (uint64_t)total.QuadPart, user);
    }
    if (st >= 0) {
        digest.resize(hashLen);
        st = BCryptFinishHash(hashHandle, &digest[0], hashLen, 0);
    }
    if (hashHandle) BCryptDestroyHash(hashHandle);
    BCryptCloseAlgorithmProvider(algHandle, 0);
    if (st < 0) digest.clear();
    return st >= 0;
}

std::wstring HashHex(HashAlg alg, const void* data, size_t size) {
    std::vector<byte> digest;
    if (!HashBuffer(alg, data, size, digest)) return std::wstring();
    return HexEncode(digest.empty() ? NULL : &digest[0], digest.size());
}

std::wstring HashFileHex(HashAlg alg, const std::wstring& path,
                         HashProgress progress, void* user) {
    std::vector<byte> digest;
    if (!HashFile(alg, path, digest, progress, user)) return std::wstring();
    return HexEncode(digest.empty() ? NULL : &digest[0], digest.size());
}

bool ConstantTimeEqualHex(const std::string& a, const std::string& b) {
    if (a.size() != b.size() || a.size() != 64) return false;
    unsigned diff = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'F') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'F') y = (char)(y - 'A' + 'a');
        diff |= (unsigned)(x ^ y);
    }
    return diff == 0;
}

bool IsHex64(const std::wstring& s) {
    if (s.size() != 64) return false;
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t c = s[i];
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F')))
            return false;
    }
    return true;
}

bool IsHex64(const std::string& s) {
    if (s.size() != 64) return false;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
            return false;
    }
    return true;
}

} // namespace cdi
