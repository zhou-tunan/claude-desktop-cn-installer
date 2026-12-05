#include "common.h"
#include <shlobj.h>
#include <tlhelp32.h>
#include <sstream>
#include <algorithm>
#include <cwctype>
#include <cstring>
#include <cstdlib>

namespace cdi {

// ---------------- encoding ----------------
std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), NULL, 0);
    if (n <= 0) n = MultiByteToWideChar(CP_ACP, 0, s.data(), (int)s.size(), NULL, 0);
    if (n <= 0) return std::wstring();
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), &out[0], n);
    return out;
}

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), NULL, 0, NULL, NULL);
    if (n <= 0) return std::string();
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n, NULL, NULL);
    return out;
}

static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string Base64Encode(const void* data, size_t size) {
    const byte* p = static_cast<const byte*>(data);
    std::string out;
    out.reserve(((size + 2) / 3) * 4);
    size_t i = 0;
    while (i + 3 <= size) {
        unsigned v = (p[i] << 16) | (p[i + 1] << 8) | p[i + 2];
        out.push_back(kB64[(v >> 18) & 63]);
        out.push_back(kB64[(v >> 12) & 63]);
        out.push_back(kB64[(v >> 6) & 63]);
        out.push_back(kB64[v & 63]);
        i += 3;
    }
    if (i < size) {
        unsigned v = p[i] << 16;
        if (i + 1 < size) v |= p[i + 1] << 8;
        out.push_back(kB64[(v >> 18) & 63]);
        out.push_back(kB64[(v >> 12) & 63]);
        out.push_back(i + 1 < size ? kB64[(v >> 6) & 63] : '=');
        out.push_back('=');
    }
    return out;
}

static int B64Value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

bool Base64Decode(const std::string& text, std::vector<byte>& out) {
    out.clear();
    int val = 0, bits = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (c == '=') break;
        int v = B64Value(c);
        if (v < 0) {
            if (c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
            return false;
        }
        val = (val << 6) | v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back((byte)((val >> bits) & 0xFF));
        }
    }
    return true;
}

std::wstring HexEncode(const void* data, size_t size) {
    static const wchar_t* hex = L"0123456789abcdef";
    const byte* p = static_cast<const byte*>(data);
    std::wstring out;
    out.reserve(size * 2);
    for (size_t i = 0; i < size; ++i) {
        out.push_back(hex[p[i] >> 4]);
        out.push_back(hex[p[i] & 15]);
    }
    return out;
}

// ---------------- strings ----------------
std::wstring ToLower(std::wstring s) {
    for (size_t i = 0; i < s.size(); ++i) s[i] = (wchar_t)towlower(s[i]);
    return s;
}

