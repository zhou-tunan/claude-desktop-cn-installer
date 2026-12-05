#include "net.h"
#include <winhttp.h>
#include <algorithm>
#include <cmath>

namespace cdi {

static bool CrackUrl(const std::wstring& url, std::wstring& host, INTERNET_PORT& port,
                     std::wstring& path, bool& secure, std::wstring& error) {
    URL_COMPONENTS uc;
    ZeroMemory(&uc, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    uc.dwSchemeLength = (DWORD)-1;
    uc.dwHostNameLength = (DWORD)-1;
    uc.dwUrlPathLength = (DWORD)-1;
    uc.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(url.c_str(), (DWORD)url.size(), 0, &uc)) {
        error = W("URL 解析失败: ") + url;
        return false;
    }
    if (uc.nScheme != INTERNET_SCHEME_HTTPS) {
        error = W("只允许 HTTPS: ") + url;
        return false;
    }
    host.assign(uc.lpszHostName, uc.dwHostNameLength);
    path.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (uc.lpszExtraInfo && uc.dwExtraInfoLength)
        path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    port = uc.nPort;
    secure = true;
    return true;
}

static std::wstring WinHttpErrorText(const wchar_t* what) {
    DWORD e = GetLastError();
    return std::wstring(what) + L": " + Win32ErrorText(e);
}

HttpResult HttpPerform(const HttpRequestOptions& opt) {
    HttpResult result;
    std::wstring host, path, error;
    INTERNET_PORT port = 443;
    bool secure = false;
    if (!CrackUrl(opt.url, host, port, path, secure, error)) {
        result.error = error;
        return result;
    }

    std::wstring proxy = opt.proxy;
    DWORD access = proxy.empty() ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
                                 : WINHTTP_ACCESS_TYPE_NAMED_PROXY;
    HINTERNET session = WinHttpOpen(L"ClaudeDesktopInstallerCN/1.0",
                                    access,
                                    proxy.empty() ? WINHTTP_NO_PROXY_NAME : proxy.c_str(),
                                    NULL, 0);
    if (!session && proxy.empty()) {
        session = WinHttpOpen(L"ClaudeDesktopInstallerCN/1.0",
                              WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                              WINHTTP_NO_PROXY_NAME, NULL, 0);
    }
    if (!session) {
        result.error = WinHttpErrorText(L"WinHttpOpen");
        return result;
    }

    WinHttpSetTimeouts(session, 15000, 15000, opt.timeoutMs, opt.timeoutMs);
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
    protocols |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#else
    protocols |= 0x00002000;
#endif
    WinHttpSetOption(session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));

    HINTERNET connect = WinHttpConnect(session, host.c_str(), port, 0);
    if (!connect) {
        result.error = WinHttpErrorText(L"WinHttpConnect");
        WinHttpCloseHandle(session);
        return result;
    }

    std::wstring method = opt.method.empty() ? L"GET" : opt.method;
    HINTERNET request = WinHttpOpenRequest(connect, method.c_str(), path.c_str(),
                                           NULL, WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES,
                                           secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request) {
        result.error = WinHttpErrorText(L"WinHttpOpenRequest");
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return result;
    }

    std::wstring partPath = opt.savePath.empty() ? L"" : (opt.savePath + L".part");
    uint64_t startOffset = 0;
    if (!partPath.empty()) {
        EnsureDirectory(DirNameOf(opt.savePath));
        if (opt.allowResume && FileExists(partPath)) startOffset = FileSize(partPath);
        if (!opt.allowResume) DeleteFileQuiet(partPath);
    }

    std::wstring headers;
    for (size_t i = 0; i < opt.headers.size(); ++i) {
        headers += opt.headers[i];
        headers += L"\r\n";
    }
    if (startOffset > 0) {
        wchar_t range[64];
        swprintf(range, 64, L"Range: bytes=%llu-\r\n", (unsigned long long)startOffset);
        headers += range;
    }
    if (headers.empty()) headers = L"Accept: */*\r\n";

