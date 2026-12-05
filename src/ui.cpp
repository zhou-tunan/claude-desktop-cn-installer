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

static D2D1_COLOR_F WithAlpha(D2D1_COLOR_F c, float a) {
    c.a = a;
    return c;
}

static const wchar_t* kUiVersion = L"1.1.0";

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
      d2d_(NULL), dwrite_(NULL), wic_(NULL), logo_(NULL), strokeRound_(NULL),
      geomShield_(NULL), glow_(NULL), rt_(NULL), brBg_(NULL), brSurface_(NULL),
      brSurfaceAlt_(NULL), brBorder_(NULL), brText_(NULL), brMuted_(NULL),
      brAccent_(NULL), brAccentHover_(NULL), brAccentPressed_(NULL), brSuccess_(NULL),
      brDanger_(NULL), brWarning_(NULL), brTrack_(NULL), brWhite_(NULL),
      brAccentSoft_(NULL), brSuccessSoft_(NULL), brWarningSoft_(NULL), brDangerSoft_(NULL),
      brDivider_(NULL), brShadow_(NULL),
      fmtH1_(NULL), fmtBrand_(NULL), fmtH2_(NULL), fmtBody_(NULL), fmtSmall_(NULL), fmtCaption_(NULL),
      fmtBodyBold_(NULL), fmtTiny_(NULL),
      fmtMono_(NULL), fmtButton_(NULL), fmtPercent_(NULL), fmtGlyph_(NULL),
      fmtStepNum_(NULL) {}

