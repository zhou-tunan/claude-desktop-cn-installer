#pragma once
#include "common.h"

namespace cdi {

enum class HashAlg { Sha1, Sha256, Sha512 };

typedef void (*HashProgress)(uint64_t done, uint64_t total, void* user);

bool HashBuffer(HashAlg alg, const void* data, size_t size, std::vector<byte>& digest);
bool HashFile(HashAlg alg, const std::wstring& path, std::vector<byte>& digest,
              HashProgress progress = NULL, void* user = NULL);
std::wstring HashHex(HashAlg alg, const void* data, size_t size);
std::wstring HashFileHex(HashAlg alg, const std::wstring& path,
                         HashProgress progress = NULL, void* user = NULL);
bool ConstantTimeEqualHex(const std::string& a, const std::string& b);
bool IsHex64(const std::wstring& s);
bool IsHex64(const std::string& s);

} // namespace cdi
