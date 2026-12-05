// Console test harness for the installer pipeline.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <cstdio>
#include <string>
#include "installer.h"
#include "hash.h"
#include "net.h"
#include "agent.h"

using namespace cdi;

static void ConsoleOut(const std::wstring& s) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(h, &mode)) {
        DWORD w = 0;
        WriteConsoleW(h, s.c_str(), (DWORD)s.size(), &w, NULL);
    } else {
        std::string u8 = WideToUtf8(s);
        DWORD w = 0;
        WriteFile(h, u8.data(), (DWORD)u8.size(), &w, NULL);
    }
}

static void LogCb(LogLevel level, const std::wstring& line, void*) {
    (void)level;
    ConsoleOut(line + L"\r\n");
}

static void ProgressCb(const ProgressInfo& p, void*) {
    wchar_t buf[512];
    swprintf(buf, 512, L"[%3d%%] %-10ls %3d%%  %ls  %ls\r\n",
             p.overall, StageName(p.stage), p.stagePercent,
             p.detail.c_str(), p.title.c_str());
    ConsoleOut(buf);
}

static bool SelfTest() {
    bool ok = true;
    std::wstring h = HashHex(HashAlg::Sha256, "abc", 3);
    bool shaOk = h == L"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    ConsoleOut(std::wstring(L"SHA256(abc): ") + (shaOk ? L"OK" : L"FAIL") + L"\r\n");
    ok = ok && shaOk;

    const char* src = "hello-base64";
    std::vector<byte> raw(src, src + strlen(src));
    std::string b64 = Base64Encode(raw.empty() ? NULL : &raw[0], raw.size());
    std::vector<byte> back;
    bool b64Ok = Base64Decode(b64, back) && back.size() == raw.size() &&
                 memcmp(&back[0], &raw[0], raw.size()) == 0;
    ConsoleOut(std::wstring(L"Base64 roundtrip: ") + (b64Ok ? L"OK" : L"FAIL") + L"\r\n");
    ok = ok && b64Ok;

    bool cmpOk = CompareVersions(L"2.1.335", L"2.1.337") < 0 &&
                 CompareVersions(L"2.1.337", L"2.1.337") == 0 &&
                 CompareVersions(L"2.1.337", L"2.1.335") > 0;
    ConsoleOut(std::wstring(L"CompareVersions: ") + (cmpOk ? L"OK" : L"FAIL") + L"\r\n");
    ok = ok && cmpOk;

    ConsoleOut(L"Arch: " + GetNativeArch() + L"\r\n");
    return ok;
}

int wmain(int argc, wchar_t** argv) {
    std::wstring logDir = JoinPath(GetLocalAppData(), L"ClaudeInstallerCN\\logs");
    EnsureDirectory(logDir);
    std::wstring logPath = JoinPath(logDir, L"cli-" + TimestampForFile() + L".log");
    Logger::Instance().SetLogFile(logPath);
    Logger::Instance().SetCallback(LogCb, NULL);
    LogInfo(L"日志: " + logPath);

    InstallOptions opt;
    bool selfTest = false;
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--download-only") opt.downloadOnly = true;
        else if (a == L"--repair-agent") opt.repairAgentOnly = true;
        else if (a == L"--no-force-latest") opt.forceLatest = false;
        else if (a == L"--all-users") opt.allUsers = true;
        else if (a == L"--allow-untrusted-local-msix") opt.allowUntrustedLocalMsix = true;
        else if (a == L"--no-shortcut") opt.createShortcut = false;
        else if (a == L"--launch") opt.launchAfter = true;
        else if (a == L"--self-test") selfTest = true;
        else if (a == L"--msix" && i + 1 < argc) opt.localMsix = argv[++i];
        else if (a == L"--proxy" && i + 1 < argc) opt.proxy = argv[++i];
        else if (a == L"--agent" && i + 1 < argc) opt.localKernel = argv[++i];
    }

    if (selfTest) {
        int rc = SelfTest() ? 0 : 1;
        ConsoleOut(L"\r\nself-test exit=" + std::to_wstring(rc) + L"\r\n");
        return rc;
    }

    std::wstring proxyNorm, proxyErr;
    if (!NormalizeHttpProxy(opt.proxy, proxyNorm, proxyErr)) {
        ConsoleOut(L"代理错误: " + proxyErr + L"\r\n");
        return 2;
    }
    opt.proxy = proxyNorm;
    if (!opt.proxy.empty()) LogInfo(L"使用代理: " + opt.proxy);

    InstallCallbacks cb;
    cb.progress = ProgressCb;
    cb.user = NULL;
    InstallSummary summary;
    std::wstring err;
    bool ok = RunInstall(opt, cb, summary, err);
    ConsoleOut(L"\r\n========================================\r\n");
    if (!ok) {
        ConsoleOut(L"安装失败: " + err + L"\r\n");
        return 1;
    }
    ConsoleOut(L"完成\r\n");
    ConsoleOut(L"桌面版本: " + summary.desktopVersion + L"\r\n");
    ConsoleOut(L"锁定内核: " + summary.pinnedVersion + L"\r\n");
    ConsoleOut(L"最新内核: " + summary.latestVersion + L"\r\n");
    ConsoleOut(L"实际部署: " + summary.deployedVersion + L"\r\n");
    ConsoleOut(L"强制最新: " + std::wstring(summary.forceMode ? L"是" : L"否") + L"\r\n");
    ConsoleOut(L"内核路径: " + summary.kernelPath + L"\r\n");
    ConsoleOut(L"包族名: " + summary.packageFamilyName + L"\r\n");
    ConsoleOut(L"AUMID: " + summary.aumid + L"\r\n");
    return 0;
}