UiApp::~UiApp() {
    if (worker_.joinable()) worker_.detach();
    DiscardDeviceResources();
    if (rt_) { rt_->Release(); rt_ = NULL; }
    IDWriteTextFormat* fmts[] = {fmtH1_, fmtBrand_, fmtH2_, fmtBody_, fmtSmall_, fmtCaption_,
                                 fmtBodyBold_, fmtTiny_, fmtMono_, fmtButton_, fmtPercent_,
                                 fmtGlyph_, fmtStepNum_};
    for (size_t i = 0; i < sizeof(fmts) / sizeof(fmts[0]); ++i) if (fmts[i]) fmts[i]->Release();
    for (std::map<int, IDWriteTextFormat*>::iterator it = glyphCenter_.begin(); it != glyphCenter_.end(); ++it)
        if (it->second) it->second->Release();
    for (std::map<int, IDWriteTextFormat*>::iterator it = glyphTrailing_.begin(); it != glyphTrailing_.end(); ++it)
        if (it->second) it->second->Release();
    if (geomShield_) { geomShield_->Release(); geomShield_ = NULL; }
    if (strokeRound_) { strokeRound_->Release(); strokeRound_ = NULL; }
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
    if (!strokeRound_ && d2d_) {
        D2D1_STROKE_STYLE_PROPERTIES props;
        props.startCap = D2D1_CAP_STYLE_ROUND;
        props.endCap = D2D1_CAP_STYLE_ROUND;
        props.dashCap = D2D1_CAP_STYLE_ROUND;
        props.lineJoin = D2D1_LINE_JOIN_ROUND;
        props.miterLimit = 10.0f;
        props.dashStyle = D2D1_DASH_STYLE_SOLID;
        props.dashOffset = 0.0f;
        d2d_->CreateStrokeStyle(props, NULL, 0, &strokeRound_);
    }
    if (!geomShield_ && d2d_) {
        ID2D1PathGeometry* g = NULL;
        if (SUCCEEDED(d2d_->CreatePathGeometry(&g)) && g) {
            ID2D1GeometrySink* sink = NULL;
            if (SUCCEEDED(g->Open(&sink)) && sink) {
                sink->BeginFigure(D2D1::Point2F(12.0f, 2.0f), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(D2D1::Point2F(20.0f, 5.0f));
                sink->AddLine(D2D1::Point2F(20.0f, 11.0f));
                sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(20.0f, 16.5f),
                                                    D2D1::Point2F(16.0f, 20.0f),
                                                    D2D1::Point2F(12.0f, 22.0f)));
                sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(8.0f, 20.0f),
                                                    D2D1::Point2F(4.0f, 16.5f),
                                                    D2D1::Point2F(4.0f, 11.0f)));
                sink->AddLine(D2D1::Point2F(4.0f, 5.0f));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                sink->Release();
                geomShield_ = g;
            } else {
                g->Release();
            }
        }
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
    fmtBodyBold_ = MakeFormat(dwrite_, ui, DWRITE_FONT_WEIGHT_SEMI_BOLD, 13.5f);
    fmtSmall_ = MakeFormat(dwrite_, ui, DWRITE_FONT_WEIGHT_NORMAL, 12.0f);
    fmtCaption_ = MakeFormat(dwrite_, ui, DWRITE_FONT_WEIGHT_NORMAL, 11.0f);
    fmtTiny_ = MakeFormat(dwrite_, ui, DWRITE_FONT_WEIGHT_NORMAL, 10.5f,
                          DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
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
        t.bg = C(0xFAF9F5); t.surface = C(0xFFFFFF); t.surfaceAlt = C(0xF4F1EA);
        t.border = C(0xE7E1D8); t.divider = C(0xF0EBE2);
        t.text = C(0x23211F); t.muted = C(0x6F6A63);
        t.accent = C(0xD97757); t.accentHover = C(0xC96545); t.accentPressed = C(0xB85738);
        t.success = C(0x3E8E6E); t.danger = C(0xC0453B); t.warning = C(0xB7791F);
        t.track = C(0xEDE7DD); t.white = C(0xFFFFFF); t.shadow = C(0x2B2118);
    } else {
        t.bg = C(0x1B1A18); t.surface = C(0x242220); t.surfaceAlt = C(0x1F1E1C);
        t.border = C(0x35322E); t.divider = C(0x2E2B28);
        t.text = C(0xF2EFE9); t.muted = C(0xA39D94);
        t.accent = C(0xE08A6A); t.accentHover = C(0xE99A7D); t.accentPressed = C(0xC97658);
        t.success = C(0x5BBF95); t.danger = C(0xE06C5F); t.warning = C(0xD9A441);
        t.track = C(0x322F2B); t.white = C(0xFFFFFF); t.shadow = C(0x000000);
    }
    if (brBg_) brBg_->SetColor(t.bg);
    if (brSurface_) brSurface_->SetColor(t.surface);
    if (brSurfaceAlt_) brSurfaceAlt_->SetColor(t.surfaceAlt);
    if (brBorder_) brBorder_->SetColor(t.border);
    if (brDivider_) brDivider_->SetColor(t.divider);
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
    if (brAccentSoft_) brAccentSoft_->SetColor(WithAlpha(t.accent, 0.13f));
    if (brSuccessSoft_) brSuccessSoft_->SetColor(WithAlpha(t.success, 0.14f));
    if (brWarningSoft_) brWarningSoft_->SetColor(WithAlpha(t.warning, 0.14f));
    if (brDangerSoft_) brDangerSoft_->SetColor(WithAlpha(t.danger, 0.13f));
    if (brShadow_) brShadow_->SetColor(t.shadow);

    if (glow_) { glow_->Release(); glow_ = NULL; }
    if (rt_) {
        D2D1_GRADIENT_STOP stops[2];
        stops[0].position = 0.0f;
        stops[0].color = WithAlpha(t.accent, light_ ? 0.11f : 0.14f);
        stops[1].position = 1.0f;
        stops[1].color = WithAlpha(t.accent, 0.0f);
        ID2D1GradientStopCollection* coll = NULL;
        if (SUCCEEDED(rt_->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2,
                                                        D2D1_EXTEND_MODE_CLAMP, &coll)) && coll) {
            D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES props;
            props.center = D2D1::Point2F(842.0f, 46.0f);
            props.gradientOriginOffset = D2D1::Point2F(0.0f, 0.0f);
            props.radiusX = 470.0f;
            props.radiusY = 470.0f;
            rt_->CreateRadialGradientBrush(props, coll, &glow_);
            coll->Release();
        }
    }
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
    rt_->CreateSolidColorBrush(white, &brAccentSoft_);
    rt_->CreateSolidColorBrush(white, &brSuccessSoft_);
    rt_->CreateSolidColorBrush(white, &brWarningSoft_);
    rt_->CreateSolidColorBrush(white, &brDangerSoft_);
    rt_->CreateSolidColorBrush(white, &brDivider_);
    rt_->CreateSolidColorBrush(white, &brShadow_);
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
        &brWarning_, &brTrack_, &brWhite_, &brAccentSoft_, &brSuccessSoft_,
        &brWarningSoft_, &brDangerSoft_, &brDivider_, &brShadow_
    };
    for (size_t i = 0; i < sizeof(brushes) / sizeof(brushes[0]); ++i) {
        if (*brushes[i]) { (*brushes[i])->Release(); *brushes[i] = NULL; }
    }
    if (glow_) { glow_->Release(); glow_ = NULL; }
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

void UiApp::DrawShadow(const D2D1_RECT_F& rect, float radius, float alpha) {
    if (!brShadow_) return;
    for (int i = 0; i < 2; ++i) {
        float spread = 1.0f + i * 3.0f;
        D2D1_RECT_F r = D2D1::RectF(rect.left - spread,
                                    rect.top + 2.0f + i * 2.0f,
                                    rect.right + spread,
                                    rect.bottom + 3.0f + i * 3.0f);
        brShadow_->SetOpacity(alpha * (i == 0 ? 1.0f : 0.55f));
        rt_->FillRoundedRectangle(RR(r, radius + spread), brShadow_);
    }
    brShadow_->SetOpacity(1.0f);
}

