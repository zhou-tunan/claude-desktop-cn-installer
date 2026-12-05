#include "appx.h"
#include "vendor/picojson.h"
#include <shellapi.h>
#include <tlhelp32.h>
#include <cstring>

#ifndef PROCESS_QUERY_LIMITED_INFORMATION
#define PROCESS_QUERY_LIMITED_INFORMATION 0x1000
#endif

namespace cdi {

static std::wstring EncodePowerShell(const std::wstring& script) {
    std::vector<byte> bytes(script.size() * 2 + 2);
    for (size_t i = 0; i < script.size(); ++i) {
        bytes[i * 2] = (byte)(script[i] & 0xFF);
        bytes[i * 2 + 1] = (byte)((script[i] >> 8) & 0xFF);
    }
    return Utf8ToWide(Base64Encode(&bytes[0], script.size() * 2));
}

std::wstring RunPowerShellScript(const std::wstring& script, DWORD timeoutMs,
                                 std::wstring* stderrOut, DWORD* exitCode) {
    if (stderrOut) stderrOut->clear();
    if (exitCode) *exitCode = (DWORD)-1;
    std::wstring ps = GetSystem32Path(L"WindowsPowerShell\\v1.0\\powershell.exe");
    if (!FileExists(ps)) {
        if (stderrOut) *stderrOut = W("未找到 powershell.exe");
        return std::wstring();
    }
    std::wstring encoded = EncodePowerShell(script);
    std::wstring cmd = QuoteArg(ps) +
        L" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -OutputFormat Text -EncodedCommand " + encoded;
    std::string out, err;
    DWORD code = 0;
    bool ok = RunChildProcess(cmd, L"", &out, &err, timeoutMs, &code, true);
    if (stderrOut) *stderrOut = Utf8ToWide(err);
    if (exitCode) *exitCode = code;
    if (!ok) return std::wstring();
    std::wstring wout = Utf8ToWide(out);
    if (wout.empty() && !out.empty()) wout = Utf8ToWide(out);
    return wout;
}

static std::string JsonString(const picojson::object& o, const char* key) {
    picojson::object::const_iterator it = o.find(key);
    if (it == o.end() || !it->second.is<std::string>()) return std::string();
    return it->second.get<std::string>();
}

static bool JsonBool(const picojson::object& o, const char* key) {
    picojson::object::const_iterator it = o.find(key);
    if (it == o.end() || !it->second.is<bool>()) return false;
    return it->second.get<bool>();
}

static bool ParseJsonObject(const std::wstring& text, picojson::object& out, std::wstring& error) {
    std::string u8 = WideToUtf8(text);
    size_t a = u8.find('{');
    size_t b = u8.rfind('}');
    if (a == std::string::npos || b == std::string::npos || b < a) {
        error = W("PowerShell 未返回 JSON");
        return false;
    }
    std::string json = u8.substr(a, b - a + 1);
    picojson::value v;
    std::string err = picojson::parse(v, json);
    if (!err.empty() || !v.is<picojson::object>()) {
        error = W("PowerShell JSON 解析失败: ") + Utf8ToWide(err);
        return false;
    }
    out = v.get<picojson::object>();
    return true;
}

static void FillPackage(const picojson::object& o, PackageInfo& p) {
    p.name = Utf8ToWide(JsonString(o, "name"));
    p.version = Utf8ToWide(JsonString(o, "version"));
    p.packageFamilyName = Utf8ToWide(JsonString(o, "pfn"));
    p.packageFullName = Utf8ToWide(JsonString(o, "full"));
    p.installLocation = Utf8ToWide(JsonString(o, "location"));
    p.publisher = Utf8ToWide(JsonString(o, "publisher"));
    p.status = Utf8ToWide(JsonString(o, "status"));
    p.signatureKind = Utf8ToWide(JsonString(o, "sig"));
    p.installed = true;
}

PackageInfo QueryClaudePackage(std::wstring* error) {
    if (error) error->clear();
    const wchar_t* script =
        LR"PS(
[Console]::OutputEncoding=[Text.Encoding]::UTF8
$ErrorActionPreference='Stop'
try {
  $p = Get-AppxPackage -Name 'Claude' | Where-Object { $_.Name -notlike '*ClaudeCode*' } | Sort-Object Version -Descending | Select-Object -First 1
  if ($p) {
    [pscustomobject]@{
      ok=$true; installed=$true; name=$p.Name; version=$p.Version.ToString();
      pfn=$p.PackageFamilyName; full=$p.PackageFullName; location=$p.InstallLocation;
      publisher=$p.Publisher; status="$($p.Status)"; sig="$($p.SignatureKind)"
    } | ConvertTo-Json -Compress
  } else {
    [pscustomobject]@{ ok=$true; installed=$false } | ConvertTo-Json -Compress
  }
} catch {
  [pscustomobject]@{ ok=$false; installed=$false; error=$_.Exception.Message } | ConvertTo-Json -Compress
  exit 1
}
)PS";
    std::wstring se;
    DWORD code = 0;
    std::wstring text = RunPowerShellScript(script, 30000, &se, &code);
    picojson::object o;
    std::wstring perr;
    if (!ParseJsonObject(text, o, perr)) {
        if (error) *error = perr + L" " + se;
        return PackageInfo();
    }
    if (!JsonBool(o, "ok")) {
        if (error) *error = Utf8ToWide(JsonString(o, "error"));
        return PackageInfo();
    }
    PackageInfo p;
    if (JsonBool(o, "installed")) FillPackage(o, p);
    return p;
}

