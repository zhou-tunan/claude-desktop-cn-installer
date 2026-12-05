#include "agent.h"
#include "hash.h"
#include "archive.h"
#include "vendor/picojson.h"
#include <algorithm>
#include <cstdlib>
#include <cwchar>

namespace cdi {

#ifndef PROCESSOR_ARCHITECTURE_ARM64
#define PROCESSOR_ARCHITECTURE_ARM64 12
#endif

static bool ParseJsonValue(const std::wstring& text, picojson::value& out, std::wstring& error) {
    std::string u8 = WideToUtf8(text);
    size_t a = u8.find_first_of("{[");
    if (a == std::string::npos) { error = W("响应不是 JSON"); return false; }
    size_t b = u8.find_last_of("}]");
    if (b == std::string::npos || b < a) { error = W("响应不是 JSON"); return false; }
    std::string json = u8.substr(a, b - a + 1);
    std::string err = picojson::parse(out, json);
    if (!err.empty()) {
        error = W("JSON 解析失败: ") + Utf8ToWide(err);
        return false;
    }
    return true;
}

static const picojson::value* Member(const picojson::object& o, const char* key) {
    picojson::object::const_iterator it = o.find(key);
    return it == o.end() ? NULL : &it->second;
}

static std::wstring StrMember(const picojson::object& o, const char* key) {
    const picojson::value* v = Member(o, key);
    if (!v || !v->is<std::string>()) return std::wstring();
    return Utf8ToWide(v->get<std::string>());
}

static double NumMember(const picojson::object& o, const char* key) {
    const picojson::value* v = Member(o, key);
    return (v && v->is<double>()) ? v->get<double>() : 0.0;
}

std::wstring GetNativeArch() {
    SYSTEM_INFO si;
    GetNativeSystemInfo(&si);
    if (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64) return L"arm64";
    if (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64) return L"x64";
    return L"x64";
}

std::wstring ArchPlatformKey(const std::wstring& arch) {
    return arch == L"arm64" ? L"win32-arm64" : L"win32-x64";
}

int CompareVersions(const std::wstring& a, const std::wstring& b) {
    std::wstring x = a, y = b;
    if (!x.empty() && (x[0] == L'v' || x[0] == L'V')) x = x.substr(1);
    if (!y.empty() && (y[0] == L'v' || y[0] == L'V')) y = y.substr(1);
    size_t ix = 0, iy = 0;
    for (int part = 0; part < 3; ++part) {
        while (ix < x.size() && !iswdigit(x[ix])) ++ix;
        while (iy < y.size() && !iswdigit(y[iy])) ++iy;
        long long vx = 0, vy = 0;
        while (ix < x.size() && iswdigit(x[ix])) { vx = vx * 10 + (x[ix] - L'0'); ++ix; }
        while (iy < y.size() && iswdigit(y[iy])) { vy = vy * 10 + (y[iy] - L'0'); ++iy; }
        if (vx < vy) return -1;
        if (vx > vy) return 1;
        while (ix < x.size() && x[ix] != L'.') ++ix;
        while (iy < y.size() && y[iy] != L'.') ++iy;
        if (ix < x.size()) ++ix;
        if (iy < y.size()) ++iy;
    }
    return 0;
}

static bool IsSemver(const std::wstring& s) {
    int dots = 0;
    bool digit = false;
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t c = s[i];
        if (c == L'.') { ++dots; continue; }
        if (c >= L'0' && c <= L'9') { digit = true; continue; }
        if (c == L'-' || c == L'+') break;
        return false;
    }
    return digit && dots >= 2;
}