void UiApp::DrawCard(const D2D1_RECT_F& rect) {
    DrawShadow(rect, 12.0f, light_ ? 0.055f : 0.24f);
    rt_->FillRoundedRectangle(RR(rect, 12.0f), brSurface_);
    rt_->DrawRoundedRectangle(RR(rect, 12.0f), brBorder_, 1.0f);
}

void UiApp::DrawPill(const D2D1_RECT_F& rect, const std::wstring& text,
                     ID2D1Brush* bg, ID2D1Brush* fg) {
    float h = rect.bottom - rect.top;
    rt_->FillRoundedRectangle(RR(rect, h * 0.5f), bg);
    DrawTextRect(rect, text, fmtTiny_, fg);
}

void UiApp::DrawCheck(const D2D1_RECT_F& rect, float stroke, ID2D1Brush* brush) {
    float w = rect.right - rect.left, h = rect.bottom - rect.top;
    D2D1_POINT_2F p1 = D2D1::Point2F(rect.left + w * 0.22f, rect.top + h * 0.52f);
    D2D1_POINT_2F p2 = D2D1::Point2F(rect.left + w * 0.42f, rect.top + h * 0.72f);
    D2D1_POINT_2F p3 = D2D1::Point2F(rect.left + w * 0.78f, rect.top + h * 0.30f);
    rt_->DrawLine(p1, p2, brush, stroke, strokeRound_);
    rt_->DrawLine(p2, p3, brush, stroke, strokeRound_);
}

void UiApp::DrawShield(const D2D1_RECT_F& rect, ID2D1Brush* brush) {
    if (!geomShield_) return;
    float s = (rect.right - rect.left) / 24.0f;
    D2D1_MATRIX_3X2_F base = D2D1::Matrix3x2F::Scale(fit_, fit_);
    rt_->SetTransform(base * D2D1::Matrix3x2F::Scale(s, s) *
                      D2D1::Matrix3x2F::Translation(rect.left, rect.top));
    rt_->FillGeometry(geomShield_, brush);
    rt_->SetTransform(base);
}

void UiApp::DrawWarningIcon(const D2D1_RECT_F& rect, ID2D1Brush* brush) {
    float w = rect.right - rect.left, h = rect.bottom - rect.top;
    D2D1_POINT_2F a = D2D1::Point2F(rect.left + w * 0.5f, rect.top + h * 0.12f);
    D2D1_POINT_2F b = D2D1::Point2F(rect.right - w * 0.08f, rect.bottom - h * 0.12f);
    D2D1_POINT_2F c = D2D1::Point2F(rect.left + w * 0.08f, rect.bottom - h * 0.12f);
    rt_->DrawLine(a, b, brush, 1.6f, strokeRound_);
    rt_->DrawLine(b, c, brush, 1.6f, strokeRound_);
    rt_->DrawLine(c, a, brush, 1.6f, strokeRound_);
    rt_->DrawLine(D2D1::Point2F(rect.left + w * 0.5f, rect.top + h * 0.38f),
                  D2D1::Point2F(rect.left + w * 0.5f, rect.top + h * 0.62f),
                  brush, 1.6f, strokeRound_);
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rect.left + w * 0.5f, rect.top + h * 0.76f),
                                   1.0f, 1.0f), brush);
}

void UiApp::DrawDownloadIcon(const D2D1_RECT_F& rect, ID2D1Brush* brush) {
    float w = rect.right - rect.left, h = rect.bottom - rect.top;
    float cx = rect.left + w * 0.5f;
    rt_->DrawLine(D2D1::Point2F(cx, rect.top + h * 0.14f),
                  D2D1::Point2F(cx, rect.top + h * 0.62f), brush, 1.6f, strokeRound_);
    rt_->DrawLine(D2D1::Point2F(cx - w * 0.24f, rect.top + h * 0.44f),
                  D2D1::Point2F(cx, rect.top + h * 0.64f), brush, 1.6f, strokeRound_);
    rt_->DrawLine(D2D1::Point2F(cx + w * 0.24f, rect.top + h * 0.44f),
                  D2D1::Point2F(cx, rect.top + h * 0.64f), brush, 1.6f, strokeRound_);
    rt_->DrawLine(D2D1::Point2F(rect.left + w * 0.18f, rect.bottom - h * 0.12f),
                  D2D1::Point2F(rect.right - w * 0.18f, rect.bottom - h * 0.12f),
                  brush, 1.6f, strokeRound_);
}

void UiApp::DrawMoon(const D2D1_RECT_F& rect, ID2D1Brush* brush, ID2D1Brush* bg) {
    float w = rect.right - rect.left, h = rect.bottom - rect.top;
    float r = w * 0.42f;
    float cx = rect.left + w * 0.5f, cy = rect.top + h * 0.5f;
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush);
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + r * 0.45f, cy - r * 0.32f),
                                   r * 0.86f, r * 0.86f), bg);
}

