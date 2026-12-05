// Toolchain probe: Direct2D + DirectWrite + DWM + WinHTTP + BCrypt + std::thread.
// Build with TDM-GCC 4.9.2 (C++11) or a modern MinGW-w64.
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

static const IID kIID_ID2D1Factory =
    {0x06152247, 0x6f50, 0x465a, {0x92, 0x45, 0x11, 0x8b, 0xfd, 0x3b, 0x60, 0x07}};
static const IID kIID_IDWriteFactory =
    {0xb859ee5a, 0xd838, 0x4b5b, {0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48}};

static std::wstring g_log;
static void LogLine(const wchar_t* line) {
    g_log += line;
    g_log += L"\r\n";
}
static void LogHex(const wchar_t* label, const BYTE* data, DWORD n) {
    static const wchar_t* hex = L"0123456789abcdef";
    g_log += label;
    g_log += L"=";
    for (DWORD i = 0; i < n; ++i) {
        wchar_t b[3] = {hex[data[i] >> 4], hex[data[i] & 15], 0};
        g_log += b;
    }
    g_log += L"\r\n";
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    HRESULT hr = S_OK;

    // Direct2D
    ID2D1Factory* d2d = NULL;
    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, kIID_ID2D1Factory, NULL,
                           reinterpret_cast<void**>(&d2d));
    LogLine(hr == S_OK && d2d ? L"D2D_FACTORY_OK" : L"D2D_FACTORY_FAIL");

    // DirectWrite
    IDWriteFactory* dwrite = NULL;
    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, kIID_IDWriteFactory,
                             reinterpret_cast<IUnknown**>(&dwrite));
    LogLine(hr == S_OK && dwrite ? L"DWRITE_FACTORY_OK" : L"DWRITE_FACTORY_FAIL");

    // BCrypt SHA-256("abc")
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    BYTE digest[32] = {0};
    NTSTATUS st = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0);
    if (st >= 0) st = BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0);
    if (st >= 0) st = BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>("abc")), 3, 0);
    if (st >= 0) st = BCryptFinishHash(hash, digest, sizeof(digest), 0);
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    LogHex(L"SHA256_ABC", digest, 32);

    // WinHTTP
    HINTERNET session = WinHttpOpen(L"ClaudeInstallerProbe/1.0",
                                    WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    LogLine(session ? L"WINHTTP_OPEN_OK" : L"WINHTTP_OPEN_FAIL");
    if (session) WinHttpCloseHandle(session);

    // Window + D2D render target + DWM
    WNDCLASSEXW wc = {0};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"ProbeWnd";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, L"ProbeWnd", L"probe", WS_OVERLAPPEDWINDOW,
                                0, 0, 120, 80, NULL, NULL, hInst, NULL);
    LogLine(hwnd ? L"WINDOW_OK" : L"WINDOW_FAIL");
    if (hwnd && d2d) {
        ID2D1HwndRenderTarget* rt = NULL;
        hr = d2d->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(),
            D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(120, 80)), &rt);
        LogLine(hr == S_OK && rt ? L"D2D_HWND_RT_OK" : L"D2D_HWND_RT_FAIL");
        if (rt) {
            ID2D1SolidColorBrush* brush = NULL;
            rt->CreateSolidColorBrush(D2D1::ColorF(0.85f, 0.46f, 0.34f, 1.0f), &brush);
            rt->BeginDraw();
            rt->Clear(D2D1::ColorF(0.98f, 0.97f, 0.94f, 1.0f));
            if (brush) rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(8, 8, 112, 72), 10, 10), brush);
            hr = rt->EndDraw();
            LogLine(hr == S_OK ? L"D2D_DRAW_OK" : L"D2D_DRAW_FAIL");
            if (brush) brush->Release();
            rt->Release();
        }
    }
    if (hwnd) {
        BOOL dark = TRUE;
        HRESULT dhr = DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
        LogLine(dhr == S_OK ? L"DWM_ATTR_OK" : L"DWM_ATTR_SKIPPED");
        DestroyWindow(hwnd);
    }

    // std::thread
    std::atomic<int> value(0);
    std::thread th([&value]() { value.fetch_add(1); });
    th.join();
    LogLine(value.load() == 1 ? L"THREAD_OK" : L"THREAD_FAIL");

    if (dwrite) dwrite->Release();
    if (d2d) d2d->Release();

    // Write result next to the working directory.
    HANDLE f = CreateFileW(L"probe_result.txt", GENERIC_WRITE, 0, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(f, g_log.data(), (DWORD)(g_log.size() * sizeof(wchar_t)), &written, NULL);
        CloseHandle(f);
    }

    bool ok = g_log.find(L"_FAIL") == std::wstring::npos &&
              g_log.find(L"SHA256_ABC=ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") != std::wstring::npos;
    return ok ? 0 : 1;
}
