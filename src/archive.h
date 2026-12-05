#pragma once
#include "common.h"

namespace cdi {

struct ZipEntry {
    std::wstring name;
    uint16_t method;
    uint64_t compressedSize;
    uint64_t uncompressedSize;
    uint64_t localOffset;
    uint32_t crc32;
    ZipEntry() : method(0), compressedSize(0), uncompressedSize(0), localOffset(0), crc32(0) {}
};

class ZipReader {
public:
    bool Open(const std::wstring& path, std::wstring& error);
    const std::vector<ZipEntry>& Entries() const { return entries_; }
    bool Extract(const ZipEntry& entry, size_t maxSize, std::vector<byte>& out, std::wstring& error);
    bool ExtractSuffix(const std::wstring& suffix, size_t maxSize, std::vector<byte>& out,
                       std::wstring& error, ZipEntry* found = NULL);
private:
    bool ReadAt(uint64_t offset, void* buf, size_t size);
    std::wstring path_;
    Handle file_;
    std::vector<ZipEntry> entries_;
};

// Extract "package/claude.exe" (or "package/bin/claude.exe") from an npm .tgz.
bool ExtractClaudeExeFromTgz(const std::wstring& tgzPath, const std::wstring& outPath,
                             size_t maxOut, std::wstring& error);

bool GunzipBuffer(const std::vector<byte>& gz, std::vector<byte>& out, std::wstring& error);

} // namespace cdi