void UiApp::DrawSun(const D2D1_RECT_F& rect, ID2D1Brush* brush) {
    float w = rect.right - rect.left, h = rect.bottom - rect.top;
    float cx = rect.left + w * 0.5f, cy = rect.top + h * 0.5f;
    float r = w * 0.20f;
    rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), brush, 1.4f, strokeRound_);
    for (int i = 0; i < 8; ++i) {
        double a = i * 3.14159265358979 / 4.0;
        float x1 = cx + (float)cos(a) * (r + 2.4f);
        float y1 = cy + (float)sin(a) * (r + 2.4f);
        float x2 = cx + (float)cos(a) * (r + 4.6f);
        float y2 = cy + (float)sin(a) * (r + 4.6f);
        rt_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush, 1.4f, strokeRound_);
    }
}

void UiApp::DrawOptionRow(const D2D1_RECT_F& rect, bool checked, bool required,
                          const std::wstring& label, const std::wstring& sub, HitId id) {
    bool interactive = (id != HitId::None);
    if (interactive) AddHit(rect, id);
    bool hover = interactive && hover_ == id;
    if (hover) rt_->FillRoundedRectangle(RR(rect, 8.0f), brSurfaceAlt_);

    float cy = (rect.top + rect.bottom) * 0.5f;
    D2D1_RECT_F box = R(rect.left + 10, cy - 10, 20, 20);
    if (checked) {
        rt_->FillRoundedRectangle(RR(box, 6.0f), brAccent_);
        DrawCheck(R(box.left + 4, box.top + 4, 12, 12), 1.8f, brWhite_);
    } else {
        rt_->FillRoundedRectangle(RR(box, 6.0f), brSurface_);
        rt_->DrawRoundedRectangle(RR(box, 6.0f), hover ? brAccent_ : brBorder_, 1.2f);
    }

    float tx = rect.left + 42;
    float tw = rect.right - tx - (required ? 66.0f : 16.0f);
    if (sub.empty()) {
        DrawTextRect(R(tx, cy - 10, tw, 20), label, fmtBody_, brText_);
    } else {
        DrawTextRect(R(tx, rect.top + 7, tw, 20), label, fmtBody_, brText_);
        DrawTextEllipsis(R(tx, rect.top + 26, tw, 18), sub, fmtCaption_, brMuted_);
    }
    if (required) {
        DrawPill(R(rect.right - 58, cy - 10, 46, 20), W("必选"), brSurfaceAlt_, brMuted_);
    }
}

void UiApp::DrawCheckbox(const D2D1_RECT_F& rect, bool checked, const std::wstring& label,
                         const std::wstring& sub, HitId id) {
    DrawOptionRow(rect, checked, false, label, sub, id);
}

void UiApp::DrawButton(const D2D1_RECT_F& rect, const std::wstring& label, bool primary,
                       HitId id, bool enabled) {
    AddHit(rect, enabled ? id : HitId::None);
    bool hover = enabled && hover_ == id;
    bool press = enabled && pressed_ == id;
    if (primary) {
        DrawShadow(rect, 10.0f, light_ ? 0.20f : 0.35f);
        ID2D1Brush* b = press ? brAccentPressed_ : (hover ? brAccentHover_ : brAccent_);
        rt_->FillRoundedRectangle(RR(rect, 10.0f), b);
        DrawTextRect(rect, label, fmtButton_, brWhite_);
    } else {
        rt_->FillRoundedRectangle(RR(rect, 10.0f), hover ? brSurfaceAlt_ : brSurface_);
        rt_->DrawRoundedRectangle(RR(rect, 10.0f), hover ? brAccent_ : brBorder_, 1.0f);
        DrawTextRect(rect, label, fmtButton_, enabled ? brText_ : brMuted_);
    }
}