    BOOL sent = WinHttpSendRequest(request,
                                   headers.c_str(), (DWORD)-1L,
                                   WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (!sent) {
        result.error = WinHttpErrorText(L"WinHttpSendRequest");
        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return result;
    }
    if (!WinHttpReceiveResponse(request, NULL)) {
        result.error = WinHttpErrorText(L"WinHttpReceiveResponse");
        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return result;
    }

    DWORD status = 0, len = sizeof(status);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX);
    result.status = (int)status;

    DWORD64 contentLength = 0;
    len = sizeof(contentLength);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &contentLength, &len,
                             WINHTTP_NO_HEADER_INDEX)) {
        contentLength = 0;
    }

    wchar_t urlBuf[4096];
    DWORD urlLen = sizeof(urlBuf);
    if (WinHttpQueryOption(request, WINHTTP_OPTION_URL, urlBuf, &urlLen) && urlLen >= sizeof(wchar_t)) {
        result.finalUrl.assign(urlBuf, (urlLen / sizeof(wchar_t)) - 1);
    } else {
        result.finalUrl = opt.url;
    }

    if (status == 416) {
        DeleteFileQuiet(partPath);
        result.error = L"HTTP 416 Range Not Satisfiable";
        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return result;
    }
    if (status < 200 || status >= 300) {
        // Capture a short error body for diagnostics.
        char tmp[1024];
        DWORD got = 0;
        while (WinHttpReadData(request, tmp, sizeof(tmp), &got) && got > 0) {
            if (result.body.size() < 4096) result.body.append(tmp, got);
            else break;
        }
        wchar_t code[64];
        swprintf(code, 64, L"HTTP %u", status);
        result.error = code;
        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return result;
    }

    bool append = (status == 206 && startOffset > 0);
    if (status == 200) startOffset = 0;

    Handle file;
    if (!partPath.empty()) {
        DWORD creation = append ? OPEN_ALWAYS : CREATE_ALWAYS;
        file.Attach(CreateFileW(partPath.c_str(), GENERIC_WRITE, 0, NULL, creation,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL));
        if (!file.valid()) {
            result.error = WinHttpErrorText(L"创建下载文件失败");
            WinHttpCloseHandle(request);
            WinHttpCloseHandle(connect);
            WinHttpCloseHandle(session);
            return result;
        }
        if (append) {
            LARGE_INTEGER zero;
            zero.QuadPart = 0;
            SetFilePointerEx(file.Get(), zero, NULL, FILE_END);
        }
    }

    uint64_t downloaded = startOffset;
    uint64_t total = contentLength ? (contentLength + startOffset) : 0;
    ULONGLONG lastTick = GetTickCount64();
    ULONGLONG lastBytes = downloaded;
    double speed = 0.0;
    std::vector<char> buf(64 * 1024);

    for (;;) {
        if (opt.cancel && opt.cancel->load()) {
            result.error = W("已取消");
            break;
        }
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(request, &avail)) {
            result.error = WinHttpErrorText(L"WinHttpQueryDataAvailable");
            break;
        }
        if (avail == 0) break;
        DWORD want = (DWORD)std::min<size_t>(avail, buf.size());
        DWORD got = 0;
        if (!WinHttpReadData(request, &buf[0], want, &got)) {
            result.error = WinHttpErrorText(L"WinHttpReadData");
            break;
        }
        if (got == 0) break;
        if (!partPath.empty()) {
            DWORD wrote = 0;
            if (!WriteFile(file.Get(), &buf[0], got, &wrote, NULL) || wrote != got) {
                result.error = WinHttpErrorText(L"写入下载文件失败");
                break;
            }
        } else {
            if (result.body.size() + got > opt.maxBody) {
                result.error = W("响应体过大");
                break;
            }
            result.body.append(&buf[0], got);
        }
        downloaded += got;

        ULONGLONG now = GetTickCount64();
        if (now - lastTick >= 200) {
            double dt = (double)(now - lastTick) / 1000.0;
            if (dt > 0) speed = (double)(downloaded - lastBytes) / dt;
            lastTick = now;
            lastBytes = downloaded;
            if (opt.progress) {
                DownloadProgressInfo info;
                info.downloaded = downloaded;
                info.total = total;
                info.bytesPerSecond = speed;
                info.etaSeconds = (speed > 1.0 && total > downloaded)
                                      ? (double)(total - downloaded) / speed
                                      : -1.0;
                opt.progress(info, opt.user);
            }
        }
    }

    if (!partPath.empty()) file.Close();
    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);

    if (!result.error.empty()) return result;

    result.bytes = downloaded;
    if (!partPath.empty()) {
        if (!MoveFileExW(partPath.c_str(), opt.savePath.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            result.error = WinHttpErrorText(L"移动下载文件失败");
            return result;
        }
    }
    if (opt.progress) {
        DownloadProgressInfo info;
        info.downloaded = downloaded;
        info.total = total ? total : downloaded;
        info.bytesPerSecond = speed;
        info.etaSeconds = 0.0;
        opt.progress(info, opt.user);
    }
    result.ok = true;
    return result;
}