bool StartsWith(const std::wstring& s, const std::wstring& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

bool EndsWith(const std::wstring& s, const std::wstring& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool ContainsNoCase(const std::wstring& s, const std::wstring& needle) {
    if (needle.empty()) return true;
    std::wstring a = ToLower(s), b = ToLower(needle);
    return a.find(b) != std::wstring::npos;
}

std::wstring Trim(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && iswspace(s[a])) ++a;
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::wstring FormatBytes(uint64_t bytes) {
    wchar_t buf[64];
    const wchar_t* unit = L"B";
    double v = (double)bytes;
    if (v >= 1024.0 * 1024.0 * 1024.0) { v /= 1024.0 * 1024.0 * 1024.0; unit = L"GB"; }
    else if (v >= 1024.0 * 1024.0) { v /= 1024.0 * 1024.0; unit = L"MB"; }
    else if (v >= 1024.0) { v /= 1024.0; unit = L"KB"; }
    swprintf(buf, 64, (v >= 100.0 || unit[0] == L'B') ? L"%.0f %s" : L"%.1f %s", v, unit);
    return buf;
}

std::wstring FormatSpeed(uint64_t bytesPerSec) {
    return FormatBytes(bytesPerSec) + L"/s";
}

std::wstring FormatEta(double seconds) {
    if (seconds < 0 || seconds > 3600.0 * 24) return L"--";
    int s = (int)(seconds + 0.5);
    wchar_t buf[64];
    if (s >= 3600) swprintf(buf, 64, L"%d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
    else swprintf(buf, 64, L"%02d:%02d", s / 60, s % 60);
    return buf;
}

// ---------------- paths / files ----------------
std::wstring GetExePath() {
    std::wstring buf(32768, L'\0');
    DWORD n = GetModuleFileNameW(NULL, &buf[0], (DWORD)buf.size());
    if (n == 0) return std::wstring();
    buf.resize(n);
    return buf;
}

std::wstring GetExeDir() {
    return DirNameOf(GetExePath());
}

std::wstring GetLocalAppData() {
    wchar_t buf[MAX_PATH * 2];
    if (SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, NULL, SHGFP_TYPE_CURRENT, buf) == S_OK)
        return buf;
    std::wstring env = GetEnvVar(L"LOCALAPPDATA");
    return env;
}

std::wstring GetTempDir() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetTempPathW((DWORD)(sizeof(buf) / sizeof(buf[0])), buf);
    if (n == 0) return GetLocalAppData();
    std::wstring s(buf, n);
    return s;
}

std::wstring JoinPath(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    std::wstring out = a;
    wchar_t last = out[out.size() - 1];
    if (last != L'\\' && last != L'/') out.push_back(L'\\');
    size_t i = 0;
    while (i < b.size() && (b[i] == L'\\' || b[i] == L'/')) ++i;
    out.append(b, i, b.size() - i);
    return out;
}

std::wstring FileNameOf(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? path : path.substr(p + 1);
}

std::wstring DirNameOf(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    if (p == std::wstring::npos) return std::wstring();
    if (p == 0) return path.substr(0, 1);
    return path.substr(0, p);
}

bool EnsureDirectory(const std::wstring& path) {
    if (path.empty()) return false;
    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) return true;
    std::wstring parent = DirNameOf(path);
    if (!parent.empty() && parent != path && !EnsureDirectory(parent)) return false;
    if (CreateDirectoryW(path.c_str(), NULL)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

bool FileExists(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool DirectoryExists(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

uint64_t FileSize(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return 0;
    return ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
}

bool ReadAllBytes(const std::wstring& path, std::vector<byte>& out) {
    out.clear();
    Handle f(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL,
                         OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL));
    if (!f.valid()) return false;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(f.Get(), &sz)) return false;
    if (sz.QuadPart < 0 || sz.QuadPart > (LONGLONG)1024 * 1024 * 1024) return false;
    out.resize((size_t)sz.QuadPart);
    size_t done = 0;
    while (done < out.size()) {
        DWORD chunk = (DWORD)std::min<size_t>(out.size() - done, 4 * 1024 * 1024);
        DWORD got = 0;
        if (!ReadFile(f.Get(), &out[done], chunk, &got, NULL) || got == 0) return false;
        done += got;
    }
    return true;
}

bool WriteAllBytes(const std::wstring& path, const void* data, size_t size) {
    Handle f(CreateFileW(path.c_str(), GENERIC_WRITE, 0, NULL,
                         CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL));
    if (!f.valid()) return false;
    const byte* p = static_cast<const byte*>(data);
    size_t done = 0;
    while (done < size) {
        DWORD chunk = (DWORD)std::min<size_t>(size - done, 4 * 1024 * 1024);
        DWORD wrote = 0;
        if (!WriteFile(f.Get(), p + done, chunk, &wrote, NULL) || wrote == 0) return false;
        done += wrote;
    }
    return FlushFileBuffers(f.Get()) != FALSE;
}

bool AtomicWriteFile(const std::wstring& path, const void* data, size_t size) {
    std::wstring tmp = path + L".tmp." + std::to_wstring((unsigned long)GetCurrentProcessId());
    if (!WriteAllBytes(tmp, data, size)) { DeleteFileQuiet(tmp); return false; }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileQuiet(tmp);
        return false;
    }
    return true;
}

bool DeleteFileQuiet(const std::wstring& path) {
    if (DeleteFileW(path.c_str())) return true;
    DWORD e = GetLastError();
    return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
}

bool DeleteTreeQuiet(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return true;
    if (!(attr & FILE_ATTRIBUTE_DIRECTORY) || (attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
        return DeleteFileQuiet(path);
    }
    std::wstring pattern = JoinPath(path, L"*");
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring child = JoinPath(path, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) DeleteTreeQuiet(child);
            else DeleteFileQuiet(child);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return RemoveDirectoryW(path.c_str()) != FALSE || GetLastError() == ERROR_FILE_NOT_FOUND;
}

uint64_t GetFreeDiskSpaceBytes(const std::wstring& path) {
    ULARGE_INTEGER freeBytes = {0}, total = {0}, totalFree = {0};
    if (!GetDiskFreeSpaceExW(path.c_str(), &freeBytes, &total, &totalFree)) return 0;
    return freeBytes.QuadPart;
}

std::wstring GetEnvVar(const wchar_t* name) {
    DWORD n = GetEnvironmentVariableW(name, NULL, 0);
    if (n == 0) return std::wstring();
    std::wstring out(n, L'\0');
    DWORD got = GetEnvironmentVariableW(name, &out[0], n);
    if (got == 0) return std::wstring();
    out.resize(got);
    return out;
}

std::wstring Win32ErrorText(DWORD code) {
    wchar_t* msg = NULL;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                 FORMAT_MESSAGE_IGNORE_INSERTS,
                             NULL, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                             (LPWSTR)&msg, 0, NULL);
    std::wstring out;
    if (n && msg) out.assign(msg, n);
    if (msg) LocalFree(msg);
    while (!out.empty() && (out[out.size() - 1] == L'\r' || out[out.size() - 1] == L'\n' || out[out.size() - 1] == L' '))
        out.resize(out.size() - 1);
    wchar_t buf[32];
    swprintf(buf, 32, L" (0x%08X)", (unsigned)code);
    return out + buf;
}

static std::wstring Timestamp(const wchar_t* fmt) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t buf[64];
    swprintf(buf, 64, fmt, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

std::wstring TimestampForFile() { return Timestamp(L"%04d%02d%02d-%02d%02d%02d"); }
std::wstring TimestampForLog() { return Timestamp(L"%02d:%02d:%02d"); }

Error Error::FromWin32(const std::wstring& what, DWORD code) {
    return Error((int)code, what + L": " + Win32ErrorText(code));
}

// ---------------- logger ----------------
Logger& Logger::Instance() {
    static Logger logger;
    return logger;
}

Logger::Logger() : cb_(NULL), user_(NULL) {}

void Logger::SetLogFile(const std::wstring& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    path_ = path;
    if (!path_.empty()) {
        EnsureDirectory(DirNameOf(path_));
        HANDLE h = CreateFileW(path_.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, NULL,
                               OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER sz;
            if (GetFileSizeEx(h, &sz) && sz.QuadPart == 0) {
                const byte bom[3] = {0xEF, 0xBB, 0xBF};
                DWORD w = 0;
                WriteFile(h, bom, 3, &w, NULL);
            }
            CloseHandle(h);
        }
    }
}

void Logger::SetCallback(LogCallback cb, void* user) {
    std::lock_guard<std::mutex> lock(mutex_);
    cb_ = cb;
    user_ = user;
}

void Logger::Write(LogLevel level, const std::wstring& text) {
    const wchar_t* tag = L"INFO";
    switch (level) {
        case LogLevel::Debug: tag = L"DEBUG"; break;
        case LogLevel::Ok: tag = L"OK"; break;
        case LogLevel::Warn: tag = L"WARN"; break;
        case LogLevel::Error: tag = L"ERROR"; break;
        default: tag = L"INFO"; break;
    }
    std::wstring line = L"[" + TimestampForLog() + L"] [" + tag + L"] " + text;
    LogCallback cb = NULL;
    void* user = NULL;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cb = cb_;
        user = user_;
        if (!path_.empty()) {
            std::string u8 = WideToUtf8(line + L"\r\n");
            HANDLE h = CreateFileW(path_.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, NULL,
                                   OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (h != INVALID_HANDLE_VALUE) {
                DWORD wrote = 0;
                WriteFile(h, u8.data(), (DWORD)u8.size(), &wrote, NULL);
                CloseHandle(h);
            }
        }
    }
    if (cb) cb(level, line, user);
}

void Logger::WriteF(LogLevel level, const wchar_t* fmt, ...) {
    wchar_t buf[4096];
    va_list ap;
    va_start(ap, fmt);
    vswprintf(buf, 4096, fmt, ap);
    va_end(ap);
    Write(level, buf);
}

void LogInfo(const std::wstring& t) { Logger::Instance().Write(LogLevel::Info, t); }
void LogOk(const std::wstring& t) { Logger::Instance().Write(LogLevel::Ok, t); }
void LogWarn(const std::wstring& t) { Logger::Instance().Write(LogLevel::Warn, t); }
void LogError(const std::wstring& t) { Logger::Instance().Write(LogLevel::Error, t); }
void LogDebug(const std::wstring& t) { Logger::Instance().Write(LogLevel::Debug, t); }

// ---------------- child processes ----------------
std::wstring QuoteArg(const std::wstring& arg) {
    if (arg.empty()) return L"\"\"";
    bool need = false;
    for (size_t i = 0; i < arg.size(); ++i) {
        if (arg[i] == L' ' || arg[i] == L'\t' || arg[i] == L'"') { need = true; break; }
    }
    if (!need) return arg;
    std::wstring out = L"\"";
    size_t backslashes = 0;
    for (size_t i = 0; i < arg.size(); ++i) {
        wchar_t c = arg[i];
        if (c == L'\\') { ++backslashes; continue; }
        if (c == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            if (backslashes) out.append(backslashes, L'\\');
            out.push_back(c);
        }
        backslashes = 0;
    }
    if (backslashes) out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

static DWORD WINAPI PipeReaderThread(LPVOID param) {
    struct ReaderCtx { HANDLE pipe; std::string* out; };
    ReaderCtx* ctx = static_cast<ReaderCtx*>(param);
    char buf[8192];
    DWORD got = 0;
    while (ReadFile(ctx->pipe, buf, sizeof(buf), &got, NULL) && got > 0) {
        ctx->out->append(buf, got);
    }
    return 0;
}

bool RunChildProcess(const std::wstring& commandLine,
                     const std::wstring& workingDir,
                     std::string* stdoutBytes,
                     std::string* stderrBytes,
                     DWORD timeoutMs,
                     DWORD* exitCode,
                     bool hidden) {
    if (stdoutBytes) stdoutBytes->clear();
    if (stderrBytes) stderrBytes->clear();
    if (exitCode) *exitCode = (DWORD)-1;

    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;

    HANDLE outRead = NULL, outWrite = NULL, errRead = NULL, errWrite = NULL, nul = NULL;
    if (!CreatePipe(&outRead, &outWrite, &sa, 0)) return false;
    SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    if (!CreatePipe(&errRead, &errWrite, &sa, 0)) {
        CloseHandle(outRead); CloseHandle(outWrite);
        return false;
    }
    SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);
    nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                      OPEN_EXISTING, 0, NULL);

    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = (nul != INVALID_HANDLE_VALUE) ? nul : NULL;
    si.hStdOutput = outWrite;
    si.hStdError = errWrite;

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));

    std::wstring cmd = commandLine;
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');

    DWORD flags = CREATE_UNICODE_ENVIRONMENT;
    if (hidden) flags |= CREATE_NO_WINDOW;

    BOOL ok = CreateProcessW(NULL, &cmdBuf[0], NULL, NULL, TRUE, flags, NULL,
                             workingDir.empty() ? NULL : workingDir.c_str(), &si, &pi);
    CloseHandle(outWrite);
    CloseHandle(errWrite);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) {
        CloseHandle(outRead);
        CloseHandle(errRead);
        return false;
    }

    struct ReaderCtx { HANDLE pipe; std::string* out; };
    ReaderCtx rc1 = {outRead, stdoutBytes ? stdoutBytes : new std::string()};
    ReaderCtx rc2 = {errRead, stderrBytes ? stderrBytes : new std::string()};
    bool own1 = stdoutBytes == NULL, own2 = stderrBytes == NULL;
    HANDLE t1 = CreateThread(NULL, 0, PipeReaderThread, &rc1, 0, NULL);
    HANDLE t2 = CreateThread(NULL, 0, PipeReaderThread, &rc2, 0, NULL);

    DWORD wait = WaitForSingleObject(pi.hProcess, timeoutMs);
    bool timedOut = (wait == WAIT_TIMEOUT);
    if (timedOut) TerminateProcess(pi.hProcess, 1);
    WaitForSingleObject(pi.hProcess, 5000);

    if (t1) { WaitForSingleObject(t1, 10000); CloseHandle(t1); }
    if (t2) { WaitForSingleObject(t2, 10000); CloseHandle(t2); }
    CloseHandle(outRead);
    CloseHandle(errRead);

    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    if (exitCode) *exitCode = code;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (own1) delete rc1.out;
    if (own2) delete rc2.out;
    if (timedOut && exitCode) *exitCode = (DWORD)-2;
    return !timedOut;
}

std::wstring GetSystem32Path(const wchar_t* name) {
    wchar_t dir[MAX_PATH * 2];
    UINT n = GetSystemDirectoryW(dir, (UINT)(sizeof(dir) / sizeof(dir[0])));
    if (n == 0) return name;
    return JoinPath(std::wstring(dir, n), name);
}

bool IsProcessRunningByName(const wchar_t* exeName) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe;
    ZeroMemory(&pe, sizeof(pe));
    pe.dwSize = sizeof(pe);
    bool found = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, exeName) == 0 && pe.th32ProcessID != GetCurrentProcessId()) {
                found = true;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

} // namespace cdi
