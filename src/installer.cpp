#include "installer.h"
#include "appx.h"
#include "archive.h"
#include "net.h"
#include "hash.h"
#include "vendor/picojson.h"
#include <algorithm>
#include <cstring>

namespace cdi {

const wchar_t* StageName(Stage stage) {
    switch (stage) {
        case Stage::Check: return L"环境检查";
        case Stage::Manifest: return L"获取最新版本";
        case Stage::DownloadMsix: return L"下载桌面版";
        case Stage::VerifyMsix: return L"校验安装包";
        case Stage::ParseMsix: return L"解析内核清单";
        case Stage::InstallMsix: return L"安装桌面版";
        case Stage::ResolveKernel: return L"确定内核版本";
        case Stage::DownloadKernel: return L"下载内核";
        case Stage::DeployKernel: return L"部署内核";
        case Stage::Finalize: return L"收尾";
        case Stage::Done: return L"完成";
        case Stage::Failed: return L"失败";
        case Stage::Cancelled: return L"已取消";
        default: return L"准备中";
    }
}

static void Emit(const InstallCallbacks& cb, Stage stage, int overall, int stagePercent,
                 const std::wstring& title, const std::wstring& detail,
                 uint64_t done = 0, uint64_t total = 0, double speed = 0, double eta = -1) {
    if (!cb.progress) return;
    ProgressInfo p;
    p.stage = stage;
    p.overall = std::max(0, std::min(100, overall));
    p.stagePercent = std::max(0, std::min(100, stagePercent));
    p.title = title;
    p.detail = detail;
    p.done = done;
    p.total = total;
    p.speed = speed;
    p.eta = eta;
    cb.progress(p, cb.user);
}

struct DlCtx {
    const InstallCallbacks* cb;
    Stage stage;
    int base;
    int span;
    std::wstring label;
};

static void DlProgress(const DownloadProgressInfo& info, void* user) {
    DlCtx* c = static_cast<DlCtx*>(user);
    int pct = info.total ? (int)((info.downloaded * 100) / info.total) : 0;
    pct = std::max(0, std::min(100, pct));
    int overall = c->base + (pct * c->span) / 100;
    Emit(*c->cb, c->stage, overall, pct, c->label,
         FormatBytes(info.downloaded) + L" / " +
             (info.total ? FormatBytes(info.total) : std::wstring(L"未知")) +
             L"  " + FormatSpeed((uint64_t)info.bytesPerSecond),
         info.downloaded, info.total, info.bytesPerSecond, info.etaSeconds);
}

static bool ParseJson(const std::wstring& text, picojson::value& out, std::wstring& error) {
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

static const picojson::value* JMember(const picojson::object& o, const char* key) {
    picojson::object::const_iterator it = o.find(key);
    return it == o.end() ? NULL : &it->second;
}

static std::wstring JStr(const picojson::object& o, const char* key) {
    const picojson::value* v = JMember(o, key);
    if (!v || !v->is<std::string>()) return std::wstring();
    return Utf8ToWide(v->get<std::string>());
}

static double JNum(const picojson::object& o, const char* key) {
    const picojson::value* v = JMember(o, key);
    return (v && v->is<double>()) ? v->get<double>() : 0.0;
}

struct MirrorInfo {
    bool ok;
    std::wstring version;
    std::wstring sha256;
    std::wstring assetName;
    std::wstring releaseTag;
    uint64_t contentLength;
    MirrorInfo() : ok(false), contentLength(0) {}
};

static bool ParseMirrorManifest(const std::wstring& text, const std::wstring& archKey,
                                MirrorInfo& out, std::wstring& error) {
    picojson::value v;
    if (!ParseJson(text, v, error)) return false;
    if (!v.is<picojson::object>()) { error = W("manifest 不是对象"); return false; }
    picojson::object root = v.get<picojson::object>();
    std::wstring releaseTag = JStr(root, "releaseTag");
    const picojson::value* sources = JMember(root, "sources");
    if (!sources || !sources->is<picojson::object>()) { error = W("manifest 缺少 sources"); return false; }
    const picojson::value* win = JMember(sources->get<picojson::object>(), "windows");
    if (!win || !win->is<picojson::object>()) { error = W("manifest 缺少 sources.windows"); return false; }
    std::string key = WideToUtf8(archKey);
    const picojson::value* a = JMember(win->get<picojson::object>(), key.c_str());
    if (!a || !a->is<picojson::object>()) { error = W("manifest 缺少架构: ") + archKey; return false; }
    picojson::object o = a->get<picojson::object>();
    out.version = JStr(o, "version");
    out.sha256 = JStr(o, "sha256");
    out.assetName = JStr(o, "assetName");
    out.contentLength = (uint64_t)JNum(o, "contentLength");
    out.releaseTag = releaseTag;
    if (out.version.empty() || !IsHex64(out.sha256)) {
        error = W("manifest 版本/哈希无效");
        return false;
    }
    out.ok = true;
    return true;
}

static bool FetchMirrorManifest(const std::wstring& archKey, const std::wstring& proxy,
                                std::atomic<bool>* cancel, MirrorInfo& out, std::wstring& error) {
    wchar_t ts[32];
    swprintf(ts, 32, L"%llu", (unsigned long long)GetTickCount64());
    std::wstring urls[2] = {
        std::wstring(L"https://claudeapp.agentsmirror.com/latest/manifest?ts=") + ts,
        std::wstring(L"https://claudeapp-r2.agentsmirror.com/latest/manifest?ts=") + ts
    };
    std::wstring lastErr;
    for (int i = 0; i < 2; ++i) {
        HttpResult r = HttpGetSmall(urls[i], proxy, 8 * 1024 * 1024, cancel);
        if (!r.ok) {
            lastErr = W("HTTP ") + std::to_wstring(r.status) + L" " + r.error;
            continue;
        }
        MirrorInfo mi;
        std::wstring pe;
        if (ParseMirrorManifest(Utf8ToWide(r.body), archKey, mi, pe)) {
            out = mi;
            LogOk(W("最新桌面版本: ") + out.version + L" sha256=" + out.sha256.substr(0, 12) + L"...");
            return true;
        }
        lastErr = pe;
    }
    error = W("获取镜像 manifest 失败: ") + lastErr;
    return false;
}

static bool DownloadMsix(const MirrorInfo& mi, const std::wstring& arch,
                         const std::wstring& cacheDir, const std::wstring& proxy,
                         const InstallCallbacks& cb, std::atomic<bool>* cancel,
                         std::wstring& outPath, std::wstring& error) {
    error.clear();
    EnsureDirectory(cacheDir);
    outPath = JoinPath(cacheDir, L"Claude-" + mi.version + L"-win-" + arch + L".msix");
    if (FileExists(outPath) && FileSize(outPath) > 100ULL * 1024 * 1024) {
        std::wstring have = HashFileHex(HashAlg::Sha256, outPath);
        if (_wcsicmp(have.c_str(), mi.sha256.c_str()) == 0) {
            LogOk(L"命中 MSIX 缓存: " + outPath);
            Emit(cb, Stage::DownloadMsix, 40, 100, StageName(Stage::DownloadMsix),
                 L"使用已缓存的安装包");
            return true;
        }
        LogWarn(L"缓存 MSIX 哈希不匹配，删除");
        DeleteFileQuiet(outPath);
    }

    std::vector<std::wstring> urls;
    urls.push_back(L"https://claudeapp.agentsmirror.com/latest/win-" + arch);
    urls.push_back(L"https://claudeapp-r2.agentsmirror.com/latest/win-" + arch);
    if (!mi.releaseTag.empty() && !mi.assetName.empty()) {
        urls.push_back(L"https://gh-proxy.org/https://github.com/Wangnov/claude-app-mirror/releases/download/" +
                       mi.releaseTag + L"/" + mi.assetName);
    }
    urls.push_back(L"https://api.anthropic.com/api/desktop/win32/" + arch + L"/msix/latest/redirect");

    std::wstring lastErr;
    for (size_t i = 0; i < urls.size(); ++i) {
        if (cancel && cancel->load()) { error = W("已取消"); return false; }
        LogInfo(W("下载 MSIX 源 ") + std::to_wstring(i + 1) + L": " + urls[i]);
        DlCtx ctx = {&cb, Stage::DownloadMsix, 7, 33, L"下载 Claude Desktop 安装包"};
        HttpResult r = HttpDownload(urls[i], outPath, proxy, DlProgress, &ctx, cancel);
        if (!r.ok) {
            lastErr = r.error;
            LogWarn(L"MSIX 下载失败: " + r.error);
            continue;
        }
        std::wstring have = HashFileHex(HashAlg::Sha256, outPath);
        if (_wcsicmp(have.c_str(), mi.sha256.c_str()) != 0) {
            lastErr = W("SHA-256 不匹配");
            LogWarn(W("MSIX SHA-256 不匹配: 期望 ") + mi.sha256 + L" 实际 " + have);
            DeleteFileQuiet(outPath);
            continue;
        }
        LogOk(W("MSIX 校验通过: ") + have);
        return true;
    }
    error = W("所有 MSIX 下载源失败: ") + lastErr;
    return false;
}

static std::wstring XmlDecode(const std::string& s) {
    std::wstring out = Utf8ToWide(s);
    const struct { const wchar_t* ent; wchar_t ch; } ents[] = {
        {L"&quot;", L'"'}, {L"&amp;", L'&'}, {L"&lt;", L'<'}, {L"&gt;", L'>'}, {L"&apos;", L'\''}
    };
    for (size_t i = 0; i < sizeof(ents) / sizeof(ents[0]); ++i) {
        std::wstring from = ents[i].ent;
        std::wstring to(1, ents[i].ch);
        size_t p = 0;
        while ((p = out.find(from, p)) != std::wstring::npos) {
            out.replace(p, from.size(), to);
            p += to.size();
        }
    }
    return out;
}

static bool XmlAttr(const std::string& xml, const std::string& tag, const char* attr,
                    std::wstring& out) {
    size_t t = xml.find(tag);
    if (t == std::string::npos) return false;
    size_t gt = xml.find('>', t);
    if (gt == std::string::npos) return false;
    std::string seg = xml.substr(t, gt - t);
    std::string key(attr);
    size_t p = 0;
    while ((p = seg.find(key, p)) != std::string::npos) {
        size_t q = p + key.size();
        while (q < seg.size() && (seg[q] == ' ' || seg[q] == '\t')) ++q;
        if (q >= seg.size() || seg[q] != '=') { p += key.size(); continue; }
        ++q;
        while (q < seg.size() && (seg[q] == ' ' || seg[q] == '\t')) ++q;
        if (q >= seg.size() || (seg[q] != '"' && seg[q] != '\'')) { p += key.size(); continue; }
        char quote = seg[q++];
        size_t e = seg.find(quote, q);
        if (e == std::string::npos) return false;
        out = XmlDecode(seg.substr(q, e - q));
        return true;
    }
    return false;
}

struct MsixIdentity {
    std::wstring name;
    std::wstring publisher;
    std::wstring version;
    std::wstring arch;
};

static bool ParseMsixIdentity(const std::vector<byte>& xml, MsixIdentity& id, std::wstring& error) {
    std::string s((const char*)&xml[0], xml.size());
    if (!XmlAttr(s, "<Identity", "Name", id.name) ||
        !XmlAttr(s, "<Identity", "Publisher", id.publisher) ||
        !XmlAttr(s, "<Identity", "Version", id.version) ||
        !XmlAttr(s, "<Identity", "ProcessorArchitecture", id.arch)) {
        error = W("AppxManifest.xml 缺少 Identity 属性");
        return false;
    }
    if (_wcsicmp(id.name.c_str(), L"Claude") != 0) {
        error = W("MSIX 包名不是 Claude: ") + id.name;
        return false;
    }
    if (!ContainsNoCase(id.publisher, L"Anthropic")) {
        error = W("MSIX 发布者不是 Anthropic: ") + id.publisher;
        return false;
    }
    LogInfo(W("MSIX 身份: ") + id.name + L" " + id.version + L" " + id.arch);
    return true;
}

static bool LoadKernelManifestFromInstalled(const PackageInfo& p, const std::wstring& platform,
                                            KernelManifest& km, std::wstring& error) {
    if (!p.installed || p.installLocation.empty()) {
        error = W("未安装或安装路径为空");
        return false;
    }
    std::wstring candidates[2] = {
        JoinPath(p.installLocation, L"app\\resources\\app.asar"),
        JoinPath(p.installLocation, L"resources\\app.asar")
    };
    for (int i = 0; i < 2; ++i) {
        if (!FileExists(candidates[i])) continue;
        std::vector<byte> asar;
        if (!ReadAllBytes(candidates[i], asar)) continue;
        std::wstring e;
        if (ParseKernelManifestFromAsar(asar, platform, km, e)) {
            LogOk(W("从已安装 app.asar 读取内核清单: ") + candidates[i]);
            return true;
        }
        error = e;
    }
    if (error.empty()) error = W("未找到已安装的 app.asar");
    return false;
}

static bool CheckCancel(std::atomic<bool>* cancel, std::wstring& error) {
    if (cancel && cancel->load()) { error = W("已取消"); return false; }
    return true;
}

bool RunInstall(const InstallOptions& options, const InstallCallbacks& callbacks,
                InstallSummary& summary, std::wstring& error) {
    summary = InstallSummary();
    error.clear();

    std::wstring arch = GetNativeArch();
    std::wstring platform = ArchPlatformKey(arch);
    std::wstring archKey = (arch == L"arm64") ? L"arm64" : L"x64";

    Emit(callbacks, Stage::Check, 0, 0, StageName(Stage::Check), L"检查系统环境…");
    LogInfo(W("开始安装: arch=") + arch + L", platform=" + platform +
            L", forceLatest=" + (options.forceLatest ? L"true" : L"false"));

    if (arch != L"x64" && arch != L"arm64") {
        error = W("不支持的 CPU 架构");
        Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
        return false;
    }
    uint64_t freeBytes = GetFreeDiskSpaceBytes(GetLocalAppData());
    if (freeBytes < 3ULL * 1024 * 1024 * 1024) {
        error = W("磁盘空间不足，至少需要 3GB，可用: ") + FormatBytes(freeBytes);
        Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
        return false;
    }

    std::wstring baseDir = JoinPath(GetLocalAppData(), L"ClaudeInstallerCN");
    std::wstring cacheDir = JoinPath(baseDir, L"cache");
    std::wstring msixDir = JoinPath(cacheDir, L"msix");
    std::wstring kernelDir = JoinPath(cacheDir, L"kernel");
    if (!EnsureDirectory(msixDir) || !EnsureDirectory(kernelDir)) {
        error = W("无法创建缓存目录");
        Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
        return false;
    }

    std::wstring qerr;
    PackageInfo installed = QueryClaudePackage(&qerr);
    if (installed.installed) {
        LogInfo(W("已安装 Claude Desktop: ") + installed.version + L" " + installed.packageFamilyName);
        summary.desktopInstalled = true;
        summary.desktopVersion = installed.version;
    } else {
        LogInfo(L"未检测到 Claude Desktop 安装");
    }

    if (!CheckCancel(options.cancel, error)) {
        Emit(callbacks, Stage::Cancelled, 0, 0, StageName(Stage::Cancelled), error);
        return false;
    }

    // Fetch the latest mirror manifest (unless a local MSIX is used and the
    // manifest is unreachable).
    Emit(callbacks, Stage::Manifest, 4, 0, StageName(Stage::Manifest), L"获取国内镜像最新版本…");
    MirrorInfo mi;
    std::wstring manifestErr;
    bool haveManifest = FetchMirrorManifest(archKey, options.proxy, options.cancel, mi, manifestErr);
    if (!haveManifest) {
        LogWarn(manifestErr);
        if (options.localMsix.empty()) {
            error = manifestErr;
            Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
            return false;
        }
    }
    Emit(callbacks, Stage::Manifest, 7, 100, StageName(Stage::Manifest),
         haveManifest ? (L"最新桌面版本: " + mi.version) : L"使用本地安装包");

    // Determine MSIX path and kernel manifest.
    std::wstring msixPath;
    KernelManifest km;
    bool haveKm = false;

    if (!options.localMsix.empty()) {
        if (!FileExists(options.localMsix)) {
            error = W("本地 MSIX 不存在: ") + options.localMsix;
            Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
            return false;
        }
        msixPath = options.localMsix;
        summary.msixPath = msixPath;
        Emit(callbacks, Stage::VerifyMsix, 40, 0, StageName(Stage::VerifyMsix), L"校验本地安装包…");
        std::wstring h = HashFileHex(HashAlg::Sha256, msixPath);
        if (haveManifest && _wcsicmp(h.c_str(), mi.sha256.c_str()) != 0) {
            if (!options.allowUntrustedLocalMsix) {
                error = W("本地 MSIX SHA-256 与镜像清单不一致；如确认来源可信，请允许本地包");
                Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
                return false;
            }
            LogWarn(W("本地 MSIX 哈希与清单不一致，用户已允许: ") + h);
        } else if (haveManifest) {
            LogOk(L"本地 MSIX SHA-256 校验通过");
        }
    } else if (options.repairAgentOnly && installed.installed) {
        if (LoadKernelManifestFromInstalled(installed, platform, km, error)) {
            haveKm = true;
            LogInfo(L"修复模式: 使用已安装的 app.asar，不重新下载 MSIX");
        } else {
            LogWarn(L"无法读取已安装 app.asar，回退到下载 MSIX: " + error);
        }
    }

    if (!haveKm && msixPath.empty()) {
        if (!CheckCancel(options.cancel, error)) {
            Emit(callbacks, Stage::Cancelled, 0, 0, StageName(Stage::Cancelled), error);
            return false;
        }
        Emit(callbacks, Stage::DownloadMsix, 7, 0, StageName(Stage::DownloadMsix), L"准备下载最新安装包…");
        if (!DownloadMsix(mi, arch, msixDir, options.proxy, callbacks, options.cancel, msixPath, error)) {
            Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
            return false;
        }
        summary.msixPath = msixPath;
    }

    if (!msixPath.empty()) {
        Emit(callbacks, Stage::VerifyMsix, 40, 100, StageName(Stage::VerifyMsix), L"安装包 SHA-256 已校验");
        Emit(callbacks, Stage::ParseMsix, 45, 0, StageName(Stage::ParseMsix), L"解析 MSIX 身份与内核清单…");
        ZipReader zip;
        std::wstring zerr;
        if (!zip.Open(msixPath, zerr)) {
            error = zerr;
            Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
            return false;
        }
        std::vector<byte> xml;
        if (!zip.ExtractSuffix(L"AppxManifest.xml", 1024 * 1024, xml, zerr)) {
            error = W("读取 AppxManifest.xml 失败: ") + zerr;
            Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
            return false;
        }
        MsixIdentity id;
        if (!ParseMsixIdentity(xml, id, zerr)) {
            error = zerr;
            Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
            return false;
        }
        if (!(id.arch == L"neutral" || _wcsicmp(id.arch.c_str(), arch.c_str()) == 0)) {
            error = W("MSIX 架构不匹配: ") + id.arch;
            Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
            return false;
        }
        summary.desktopVersion = id.version;

        std::vector<byte> asar;
        if (!zip.ExtractSuffix(L"resources/app.asar", 512ULL * 1024 * 1024, asar, zerr)) {
            error = W("读取 app.asar 失败: ") + zerr;
            Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
            return false;
        }
        std::wstring kmErr;
        if (!ParseKernelManifestFromAsar(asar, platform, km, kmErr)) {
            error = W("无法确定内核版本: ") + kmErr;
            Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
            return false;
        }
        haveKm = true;
        Emit(callbacks, Stage::ParseMsix, 48, 100, StageName(Stage::ParseMsix),
             L"锁定内核 " + km.version);
    }
    if (!haveKm) {
        error = W("无法确定内核锁定版本，请启动一次 Claude 后重试");
        Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
        return false;
    }

    summary.pinnedVersion = km.version;
    summary.checksum = km.checksum;

    // Install/update desktop if needed.
    PackageInfo package = installed;
    if (!options.downloadOnly) {
        bool needInstall = !installed.installed;
        if (installed.installed && haveManifest) {
            int cmp = CompareVersions(installed.version, mi.version);
            if (cmp < 0) needInstall = true;
            else if (cmp > 0) {
                LogInfo(L"已安装版本高于镜像版本，不降级");
                needInstall = false;
            } else {
                LogInfo(L"已安装版本与镜像一致，跳过安装");
            }
        }
        if (options.repairAgentOnly && installed.installed) needInstall = false;
        if (needInstall) {
            if (IsClaudeRunning()) {
                error = W("Claude Desktop 正在运行，请完全退出后重试");
                Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
                return false;
            }
            Emit(callbacks, Stage::InstallMsix, 50, 0, StageName(Stage::InstallMsix),
                 L"安装 Claude Desktop（可能需要几分钟）…");
            std::wstring ierr;
            AppxInstallResult ir = InstallClaudeMsix(msixPath, options.allUsers, options.cancel);
            package = ir.package;
            if (!ir.ok) {
                error = ir.error.empty() ? W("MSIX 安装失败") : ir.error;
                Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
                return false;
            }
            if (!ir.error.empty()) LogWarn(ir.error);
            if (!package.installed) {
                package = QueryClaudePackage(&ierr);
            }
            std::wstring identErr;
            if (!IsPackageIdentityTrusted(package, &identErr)) {
                error = identErr;
                Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
                return false;
            }
            summary.desktopInstalled = true;
            summary.desktopUpdated = true;
            summary.desktopVersion = package.version;
            Emit(callbacks, Stage::InstallMsix, 62, 100, StageName(Stage::InstallMsix),
                 L"Claude Desktop " + package.version + L" 已安装");
        } else {
            summary.desktopInstalled = true;
            Emit(callbacks, Stage::InstallMsix, 62, 100, StageName(Stage::InstallMsix),
                 installed.installed ? (L"已安装 " + installed.version) : L"跳过安装");
        }
    }
    summary.packageFamilyName = package.packageFamilyName;
    if (!options.downloadOnly && package.packageFamilyName.empty()) {
        error = W("无法确定 Claude 包族名");
        Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
        return false;
    }

    // Resolve latest kernel.
    Emit(callbacks, Stage::ResolveKernel, 63, 0, StageName(Stage::ResolveKernel), L"查询最新内核版本…");
    std::wstring lerr;
    std::wstring latest = GetLatestKernelVersion(platform, options.proxy, options.cancel, lerr);
    if (latest.empty()) {
        LogWarn(L"无法查询最新内核，使用桌面锁定版本: " + lerr);
        latest = km.version;
    }
    if (CompareVersions(latest, km.version) < 0) latest = km.version;
    summary.latestVersion = latest;
    KernelPlan plan;
    plan.pinnedVersion = km.version;
    plan.pinnedChecksum = km.checksum;
    plan.latestVersion = latest;
    plan.platform = platform;
    plan.forceLatest = options.forceLatest;
    summary.forceMode = options.forceLatest && CompareVersions(latest, km.version) > 0;
    Emit(callbacks, Stage::ResolveKernel, 65, 100, StageName(Stage::ResolveKernel),
         L"桌面锁定 " + km.version + L"，最新 " + latest);

    if (options.downloadOnly) {
        Emit(callbacks, Stage::DownloadKernel, 66, 0, StageName(Stage::DownloadKernel), L"下载内核到缓存…");
        DlCtx kctx = {&callbacks, Stage::DownloadKernel, 66, 24, L"下载内核"};
        std::wstring pinnedPath, deployPath, kerr;
        if (!DownloadKernelBinaries(plan, kernelDir, options.proxy, DlProgress, &kctx,
                                    options.cancel, pinnedPath, deployPath, kerr)) {
            error = kerr;
            Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
            return false;
        }
        summary.kernelPath = deployPath;
        summary.deployedVersion = plan.forceLatest ? latest : km.version;
        summary.kernelInstalled = false;
        Emit(callbacks, Stage::Done, 100, 100, StageName(Stage::Done), L"下载完成");
        LogOk(L"仅下载完成: MSIX=" + msixPath + L", kernel=" + deployPath);
        return true;
    }

    Emit(callbacks, Stage::DownloadKernel, 66, 0, StageName(Stage::DownloadKernel), L"下载/校验内核…");
    DlCtx kctx = {&callbacks, Stage::DownloadKernel, 66, 24, L"下载内核"};
    KernelInstallResult kr;
    if (!InstallKernel(plan, package.packageFamilyName, kernelDir, options.proxy,
                       DlProgress, &kctx, options.cancel, kr)) {
        error = kr.error.empty() ? W("内核部署失败") : kr.error;
        Emit(callbacks, Stage::Failed, 0, 0, StageName(Stage::Failed), error);
        return false;
    }
    summary.kernelInstalled = true;
    summary.forceMode = kr.forceMode;
    summary.fellBack = kr.fellBack;
    summary.deployedVersion = kr.deployedVersion;
    summary.kernelPath = kr.targetPath;
    summary.source = kr.source;
    Emit(callbacks, Stage::DeployKernel, 92, 100, StageName(Stage::DeployKernel),
         L"内核 " + kr.deployedVersion + L" 已部署");

    // Finalize.
    Emit(callbacks, Stage::Finalize, 96, 0, StageName(Stage::Finalize), L"创建快捷方式/收尾…");
    std::wstring aumid;
    if (options.createShortcut) {
        std::wstring serr;
        if (CreateClaudeDesktopShortcut(package, &aumid, &serr)) {
            summary.aumid = aumid;
            summary.shortcutPath = L"Desktop\\Claude Desktop.lnk";
            LogOk(L"已创建桌面快捷方式");
        } else {
            LogWarn(L"创建快捷方式失败: " + serr);
        }
    }
    if (summary.aumid.empty()) summary.aumid = package.packageFamilyName + L"!Claude";
    if (options.launchAfter) {
        std::wstring lerr2;
        if (LaunchClaude(summary.aumid, &lerr2)) LogOk(L"已启动 Claude Desktop");
        else LogWarn(lerr2);
    }
    Emit(callbacks, Stage::Done, 100, 100, StageName(Stage::Done), L"安装完成");
    LogOk(W("全部完成: desktop=") + summary.desktopVersion + L", pinned=" + summary.pinnedVersion +
          L", latest=" + summary.latestVersion + L", deployed=" + summary.deployedVersion +
          L", force=" + (summary.forceMode ? L"true" : L"false") + L", kernel=" + summary.kernelPath);
    return true;
}

} // namespace cdi