bool ParseKernelManifestFromAsar(const std::vector<byte>& asar, const std::wstring& platform,
                                 KernelManifest& out, std::wstring& error) {
    out = KernelManifest();
    error.clear();
    if (asar.empty()) { error = W("app.asar 为空"); return false; }
    std::string text((const char*)&asar[0], asar.size());
    const std::string marker = "\"baseUrl\":\"https://downloads.claude.ai/claude-code-releases\"";
    size_t m = text.find(marker);
    if (m == std::string::npos) { error = W("app.asar 中未找到 claude-code 清单"); return false; }

    size_t parsePos = text.rfind("JSON.parse('", m);
    if (parsePos == std::string::npos) { error = W("未找到清单 JSON.parse"); return false; }
    size_t jsonStart = parsePos + strlen("JSON.parse('");
    size_t jsonEnd = text.find("')", m);
    if (jsonEnd == std::string::npos || jsonEnd <= jsonStart) { error = W("未找到清单 JSON 结尾"); return false; }
    std::string json = text.substr(jsonStart, jsonEnd - jsonStart);

    picojson::value v;
    std::string perr = picojson::parse(v, json);
    if (!perr.empty() || !v.is<picojson::object>()) {
        // Fallback: brace matching from the first '{'.
        size_t b = json.find('{');
        if (b == std::string::npos) { error = W("清单 JSON 无效"); return false; }
        int depth = 0;
        bool inStr = false, esc = false;
        size_t e = std::string::npos;
        for (size_t i = b; i < json.size(); ++i) {
            char c = json[i];
            if (inStr) {
                if (esc) esc = false;
                else if (c == '\\') esc = true;
                else if (c == '"') inStr = false;
            } else {
                if (c == '"') inStr = true;
                else if (c == '{') ++depth;
                else if (c == '}') { --depth; if (depth == 0) { e = i; break; } }
            }
        }
        if (e == std::string::npos) { error = W("清单 JSON 括号不匹配"); return false; }
        json = json.substr(b, e - b + 1);
        perr = picojson::parse(v, json);
        if (!perr.empty() || !v.is<picojson::object>()) {
            error = W("清单 JSON 解析失败: ") + Utf8ToWide(perr);
            return false;
        }
    }

    picojson::object root = v.get<picojson::object>();
    std::wstring version = StrMember(root, "version");
    const picojson::value* mf = Member(root, "manifest");
    if (!mf || !mf->is<picojson::object>()) { error = W("清单缺少 manifest"); return false; }
    picojson::object manifest = mf->get<picojson::object>();
    if (version.empty()) version = StrMember(manifest, "version");
    if (!IsSemver(version)) { error = W("清单版本号无效"); return false; }

    const picojson::value* plats = Member(manifest, "platforms");
    if (!plats || !plats->is<picojson::object>()) { error = W("清单缺少 platforms"); return false; }
    picojson::object platforms = plats->get<picojson::object>();
    std::string pkey = WideToUtf8(platform);
    picojson::object::const_iterator pit = platforms.find(pkey);
    if (pit == platforms.end() || !pit->second.is<picojson::object>()) {
        error = W("清单缺少平台: ") + platform;
        return false;
    }
    picojson::object po = pit->second.get<picojson::object>();
    std::wstring checksum = StrMember(po, "checksum");
    std::wstring binary = StrMember(po, "binary");
    double size = NumMember(po, "size");
    if (!IsHex64(checksum)) { error = W("清单 checksum 无效"); return false; }
    if (size <= 0) { error = W("清单 size 无效"); return false; }

    out.valid = true;
    out.version = version;
    out.checksum = ToLower(checksum);
    out.compressedSize = (uint64_t)size;
    out.binaryName = binary;
    LogInfo(W("内核清单: version=") + out.version + L", platform=" + platform +
            L", checksum=" + out.checksum.substr(0, 12) + L"..., size=" + FormatBytes(out.compressedSize));
    return true;
}

static std::wstring NpmRegistryBase() {
    return L"https://registry.npmmirror.com";
}

static bool GetJsonUrl(const std::wstring& url, const std::wstring& proxy,
                       std::atomic<bool>* cancel, picojson::value& out, std::wstring& error) {
    HttpResult r = HttpGetSmall(url, proxy, 32 * 1024 * 1024, cancel);
    if (!r.ok) {
        error = W("请求失败 HTTP ") + std::to_wstring(r.status) + L" " + r.error + L" " + url;
        return false;
    }
    return ParseJsonValue(Utf8ToWide(r.body), out, error);
}

static std::wstring GetNpmLatestVersion(const std::wstring& platform, const std::wstring& proxy,
                                        std::atomic<bool>* cancel, std::wstring& error) {
    std::wstring url = NpmRegistryBase() + L"/@anthropic-ai/claude-code-" + platform;
    picojson::value v;
    if (!GetJsonUrl(url, proxy, cancel, v, error)) return std::wstring();
    if (!v.is<picojson::object>()) { error = W("npm 元数据不是对象"); return std::wstring(); }
    picojson::object o = v.get<picojson::object>();
    const picojson::value* tags = Member(o, "dist-tags");
    if (!tags || !tags->is<picojson::object>()) { error = W("npm 元数据缺少 dist-tags"); return std::wstring(); }
    std::wstring latest = StrMember(tags->get<picojson::object>(), "latest");
    if (!IsSemver(latest)) { error = W("npm latest 版本无效"); return std::wstring(); }
    return latest;
}

