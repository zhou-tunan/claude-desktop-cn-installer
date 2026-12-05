#include "ui.h"
#include "appx.h"
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <exception>

#ifndef HOVER_DEFAULT
#define HOVER_DEFAULT 0xFFFFFFFF
#endif

namespace cdi {

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

static const UINT WM_APP_PROGRESS = WM_APP + 1;
static const UINT WM_APP_LOG = WM_APP + 2;
static const UINT WM_APP_DONE = WM_APP + 3;

static const IID kIID_ID2D1Factory =
    {0x06152247, 0x6f50, 0x465a, {0x92, 0x45, 0x11, 0x8b, 0xfd, 0x3b, 0x60, 0x07}};
static const IID kIID_IDWriteFactory =
    {0xb859ee5a, 0xd838, 0x4b5b, {0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48}};

static D2D1_COLOR_F C(unsigned rgb, float a = 1.0f) {
    return D2D1::ColorF(((rgb >> 16) & 0xFF) / 255.0f,
                        ((rgb >> 8) & 0xFF) / 255.0f,
                        (rgb & 0xFF) / 255.0f, a);
}

static D2D1_ROUNDED_RECT RR(const D2D1_RECT_F& r, float rad) {
    return D2D1::RoundedRect(r, rad, rad);
}

static bool InRect(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

static bool ReadLightTheme() {
    DWORD v = 1, sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &v, &sz) != ERROR_SUCCESS)
        return true;
    return v != 0;
}

static IDWriteTextFormat* MakeFormat(IDWriteFactory* f, const wchar_t* family,
                                     DWRITE_FONT_WEIGHT weight, float size,
                                     DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
                                     DWRITE_PARAGRAPH_ALIGNMENT palign = DWRITE_PARAGRAPH_ALIGNMENT_NEAR) {
    if (!f) return NULL;
    IDWriteTextFormat* fmt = NULL;
    HRESULT hr = f->CreateTextFormat(family, NULL, weight, DWRITE_FONT_STYLE_NORMAL,
                                     DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", &fmt);
    if (FAILED(hr) || !fmt) {
        hr = f->CreateTextFormat(L"Segoe UI", NULL, weight, DWRITE_FONT_STYLE_NORMAL,
                                 DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", &fmt);
    }
    if (FAILED(hr) || !fmt) return NULL;
    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(palign);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    return fmt;
}

UiApp::UiApp()
    : hwnd_(NULL), hinst_(NULL), dpi_(96.0f), fit_(1.0f), uiScale_(1.0f),
      page_(Page::Welcome), light_(true), running_(false), moving_(false), advanced_(false),
      logExpanded_(false), hoverAny_(false), hover_(HitId::None), pressed_(HitId::None),
      forceLatest_(true), shortcut_(true), launch_(false), repairOnly_(false),
      cancel_(false), workerJoinable_(false), checkAnim_(0.0f), lastTick_(0),
      d2d_(NULL), dwrite_(NULL), wic_(NULL), logo_(NULL), rt_(NULL), brBg_(NULL), brSurface_(NULL),
      brSurfaceAlt_(NULL), brBorder_(NULL), brText_(NULL), brMuted_(NULL),
      brAccent_(NULL), brAccentHover_(NULL), brAccentPressed_(NULL), brSuccess_(NULL),
      brDanger_(NULL), brWarning_(NULL), brTrack_(NULL), brWhite_(NULL),
      fmtH1_(NULL), fmtBrand_(NULL), fmtH2_(NULL), fmtBody_(NULL), fmtSmall_(NULL), fmtCaption_(NULL),
      fmtMono_(NULL), fmtButton_(NULL), fmtPercent_(NULL), fmtGlyph_(NULL),
      fmtStepNum_(NULL) {}

UiApp::~UiApp() {
    if (worker_.joinable()) worker_.detach();
    DiscardDeviceResources();
    if (rt_) { rt_->Release(); rt_ = NULL; }
    IDWriteTextFormat* fmts[] = {fmtH1_, fmtBrand_, fmtH2_, fmtBody_, fmtSmall_, fmtCaption_,
                                 fmtMono_, fmtButton_, fmtPercent_, fmtGlyph_, fmtStepNum_};
    for (size_t i = 0; i < sizeof(fmts) / sizeof(fmts[0]); ++i) if (fmts[i]) fmts[i]->Release();
    for (std::map<int, IDWriteTextFormat*>::iterator it = glyphCenter_.begin(); it != glyphCenter_.end(); ++it)
        if (it->second) it->second->Release();
    for (std::map<int, IDWriteTextFormat*>::iterator it = glyphTrailing_.begin(); it != glyphTrailing_.end(); ++it)
        if (it->second) it->second->Release();
    if (wic_) wic_->Release();
    if (dwrite_) dwrite_->Release();
    if (d2d_) d2d_->Release();
}

void UiApp::SetDefaults(const std::wstring& proxy, const std::wstring& localMsix, bool forceLatest) {
    manualProxy_ = proxy;
    localMsix_ = localMsix;
    forceLatest_ = forceLatest;
    if (!manualProxy_.empty()) proxyInfo_ = manualProxy_;
}

bool UiApp::EnsureFactory() {
    if (!d2d_) {
        HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, kIID_ID2D1Factory,
                                       NULL, reinterpret_cast<void**>(&d2d_));
        if (FAILED(hr) || !d2d_) return false;
    }
    if (!dwrite_) {
        HRESULT hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, kIID_IDWriteFactory,
                                         reinterpret_cast<IUnknown**>(&dwrite_));
        if (FAILED(hr) || !dwrite_) return false;
    }
    if (!wic_) {
        CoCreateInstance(CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER,
                         IID_IWICImagingFactory, reinterpret_cast<void**>(&wic_));
    }
    return true;
}