HttpResult HttpGetSmall(const std::wstring& url, const std::wstring& proxy,
                        size_t maxBody, std::atomic<bool>* cancel) {
    HttpRequestOptions opt;
    opt.url = url;
    opt.method = L"GET";
    opt.proxy = proxy;
    opt.maxBody = maxBody;
    opt.cancel = cancel;
    opt.headers.push_back(L"Cache-Control: no-cache");
    opt.headers.push_back(L"Accept: application/json, text/plain, */*");
    return HttpPerform(opt);
}

HttpResult HttpDownload(const std::wstring& url, const std::wstring& destPath,
                        const std::wstring& proxy, DownloadProgressFn progress,
                        void* user, std::atomic<bool>* cancel) {
    HttpRequestOptions opt;
    opt.url = url;
    opt.method = L"GET";
    opt.proxy = proxy;
    opt.savePath = destPath;
    opt.allowResume = true;
    opt.progress = progress;
    opt.user = user;
    opt.cancel = cancel;
    opt.timeoutMs = 60000;
    return HttpPerform(opt);
}

bool NormalizeHttpProxy(const std::wstring& input, std::wstring& out, std::wstring& error) {
    out.clear();
    error.clear();
    std::wstring s = Trim(input);
    if (s.empty()) return true;
    std::wstring low = ToLower(s);
    if (StartsWith(low, L"http://")) s = s.substr(7);
    else if (StartsWith(low, L"https://")) s = s.substr(8);
    while (!s.empty() && s[s.size() - 1] == L'/') s.resize(s.size() - 1);
    if (s.find(L'@') != std::wstring::npos) {
        error = W("代理不支持用户名/密码，请使用本地无认证代理");
        return false;
    }
    if (ContainsNoCase(s, L"socks")) {
        error = W("仅支持 HTTP/HTTPS 代理（WinHTTP 不支持 SOCKS）");
        return false;
    }
    size_t colon = s.find_last_of(L':');
    if (colon == std::wstring::npos || colon == 0 || colon + 1 >= s.size()) {
        error = W("代理格式应为 host:port，例如 127.0.0.1:7897");
        return false;
    }
    int port = _wtoi(s.c_str() + colon + 1);
    if (port < 1 || port > 65535) {
        error = W("代理端口无效");
        return false;
    }
    out = s;
    return true;
}

std::wstring DetectSystemProxyForDisplay() {
    WINHTTP_CURRENT_USER_IE_PROXY_CONFIG cfg;
    ZeroMemory(&cfg, sizeof(cfg));
    std::wstring result;
    if (WinHttpGetIEProxyConfigForCurrentUser(&cfg)) {
        if (cfg.lpszProxy) result = cfg.lpszProxy;
        else if (cfg.lpszAutoConfigUrl) result = cfg.lpszAutoConfigUrl;
        if (cfg.lpszProxy) GlobalFree(cfg.lpszProxy);
        if (cfg.lpszProxyBypass) GlobalFree(cfg.lpszProxyBypass);
        if (cfg.lpszAutoConfigUrl) GlobalFree(cfg.lpszAutoConfigUrl);
    }
    return result;
}

} // namespace cdi