bool IsPackageIdentityTrusted(const PackageInfo& p, std::wstring* error) {
    if (!p.installed) {
        if (error) *error = W("未检测到已安装的 Claude Desktop");
        return false;
    }
    if (_wcsicmp(p.name.c_str(), L"Claude") != 0) {
        if (error) *error = W("包名不是 Claude: ") + p.name;
        return false;
    }
    if (!ContainsNoCase(p.publisher, L"Anthropic")) {
        if (error) *error = W("发布者不是 Anthropic: ") + p.publisher;
        return false;
    }
    if (!StartsWith(p.packageFamilyName, L"Claude_")) {
        if (error) *error = W("包族名异常: ") + p.packageFamilyName;
        return false;
    }
    return true;
}

AppxInstallResult InstallClaudeMsix(const std::wstring& msixPath, bool allUsers,
                                    std::atomic<bool>* cancel) {
    AppxInstallResult result;
    (void)cancel;
    (void)allUsers;
    std::string pathUtf8 = WideToUtf8(msixPath);
    std::string b64 = Base64Encode(pathUtf8.data(), pathUtf8.size());
    // Paths are passed as base64 so no PowerShell string interpolation is possible.
    std::wstring script =
        LR"PS(
[Console]::OutputEncoding=[Text.Encoding]::UTF8
$ErrorActionPreference='Stop'
$path=[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String(')PS" + Utf8ToWide(b64) + LR"PS('))
if (-not (Test-Path -LiteralPath $path)) { throw 'MSIX 文件不存在' }
$provision=''
try {
  Add-AppxProvisionedPackage -Online -PackagePath $path -SkipLicense -Regions all -ErrorAction Stop | Out-Null
  $provision='ok'
} catch {
  $provision=$_.Exception.Message
}
$installError=''
try {
  Add-AppxPackage -Path $path -ErrorAction Stop
} catch {
  $installError=$_.Exception.Message
}
$p = Get-AppxPackage -Name 'Claude' | Where-Object { $_.Name -notlike '*ClaudeCode*' } | Sort-Object Version -Descending | Select-Object -First 1
$o = [ordered]@{ ok=$true; installed=($p -ne $null); error=$installError; provision=$provision }
if ($p) {
  $o.name=$p.Name; $o.version=$p.Version.ToString(); $o.pfn=$p.PackageFamilyName;
  $o.full=$p.PackageFullName; $o.location=$p.InstallLocation; $o.publisher=$p.Publisher;
  $o.status="$($p.Status)"; $o.sig="$($p.SignatureKind)"
}
$o | ConvertTo-Json -Compress
if ($installError -ne '' -and $p -eq $null) { exit 1 }
)PS";
    std::wstring se;
    DWORD code = 0;
    std::wstring text = RunPowerShellScript(script, 15 * 60 * 1000, &se, &code);
    result.output = text + L"\n" + se;
    picojson::object o;
    std::wstring perr;
    if (!ParseJsonObject(text, o, perr)) {
        result.error = perr + L" " + se;
        return result;
    }
    if (!JsonBool(o, "ok")) {
        result.error = Utf8ToWide(JsonString(o, "error"));
        return result;
    }
    result.error = Utf8ToWide(JsonString(o, "error"));
    std::wstring provision = Utf8ToWide(JsonString(o, "provision"));
    if (JsonBool(o, "installed")) FillPackage(o, result.package);
    if (!result.package.installed) {
        result.registerPending = true;
        if (_wcsicmp(provision.c_str(), L"ok") == 0)
            result.error = W("程序包已预置，但当前用户尚未注册；请注销并重新登录后再次运行安装器");
        else
            result.error = result.error.empty() ? W("MSIX 安装后未检测到当前用户注册") : result.error;
        return result;
    }
    std::wstring identErr;
    if (!IsPackageIdentityTrusted(result.package, &identErr)) {
        result.error = identErr;
        return result;
    }
    if (code != 0 && !result.error.empty()) {
        // A stale package may still be usable; keep the error but report installed.
        result.ok = true;
        return result;
    }
    result.ok = true;
    return result;
}

