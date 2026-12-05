#include "archive.h"
#include <algorithm>
#include <cstring>

extern "C" {
#include "vendor/miniz.h"
}

namespace cdi {

static uint16_t Rd16(const byte* p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t Rd32(const byte* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t Rd64(const byte* p) {
    return (uint64_t)Rd32(p) | ((uint64_t)Rd32(p + 4) << 32);
}

bool ZipReader::ReadAt(uint64_t offset, void* buf, size_t size) {
    if (!file_.valid()) return false;
    LARGE_INTEGER off;
    off.QuadPart = (LONGLONG)offset;
    if (!SetFilePointerEx(file_.Get(), off, NULL, FILE_BEGIN)) return false;
    byte* p = static_cast<byte*>(buf);
    size_t done = 0;
    while (done < size) {
        DWORD got = 0;
        DWORD want = (DWORD)std::min<size_t>(size - done, 8 * 1024 * 1024);
        if (!ReadFile(file_.Get(), p + done, want, &got, NULL) || got == 0) return false;
        done += got;
    }
    return true;
}

bool ZipReader::Open(const std::wstring& path, std::wstring& error) {
    error.clear();
    entries_.clear();
    path_ = path;
    file_.Attach(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL));
    if (!file_.valid()) {
        error = W("无法打开 MSIX: ") + Win32ErrorText(GetLastError());
        return false;
    }
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(file_.Get(), &sz) || sz.QuadPart < 22) {
        error = W("MSIX 文件过小或无效");
        return false;
    }
    uint64_t fileSize = (uint64_t)sz.QuadPart;
    size_t tailSize = (size_t)std::min<uint64_t>(fileSize, 65557);
    std::vector<byte> tail(tailSize);
    if (!ReadAt(fileSize - tailSize, &tail[0], tailSize)) {
        error = W("读取 MSIX 尾部失败");
        return false;
    }
    long eocd = -1;
    for (long i = (long)tailSize - 22; i >= 0; --i) {
        if (Rd32(&tail[i]) == 0x06054b50) { eocd = i; break; }
    }
    if (eocd < 0) {
        error = W("未找到 ZIP EOCD（不是有效 MSIX）");
        return false;
    }

    uint64_t totalEntries = Rd16(&tail[eocd + 10]);
    uint64_t cdSize = Rd32(&tail[eocd + 12]);
    uint64_t cdOffset = Rd32(&tail[eocd + 16]);

    bool needZip64 = (totalEntries == 0xFFFF || cdSize == 0xFFFFFFFF || cdOffset == 0xFFFFFFFF);
    if (needZip64) {
        long locator = eocd - 20;
        if (locator < 0 || Rd32(&tail[locator]) != 0x07064b50) {
            error = W("ZIP64 定位器缺失");
            return false;
        }
        uint64_t z64Off = Rd64(&tail[locator + 8]);
        byte z64[56];
        if (!ReadAt(z64Off, z64, sizeof(z64)) || Rd32(z64) != 0x06064b50) {
            error = W("ZIP64 EOCD 无效");
            return false;
        }
        totalEntries = Rd64(z64 + 32);
        cdSize = Rd64(z64 + 40);
        cdOffset = Rd64(z64 + 48);
    }

    if (cdSize == 0 || cdSize > 64 * 1024 * 1024 || cdOffset + cdSize > fileSize) {
        error = W("ZIP 中央目录大小/偏移异常");
        return false;
    }
    std::vector<byte> cd((size_t)cdSize);
    if (!ReadAt(cdOffset, &cd[0], cd.size())) {
        error = W("读取 ZIP 中央目录失败");
        return false;
    }

    size_t p = 0;
    uint64_t parsed = 0;
    while (p + 46 <= cd.size() && parsed < totalEntries) {
        if (Rd32(&cd[p]) != 0x02014b50) break;
        ZipEntry e;
        e.method = Rd16(&cd[p + 10]);
        e.crc32 = Rd32(&cd[p + 16]);
        uint32_t csize32 = Rd32(&cd[p + 20]);
        uint32_t usize32 = Rd32(&cd[p + 24]);
        uint16_t nlen = Rd16(&cd[p + 28]);
        uint16_t elen = Rd16(&cd[p + 30]);
        uint16_t clen = Rd16(&cd[p + 32]);
        uint32_t lho32 = Rd32(&cd[p + 42]);
        if (p + 46 + nlen + elen + clen > cd.size()) {
            error = W("ZIP 中央目录条目越界");
            return false;
        }
        std::string name((const char*)&cd[p + 46], nlen);
        e.name = Utf8ToWide(name);
        for (size_t i = 0; i < e.name.size(); ++i) if (e.name[i] == L'\\') e.name[i] = L'/';

        uint64_t usize = usize32, csize = csize32, lho = lho32;
        size_t ep = p + 46 + nlen;
        size_t ee = ep + elen;
        while (ep + 4 <= ee) {
            uint16_t id = Rd16(&cd[ep]);
            uint16_t dsz = Rd16(&cd[ep + 2]);
            size_t dp = ep + 4;
            if (dp + dsz > ee) break;
            if (id == 0x0001) {
                size_t q = dp;
                if (usize32 == 0xFFFFFFFF && q + 8 <= dp + dsz) { usize = Rd64(&cd[q]); q += 8; }
                if (csize32 == 0xFFFFFFFF && q + 8 <= dp + dsz) { csize = Rd64(&cd[q]); q += 8; }
                if (lho32 == 0xFFFFFFFF && q + 8 <= dp + dsz) { lho = Rd64(&cd[q]); q += 8; }
            }
            ep = dp + dsz;
        }
        e.compressedSize = csize;
        e.uncompressedSize = usize;
        e.localOffset = lho;
        entries_.push_back(e);

        p += 46 + nlen + elen + clen;
        ++parsed;
    }
    if (entries_.empty()) {
        error = W("ZIP 中没有任何条目");
        return false;
    }
    return true;
}

bool ZipReader::Extract(const ZipEntry& entry, size_t maxSize, std::vector<byte>& out,
                        std::wstring& error) {
    error.clear();
    out.clear();
    if (entry.uncompressedSize == 0 || entry.uncompressedSize > maxSize) {
        error = W("条目大小超出限制");
        return false;
    }
    byte lh[30];
    if (!ReadAt(entry.localOffset, lh, sizeof(lh)) || Rd32(lh) != 0x04034b50) {
        error = W("ZIP 本地文件头无效");
        return false;
    }
    uint16_t nlen = Rd16(lh + 26);
    uint16_t elen = Rd16(lh + 28);
    uint64_t dataOff = entry.localOffset + 30 + nlen + elen;
    if (entry.compressedSize == 0 || entry.compressedSize > 600ULL * 1024 * 1024) {
        error = W("ZIP 压缩数据大小异常");
        return false;
    }
    std::vector<byte> comp((size_t)entry.compressedSize);
    if (!ReadAt(dataOff, &comp[0], comp.size())) {
        error = W("读取 ZIP 压缩数据失败");
        return false;
    }
    if (entry.method == 0) {
        if (comp.size() != entry.uncompressedSize) {
            error = W("ZIP stored 条目大小不一致");
            return false;
        }
        out.swap(comp);
    } else if (entry.method == 8) {
        out.resize((size_t)entry.uncompressedSize);
        size_t got = tinfl_decompress_mem_to_mem(&out[0], out.size(), &comp[0], comp.size(), 0);
        if (got == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED || got != out.size()) {
            error = W("ZIP deflate 解压失败");
            return false;
        }
    } else {
        error = W("不支持的 ZIP 压缩方法");
        return false;
    }
    if (entry.crc32 != 0) {
        mz_ulong crc = mz_crc32(0, &out[0], out.size());
        if ((uint32_t)crc != entry.crc32) {
            error = W("ZIP CRC32 校验失败");
            return false;
        }
    }
    return true;
}

bool ZipReader::ExtractSuffix(const std::wstring& suffix, size_t maxSize, std::vector<byte>& out,
                              std::wstring& error, ZipEntry* found) {
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (EndsWith(entries_[i].name, suffix)) {
            if (found) *found = entries_[i];
            return Extract(entries_[i], maxSize, out, error);
        }
    }
    error = W("未找到 ZIP 条目: ") + suffix;
    return false;
}