void UiApp::CreateFormats() {
    if (!dwrite_) return;
    const wchar_t* ui = L"Microsoft YaHei UI";
    fmtH1_ = MakeFormat(dwrite_, ui, DWRITE_FONT_WEIGHT_BOLD, 25.0f);
    fmtBrand_ = MakeFormat(dwrite_, L"Georgia", DWRITE_FONT_WEIGHT_BOLD, 19.5f);
    if (!fmtBrand_) fmtBrand_ = MakeFormat(dwrite_, L"Cambria", DWRITE_FONT_WEIGHT_BOLD, 19.5f);
    fmtH2_ = MakeFormat(dwrite_, L"Segoe UI", DWRITE_FONT_WEIGHT_SEMI_BOLD, 17.0f);
    fmtBody_ = MakeFormat(dwrite_, ui, DWRITE_FONT_WEIGHT_NORMAL, 13.5f);
    fmtSmall_ = MakeFormat(dwrite_, ui, DWRITE_FONT_WEIGHT_NORMAL, 12.0f);
    fmtCaption_ = MakeFormat(dwrite_, ui, DWRITE_FONT_WEIGHT_NORMAL, 11.0f);
    fmtMono_ = MakeFormat(dwrite_, L"Consolas", DWRITE_FONT_WEIGHT_NORMAL, 10.5f);
    fmtButton_ = MakeFormat(dwrite_, ui, DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.5f,
                            DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    fmtPercent_ = MakeFormat(dwrite_, L"Segoe UI", DWRITE_FONT_WEIGHT_BOLD, 38.0f);
    fmtGlyph_ = MakeFormat(dwrite_, L"Segoe MDL2 Assets", DWRITE_FONT_WEIGHT_NORMAL, 15.0f,
                           DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    fmtStepNum_ = MakeFormat(dwrite_, L"Segoe UI", DWRITE_FONT_WEIGHT_BOLD, 12.0f,
                             DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

IDWriteTextFormat* UiApp::GetGlyphFormat(float size, DWRITE_TEXT_ALIGNMENT align) {
    if (!dwrite_) return NULL;
    int key = (int)(size * 10.0f + 0.5f);
    std::map<int, IDWriteTextFormat*>& cache =
        (align == DWRITE_TEXT_ALIGNMENT_TRAILING) ? glyphTrailing_ : glyphCenter_;
    std::map<int, IDWriteTextFormat*>::iterator it = cache.find(key);
    if (it != cache.end()) return it->second;
    IDWriteTextFormat* fmt = MakeFormat(dwrite_, L"Segoe MDL2 Assets", DWRITE_FONT_WEIGHT_NORMAL,
                                        size, align, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    cache[key] = fmt;
    return fmt;
}

void UiApp::RebuildTheme() {
    Theme t;
    if (light_) {
        t.bg = C(0xFAF9F5); t.surface = C(0xFFFFFF); t.surfaceAlt = C(0xF3EFE7);
        t.border = C(0xE7E1D8); t.text = C(0x23211F); t.muted = C(0x6F6A63);
        t.accent = C(0xD97757); t.accentHover = C(0xC96545); t.accentPressed = C(0xB85738);
        t.success = C(0x3E8E6E); t.danger = C(0xC0453B); t.warning = C(0xB7791F);
        t.track = C(0xEDE7DD); t.white = C(0xFFFFFF);
    } else {
        t.bg = C(0x1B1A18); t.surface = C(0x242220); t.surfaceAlt = C(0x201F1D);
        t.border = C(0x35322E); t.text = C(0xF2EFE9); t.muted = C(0xA39D94);
        t.accent = C(0xE08A6A); t.accentHover = C(0xE99A7D); t.accentPressed = C(0xC97658);
        t.success = C(0x5BBF95); t.danger = C(0xE06C5F); t.warning = C(0xD9A441);
        t.track = C(0x322F2B); t.white = C(0xFFFFFF);
    }
    if (brBg_) brBg_->SetColor(t.bg);
    if (brSurface_) brSurface_->SetColor(t.surface);
    if (brSurfaceAlt_) brSurfaceAlt_->SetColor(t.surfaceAlt);
    if (brBorder_) brBorder_->SetColor(t.border);
    if (brText_) brText_->SetColor(t.text);
    if (brMuted_) brMuted_->SetColor(t.muted);
    if (brAccent_) brAccent_->SetColor(t.accent);
    if (brAccentHover_) brAccentHover_->SetColor(t.accentHover);
    if (brAccentPressed_) brAccentPressed_->SetColor(t.accentPressed);
    if (brSuccess_) brSuccess_->SetColor(t.success);
    if (brDanger_) brDanger_->SetColor(t.danger);
    if (brWarning_) brWarning_->SetColor(t.warning);
    if (brTrack_) brTrack_->SetColor(t.track);
    if (brWhite_) brWhite_->SetColor(t.white);
}

bool UiApp::EnsureDeviceResources() {
    if (!EnsureFactory()) return false;
    if (rt_) { rt_->SetDpi(dpi_, dpi_); return true; }
    RECT rc;
    GetClientRect(hwnd_, &rc);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return false;
    HRESULT hr = d2d_->CreateHwndRenderTarget(
        D2D1::RenderTargetProperties(),
        D2D1::HwndRenderTargetProperties(hwnd_, D2D1::SizeU(w, h)), &rt_);
    if (FAILED(hr) || !rt_) return false;
    rt_->SetDpi(dpi_, dpi_);
    rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    D2D1_COLOR_F white = C(0xFFFFFF);
    rt_->CreateSolidColorBrush(white, &brBg_);
    rt_->CreateSolidColorBrush(white, &brSurface_);
    rt_->CreateSolidColorBrush(white, &brSurfaceAlt_);
    rt_->CreateSolidColorBrush(white, &brBorder_);
    rt_->CreateSolidColorBrush(white, &brText_);
    rt_->CreateSolidColorBrush(white, &brMuted_);
    rt_->CreateSolidColorBrush(white, &brAccent_);
    rt_->CreateSolidColorBrush(white, &brAccentHover_);
    rt_->CreateSolidColorBrush(white, &brAccentPressed_);
    rt_->CreateSolidColorBrush(white, &brSuccess_);
    rt_->CreateSolidColorBrush(white, &brDanger_);
    rt_->CreateSolidColorBrush(white, &brWarning_);
    rt_->CreateSolidColorBrush(white, &brTrack_);
    rt_->CreateSolidColorBrush(white, &brWhite_);
    RebuildTheme();

    if (wic_ && !logo_) {
        HRSRC hr = FindResourceW(hinst_, MAKEINTRESOURCEW(102), RT_RCDATA);
        if (hr) {
            HGLOBAL hg = LoadResource(hinst_, hr);
            DWORD sz = SizeofResource(hinst_, hr);
            const BYTE* data = hg ? (const BYTE*)LockResource(hg) : NULL;
            if (data && sz) {
                IStream* stream = NULL;
                HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, sz);
                if (hmem) {
                    void* dst = GlobalLock(hmem);
                    if (dst) {
                        memcpy(dst, data, sz);
                        GlobalUnlock(hmem);
                        if (FAILED(CreateStreamOnHGlobal(hmem, TRUE, &stream))) stream = NULL;
                    }
                    if (!stream) GlobalFree(hmem);
                }
                if (stream) {
                    IWICBitmapDecoder* dec = NULL;
                    IWICBitmapFrameDecode* frame = NULL;
                    IWICFormatConverter* conv = NULL;
                    HRESULT dh = wic_->CreateDecoderFromStream(stream, NULL, WICDecodeMetadataCacheOnLoad, &dec);
                    if (SUCCEEDED(dh) && dec && SUCCEEDED(dec->GetFrame(0, &frame)) && frame &&
                        SUCCEEDED(wic_->CreateFormatConverter(&conv)) && conv) {
                        conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA,
                                         WICBitmapDitherTypeNone, NULL, 0.0,
                                         WICBitmapPaletteTypeCustom);
                        rt_->CreateBitmapFromWicBitmap(conv, NULL, &logo_);
                    }
                    if (conv) conv->Release();
                    if (frame) frame->Release();
                    if (dec) dec->Release();
                    stream->Release();
                }
            }
        }
        if (!logo_) LogWarn(L"官方 logo 资源加载失败，使用矢量替代");
    }
    return true;
}

void UiApp::DiscardDeviceResources() {
    // Important: release through pointers to the members so they are nulled.
    // A local array of copies would leave dangling member pointers and crash
    // on the next device loss (e.g. minimize -> restore).
    ID2D1SolidColorBrush** brushes[] = {
        &brBg_, &brSurface_, &brSurfaceAlt_, &brBorder_, &brText_, &brMuted_,
        &brAccent_, &brAccentHover_, &brAccentPressed_, &brSuccess_, &brDanger_,
        &brWarning_, &brTrack_, &brWhite_
    };
    for (size_t i = 0; i < sizeof(brushes) / sizeof(brushes[0]); ++i) {
        if (*brushes[i]) { (*brushes[i])->Release(); *brushes[i] = NULL; }
    }
    if (logo_) { logo_->Release(); logo_ = NULL; }
    if (rt_) { rt_->Release(); rt_ = NULL; }
}

D2D1_RECT_F UiApp::R(float x, float y, float w, float h) const {
    return D2D1::RectF(x, y, x + w, y + h);
}

D2D1_POINT_2F UiApp::ToLogical(int px, int py) const {
    float s = uiScale_ > 0.01f ? uiScale_ : 1.0f;
    return D2D1::Point2F(px / s, py / s);
}

void UiApp::AddHit(const D2D1_RECT_F& rect, HitId id) {
    if (id == HitId::None) return;
    HitArea a;
    a.rect = rect;
    a.id = id;
    hits_.push_back(a);
}

UiApp::HitId UiApp::HitTest(float x, float y) {
    for (size_t i = hits_.size(); i > 0; --i) {
        if (InRect(hits_[i - 1].rect, x, y)) return hits_[i - 1].id;
    }
    return HitId::None;
}

bool UiApp::Create(HINSTANCE hinst) {
    hinst_ = hinst;
    dpi_ = (float)GetDeviceCaps(GetDC(NULL), LOGPIXELSX);
    if (dpi_ < 96.0f) dpi_ = 96.0f;
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    float base = dpi_ / 96.0f;
    float availW = (float)(work.right - work.left);
    float availH = (float)(work.bottom - work.top);
    float fitW = (availW - 48.0f) / (880.0f * base);
    float fitH = (availH - 96.0f) / (620.0f * base);
    fit_ = std::min(1.0f, std::min(fitW, fitH));
    if (fit_ < 0.62f) fit_ = 0.62f;
    uiScale_ = base * fit_;
    int w = (int)(880.0f * uiScale_);
    int h = (int)(620.0f * uiScale_);
    int x = work.left + ((work.right - work.left) - w) / 2;
    int y = work.top + ((work.bottom - work.top) - h) / 2;

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = WndProcStatic;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = L"ClaudeInstallerCN_UI";
    wc.hIcon = LoadIconW(hinst, MAKEINTRESOURCEW(101));
    if (!wc.hIcon) wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hIconSm = wc.hIcon;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(WS_EX_APPWINDOW, L"ClaudeInstallerCN_UI",
                            L"Claude Desktop 安装器",
                            WS_POPUP | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                            x, y, w, h, NULL, NULL, hinst, this);
    if (!hwnd_) return false;

    int corner = 2;
    DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    BOOL dark = light_ ? FALSE : TRUE;
    DwmSetWindowAttribute(hwnd_, 20, &dark, sizeof(dark));

    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    return true;
}

int UiApp::Run() {
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}

LRESULT CALLBACK UiApp::WndProcStatic(HWND h, UINT m, WPARAM w, LPARAM l) {
    UiApp* self = reinterpret_cast<UiApp*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (m == WM_NCCREATE) {
        CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(l);
        self = reinterpret_cast<UiApp*>(cs->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) self->hwnd_ = h;
    }
    if (!self) return DefWindowProcW(h, m, w, l);
    return self->WndProc(m, w, l);
}

LRESULT UiApp::WndProc(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_CREATE:
            OnCreate();
            return 0;
        case WM_PAINT:
            OnPaint();
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE:
            OnSize();
            return 0;
        case WM_DPICHANGED: {
            int nd = HIWORD(w);
            if (nd > 0) OnDpiChanged(nd);
            return 0;
        }
        case WM_MOUSEMOVE: {
            int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
            OnMouseMove(x, y);
            return 0;
        }
        case WM_MOUSELEAVE:
            hoverAny_ = false;
            if (hover_ != HitId::None) {
                hover_ = HitId::None;
                SetCursor(LoadCursor(NULL, IDC_ARROW));
                InvalidateRect(hwnd_, NULL, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN: {
            int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
            D2D1_POINT_2F p = ToLogical(x, y);
            HitId hit = HitTest(p.x, p.y);
            if (hit == HitId::None && p.y < 52.0f) {
                // Fallback drag for the custom title bar.
                ReleaseCapture();
                SendMessageW(hwnd_, WM_NCLBUTTONDOWN, HTCAPTION, (LPARAM)GetMessagePos());
                return 0;
            }
            pressed_ = hit;
            if (pressed_ != HitId::None) SetCapture(hwnd_);
            InvalidateRect(hwnd_, NULL, FALSE);
            return 0;
        }
        case WM_LBUTTONUP: {
            int x = GET_X_LPARAM(l), y = GET_Y_LPARAM(l);
            D2D1_POINT_2F p = ToLogical(x, y);
            HitId hit = HitTest(p.x, p.y);
            if (pressed_ != HitId::None && hit == pressed_) OnClick(hit);
            pressed_ = HitId::None;
            if (GetCapture() == hwnd_) ReleaseCapture();
            InvalidateRect(hwnd_, NULL, FALSE);
            return 0;
        }
        case WM_NCHITTEST: {
            POINT pt;
            pt.x = GET_X_LPARAM(l);
            pt.y = GET_Y_LPARAM(l);
            ScreenToClient(hwnd_, &pt);
            D2D1_POINT_2F p = ToLogical(pt.x, pt.y);
            if (p.y < 52.0f) {
                HitId h = HitTest(p.x, p.y);
                if (h == HitId::Close || h == HitId::Minimize || h == HitId::Theme)
                    return HTCLIENT;
                return HTCAPTION;
            }
            return HTCLIENT;
        }
        case WM_KEYDOWN:
            if (w == VK_RETURN) {
                if (page_ == Page::Welcome) StartInstall(false);
                else if (page_ == Page::Error) StartInstall(options_.repairAgentOnly);
                else if (page_ == Page::Done) OnClose();
            } else if (w == VK_ESCAPE) {
                OnClose();
            }
            return 0;
        case WM_ENTERSIZEMOVE:
            moving_ = true;
            return 0;
        case WM_EXITSIZEMOVE:
            moving_ = false;
            InvalidateRect(hwnd_, NULL, FALSE);
            return 0;
        case WM_TIMER:
            if (w == 1 || w == 2) {
                if (moving_) return 0;
                ULONGLONG now = GetTickCount64();
                if (lastTick_ == 0) lastTick_ = now;
                float dt = (float)(now - lastTick_) / 1000.0f;
                lastTick_ = now;
                if (checkAnim_ < 1.0f) checkAnim_ = std::min(1.0f, checkAnim_ + dt * 2.2f);
                InvalidateRect(hwnd_, NULL, FALSE);
                if (!running_ && checkAnim_ >= 1.0f) KillTimer(hwnd_, w);
            }
            return 0;
        case WM_APP_PROGRESS: {
            ProgressInfo* p = reinterpret_cast<ProgressInfo*>(l);
            if (p) {
                progress_ = *p;
                delete p;
                SetTimer(hwnd_, 1, 16, NULL);
                InvalidateRect(hwnd_, NULL, FALSE);
            }
            return 0;
        }
        case WM_APP_LOG: {
            LogLine* line = reinterpret_cast<LogLine*>(l);
            if (line) {
                AppendLog(line->level, line->text);
                delete line;
            }
            return 0;
        }
        case WM_APP_DONE: {
            DonePayload* p = reinterpret_cast<DonePayload*>(l);
            FinishInstall(p);
            return 0;
        }
        case WM_CLOSE:
            OnClose();
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd_, m, w, l);
    }
}

void UiApp::OnCreate() {
    light_ = ReadLightTheme();
    logPath_ = JoinPath(JoinPath(GetLocalAppData(), L"ClaudeInstallerCN\\logs"),
                        L"ui-" + TimestampForFile() + L".log");
    EnsureDirectory(DirNameOf(logPath_));
    Logger::Instance().SetLogFile(logPath_);
    Logger::Instance().SetCallback(&UiApp::LogThunk, this);
    if (proxyInfo_.empty()) {
        proxyInfo_ = manualProxy_.empty() ? DetectSystemProxyForDisplay() : manualProxy_;
        if (proxyInfo_.empty()) proxyInfo_ = W("系统代理（自动）");
    }
    EnsureFactory();
    CreateFormats();
#ifdef UI_DEMO_DONE
    page_ = Page::Done;
    summary_.desktopVersion = L"18.35363.2.0";
    summary_.pinnedVersion = L"2.1.335";
    summary_.latestVersion = L"2.1.337";
    summary_.deployedVersion = L"2.1.337";
    summary_.checksum = L"b4d854cb6e07653fc991876cd5af2fbf848ffdc2a6e1fea49672671a3c5af550";
    summary_.kernelPath = L"C:\\Users\\12\\AppData\\Local\\Claude-Data\\Claude_pzs8sxrjxfjjc\\claude-code\\2.1.335\\b4d854cb6e07\\claude.exe";
    summary_.forceMode = true;
    summary_.aumid = L"Claude_pzs8sxrjxfjjc!Claude";
    checkAnim_ = 1.0f;
#endif
    LogInfo(W("Claude Desktop 安装器已启动"));
    LogInfo(W("日志文件: ") + logPath_);
    if (!proxyInfo_.empty()) LogInfo(W("代理: ") + proxyInfo_);
}

void UiApp::OnSize() {
    DiscardDeviceResources();
    InvalidateRect(hwnd_, NULL, FALSE);
}

void UiApp::OnDpiChanged(int dpi) {
    dpi_ = (float)dpi;
    if (dpi_ < 96.0f) dpi_ = 96.0f;
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    float base = dpi_ / 96.0f;
    float fitW = ((float)(work.right - work.left) - 48.0f) / (880.0f * base);
    float fitH = ((float)(work.bottom - work.top) - 96.0f) / (620.0f * base);
    fit_ = std::min(1.0f, std::min(fitW, fitH));
    if (fit_ < 0.62f) fit_ = 0.62f;
    uiScale_ = base * fit_;
    int w = (int)(880.0f * uiScale_);
    int h = (int)(620.0f * uiScale_);
    SetWindowPos(hwnd_, NULL, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    DiscardDeviceResources();
    InvalidateRect(hwnd_, NULL, FALSE);
}

void UiApp::OnPaint() {
    PAINTSTRUCT ps;
    BeginPaint(hwnd_, &ps);
    Render();
    EndPaint(hwnd_, &ps);
}

void UiApp::InvalidateAll() {
    InvalidateRect(hwnd_, NULL, FALSE);
}

void UiApp::OnMouseMove(int x, int y) {
    D2D1_POINT_2F p = ToLogical(x, y);
    HitId h = HitTest(p.x, p.y);
    if (h != hover_) {
        hover_ = h;
        SetCursor(LoadCursor(NULL, h == HitId::None ? IDC_ARROW : IDC_HAND));
        InvalidateRect(hwnd_, NULL, FALSE);
    }
    if (!hoverAny_) {
        hoverAny_ = true;
        TRACKMOUSEEVENT tme;
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = hwnd_;
        tme.dwHoverTime = HOVER_DEFAULT;
        TrackMouseEvent(&tme);
    }
}

void UiApp::OnClick(HitId id) {
    switch (id) {
        case HitId::Close:
            OnClose();
            break;
        case HitId::Minimize:
            ShowWindow(hwnd_, SW_MINIMIZE);
            break;
        case HitId::Theme: {
            light_ = !light_;
            RebuildTheme();
            BOOL dark = light_ ? FALSE : TRUE;
            DwmSetWindowAttribute(hwnd_, 20, &dark, sizeof(dark));
            InvalidateRect(hwnd_, NULL, FALSE);
            break;
        }
        case HitId::CheckShortcut:
            shortcut_ = !shortcut_;
            InvalidateRect(hwnd_, NULL, FALSE);
            break;
        case HitId::CheckLaunch:
            launch_ = !launch_;
            InvalidateRect(hwnd_, NULL, FALSE);
            break;
        case HitId::CheckForce:
            forceLatest_ = !forceLatest_;
            InvalidateRect(hwnd_, NULL, FALSE);
            break;
        case HitId::CheckRepair:
            repairOnly_ = !repairOnly_;
            InvalidateRect(hwnd_, NULL, FALSE);
            break;
        case HitId::Advanced:
            advanced_ = !advanced_;
            InvalidateRect(hwnd_, NULL, FALSE);
            break;
        case HitId::Start:
            StartInstall(false);
            break;
        case HitId::Cancel:
            cancel_ = true;
            LogWarn(L"正在取消…");
            InvalidateRect(hwnd_, NULL, FALSE);
            break;
        case HitId::ToggleLog:
            logExpanded_ = !logExpanded_;
            InvalidateRect(hwnd_, NULL, FALSE);
            break;
        case HitId::OpenLog:
            OpenLog();
            break;
        case HitId::Finish:
            OnClose();
            break;
        case HitId::Restore:
            forceLatest_ = false;
            StartInstall(true);
            break;
        case HitId::Launch:
            if (!summary_.aumid.empty()) {
                std::wstring e;
                if (!LaunchClaude(summary_.aumid, &e)) LogWarn(e);
            }
            break;
        case HitId::Retry:
            StartInstall(options_.repairAgentOnly);
            break;
        default:
            break;
    }
}

void UiApp::OnClose() {
    if (running_) {
        int r = MessageBoxW(hwnd_, L"安装正在进行中。确定要退出吗？\n退出会中断当前操作。",
                            L"Claude Desktop 安装器", MB_YESNO | MB_ICONWARNING);
        if (r != IDYES) return;
        cancel_ = true;
        if (worker_.joinable()) worker_.detach();
    }
    DestroyWindow(hwnd_);
}

void UiApp::StartInstall(bool repairOnly) {
    if (running_) return;
    options_ = InstallOptions();
    options_.proxy = manualProxy_;
    options_.localMsix = localMsix_;
    options_.forceLatest = forceLatest_;
    options_.createShortcut = shortcut_;
    options_.launchAfter = launch_;
    options_.repairAgentOnly = repairOnly || repairOnly_;
    options_.cancel = &cancel_;
    cancel_ = false;
    running_ = true;
    page_ = Page::Progress;
    progress_ = ProgressInfo();
    summary_ = InstallSummary();
    error_.clear();
    logs_.clear();
    checkAnim_ = 0.0f;
    lastTick_ = 0;
    LogInfo(L"开始安装…");
    SetTimer(hwnd_, 1, 33, NULL);
    worker_ = std::thread(&UiApp::Worker, this);
    workerJoinable_ = true;
    InvalidateRect(hwnd_, NULL, FALSE);
}

void UiApp::Worker() {
    InstallCallbacks cb;
    cb.progress = &UiApp::ProgressThunk;
    cb.user = this;
    InstallSummary s;
    std::wstring e;
    bool ok = RunInstall(options_, cb, s, e);
    DonePayload* p = new DonePayload();
    p->ok = ok;
    p->summary = s;
    p->error = e;
    if (!PostMessageW(hwnd_, WM_APP_DONE, 0, reinterpret_cast<LPARAM>(p))) delete p;
}

void UiApp::FinishInstall(DonePayload* p) {
    if (!p) return;
    if (worker_.joinable()) worker_.join();
    workerJoinable_ = false;
    running_ = false;
    summary_ = p->summary;
    error_ = p->error;
    page_ = p->ok ? Page::Done : Page::Error;
    checkAnim_ = 0.0f;
    lastTick_ = 0;
    if (p->ok && summary_.forceMode) {
        LogWarn(L"实验模式：Desktop 锁定 " + summary_.pinnedVersion +
                L"，实际部署 " + summary_.deployedVersion + L"；如报错请恢复官方内核。");
    }
    delete p;
    SetTimer(hwnd_, 2, 33, NULL);
    InvalidateRect(hwnd_, NULL, FALSE);
}

void UiApp::AppendLog(LogLevel level, const std::wstring& text) {
    LogLine l;
    l.level = level;
    l.text = text;
    logs_.push_back(l);
    while (logs_.size() > 300) logs_.pop_front();
    if (page_ == Page::Progress) InvalidateRect(hwnd_, NULL, FALSE);
}

void UiApp::OpenLog() {
    if (logPath_.empty()) return;
    HINSTANCE r = ShellExecuteW(NULL, L"open", logPath_.c_str(), NULL, NULL, SW_SHOWNORMAL);
    if ((INT_PTR)r <= 32) {
        ShellExecuteW(NULL, L"open", DirNameOf(logPath_).c_str(), NULL, NULL, SW_SHOWNORMAL);
    }
}

void UiApp::ProgressThunk(const ProgressInfo& info, void* user) {
    UiApp* self = static_cast<UiApp*>(user);
    if (!self || !self->hwnd_) return;
    ProgressInfo* p = new ProgressInfo(info);
    if (!PostMessageW(self->hwnd_, WM_APP_PROGRESS, 0, reinterpret_cast<LPARAM>(p))) delete p;
}

void UiApp::LogThunk(LogLevel level, const std::wstring& text, void* user) {
    UiApp* self = static_cast<UiApp*>(user);
    if (!self || !self->hwnd_) return;
    LogLine* l = new LogLine();
    l->level = level;
    l->text = text;
    if (!PostMessageW(self->hwnd_, WM_APP_LOG, 0, reinterpret_cast<LPARAM>(l))) delete l;
}

// ---------------- drawing helpers ----------------
void UiApp::DrawTextRect(const D2D1_RECT_F& rect, const std::wstring& text,
                         IDWriteTextFormat* fmt, ID2D1Brush* brush,
                         D2D1_DRAW_TEXT_OPTIONS options) {
    if (!fmt || !brush) return;
    rt_->DrawTextW(text.c_str(), (UINT32)text.size(), fmt, rect, brush, options,
                   DWRITE_MEASURING_MODE_NATURAL);
}

void UiApp::DrawTextEllipsis(const D2D1_RECT_F& rect, const std::wstring& text,
                             IDWriteTextFormat* fmt, ID2D1Brush* brush) {
    if (!fmt || !brush || !dwrite_) return;
    IDWriteTextLayout* layout = NULL;
    HRESULT hr = dwrite_->CreateTextLayout(text.c_str(), (UINT32)text.size(), fmt,
                                           rect.right - rect.left, rect.bottom - rect.top, &layout);
    if (FAILED(hr) || !layout) {
        DrawTextRect(rect, text, fmt, brush);
        return;
    }
    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    DWRITE_TRIMMING trim;
    trim.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
    trim.delimiter = 0;
    trim.delimiterCount = 0;
    IDWriteInlineObject* ellipsis = NULL;
    if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(fmt, &ellipsis)) && ellipsis)
        layout->SetTrimming(&trim, ellipsis);
    rt_->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout, brush);
    if (ellipsis) ellipsis->Release();
    layout->Release();
}

void UiApp::DrawGlyph(const D2D1_RECT_F& rect, const wchar_t* glyph, float size,
                      ID2D1Brush* brush, DWRITE_TEXT_ALIGNMENT align) {
    IDWriteTextFormat* fmt = GetGlyphFormat(size, align);
    if (!fmt) return;
    rt_->DrawTextW(glyph, (UINT32)wcslen(glyph), fmt, rect, brush,
                   D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
}

void UiApp::DrawCard(const D2D1_RECT_F& rect) {
    rt_->FillRoundedRectangle(RR(rect, 12.0f), brSurface_);
    rt_->DrawRoundedRectangle(RR(rect, 12.0f), brBorder_, 1.0f);
}

void UiApp::DrawCheckbox(const D2D1_RECT_F& rect, bool checked, const std::wstring& label,
                         const std::wstring& sub, HitId id) {
    bool interactive = (id != HitId::None);
    if (interactive) AddHit(rect, id);
    D2D1_RECT_F box = R(rect.left + 2, rect.top + 6, 20, 20);
    if (checked) {
        rt_->FillRoundedRectangle(RR(box, 5.0f), brAccent_);
        DrawGlyph(box, L"", 12.0f, brWhite_);
    } else {
        rt_->FillRoundedRectangle(RR(box, 5.0f), brSurface_);
        rt_->DrawRoundedRectangle(RR(box, 5.0f), brBorder_, 1.0f);
    }
    DrawTextRect(R(rect.left + 34, rect.top - 1, rect.right - rect.left - 34, 20),
                 label, fmtBody_, brText_);
    if (!sub.empty()) {
        DrawTextRect(R(rect.left + 34, rect.top + 17, rect.right - rect.left - 34, 18),
                     sub, fmtCaption_, brMuted_);
    }
}

void UiApp::DrawButton(const D2D1_RECT_F& rect, const std::wstring& label, bool primary,
                       HitId id, bool enabled) {
    AddHit(rect, enabled ? id : HitId::None);
    bool hover = enabled && hover_ == id;
    bool press = enabled && pressed_ == id;
    if (primary) {
        ID2D1Brush* b = press ? brAccentPressed_ : (hover ? brAccentHover_ : brAccent_);
        rt_->FillRoundedRectangle(RR(rect, 10.0f), b);
        DrawTextRect(rect, label, fmtButton_, brWhite_);
    } else {
        rt_->FillRoundedRectangle(RR(rect, 10.0f), hover ? brSurfaceAlt_ : brSurface_);
        rt_->DrawRoundedRectangle(RR(rect, 10.0f), brBorder_, 1.0f);
        DrawTextRect(rect, label, fmtButton_, brText_);
    }
}

// ---------------- rendering ----------------
void UiApp::Render() {
    try {
        if (!EnsureDeviceResources()) return;
        hits_.clear();
        rt_->BeginDraw();
        rt_->SetTransform(D2D1::Matrix3x2F::Scale(fit_, fit_));
        rt_->Clear(light_ ? C(0xFAF9F5) : C(0x1B1A18));
        RenderChrome();
        RenderRail();
        switch (page_) {
            case Page::Welcome: RenderWelcome(); break;
            case Page::Progress: RenderProgress(); break;
            case Page::Done: RenderDone(); break;
            case Page::Error: RenderError(); break;
        }
        HRESULT hr = rt_->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET) DiscardDeviceResources();
    } catch (const std::exception& e) {
        LogError(W("render exception: ") + Utf8ToWide(e.what()));
    } catch (...) {
        LogError(L"render unknown exception");
    }
}

void UiApp::RenderChrome() {
    rt_->FillRectangle(R(0, 0, 880, 52), brSurface_);
    rt_->FillRectangle(R(0, 51, 880, 1), brBorder_);

    // Official Claude app icon (extracted from the official MSIX).
    if (logo_) {
        rt_->DrawBitmap(logo_, R(14, 7, 38, 38), 1.0f,
                        D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else {
        const float cx = 33.0f, cy = 26.0f;
        const float lens[12] = {12.0f, 8.6f, 11.0f, 9.2f, 12.0f, 8.6f,
                                11.0f, 9.2f, 12.0f, 8.6f, 11.0f, 9.2f};
        for (int i = 0; i < 12; ++i) {
            double a = -3.14159265358979 / 2.0 + i * 2.0 * 3.14159265358979 / 12.0;
            float x1 = cx + (float)cos(a) * 2.8f;
            float y1 = cy + (float)sin(a) * 2.8f;
            float x2 = cx + (float)cos(a) * lens[i];
            float y2 = cy + (float)sin(a) * lens[i];
            rt_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brAccent_, 1.7f);
        }
    }
    DrawTextRect(R(60, 2, 220, 26), L"Claude", fmtBrand_, brText_);
    DrawTextRect(R(60, 27, 300, 20), W("Desktop 安装器 · 国内网络"), fmtCaption_, brMuted_);

    // Theme toggle.
    D2D1_RECT_F theme = R(742, 10, 32, 32);
    AddHit(theme, HitId::Theme);
    if (hover_ == HitId::Theme) rt_->FillRoundedRectangle(RR(theme, 8), brSurfaceAlt_);
    DrawGlyph(theme, light_ ? L"" : L"", 14.0f, brMuted_);

    D2D1_RECT_F minb = R(782, 10, 32, 32);
    AddHit(minb, HitId::Minimize);
    if (hover_ == HitId::Minimize) rt_->FillRoundedRectangle(RR(minb, 8), brSurfaceAlt_);
    DrawGlyph(minb, L"", 12.0f, brMuted_);

    D2D1_RECT_F close = R(822, 10, 32, 32);
    AddHit(close, HitId::Close);
    if (hover_ == HitId::Close) {
        rt_->FillRoundedRectangle(RR(close, 8), brDanger_);
        DrawGlyph(close, L"", 12.0f, brWhite_);
    } else {
        DrawGlyph(close, L"", 12.0f, brMuted_);
    }
}

void UiApp::RenderRail() {
    rt_->FillRectangle(R(0, 52, 230, 568), brSurfaceAlt_);
    rt_->FillRectangle(R(229, 52, 1, 568), brBorder_);
    DrawTextRect(R(24, 72, 180, 20), W("安装进度"), fmtCaption_, brMuted_);

    int active = -1;
    if (page_ == Page::Done) active = 5;
    else if (page_ == Page::Welcome) active = 0;
    else if (page_ == Page::Progress || page_ == Page::Error) {
        Stage s = progress_.stage;
        if (s == Stage::Check || s == Stage::Idle) active = 0;
        else if (s == Stage::Manifest || s == Stage::DownloadMsix || s == Stage::VerifyMsix ||
                 s == Stage::ParseMsix) active = 1;
        else if (s == Stage::InstallMsix) active = 2;
        else if (s == Stage::ResolveKernel || s == Stage::DownloadKernel || s == Stage::DeployKernel) active = 3;
        else if (s == Stage::Finalize || s == Stage::Done) active = 4;
        else if (s == Stage::Failed || s == Stage::Cancelled) {
            Stage last = progress_.stage;
            active = (last == Stage::Idle) ? 0 : 3;
        }
    }
    const wchar_t* labels[5] = {L"检查环境", L"下载安装包", L"安装桌面版", L"部署内核", L"完成"};
    for (int i = 0; i < 5; ++i) {
        float cy = 128.0f + i * 72.0f;
        bool done = (active > i) || (page_ == Page::Done);
        bool cur = (active == i);
        if (i > 0) {
            ID2D1Brush* lb = (done || cur) ? brAccent_ : brBorder_;
            rt_->DrawLine(D2D1::Point2F(38, cy - 32), D2D1::Point2F(38, cy - 14), lb, 2.0f);
        }
        D2D1_ELLIPSE circ = D2D1::Ellipse(D2D1::Point2F(38, cy), 13, 13);
        if (done) {
            rt_->FillEllipse(circ, brSuccess_);
            DrawGlyph(R(25, cy - 13, 26, 26), L"", 11.0f, brWhite_);
        } else if (cur) {
            rt_->FillEllipse(circ, brAccent_);
            wchar_t num[8];
            swprintf(num, 8, L"%d", i + 1);
            if (fmtStepNum_) {
                rt_->DrawTextW(num, (UINT32)wcslen(num), fmtStepNum_, R(25, cy - 13, 26, 26), brWhite_,
                               D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
            }
        } else {
            rt_->FillEllipse(circ, brSurface_);
            rt_->DrawEllipse(circ, brBorder_, 1.0f);
            wchar_t num[8];
            swprintf(num, 8, L"%d", i + 1);
            if (fmtStepNum_) {
                rt_->DrawTextW(num, (UINT32)wcslen(num), fmtStepNum_, R(25, cy - 13, 26, 26), brMuted_,
                               D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
            }
        }
        DrawTextRect(R(62, cy - 10, 150, 24), labels[i], fmtBody_,
                     (cur || done) ? brText_ : brMuted_);
    }

    D2D1_RECT_F badge = R(18, 520, 194, 58);
    rt_->FillRoundedRectangle(RR(badge, 10), brSurface_);
    rt_->DrawRoundedRectangle(RR(badge, 10), brBorder_, 1.0f);
    DrawGlyph(R(30, 532, 22, 22), L"", 14.0f, brSuccess_);
    DrawTextRect(R(58, 528, 142, 18), W("SHA-256 安全校验"), fmtSmall_, brText_);
    DrawTextRect(R(58, 545, 142, 18), W("官方镜像 · 不执行下载内容"), fmtCaption_, brMuted_);
}

void UiApp::RenderWelcome() {
    float x = 262, w = 570;
    DrawTextRect(R(x, 76, w, 38), W("安装 Claude Desktop"), fmtH1_, brText_);
    DrawTextRect(R(x, 116, w, 22),
                 W("从国内镜像获取最新桌面版，并预置 Claude Code 内核，解决对话报错。"),
                 fmtSmall_, brMuted_);

    D2D1_RECT_F status = R(x, 150, w, 56);
    DrawCard(status);
    DrawGlyph(R(x + 16, 166, 22, 22), L"", 13.0f, brAccent_);
    DrawTextRect(R(x + 46, 162, w - 220, 18), W("自动获取最新版本 · 官方 MSIX · SHA-256 校验"),
                 fmtSmall_, brText_);
    DrawTextRect(R(x + 46, 181, w - 220, 18),
                 W("代理: ") + (proxyInfo_.empty() ? W("系统代理（自动）") : proxyInfo_),
                 fmtCaption_, brMuted_);
    DrawTextRect(R(x + w - 154, 162, 140, 18), W("国内镜像"), fmtCaption_, brSuccess_);

    D2D1_RECT_F opts = R(x, 220, w, 228);
    DrawCard(opts);
    DrawCheckbox(R(x + 18, 236, w - 36, 34), true, W("安装 / 更新 Claude Desktop"),
                 W("始终使用镜像最新版本，旧版本自动更新"), HitId::None);
    DrawCheckbox(R(x + 18, 276, w - 36, 34), true, W("预置 Claude Code 内核"),
                 W("解决 Host Claude Code binary not available"), HitId::None);
    DrawCheckbox(R(x + 18, 316, w - 36, 34), shortcut_, W("创建桌面快捷方式"),
                 std::wstring(), HitId::CheckShortcut);
    DrawCheckbox(R(x + 18, 356, w - 36, 34), launch_, W("安装完成后启动 Claude"),
                 std::wstring(), HitId::CheckLaunch);
    DrawCheckbox(R(x + 18, 396, w - 36, 40), forceLatest_,
                 W("强制使用最新内核（实验）"),
                 W("桌面锁定版本与 npm 最新版不一致时，用最新版替换；失败自动回退"),
                 HitId::CheckForce);

    D2D1_RECT_F adv = R(x, 460, 150, 24);
    AddHit(adv, HitId::Advanced);
    DrawTextRect(adv, advanced_ ? W("收起高级选项") : W("高级选项"),
                 fmtSmall_, hover_ == HitId::Advanced ? brAccent_ : brMuted_);
    {
        float cx2 = x + 116, cy2 = 470;
        ID2D1Brush* cb = hover_ == HitId::Advanced ? brAccent_ : brMuted_;
        if (advanced_) {
            rt_->DrawLine(D2D1::Point2F(cx2 - 4, cy2 + 2), D2D1::Point2F(cx2, cy2 - 2), cb, 1.4f);
            rt_->DrawLine(D2D1::Point2F(cx2, cy2 - 2), D2D1::Point2F(cx2 + 4, cy2 + 2), cb, 1.4f);
        } else {
            rt_->DrawLine(D2D1::Point2F(cx2 - 4, cy2 - 2), D2D1::Point2F(cx2, cy2 + 2), cb, 1.4f);
            rt_->DrawLine(D2D1::Point2F(cx2, cy2 + 2), D2D1::Point2F(cx2 + 4, cy2 - 2), cb, 1.4f);
        }
    }

    if (advanced_) {
        D2D1_RECT_F card = R(x, 488, w, 44);
        DrawCard(card);
        DrawCheckbox(R(x + 16, 496, w - 32, 32), repairOnly_,
                     W("仅修复 / 覆盖内核（保留已安装桌面版）"),
                     W("不重新安装桌面版，只部署内核"), HitId::CheckRepair);
    }

    DrawButton(R(x + w - 200, 552, 200, 44), W("开始安装"), true, HitId::Start);
    DrawButton(R(x + w - 320, 552, 108, 44), W("打开日志"), false, HitId::OpenLog);
    DrawTextRect(R(x, 562, 300, 24), W("日志: ") + FileNameOf(logPath_), fmtCaption_, brMuted_);
}

void UiApp::RenderProgress() {
    float x = 262, w = 570;
    DrawTextRect(R(x, 76, w, 34), W("正在安装"), fmtH1_, brText_);
    wchar_t pct[16];
    swprintf(pct, 16, L"%d%%", progress_.overall);
    DrawTextRect(R(x, 112, 170, 58), pct, fmtPercent_, brText_);
    DrawTextRect(R(x + 180, 128, w - 180, 28), StageName(progress_.stage), fmtH2_, brText_);
    DrawTextRect(R(x + 180, 154, w - 180, 20), progress_.detail, fmtSmall_, brMuted_);

    D2D1_RECT_F track = R(x, 180, w, 10);
    rt_->FillRoundedRectangle(RR(track, 5.0f), brTrack_);
    float frac = progress_.overall / 100.0f;
    if (frac > 0.0f) {
        D2D1_RECT_F fill = R(x, 180, w * frac, 10);
        if (fill.right - fill.left < 10.0f) fill.right = fill.left + 10.0f;
        rt_->FillRoundedRectangle(RR(fill, 5.0f), brAccent_);
    }
    if (progress_.total > 0) {
        std::wstring meta = FormatBytes(progress_.done) + L" / " + FormatBytes(progress_.total);
        if (progress_.speed > 0) meta += L"   " + FormatSpeed((uint64_t)progress_.speed);
        if (progress_.eta >= 0) meta += L"   剩余 " + FormatEta(progress_.eta);
        DrawTextRect(R(x, 198, w, 18), meta, fmtCaption_, brMuted_);
    }

    float logTop = 228;
    float logH = logExpanded_ ? 300 : 200;
    RenderLogPanel(R(x, logTop, w, logH));

    DrawButton(R(x + w - 200, 552, 200, 44), W("取消"), false, HitId::Cancel);
    DrawTextRect(R(x, 562, 440, 24), W("下载可断点续传；安装期间请勿关闭窗口"),
                 fmtCaption_, brMuted_);
}

void UiApp::RenderLogPanel(const D2D1_RECT_F& rect) {
    DrawCard(rect);
    DrawTextRect(R(rect.left + 16, rect.top + 10, 200, 18), W("安装日志"), fmtSmall_, brText_);
    D2D1_RECT_F toggle = R(rect.right - 92, rect.top + 8, 78, 22);
    AddHit(toggle, HitId::ToggleLog);
    DrawTextRect(toggle, logExpanded_ ? W("收起") : W("展开"), fmtCaption_,
                 hover_ == HitId::ToggleLog ? brAccent_ : brMuted_, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    {
        float cx2 = rect.right - 20, cy2 = rect.top + 17;
        if (logExpanded_) {
            rt_->DrawLine(D2D1::Point2F(cx2 - 4, cy2 + 2), D2D1::Point2F(cx2, cy2 - 2), brMuted_, 1.4f);
            rt_->DrawLine(D2D1::Point2F(cx2, cy2 - 2), D2D1::Point2F(cx2 + 4, cy2 + 2), brMuted_, 1.4f);
        } else {
            rt_->DrawLine(D2D1::Point2F(cx2 - 4, cy2 - 2), D2D1::Point2F(cx2, cy2 + 2), brMuted_, 1.4f);
            rt_->DrawLine(D2D1::Point2F(cx2, cy2 + 2), D2D1::Point2F(cx2 + 4, cy2 - 2), brMuted_, 1.4f);
        }
    }
    rt_->FillRectangle(R(rect.left + 1, rect.top + 34, rect.right - rect.left - 2, 1), brBorder_);

    D2D1_RECT_F clip = R(rect.left + 14, rect.top + 40, rect.right - rect.left - 28,
                         rect.bottom - rect.top - 48);
    rt_->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    if (logs_.empty()) {
        DrawTextRect(R(clip.left, clip.top + 4, clip.right - clip.left, 18), W("等待开始…"),
                     fmtMono_, brMuted_);
    } else {
        int maxLines = (int)((clip.bottom - clip.top) / 15.0f);
        if (maxLines < 1) maxLines = 1;
        int start = (int)logs_.size() - maxLines;
        if (start < 0) start = 0;
        float y = clip.top;
        for (int i = start; i < (int)logs_.size(); ++i) {
            ID2D1Brush* b = logs_[i].level == LogLevel::Error ? brDanger_
                            : logs_[i].level == LogLevel::Warn ? brWarning_
                            : logs_[i].level == LogLevel::Ok ? brSuccess_ : brMuted_;
            DrawTextRect(R(clip.left, y, clip.right - clip.left, 16), logs_[i].text, fmtMono_, b);
            y += 15.0f;
        }
    }
    rt_->PopAxisAlignedClip();
}

void UiApp::RenderDone() {
    float x = 262, w = 570;
    float anim = checkAnim_;
    D2D1_ELLIPSE circ = D2D1::Ellipse(D2D1::Point2F(x + 28, 100), 26 * anim + 2, 26 * anim + 2);
    rt_->FillEllipse(circ, brSuccess_);
    if (anim > 0.6f) DrawGlyph(R(x + 2, 74, 52, 52), L"", 24.0f, brWhite_);
    DrawTextRect(R(x + 70, 78, w - 70, 36), W("安装完成"), fmtH1_, brText_);
    DrawTextRect(R(x + 70, 114, w - 70, 20), W("Claude Desktop 与 Claude Code 内核已就绪"),
                 fmtSmall_, brMuted_);

    D2D1_RECT_F card = R(x, 160, w, 256);
    DrawCard(card);
    struct Row { const wchar_t* label; std::wstring value; };
    Row rows[6] = {
        {L"桌面版", summary_.desktopVersion},
        {L"桌面锁定内核 P", summary_.pinnedVersion},
        {L"最新内核 L", summary_.latestVersion},
        {L"实际部署", summary_.deployedVersion + (summary_.forceMode ? W("（实验）") : std::wstring())},
        {L"SHA-256", summary_.checksum.size() > 20 ? summary_.checksum.substr(0, 20) + L"…" : summary_.checksum},
        {L"内核路径", summary_.kernelPath}
    };
    float y = 178;
    for (int i = 0; i < 6; ++i) {
        DrawTextRect(R(x + 20, y, 146, 18), rows[i].label, fmtCaption_, brMuted_);
        D2D1_RECT_F valueRect = R(x + 168, y - 1, w - 188, 20);
        std::wstring value = rows[i].value;
        if (i == 5 && value.size() > 64)
            value = L"…\\" + value.substr(value.size() - 60);
        if (i == 5) DrawTextEllipsis(valueRect, value, fmtSmall_, brText_);
        else DrawTextRect(valueRect, value, fmtSmall_, brText_);
        y += 37;
    }

    if (summary_.forceMode) {
        D2D1_RECT_F warn = R(x, 430, w, 48);
        rt_->FillRoundedRectangle(RR(warn, 10), brSurface_);
        rt_->DrawRoundedRectangle(RR(warn, 10), brWarning_, 1.0f);
        DrawGlyph(R(x + 14, 443, 20, 20), L"", 13.0f, brWarning_);
        DrawTextRect(R(x + 44, 438, w - 58, 32),
                     W("实验模式：Desktop 锁定 ") + summary_.pinnedVersion +
                         W("，实际运行 ") + summary_.deployedVersion +
                         W("。如仍报错，请点击“恢复官方内核”。"),
                     fmtCaption_, brMuted_);
    }

    DrawButton(R(x, 552, 170, 44), W("恢复官方内核"), false, HitId::Restore);
    DrawButton(R(x + 180, 552, 104, 44), W("打开日志"), false, HitId::OpenLog);
    DrawButton(R(x + 294, 552, 80, 44), W("完成"), false, HitId::Finish);
    DrawButton(R(x + w - 190, 552, 190, 44), W("启动 Claude"), true, HitId::Launch,
               !summary_.aumid.empty());
}

void UiApp::RenderError() {
    float x = 262, w = 570;
    DrawTextRect(R(x, 76, w, 36), W("安装失败"), fmtH1_, brDanger_);
    D2D1_RECT_F card = R(x, 130, w, 250);
    DrawCard(card);
    DrawTextRect(R(x + 20, 148, w - 40, 200), error_, fmtBody_, brText_);
    DrawButton(R(x + w - 200, 552, 200, 44), W("重试"), true, HitId::Retry);
    DrawButton(R(x + w - 320, 552, 108, 44), W("打开日志"), false, HitId::OpenLog);
    DrawButton(R(x, 552, 160, 44), W("完成"), false, HitId::Finish);
    DrawTextRect(R(x, 400, w, 40), W("提示：可尝试重新运行安装器；下载支持断点续传。"),
                 fmtSmall_, brMuted_);
}

} // namespace cdi