// ---------------- rendering ----------------
void UiApp::Render() {
    try {
        if (!EnsureDeviceResources()) return;
        hits_.clear();
        rt_->BeginDraw();
        rt_->SetTransform(D2D1::Matrix3x2F::Scale(fit_, fit_));
        rt_->Clear(brBg_ ? brBg_->GetColor() : C(0xFAF9F5));
        if (glow_) rt_->FillRectangle(R(232, 52, 648, 568), glow_);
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

    // Official Claude app icon (extracted from the official MSIX at build time).
    if (logo_) {
        rt_->DrawBitmap(logo_, R(16, 8, 36, 36), 1.0f,
                        D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else {
        const float cx = 34.0f, cy = 26.0f;
        const float lens[12] = {12.0f, 8.6f, 11.0f, 9.2f, 12.0f, 8.6f,
                                11.0f, 9.2f, 12.0f, 8.6f, 11.0f, 9.2f};
        for (int i = 0; i < 12; ++i) {
            double a = -3.14159265358979 / 2.0 + i * 2.0 * 3.14159265358979 / 12.0;
            float x1 = cx + (float)cos(a) * 2.8f;
            float y1 = cy + (float)sin(a) * 2.8f;
            float x2 = cx + (float)cos(a) * lens[i];
            float y2 = cy + (float)sin(a) * lens[i];
            rt_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brAccent_, 1.7f, strokeRound_);
        }
    }
    DrawTextRect(R(62, 1, 220, 26), L"Claude", fmtBrand_, brText_);
    DrawTextRect(R(62, 26, 320, 20), W("Desktop 安装器 · 国内网络"), fmtCaption_, brMuted_);

    struct Ctrl { D2D1_RECT_F rect; HitId id; };
    Ctrl ctrls[3] = {
        {R(742, 10, 32, 32), HitId::Theme},
        {R(782, 10, 32, 32), HitId::Minimize},
        {R(822, 10, 32, 32), HitId::Close}
    };
    for (int i = 0; i < 3; ++i) {
        AddHit(ctrls[i].rect, ctrls[i].id);
        bool hover = hover_ == ctrls[i].id;
        bool isClose = ctrls[i].id == HitId::Close;
        if (hover)
            rt_->FillRoundedRectangle(RR(ctrls[i].rect, 8.0f),
                                      isClose ? brDanger_ : brSurfaceAlt_);
        ID2D1Brush* fg = (hover && isClose) ? brWhite_ : brMuted_;
        float cx = (ctrls[i].rect.left + ctrls[i].rect.right) * 0.5f;
        float cy = (ctrls[i].rect.top + ctrls[i].rect.bottom) * 0.5f;
        if (ctrls[i].id == HitId::Theme) {
            if (light_) DrawMoon(R(cx - 8, cy - 8, 16, 16), fg, hover ? brSurfaceAlt_ : brSurface_);
            else DrawSun(R(cx - 8, cy - 8, 16, 16), fg);
        } else if (ctrls[i].id == HitId::Minimize) {
            rt_->DrawLine(D2D1::Point2F(cx - 5.0f, cy + 0.5f), D2D1::Point2F(cx + 5.0f, cy + 0.5f),
                          fg, 1.2f, strokeRound_);
        } else {
            rt_->DrawLine(D2D1::Point2F(cx - 4.5f, cy - 4.5f), D2D1::Point2F(cx + 4.5f, cy + 4.5f),
                          fg, 1.3f, strokeRound_);
            rt_->DrawLine(D2D1::Point2F(cx + 4.5f, cy - 4.5f), D2D1::Point2F(cx - 4.5f, cy + 4.5f),
                          fg, 1.3f, strokeRound_);
        }
    }
}

void UiApp::RenderRail() {
    rt_->FillRectangle(R(0, 52, 232, 568), brSurfaceAlt_);
    rt_->FillRectangle(R(231, 52, 1, 568), brBorder_);
    DrawTextRect(R(28, 74, 180, 18), W("安装步骤"), fmtCaption_, brMuted_);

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
        else active = 3;
    }

    const wchar_t* labels[5] = {L"检查环境", L"下载安装包", L"安装桌面版", L"部署内核", L"完成"};
    const wchar_t* subs[5] = {L"系统与磁盘空间", L"国内镜像 · SHA-256", L"官方 MSIX",
                              L"host / VM agent", L"校验与快捷方式"};
    const float top = 120.0f, gap = 64.0f;
    for (int i = 0; i < 5; ++i) {
        float cy = top + i * gap;
        bool done = (active > i) || (page_ == Page::Done);
        bool cur = (active == i);
        if (i > 0) {
            ID2D1Brush* lb = (done || cur) ? brAccent_ : brBorder_;
            rt_->DrawLine(D2D1::Point2F(40, cy - gap + 18.0f), D2D1::Point2F(40, cy - 18.0f),
                          lb, 2.0f, strokeRound_);
        }
        D2D1_ELLIPSE circ = D2D1::Ellipse(D2D1::Point2F(40, cy), 14, 14);
        wchar_t num[8];
        swprintf(num, 8, L"%d", i + 1);
        if (done) {
            rt_->FillEllipse(circ, brSuccess_);
            DrawCheck(R(33, cy - 7, 14, 14), 1.8f, brWhite_);
        } else if (cur) {
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(40, cy), 21, 21), brAccentSoft_);
            rt_->FillEllipse(circ, brAccent_);
            if (fmtStepNum_)
                rt_->DrawTextW(num, (UINT32)wcslen(num), fmtStepNum_, R(26, cy - 14, 28, 28),
                               brWhite_, D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
        } else {
            rt_->FillEllipse(circ, brSurface_);
            rt_->DrawEllipse(circ, brBorder_, 1.2f);
            if (fmtStepNum_)
                rt_->DrawTextW(num, (UINT32)wcslen(num), fmtStepNum_, R(26, cy - 14, 28, 28),
                               brMuted_, D2D1_DRAW_TEXT_OPTIONS_CLIP, DWRITE_MEASURING_MODE_NATURAL);
        }
        DrawTextRect(R(66, cy - 11, 150, 20), labels[i], cur ? fmtBodyBold_ : fmtBody_,
                     (cur || done) ? brText_ : brMuted_);
        if (cur) DrawTextRect(R(66, cy + 9, 150, 16), subs[i], fmtCaption_, brMuted_);
    }

    D2D1_RECT_F badge = R(20, 468, 192, 66);
    DrawCard(badge);
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(badge.left + 28, badge.top + 33), 16, 16),
                     brSuccessSoft_);
    DrawShield(R(badge.left + 19, badge.top + 24, 18, 18), brSuccess_);
    DrawTextRect(R(badge.left + 52, badge.top + 16, 130, 18), W("SHA-256 校验"), fmtSmall_, brText_);
    DrawTextRect(R(badge.left + 52, badge.top + 35, 130, 18), W("不执行下载内容"), fmtCaption_, brMuted_);

    DrawTextRect(R(20, 552, 192, 16), std::wstring(L"v") + kUiVersion + L" · MIT", fmtCaption_, brMuted_);
}

