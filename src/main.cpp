#include "ui.h"
#include "net.h"
#include <shellapi.h>
#include <shlobj.h>

using namespace cdi;

static void EnableDpiAwareness() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        typedef BOOL (WINAPI *SetProcessDpiAwarenessContextFn)(HANDLE);
        SetProcessDpiAwarenessContextFn fn =
            (SetProcessDpiAwarenessContextFn)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
        if (fn) {
            // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
            if (fn((HANDLE)-4)) return;
        }
        typedef BOOL (WINAPI *SetProcessDPIAwareFn)();
        SetProcessDPIAwareFn oldFn = (SetProcessDPIAwareFn)GetProcAddress(user32, "SetProcessDPIAware");
        if (oldFn) oldFn();
    }
}

int WINAPI wWinMain(HINSTANCE hinst, HINSTANCE, PWSTR, int) {
    EnableDpiAwareness();
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    HANDLE mutex = CreateMutexW(NULL, TRUE, L"Local\\ClaudeInstallerCN.UI");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(L"ClaudeInstallerCN_UI", NULL);
        if (existing) {
            ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
        }
        CloseHandle(mutex);
        CoUninitialize();
        return 0;
    }

    std::wstring proxy, localMsix;
    bool forceLatest = true;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            std::wstring a = argv[i];
            if (a == L"--proxy" && i + 1 < argc) proxy = argv[++i];
            else if (a == L"--msix" && i + 1 < argc) localMsix = argv[++i];
            else if (a == L"--no-force-latest") forceLatest = false;
        }
        LocalFree(argv);
    }
    if (!proxy.empty()) {
        std::wstring norm, err;
        if (!NormalizeHttpProxy(proxy, norm, err)) {
            MessageBoxW(NULL, err.c_str(), L"Claude Desktop 安装器", MB_OK | MB_ICONWARNING);
            if (mutex) CloseHandle(mutex);
            CoUninitialize();
            return 2;
        }
        proxy = norm;
    }

    int rc = 0;
    {
        UiApp app;
        app.SetDefaults(proxy, localMsix, forceLatest);
        if (!app.Create(hinst)) {
            MessageBoxW(NULL, L"无法创建安装器窗口。", L"Claude Desktop 安装器", MB_OK | MB_ICONERROR);
            rc = 1;
        } else {
            rc = app.Run();
        }
    }

    if (mutex) CloseHandle(mutex);
    CoUninitialize();
    return rc;
}
