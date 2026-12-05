#pragma once
#include "common.h"

namespace cdi {

struct PackageInfo {
    bool installed;
    std::wstring name;
    std::wstring version;
    std::wstring packageFullName;
    std::wstring packageFamilyName;
    std::wstring installLocation;
    std::wstring publisher;
    std::wstring status;
    std::wstring signatureKind;
    std::wstring aumid;

    PackageInfo() : installed(false) {}
};

struct AppxInstallResult {
    bool ok;
    bool registerPending;
    PackageInfo package;
    std::wstring error;
    std::wstring output;

    AppxInstallResult() : ok(false), registerPending(false) {}
};

PackageInfo QueryClaudePackage(std::wstring* error = NULL);
AppxInstallResult InstallClaudeMsix(const std::wstring& msixPath, bool allUsers,
                                    std::atomic<bool>* cancel);
bool CreateClaudeDesktopShortcut(const PackageInfo& package, std::wstring* aumidOut,
                                 std::wstring* error);
bool LaunchClaude(const std::wstring& aumid, std::wstring* error);
bool IsClaudeRunning();
bool IsPackageIdentityTrusted(const PackageInfo& p, std::wstring* error);

std::wstring RunPowerShellScript(const std::wstring& script, DWORD timeoutMs,
                                 std::wstring* stderrOut, DWORD* exitCode);

} // namespace cdi