void UiApp::RenderWelcome() {
    const float x = 264.0f, w = 568.0f;
    DrawTextRect(R(x, 72, w, 40), W("安装 Claude Desktop"), fmtH1_, brText_);
    DrawTextRect(R(x, 114, w, 22),
                 W("从国内镜像获取最新桌面版，并预置 Claude Code 内核。"),
                 fmtSmall_, brMuted_);

    D2D1_RECT_F status = R(x, 146, w, 58);
    DrawCard(status);
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(status.left + 30, status.top + 29), 16, 16),
                     brAccentSoft_);
    DrawDownloadIcon(R(status.left + 22, status.top + 21, 16, 16), brAccent_);
    DrawTextRect(R(status.left + 56, status.top + 11, w - 180, 20), W("自动获取最新版本"),
                 fmtBodyBold_, brText_);
    std::wstring proxyText = W("官方 MSIX · SHA-256 校验 · 代理 ") +
                             (proxyInfo_.empty() ? W("系统（自动）") : proxyInfo_);
    DrawTextEllipsis(R(status.left + 56, status.top + 31, w - 180, 18), proxyText,
                     fmtCaption_, brMuted_);
    DrawPill(R(status.right - 100, status.top + 17, 84, 24), W("国内镜像"),
             brSuccessSoft_, brSuccess_);

    const float cardTop = 216.0f;
    D2D1_RECT_F opts = R(x, cardTop, w, 232);
    DrawCard(opts);

    float ry = cardTop + 8.0f;
    DrawOptionRow(R(x + 8, ry, w - 16, 48), true, true,
                  W("安装 / 更新 Claude Desktop"),
                  W("始终使用镜像最新版本，旧版本自动更新"), HitId::None);
    ry += 48.0f;
    rt_->FillRectangle(R(x + 20, ry, w - 40, 1), brDivider_);
    DrawOptionRow(R(x + 8, ry, w - 16, 48), true, true,
                  W("预置 Claude Code 内核"),
                  W("解决 Host Claude Code binary not available"), HitId::None);
    ry += 48.0f;
    rt_->FillRectangle(R(x + 20, ry, w - 40, 1), brDivider_);
    DrawOptionRow(R(x + 8, ry, w - 16, 36), shortcut_, false,
                  W("创建桌面快捷方式"), std::wstring(), HitId::CheckShortcut);
    ry += 36.0f;
    rt_->FillRectangle(R(x + 20, ry, w - 40, 1), brDivider_);
    DrawOptionRow(R(x + 8, ry, w - 16, 36), launch_, false,
                  W("安装完成后启动 Claude"), std::wstring(), HitId::CheckLaunch);
    ry += 36.0f;
    rt_->FillRectangle(R(x + 20, ry, w - 40, 1), brDivider_);
    DrawOptionRow(R(x + 8, ry, w - 16, 48), forceLatest_, false,
                  W("强制使用最新内核（实验）"),
                  W("桌面锁定版本与 npm 最新版不一致时替换；3P 模式自动跳过"),
                  HitId::CheckForce);

    const float advY = cardTop + 232.0f + 10.0f;
    D2D1_RECT_F adv = R(x, advY, 150, 24);
    AddHit(adv, HitId::Advanced);
    ID2D1Brush* ac = hover_ == HitId::Advanced ? brAccent_ : brMuted_;
    DrawTextRect(adv, advanced_ ? W("收起高级选项") : W("高级选项"), fmtSmall_, ac);
    {
        float cx2 = x + 118.0f, cy2 = advY + 12.0f;
        if (advanced_) {
            rt_->DrawLine(D2D1::Point2F(cx2 - 4, cy2 + 2), D2D1::Point2F(cx2, cy2 - 2),
                          ac, 1.4f, strokeRound_);
            rt_->DrawLine(D2D1::Point2F(cx2, cy2 - 2), D2D1::Point2F(cx2 + 4, cy2 + 2),
                          ac, 1.4f, strokeRound_);
        } else {
            rt_->DrawLine(D2D1::Point2F(cx2 - 4, cy2 - 2), D2D1::Point2F(cx2, cy2 + 2),
                          ac, 1.4f, strokeRound_);
            rt_->DrawLine(D2D1::Point2F(cx2, cy2 + 2), D2D1::Point2F(cx2 + 4, cy2 - 2),
                          ac, 1.4f, strokeRound_);
        }
    }

    if (advanced_) {
        D2D1_RECT_F card = R(x, advY + 28, w, 52);
        DrawCard(card);
        DrawOptionRow(R(x + 8, advY + 30, w - 16, 48), repairOnly_, false,
                      W("仅修复 / 覆盖内核（保留已安装桌面版）"),
                      W("不重新安装桌面版，只部署内核"), HitId::CheckRepair);
    }

    DrawButton(R(x + w - 190, 548, 190, 44), W("开始安装"), true, HitId::Start);
    DrawButton(R(x + w - 300, 548, 100, 44), W("打开日志"), false, HitId::OpenLog);
    DrawTextEllipsis(R(x, 558, w - 320, 20), W("日志 ") + FileNameOf(logPath_),
                     fmtCaption_, brMuted_);
}