// ---------------- gzip ----------------
bool GunzipBuffer(const std::vector<byte>& gz, std::vector<byte>& out, std::wstring& error) {
    error.clear();
    out.clear();
    if (gz.size() < 18 || gz[0] != 0x1F || gz[1] != 0x8B || gz[2] != 8) {
        error = W("不是有效的 gzip 数据");
        return false;
    }
    byte flags = gz[3];
    size_t p = 10;
    if (flags & 0x04) { // FEXTRA
        if (p + 2 > gz.size()) { error = W("gzip FEXTRA 越界"); return false; }
        uint16_t xlen = Rd16(&gz[p]);
        p += 2 + xlen;
    }
    if (flags & 0x08) { // FNAME
        while (p < gz.size() && gz[p] != 0) ++p;
        if (p < gz.size()) ++p;
    }
    if (flags & 0x10) { // FCOMMENT
        while (p < gz.size() && gz[p] != 0) ++p;
        if (p < gz.size()) ++p;
    }
    if (flags & 0x02) p += 2; // FHCRC
    if (p + 8 > gz.size()) { error = W("gzip 头/尾越界"); return false; }
    size_t dataEnd = gz.size() - 8;
    if (p > dataEnd) { error = W("gzip 数据为空"); return false; }
    uint32_t expectedCrc = Rd32(&gz[dataEnd]);
    uint32_t expectedSize = Rd32(&gz[dataEnd + 4]);
    if (expectedSize == 0 || expectedSize > 1024u * 1024u * 1024u) {
        error = W("gzip 解压尺寸异常");
        return false;
    }
    out.resize(expectedSize);
    size_t got = tinfl_decompress_mem_to_mem(&out[0], out.size(), &gz[p], dataEnd - p, 0);
    if (got == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED || got != out.size()) {
        error = W("gzip deflate 解压失败");
        out.clear();
        return false;
    }
    if (expectedCrc != 0) {
        mz_ulong crc = mz_crc32(0, &out[0], out.size());
        if ((uint32_t)crc != expectedCrc) {
            error = W("gzip CRC32 校验失败");
            out.clear();
            return false;
        }
    }
    return true;
}