static std::wstring GetGithubLatestVersion(const std::wstring& proxy, std::atomic<bool>* cancel,
                                           std::wstring& error) {
    std::wstring url = L"https://gh-proxy.org/https://api.github.com/repos/ProjectAILeap/claude-code-releases/releases?per_page=30";
    picojson::value v;
    if (!GetJsonUrl(url, proxy, cancel, v, error)) return std::wstring();
    if (!v.is<picojson::array>()) { error = W("GitHub releases 不是数组"); return std::wstring(); }
    picojson::array arr = v.get<picojson::array>();
    std::wstring best;
    for (size_t i = 0; i < arr.size(); ++i) {
        if (!arr[i].is<picojson::object>()) continue;
        picojson::object o = arr[i].get<picojson::object>();
        std::wstring tag = StrMember(o, "tag_name");
        if (tag.empty() || tag[0] != L'v') continue; // v2.x, not desktop-v
        std::wstring ver = tag.substr(1);
        if (!IsSemver(ver)) continue;
        if (best.empty() || CompareVersions(ver, best) > 0) best = ver;
    }
    if (best.empty()) error = W("GitHub releases 中没有 v2.x 版本");
    return best;
}

std::wstring GetLatestKernelVersion(const std::wstring& platform, const std::wstring& proxy,
                                    std::atomic<bool>* cancel, std::wstring& error) {
    error.clear();
    std::wstring v = GetNpmLatestVersion(platform, proxy, cancel, error);
    if (!v.empty()) {
        LogInfo(L"最新内核版本(npm): " + v);
        return v;
    }
    LogWarn(L"npm 最新版本查询失败，尝试 GitHub 镜像: " + error);
    std::wstring g = GetGithubLatestVersion(proxy, cancel, error);
    if (!g.empty()) LogInfo(L"最新内核版本(GitHub 镜像): " + g);
    return g;
}

std::wstring FetchGithubKernelSha256(const std::wstring& version, const std::wstring& platform,
                                     const std::wstring& proxy, std::atomic<bool>* cancel) {
    std::wstring v = version;
    if (!v.empty() && (v[0] == L'v' || v[0] == L'V')) v = v.substr(1);
    std::wstring url = L"https://gh-proxy.org/https://github.com/ProjectAILeap/claude-code-releases/releases/download/v" +
                       v + L"/sha256sums.txt";
    HttpResult r = HttpGetSmall(url, proxy, 1024 * 1024, cancel);
    if (!r.ok) {
        LogWarn(L"获取 GitHub sha256sums 失败: " + r.error);
        return std::wstring();
    }
    std::string text = r.body;
    std::string needle = "claude-" + WideToUtf8(v) + "-" + WideToUtf8(platform) + ".exe";
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        std::string line = text.substr(pos, nl - pos);
        if (line.find(needle) != std::string::npos) {
            size_t sp = line.find_first_of(" \t");
            if (sp != std::string::npos) {
                std::string hash = line.substr(0, sp);
                if (IsHex64(hash)) {
                    LogInfo(W("GitHub 原始 exe SHA-256: ") + Utf8ToWide(hash));
                    return Utf8ToWide(hash);
                }
            }
        }
        pos = nl + 1;
    }
    LogWarn(L"sha256sums 中未找到 " + Utf8ToWide(needle));
    return std::wstring();
}

struct NpmDist {
    bool ok;
    std::wstring tarball;
    std::wstring integrity;
    std::wstring shasum;
    NpmDist() : ok(false) {}
};

static bool GetNpmDist(const std::wstring& platform, const std::wstring& version,
                       const std::wstring& proxy, std::atomic<bool>* cancel, NpmDist& dist,
                       std::wstring& error) {
    dist = NpmDist();
    std::wstring url = NpmRegistryBase() + L"/@anthropic-ai/claude-code-" + platform + L"/" + version;
    picojson::value v;
    if (!GetJsonUrl(url, proxy, cancel, v, error)) return false;
    if (!v.is<picojson::object>()) { error = W("npm 版本元数据无效"); return false; }
    picojson::object o = v.get<picojson::object>();
    const picojson::value* d = Member(o, "dist");
    if (!d || !d->is<picojson::object>()) { error = W("npm 版本元数据缺少 dist"); return false; }
    picojson::object dd = d->get<picojson::object>();
    dist.tarball = StrMember(dd, "tarball");
    dist.integrity = StrMember(dd, "integrity");
    dist.shasum = StrMember(dd, "shasum");
    dist.ok = !dist.tarball.empty();
    if (!dist.ok) error = W("npm 元数据没有 tarball");
    return dist.ok;
}