void UiApp::RenderProgress() {
    const float x = 264.0f, w = 568.0f;
    DrawTextRect(R(x, 72, w, 40), W("正在安装"), fmtH1_, brText_);

    wchar_t pct[16];
    swprintf(pct, 16, L"%d%%", progress_.overall);
    DrawTextRect(R(x, 110, 150, 60), pct, fmtPercent_, brText_);
    DrawPill(R(x + 160, 118, 132, 24), StageName(progress_.stage), brAccentSoft_, brAccent_);
    DrawTextEllipsis(R(x + 160, 150, w - 160, 20), progress_.detail, fmtSmall_, brMuted_);

    D2D1_RECT_F track = R(x, 184, w, 8);
    rt_->FillRoundedRectangle(RR(track, 4.0f), brTrack_);
    float frac = progress_.overall / 100.0f;
    if (frac > 0.0f) {
        float fw = w * frac;
        if (fw < 8.0f) fw = 8.0f;
        rt_->FillRoundedRectangle(RR(R(x, 184, fw, 8), 4.0f), brAccent_);
    }
    if (progress_.total > 0) {
        std::wstring meta = FormatBytes(progress_.done) + L" / " + FormatBytes(progress_.total);
        if (progress_.speed > 0) meta += L"   " + FormatSpeed((uint64_t)progress_.speed);
        if (progress_.eta >= 0) meta += L"   剩余 " + FormatEta(progress_.eta);
        DrawTextRect(R(x, 200, w, 18), meta, fmtCaption_, brMuted_);
    }

    float logH = logExpanded_ ? 300.0f : 196.0f;
    RenderLogPanel(R(x, 226, w, logH));

    DrawButton(R(x + w - 190, 548, 190, 44), W("取消"), false, HitId::Cancel);
    DrawTextRect(R(x, 558, w - 220, 20), W("下载支持断点续传；安装期间请勿关闭窗口"),
                 fmtCaption_, brMuted_);
}

