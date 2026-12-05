#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>
#include <shlwapi.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <string>
#include <vector>
#include <memory>
#include <mutex>
#include <atomic>

namespace cdi {

typedef unsigned char byte;

// ---------- encoding ----------
std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& s);
inline std::wstring W(const char* utf8) { return Utf8ToWide(std::string(utf8 ? utf8 : "")); }
std::string Base64Encode(const void* data, size_t size);
bool Base64Decode(const std::string& text, std::vector<byte>& out);
std::wstring HexEncode(const void* data, size_t size);

// ---------- strings ----------
std::wstring ToLower(std::wstring s);
bool StartsWith(const std::wstring& s, const std::wstring& prefix);
bool EndsWith(const std::wstring& s, const std::wstring& suffix);
bool ContainsNoCase(const std::wstring& s, const std::wstring& needle);
std::wstring Trim(const std::wstring& s);
std::wstring FormatBytes(uint64_t bytes);
std::wstring FormatSpeed(uint64_t bytesPerSec);
std::wstring FormatEta(double seconds);

// ---------- paths / files ----------
std::wstring GetExePath();
std::wstring GetExeDir();
std::wstring GetLocalAppData();
std::wstring GetTempDir();
std::wstring JoinPath(const std::wstring& a, const std::wstring& b);
std::wstring FileNameOf(const std::wstring& path);
std::wstring DirNameOf(const std::wstring& path);
bool EnsureDirectory(const std::wstring& path);
bool FileExists(const std::wstring& path);
bool DirectoryExists(const std::wstring& path);
uint64_t FileSize(const std::wstring& path);
bool ReadAllBytes(const std::wstring& path, std::vector<byte>& out);
bool WriteAllBytes(const std::wstring& path, const void* data, size_t size);
bool AtomicWriteFile(const std::wstring& path, const void* data, size_t size);
bool DeleteFileQuiet(const std::wstring& path);
bool DeleteTreeQuiet(const std::wstring& path);
uint64_t GetFreeDiskSpaceBytes(const std::wstring& path);
std::wstring GetEnvVar(const wchar_t* name);
std::wstring Win32ErrorText(DWORD code);
std::wstring TimestampForFile();
std::wstring TimestampForLog();

// ---------- logging ----------
enum class LogLevel { Debug, Info, Ok, Warn, Error };
typedef void (*LogCallback)(LogLevel level, const std::wstring& line, void* user);
class Logger {
public:
    static Logger& Instance();
    void SetLogFile(const std::wstring& path);
    void SetCallback(LogCallback cb, void* user);
    void Write(LogLevel level, const std::wstring& text);
    void WriteF(LogLevel level, const wchar_t* fmt, ...);
private:
    Logger();
    std::mutex mutex_;
    std::wstring path_;
    LogCallback cb_;
    void* user_;
};
void LogInfo(const std::wstring& text);
void LogOk(const std::wstring& text);
void LogWarn(const std::wstring& text);
void LogError(const std::wstring& text);
void LogDebug(const std::wstring& text);

// ---------- errors / RAII ----------
struct Error {
    int code;
    std::wstring message;
    Error() : code(0) {}
    Error(int c, const std::wstring& m) : code(c), message(m) {}
    bool ok() const { return code == 0; }
    static Error FromWin32(const std::wstring& what, DWORD code);
    static Error Make(int code, const std::wstring& message) { return Error(code, message); }
};

template <typename T>
class ComPtr {
public:
    ComPtr() : p_(NULL) {}
    ~ComPtr() { Reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    T* Get() const { return p_; }
    T** Put() { Reset(); return &p_; }
    T* operator->() const { return p_; }
    void Attach(T* p) { Reset(); p_ = p; }
    T* Detach() { T* p = p_; p_ = NULL; return p; }
    void Reset() { if (p_) { p_->Release(); p_ = NULL; } }
private:
    T* p_;
};

class Handle {
public:
    Handle() : h_(INVALID_HANDLE_VALUE) {}
    explicit Handle(HANDLE h) : h_(h) {}
    ~Handle() { Close(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HANDLE Get() const { return h_; }
    bool valid() const { return h_ != INVALID_HANDLE_VALUE && h_ != NULL; }
    void Attach(HANDLE h) { Close(); h_ = h; }
    HANDLE Detach() { HANDLE h = h_; h_ = INVALID_HANDLE_VALUE; return h; }
    void Close() { if (valid()) { CloseHandle(h_); h_ = INVALID_HANDLE_VALUE; } }
private:
    HANDLE h_;
};

// ---------- misc ----------
bool RunChildProcess(const std::wstring& commandLine,
                     const std::wstring& workingDir,
                     std::string* stdoutBytes,
                     std::string* stderrBytes,
                     DWORD timeoutMs,
                     DWORD* exitCode,
                     bool hidden);
std::wstring QuoteArg(const std::wstring& arg);
std::wstring GetSystem32Path(const wchar_t* name);
bool IsProcessRunningByName(const wchar_t* exeName);

} // namespace cdi