bool CreateClaudeDesktopShortcut(const PackageInfo& package, std::wstring* aumidOut,
                                 std::wstring* error) {
    if (error) error->clear();
    if (aumidOut) aumidOut->clear();
    if (!package.installed || package.packageFamilyName.empty()) {
        if (error) *error = W("包未安装，无法创建快捷方式");
        return false;
    }
    // PFN is alphanumeric/underscore; reject anything else before embedding it.
    for (size_t i = 0; i < package.packageFamilyName.size(); ++i) {
        wchar_t c = package.packageFamilyName[i];
        if (!((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') ||
              (c >= L'0' && c <= L'9') || c == L'_')) {
            if (error) *error = W("包族名包含意外字符");
            return false;
        }
    }
    std::wstring script =
        LR"PS(
[Console]::OutputEncoding=[Text.Encoding]::UTF8
$ErrorActionPreference='Stop'
try {
  $pfn=')PS" + package.packageFamilyName + LR"PS('
  $a = Get-StartApps | Where-Object { $_.AppID -like "*$pfn*" } | Select-Object -First 1
  if ($a) { $aumid=$a.AppID } else { $aumid="$pfn!Claude" }
  $desktop=[Environment]::GetFolderPath('Desktop')
  $lnk=Join-Path $desktop 'Claude Desktop.lnk'
  $ws=New-Object -ComObject WScript.Shell
  $s=$ws.CreateShortcut($lnk)
  $s.TargetPath="shell:AppsFolder\$aumid"
  $s.Description='Claude Desktop'
  $s.Save()
  [pscustomobject]@{ok=$true;aumid=$aumid;path=$lnk} | ConvertTo-Json -Compress
} catch {
  [pscustomobject]@{ok=$false;error=$_.Exception.Message} | ConvertTo-Json -Compress
  exit 1
}
)PS";
    std::wstring se;
    DWORD code = 0;
    std::wstring text = RunPowerShellScript(script, 30000, &se, &code);
    picojson::object o;
    std::wstring perr;
    if (!ParseJsonObject(text, o, perr)) {
        if (error) *error = perr + L" " + se;
        return false;
    }
    if (!JsonBool(o, "ok")) {
        if (error) *error = Utf8ToWide(JsonString(o, "error"));
        return false;
    }
    if (aumidOut) *aumidOut = Utf8ToWide(JsonString(o, "aumid"));
    return true;
}

bool LaunchClaude(const std::wstring& aumid, std::wstring* error) {
    if (error) error->clear();
    if (aumid.empty()) {
        if (error) *error = W("AUMID 为空");
        return false;
    }
    std::wstring target = L"shell:AppsFolder\\" + aumid;
    SHELLEXECUTEINFOW sei;
    ZeroMemory(&sei, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"open";
    sei.lpFile = target.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&sei)) {
        if (sei.hProcess) CloseHandle(sei.hProcess);
        return true;
    }
    DWORD e = GetLastError();
    std::wstring explorer = GetSystem32Path(L"explorer.exe");
    std::wstring cmd = QuoteArg(explorer) + L" " + QuoteArg(target);
    std::string out, err;
    DWORD code = 0;
    if (RunChildProcess(cmd, L"", &out, &err, 15000, &code, false) && code == 0) return true;
    if (error) *error = W("启动 Claude 失败: ") + Win32ErrorText(e);
    return false;
}

bool IsClaudeRunning() {
    // Only the desktop app blocks replacement of its package/binary. The
    // Claude Code CLI is also called claude.exe, so check the image path.
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe;
    ZeroMemory(&pe, sizeof(pe));
    pe.dwSize = sizeof(pe);
    bool found = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"claude.exe") != 0) continue;
            HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
            if (hp) {
                wchar_t path[MAX_PATH * 2];
                DWORD n = (DWORD)(sizeof(path) / sizeof(path[0]));
                if (QueryFullProcessImageNameW(hp, 0, path, &n)) {
                    std::wstring p(path, n);
                    if (ContainsNoCase(p, L"WindowsApps") || ContainsNoCase(p, L"AnthropicClaude")) {
                        found = true;
                    }
                } else if (wcscmp(pe.szExeFile, L"Claude.exe") == 0) {
                    found = true;
                }
                CloseHandle(hp);
            } else if (wcscmp(pe.szExeFile, L"Claude.exe") == 0) {
                found = true;
            }
            if (found) break;
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

} // namespace cdi