void UiApp::RenderLogPanel(const D2D1_RECT_F& rect) {
    DrawCard(rect);
    DrawTextRect(R(rect.left + 16, rect.top + 11, 200, 18), W("安装日志"), fmtSmall_, brText_);
    D2D1_RECT_F toggle = R(rect.right - 92, rect.top + 9, 78, 22);
    AddHit(toggle, HitId::ToggleLog);
    ID2D1Brush* tb = hover_ == HitId::ToggleLog ? brAccent_ : brMuted_;
    DrawTextRect(toggle, logExpanded_ ? W("收起") : W("展开"), fmtCaption_, tb);
    {
        float cx2 = rect.right - 20.0f, cy2 = rect.top + 18.0f;
        if (logExpanded_) {
            rt_->DrawLine(D2D1::Point2F(cx2 - 4, cy2 + 2), D2D1::Point2F(cx2, cy2 - 2),
                          tb, 1.4f, strokeRound_);
            rt_->DrawLine(D2D1::Point2F(cx2, cy2 - 2), D2D1::Point2F(cx2 + 4, cy2 + 2),
                          tb, 1.4f, strokeRound_);
        } else {
            rt_->DrawLine(D2D1::Point2F(cx2 - 4, cy2 - 2), D2D1::Point2F(cx2, cy2 + 2),
                          tb, 1.4f, strokeRound_);
            rt_->DrawLine(D2D1::Point2F(cx2, cy2 + 2), D2D1::Point2F(cx2 + 4, cy2 - 2),
                          tb, 1.4f, strokeRound_);
        }
    }

    D2D1_RECT_F body = R(rect.left + 10, rect.top + 36, rect.right - rect.left - 20,
                         rect.bottom - rect.top - 46);
    rt_->FillRoundedRectangle(RR(body, 8.0f), brSurfaceAlt_);
    D2D1_RECT_F clip = R(body.left + 10, body.top + 8, body.right - body.left - 20,
                         body.bottom - body.top - 16);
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
    const float x = 264.0f, w = 568.0f;
    float anim = checkAnim_;
    float cx = x + 30.0f, cy = 100.0f;
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 30.0f * anim + 2.0f, 30.0f * anim + 2.0f),
                     brSuccessSoft_);
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 22.0f * anim + 2.0f, 22.0f * anim + 2.0f),
                     brSuccess_);
    if (anim > 0.6f) DrawCheck(R(cx - 10, cy - 10, 20, 20), 2.6f, brWhite_);
    DrawTextRect(R(x + 74, 78, w - 74, 38), W("安装完成"), fmtH1_, brText_);
    DrawTextRect(R(x + 74, 116, w - 74, 20), W("Claude Desktop 与 Claude Code 内核已就绪"),
                 fmtSmall_, brMuted_);

    D2D1_RECT_F card = R(x, 152, w, 222);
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
    float y = card.top + 14.0f;
    for (int i = 0; i < 6; ++i) {
        if (i % 2 == 1)
            rt_->FillRoundedRectangle(RR(R(card.left + 8, y - 2, w - 16, 31), 6.0f), brSurfaceAlt_);
        DrawTextRect(R(card.left + 22, y + 2, 146, 18), rows[i].label, fmtCaption_, brMuted_);
        D2D1_RECT_F valueRect = R(card.left + 170, y, w - 192, 20);
        std::wstring value = rows[i].value;
        if (i == 5 && value.size() > 64) value = L"…\\" + value.substr(value.size() - 60);
        if (i == 5) DrawTextEllipsis(valueRect, value, fmtSmall_, brText_);
        else DrawTextRect(valueRect, value, fmtSmall_, brText_);
        y += 33.0f;
    }

    if (summary_.forceMode) {
        D2D1_RECT_F warn = R(x, 386, w, 50);
        rt_->FillRoundedRectangle(RR(warn, 10.0f), brWarningSoft_);
        DrawWarningIcon(R(x + 16, 401, 20, 20), brWarning_);
        DrawTextRect(R(x + 46, 394, w - 62, 34),
                     W("实验模式：Desktop 锁定 ") + summary_.pinnedVersion +
                         W("，实际运行 ") + summary_.deployedVersion +
                         W("。如仍报错，请点击“恢复官方内核”。"),
                     fmtCaption_, brText_);
    }

    DrawButton(R(x, 548, 170, 44), W("恢复官方内核"), false, HitId::Restore);
    DrawButton(R(x + 180, 548, 104, 44), W("打开日志"), false, HitId::OpenLog);
    DrawButton(R(x + 294, 548, 80, 44), W("完成"), false, HitId::Finish);
    DrawButton(R(x + w - 190, 548, 190, 44), W("启动 Claude"), true, HitId::Launch,
               !summary_.aumid.empty());
}

void UiApp::RenderError() {
    const float x = 264.0f, w = 568.0f;
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + 22, 96), 22, 22), brDangerSoft_);
    DrawWarningIcon(R(x + 12, 86, 20, 20), brDanger_);
    DrawTextRect(R(x + 58, 76, w - 58, 38), W("安装失败"), fmtH1_, brText_);
    DrawTextRect(R(x + 58, 114, w - 58, 20), W("可以重试；下载支持断点续传"), fmtSmall_, brMuted_);

    D2D1_RECT_F card = R(x, 152, w, 240);
    DrawCard(card);
    rt_->FillRoundedRectangle(RR(R(card.left + 18, card.top + 20, 3, card.bottom - card.top - 40),
                                 1.5f), brDanger_);
    DrawTextRect(R(card.left + 34, card.top + 20, w - 60, card.bottom - card.top - 40),
                 error_, fmtBody_, brText_);

    DrawButton(R(x + w - 190, 548, 190, 44), W("重试"), true, HitId::Retry);
    DrawButton(R(x + w - 300, 548, 100, 44), W("打开日志"), false, HitId::OpenLog);
    DrawButton(R(x, 548, 96, 44), W("完成"), false, HitId::Finish);
}

} // namespace cdi