static bool VerifyIntegrity(const std::wstring& path, const NpmDist& dist) {
    if (!dist.integrity.empty() && StartsWith(ToLower(dist.integrity), L"sha512-")) {
        std::vector<byte> digest;
        if (!HashFile(HashAlg::Sha512, path, digest)) return false;
        std::string b64 = Base64Encode(digest.empty() ? NULL : &digest[0], digest.size());
        std::string expect = WideToUtf8(dist.integrity.substr(7));
        return b64 == expect;
    }
    if (!dist.shasum.empty()) {
        std::wstring h = HashFileHex(HashAlg::Sha1, path);
        return _wcsicmp(h.c_str(), dist.shasum.c_str()) == 0;
    }
    return true;
}

static bool EnsureKernelBinary(const std::wstring& version, const std::wstring& platform,
                               const std::wstring& expectedSha, const std::wstring& cacheDir,
                               const std::wstring& proxy, DownloadProgressFn progress, void* user,
                               std::atomic<bool>* cancel, std::wstring& outPath, std::wstring& source,
                               std::wstring& error) {
    error.clear();
    source.clear();
    EnsureDirectory(cacheDir);
    outPath = JoinPath(cacheDir, L"kernel-" + version + L"-" + platform + L".exe");

    if (FileExists(outPath) && FileSize(outPath) > 100ULL * 1024 * 1024) {
        if (expectedSha.empty()) {
            LogInfo(L"命中内核缓存: " + outPath);
            source = L"cache";
            return true;
        }
        std::wstring have = HashFileHex(HashAlg::Sha256, outPath);
        if (_wcsicmp(have.c_str(), expectedSha.c_str()) == 0) {
            LogInfo(L"命中内核缓存(哈希匹配): " + outPath);
            source = L"cache";
            return true;
        }
        LogWarn(L"缓存内核哈希不匹配，重新下载");
        DeleteFileQuiet(outPath);
    }

    NpmDist dist;
    std::wstring npmErr;
    if (GetNpmDist(platform, version, proxy, cancel, dist, npmErr)) {
        std::wstring tgz = JoinPath(cacheDir, L"kernel-" + version + L"-" + platform + L".tgz");
        bool tgzOk = false;
        if (FileExists(tgz) && FileSize(tgz) > 1024 * 1024 && VerifyIntegrity(tgz, dist)) {
            tgzOk = true;
            LogInfo(L"命中 npm tarball 缓存");
        }
        if (!tgzOk) {
            LogInfo(W("下载 npm 内核包 ") + version + L" (" + platform + L")...");
            HttpResult r = HttpDownload(dist.tarball, tgz, proxy, progress, user, cancel);
            if (!r.ok) {
                npmErr = W("npm tarball 下载失败: ") + r.error;
            } else if (!VerifyIntegrity(tgz, dist)) {
                npmErr = W("npm tarball 完整性校验失败");
                DeleteFileQuiet(tgz);
            } else {
                tgzOk = true;
            }
        }
        if (tgzOk) {
            std::wstring tmp = outPath + L".new";
            std::wstring exErr;
            if (ExtractClaudeExeFromTgz(tgz, tmp, 600ULL * 1024 * 1024, exErr)) {
                std::wstring have = HashFileHex(HashAlg::Sha256, tmp);
                if (expectedSha.empty() || _wcsicmp(have.c_str(), expectedSha.c_str()) == 0) {
                    DeleteFileQuiet(outPath);
                    if (MoveFileExW(tmp.c_str(), outPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                        LogOk(W("内核就绪(npm): ") + outPath + L" sha256=" + have);
                        source = L"npm";
                        return true;
                    }
                    npmErr = W("移动内核文件失败");
                } else {
                    npmErr = W("npm 解出 exe 哈希不匹配，尝试 GitHub 原始文件");
                    LogWarn(npmErr);
                }
                DeleteFileQuiet(tmp);
            } else {
                npmErr = exErr;
            }
        }
    }
    LogWarn(L"npm 源失败: " + npmErr);

    // GitHub raw fallback.
    std::wstring v = version;
    if (!v.empty() && (v[0] == L'v' || v[0] == L'V')) v = v.substr(1);
    std::wstring url = L"https://gh-proxy.org/https://github.com/ProjectAILeap/claude-code-releases/releases/download/v" +
                       v + L"/claude-" + v + L"-" + platform + L".exe";
    std::wstring tmp = outPath + L".new";
    DeleteFileQuiet(tmp);
    LogInfo(W("下载 GitHub 镜像内核: ") + url);
    HttpResult r = HttpDownload(url, tmp, proxy, progress, user, cancel);
    if (!r.ok) {
        error = W("GitHub 镜像下载失败: ") + r.error;
        return false;
    }
    std::wstring have = HashFileHex(HashAlg::Sha256, tmp);
    if (!expectedSha.empty() && _wcsicmp(have.c_str(), expectedSha.c_str()) != 0) {
        error = W("GitHub 内核哈希不匹配: 期望 ") + expectedSha + L" 实际 " + have;
        DeleteFileQuiet(tmp);
        return false;
    }
    if (!expectedSha.empty())
        LogOk(W("GitHub 内核哈希校验通过: ") + have);
    else
        LogWarn(W("GitHub 内核无期望哈希，已记录: ") + have);
    DeleteFileQuiet(outPath);
    if (!MoveFileExW(tmp.c_str(), outPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = W("移动内核文件失败");
        DeleteFileQuiet(tmp);
        return false;
    }
    source = L"github";
    return true;
}

std::wstring FindClaudeUserDataDir(const std::wstring& packageFamilyName) {
    std::wstring local = GetLocalAppData();
    // 3P deployments (CC Switch / third-party inference) use:
    //   %LOCALAPPDATA%\Claude-3p
    // 1P consumer MSIX uses:
    //   %LOCALAPPDATA%\Claude-Data\<PackageFamilyName>
    // Prefer the 3P directory when it exists; CC Switch users need it.
    std::wstring alt = JoinPath(local, L"Claude-3p");
    if (DirectoryExists(alt)) return alt;
    std::wstring pkg3p = JoinPath(local, L"Packages\\" + packageFamilyName + L"\\LocalCache\\Local\\Claude-3p");
    if (DirectoryExists(pkg3p)) return pkg3p;
    std::wstring data = JoinPath(local, L"Claude-Data\\" + packageFamilyName);
    if (DirectoryExists(data)) return data;
    std::wstring roamingPkg = JoinPath(local, L"Packages\\" + packageFamilyName + L"\\LocalCache\\Roaming\\Claude");
    if (DirectoryExists(roamingPkg)) return roamingPkg;
    std::wstring roaming = GetEnvVar(L"APPDATA");
    if (!roaming.empty()) {
        std::wstring r = JoinPath(roaming, L"Claude-3p");
        if (DirectoryExists(r)) return r;
    }
    return data;
}

static std::wstring ReadMarker(const std::wstring& path) {
    std::vector<byte> b;
    if (!ReadAllBytes(path, b) || b.size() > 512) return std::wstring();
    std::string s((const char*)&b[0], b.size());
    return Trim(Utf8ToWide(s));
}

static bool MarkerEquals(const std::wstring& path, const std::wstring& checksum) {
    std::wstring m = ReadMarker(path);
    return _wcsicmp(m.c_str(), checksum.c_str()) == 0;
}

static bool CopyWithBackup(const std::wstring& src, const std::wstring& dst, std::wstring& error) {
    EnsureDirectory(DirNameOf(dst));
    if (FileExists(dst)) {
        std::wstring bak = dst + L".bak";
        DeleteFileQuiet(bak);
        if (!CopyFileW(dst.c_str(), bak.c_str(), FALSE)) {
            LogWarn(W("备份旧内核失败: ") + Win32ErrorText(GetLastError()));
        }
        DeleteFileQuiet(dst);
    }
    if (!CopyFileW(src.c_str(), dst.c_str(), FALSE)) {
        error = W("复制内核失败: ") + Win32ErrorText(GetLastError());
        return false;
    }
    return true;
}

bool InstallKernel(const KernelPlan& plan, const std::wstring& packageFamilyName,
                   const std::wstring& cacheDir, const std::wstring& proxy,
                   DownloadProgressFn progress, void* user, std::atomic<bool>* cancel,
                   KernelInstallResult& result) {
    result = KernelInstallResult();
    result.pinnedVersion = plan.pinnedVersion;
    result.latestVersion = plan.latestVersion;
    if (!IsSemver(plan.pinnedVersion) || !IsHex64(plan.pinnedChecksum)) {
        result.error = W("内核锁定版本/校验和无效");
        return false;
    }
    std::wstring platform = plan.platform.empty() ? ArchPlatformKey(GetNativeArch()) : plan.platform;
    std::wstring userData = FindClaudeUserDataDir(packageFamilyName);
    bool is3p = ContainsNoCase(userData, L"Claude-3p");
    std::wstring L = plan.latestVersion.empty() ? plan.pinnedVersion : plan.latestVersion;
    // 3P mode is pinned by the desktop's SDK wrapper; forcing a different
    // Claude Code build can break Cowork/Code sessions. Keep the official pin.
    bool force = plan.forceLatest && !is3p && CompareVersions(L, plan.pinnedVersion) > 0;
    if (plan.forceLatest && is3p)
        LogInfo(L"3P 模式：使用桌面锁定内核 " + plan.pinnedVersion + L"（不强制最新）");
    std::wstring deployVersion = force ? L : plan.pinnedVersion;
    result.forceMode = force;
    result.deployedVersion = deployVersion;
    result.checksum = plan.pinnedChecksum;

    LogInfo(W("内核计划: pinned=") + plan.pinnedVersion + L", latest=" + L +
            L", deploy=" + deployVersion + L", force=" + (force ? L"true" : L"false"));

    std::wstring shaPinned = FetchGithubKernelSha256(plan.pinnedVersion, platform, proxy, cancel);
    std::wstring shaDeploy = (deployVersion == plan.pinnedVersion)
                                 ? shaPinned
                                 : FetchGithubKernelSha256(deployVersion, platform, proxy, cancel);
    if (shaDeploy.empty()) LogWarn(L"未取得目标内核官方 SHA-256，将依赖 npm tarball 完整性/记录哈希");

    std::wstring pinnedPath, deployPath, srcPinned, srcDeploy, err;
    if (force) {
        if (!EnsureKernelBinary(plan.pinnedVersion, platform, shaPinned, cacheDir, proxy,
                                progress, user, cancel, pinnedPath, srcPinned, err)) {
            LogWarn(L"官方锁定内核备份下载失败（回退能力受限）: " + err);
        }
    }
    if (!EnsureKernelBinary(deployVersion, platform, shaDeploy, cacheDir, proxy,
                            progress, user, cancel, deployPath, srcDeploy, err)) {
        result.error = err;
        return false;
    }
    result.source = srcDeploy;
    if (FileExists(deployPath)) result.bytes = FileSize(deployPath);

    if (!EnsureDirectory(userData)) {
        result.error = W("无法创建 Claude 用户数据目录: ") + userData;
        return false;
    }
    std::wstring storage = JoinPath(userData, L"claude-code");
    std::wstring versionDir = JoinPath(storage, plan.pinnedVersion);
    std::wstring buildDir = JoinPath(versionDir, plan.pinnedChecksum.substr(0, 12));
    std::wstring target = JoinPath(buildDir, L"claude.exe");
    std::wstring marker = JoinPath(buildDir, L".verified");
    if (!EnsureDirectory(buildDir)) {
        result.error = W("无法创建内核目录: ") + buildDir;
        return false;
    }

    bool markerOk = MarkerEquals(marker, plan.pinnedChecksum);
    bool targetOk = FileExists(target) && FileSize(target) > 100ULL * 1024 * 1024;
    if (markerOk && targetOk) {
        bool matchesDeploy = true;
        if (force && !shaDeploy.empty()) {
            std::wstring have = HashFileHex(HashAlg::Sha256, target);
            matchesDeploy = _wcsicmp(have.c_str(), shaDeploy.c_str()) == 0;
        } else if (force) {
            matchesDeploy = FileSize(target) == FileSize(deployPath);
        }
        if (matchesDeploy) {
            LogOk(L"内核已就绪，无需重复部署: " + target);
            result.ok = true;
            result.targetPath = target;
            result.fellBack = false;
            return true;
        }
    }

    if (!CopyWithBackup(deployPath, target, err)) {
        result.error = err;
        return false;
    }
    std::string m8 = WideToUtf8(plan.pinnedChecksum);
    if (!AtomicWriteFile(marker, m8.data(), m8.size())) {
        result.error = W("写入 .verified 失败");
        return false;
    }

    std::wstring have = HashFileHex(HashAlg::Sha256, target);
    if (!shaDeploy.empty() && _wcsicmp(have.c_str(), shaDeploy.c_str()) != 0) {
        result.error = W("部署后内核哈希不匹配: 期望 ") + shaDeploy + L" 实际 " + have;
        return false;
    }
    LogOk(W("内核部署完成: ") + target + L" (deployed=" + deployVersion +
          L", pinned=" + plan.pinnedVersion + L", marker=" + plan.pinnedChecksum.substr(0, 12) + L")");
    result.ok = true;
    result.targetPath = target;
    return true;
}

bool RestorePinnedKernel(const KernelPlan& plan, const std::wstring& packageFamilyName,
                         const std::wstring& cacheDir, const std::wstring& proxy,
                         std::atomic<bool>* cancel, KernelInstallResult& result) {
    result = KernelInstallResult();
    result.pinnedVersion = plan.pinnedVersion;
    result.latestVersion = plan.latestVersion;
    std::wstring platform = plan.platform.empty() ? ArchPlatformKey(GetNativeArch()) : plan.platform;
    std::wstring sha = FetchGithubKernelSha256(plan.pinnedVersion, platform, proxy, cancel);
    std::wstring path, src, err;
    if (!EnsureKernelBinary(plan.pinnedVersion, platform, sha, cacheDir, proxy, NULL, NULL,
                            cancel, path, src, err)) {
        result.error = err;
        return false;
    }
    std::wstring userData = FindClaudeUserDataDir(packageFamilyName);
    std::wstring buildDir = JoinPath(JoinPath(JoinPath(userData, L"claude-code"),
                                              plan.pinnedVersion),
                                     plan.pinnedChecksum.substr(0, 12));
    std::wstring target = JoinPath(buildDir, L"claude.exe");
    std::wstring marker = JoinPath(buildDir, L".verified");
    if (!EnsureDirectory(buildDir) || !CopyWithBackup(path, target, err)) {
        result.error = err.empty() ? W("恢复官方内核失败") : err;
        return false;
    }
    std::string m8 = WideToUtf8(plan.pinnedChecksum);
    if (!AtomicWriteFile(marker, m8.data(), m8.size())) {
        result.error = W("写入 .verified 失败");
        return false;
    }
    result.ok = true;
    result.fellBack = true;
    result.deployedVersion = plan.pinnedVersion;
    result.checksum = plan.pinnedChecksum;
    result.targetPath = target;
    result.source = src;
    LogOk(L"已恢复官方锁定内核: " + target);
    return true;
}

bool DownloadKernelBinaries(const KernelPlan& plan, const std::wstring& cacheDir,
                            const std::wstring& proxy, DownloadProgressFn progress, void* user,
                            std::atomic<bool>* cancel, std::wstring& pinnedPath,
                            std::wstring& deployPath, std::wstring& error) {
    error.clear();
    pinnedPath.clear();
    deployPath.clear();
    std::wstring platform = plan.platform.empty() ? ArchPlatformKey(GetNativeArch()) : plan.platform;
    std::wstring L = plan.latestVersion.empty() ? plan.pinnedVersion : plan.latestVersion;
    bool force = plan.forceLatest && CompareVersions(L, plan.pinnedVersion) > 0;
    std::wstring deployVersion = force ? L : plan.pinnedVersion;
    std::wstring shaP = FetchGithubKernelSha256(plan.pinnedVersion, platform, proxy, cancel);
    std::wstring shaD = (deployVersion == plan.pinnedVersion)
                            ? shaP
                            : FetchGithubKernelSha256(deployVersion, platform, proxy, cancel);
    std::wstring src;
    if (force) {
        if (!EnsureKernelBinary(plan.pinnedVersion, platform, shaP, cacheDir, proxy,
                                progress, user, cancel, pinnedPath, src, error)) {
            LogWarn(L"官方锁定内核下载失败: " + error);
            pinnedPath.clear();
        }
    }
    if (!EnsureKernelBinary(deployVersion, platform, shaD, cacheDir, proxy,
                            progress, user, cancel, deployPath, src, error)) {
        return false;
    }
    return true;
}

} // namespace cdi
