#pragma once
#include "common.h"

namespace cdi {

#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif
#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 0x00000800
#endif
#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif

struct DownloadProgressInfo {
    uint64_t downloaded;
    uint64_t total;
    double bytesPerSecond;
    double etaSeconds;
};

typedef void (*DownloadProgressFn)(const DownloadProgressInfo& info, void* user);

struct HttpRequestOptions {
    std::wstring url;
    std::wstring method;          // L"GET" or L"HEAD"
    std::wstring proxy;           // empty = system/automatic
    std::vector<std::wstring> headers;
    std::wstring savePath;        // empty = read into body
    size_t maxBody;               // for body mode
    bool allowResume;             // use .part + Range
    DownloadProgressFn progress;
    void* user;
    std::atomic<bool>* cancel;
    DWORD timeoutMs;

    HttpRequestOptions()
        : maxBody(16 * 1024 * 1024), allowResume(false), progress(NULL),
          user(NULL), cancel(NULL), timeoutMs(30000) {}
};

struct HttpResult {
    bool ok;
    int status;
    std::wstring finalUrl;
    std::string body;
    uint64_t bytes;
    std::wstring error;

    HttpResult() : ok(false), status(0), bytes(0) {}
};

HttpResult HttpPerform(const HttpRequestOptions& opt);

// Convenience wrappers.
HttpResult HttpGetSmall(const std::wstring& url, const std::wstring& proxy,
                        size_t maxBody = 16 * 1024 * 1024,
                        std::atomic<bool>* cancel = NULL);
HttpResult HttpDownload(const std::wstring& url, const std::wstring& destPath,
                        const std::wstring& proxy, DownloadProgressFn progress,
                        void* user, std::atomic<bool>* cancel);

// Validate/normalise a user-supplied proxy (http://host:port -> host:port).
bool NormalizeHttpProxy(const std::wstring& input, std::wstring& out, std::wstring& error);
std::wstring DetectSystemProxyForDisplay();

} // namespace cdi