// ---------------- tar ----------------
static uint64_t TarSize(const char* field, size_t n) {
    if ((unsigned char)field[0] & 0x80) {
        // base-256
        uint64_t v = (unsigned char)field[0] & 0x7F;
        for (size_t i = 1; i < n; ++i) v = (v << 8) | (unsigned char)field[i];
        return v;
    }
    uint64_t v = 0;
    size_t i = 0;
    while (i < n && (field[i] == ' ' || field[i] == '\0')) ++i;
    for (; i < n; ++i) {
        char c = field[i];
        if (c < '0' || c > '7') break;
        v = (v << 3) | (uint64_t)(c - '0');
    }
    return v;
}

static std::string TarName(const byte* header, size_t* prefixLen) {
    std::string name;
    const char* np = (const char*)header;
    size_t n = 0;
    while (n < 100 && np[n] != '\0') ++n;
    name.assign(np, n);
    const char* pp = (const char*)header + 345;
    size_t pn = 0;
    while (pn < 155 && pp[pn] != '\0') ++pn;
    if (pn > 0) {
        if (!name.empty()) name = std::string(pp, pn) + "/" + name;
        else name.assign(pp, pn);
    }
    if (prefixLen) *prefixLen = pn;
    for (size_t i = 0; i < name.size(); ++i) if (name[i] == '\\') name[i] = '/';
    if (name.size() > 1 && name[0] == '.' && name[1] == '/') name = name.substr(2);
    return name;
}

static bool SafeTarName(const std::string& name) {
    if (name.empty()) return false;
    if (name[0] == '/') return false;
    if (name.size() > 1 && name[1] == ':') return false;
    size_t start = 0;
    while (start <= name.size()) {
        size_t slash = name.find('/', start);
        std::string part = name.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        if (part == "..") return false;
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return true;
}

bool ExtractClaudeExeFromTgz(const std::wstring& tgzPath, const std::wstring& outPath,
                             size_t maxOut, std::wstring& error) {
    error.clear();
    std::vector<byte> gz;
    if (!ReadAllBytes(tgzPath, gz)) {
        error = W("读取 npm tarball 失败");
        return false;
    }
    std::vector<byte> tar;
    if (!GunzipBuffer(gz, tar, error)) return false;

    size_t p = 0;
    std::string longName;
    while (p + 512 <= tar.size()) {
        const byte* h = &tar[p];
        bool zero = true;
        for (size_t i = 0; i < 512; ++i) { if (h[i] != 0) { zero = false; break; } }
        if (zero) break;

        char type = (char)h[156];
        uint64_t size = TarSize((const char*)h + 124, 12);
        size_t data = p + 512;
        if (data + size > tar.size()) {
            error = W("tar 条目越界");
            return false;
        }

        if (type == 'L') {
            size_t n = 0;
            while (n < size && h[0] != 0 && ((const char*)&tar[data])[n] != '\0') ++n;
            longName.assign((const char*)&tar[data], n);
            p = data + ((size + 511) / 512) * 512;
            continue;
        }
        if (type == 'x' || type == 'g') {
            // PAX extended header; honour a simple "path=" record.
            std::string pax((const char*)&tar[data], (size_t)size);
            size_t q = 0;
            while (q < pax.size()) {
                size_t nl = pax.find('\n', q);
                if (nl == std::string::npos) nl = pax.size();
                std::string line = pax.substr(q, nl - q);
                size_t sp = line.find(' ');
                if (sp != std::string::npos) {
                    std::string kv = line.substr(sp + 1);
                    if (StartsWith(Utf8ToWide(kv), L"path=")) {
                        longName = kv.substr(5);
                    }
                }
                q = nl + 1;
            }
            p = data + ((size + 511) / 512) * 512;
            continue;
        }
        if (type != '0' && type != '\0') {
            p = data + ((size + 511) / 512) * 512;
            continue;
        }

        std::string name = TarName(h, NULL);
        if (!longName.empty()) { name = longName; longName.clear(); }
        if (!SafeTarName(name)) {
            error = W("tar 条目路径不安全: ") + Utf8ToWide(name);
            return false;
        }
        if (name == "package/claude.exe" || name == "package/bin/claude.exe") {
            if (size == 0 || size > maxOut) {
                error = W("claude.exe 大小异常");
                return false;
            }
            if (!WriteAllBytes(outPath, &tar[data], (size_t)size)) {
                error = W("写入 claude.exe 失败");
                return false;
            }
            LogOk(W("已从 npm tarball 解出 package/claude.exe (") + FormatBytes(size) + L")");
            return true;
        }
        p = data + ((size + 511) / 512) * 512;
    }
    error = W("npm tarball 中未找到 package/claude.exe");
    return false;
}

} // namespace cdi
