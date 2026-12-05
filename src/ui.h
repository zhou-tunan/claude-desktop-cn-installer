#pragma once
#include "common.h"
#include "installer.h"
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <deque>
#include <map>
#include <thread>

namespace cdi {

class UiApp {
public:
    UiApp();
    ~UiApp();

    bool Create(HINSTANCE hinst);
    int Run();
    void SetDefaults(const std::wstring& proxy, const std::wstring& localMsix, bool forceLatest);

private:
    enum class Page { Welcome, Progress, Done, Error };
    enum class HitId {
        None = 0, Close, Minimize, Theme, Start, Cancel, CheckShortcut, CheckLaunch,
        CheckForce, CheckRepair, Advanced, ToggleLog, OpenLog, Finish, Restore, Launch, Retry,
        ProxyInfo
    };
    struct HitArea {
        D2D1_RECT_F rect;
        HitId id;
    };
    struct LogLine {
        LogLevel level;
        std::wstring text;
    };
    struct Theme {
        D2D1_COLOR_F bg, surface, surfaceAlt, border, divider, text, muted, accent, accentHover,
            accentPressed, success, danger, warning, track, white, shadow;
    };
    struct DonePayload {
        bool ok;
        InstallSummary summary;
        std::wstring error;
    };

    static LRESULT CALLBACK WndProcStatic(HWND, UINT, WPARAM, LPARAM);
    LRESULT WndProc(UINT, WPARAM, LPARAM);
    static void ProgressThunk(const ProgressInfo&, void*);
    static void LogThunk(LogLevel, const std::wstring&, void*);

    void OnCreate();
    void OnSize();
    void OnDpiChanged(int dpi);
    void OnPaint();
    void OnMouseMove(int x, int y);
    void OnClick(HitId id);
    void OnClose();

    void StartInstall(bool repairOnly);
    void Worker();
    void FinishInstall(DonePayload* payload);
    void AppendLog(LogLevel level, const std::wstring& text);
    void OpenLog();
    void InvalidateAll();

    bool EnsureFactory();
    bool EnsureDeviceResources();
    void DiscardDeviceResources();
    void CreateFormats();
    void RebuildTheme();

    void Render();
    void RenderChrome();
    void RenderRail();
    void RenderWelcome();
    void RenderProgress();
    void RenderDone();
    void RenderError();
    void RenderLogPanel(const D2D1_RECT_F& rect);
    void DrawCard(const D2D1_RECT_F& rect);
    void DrawShadow(const D2D1_RECT_F& rect, float radius, float alpha);
    void DrawPill(const D2D1_RECT_F& rect, const std::wstring& text,
                  ID2D1Brush* bg, ID2D1Brush* fg);
    void DrawCheck(const D2D1_RECT_F& rect, float stroke, ID2D1Brush* brush);
    void DrawShield(const D2D1_RECT_F& rect, ID2D1Brush* brush);
    void DrawWarningIcon(const D2D1_RECT_F& rect, ID2D1Brush* brush);
    void DrawDownloadIcon(const D2D1_RECT_F& rect, ID2D1Brush* brush);
    void DrawMoon(const D2D1_RECT_F& rect, ID2D1Brush* brush, ID2D1Brush* bg);
    void DrawSun(const D2D1_RECT_F& rect, ID2D1Brush* brush);
    void DrawOptionRow(const D2D1_RECT_F& rect, bool checked, bool required,
                       const std::wstring& label, const std::wstring& sub, HitId id);
    void DrawCheckbox(const D2D1_RECT_F& rect, bool checked, const std::wstring& label,
                      const std::wstring& sub, HitId id);
    void DrawButton(const D2D1_RECT_F& rect, const std::wstring& label, bool primary,
                    HitId id, bool enabled = true);
    void DrawTextRect(const D2D1_RECT_F& rect, const std::wstring& text,
                      IDWriteTextFormat* fmt, ID2D1Brush* brush,
                      D2D1_DRAW_TEXT_OPTIONS options = D2D1_DRAW_TEXT_OPTIONS_CLIP);
    void DrawTextEllipsis(const D2D1_RECT_F& rect, const std::wstring& text,
                          IDWriteTextFormat* fmt, ID2D1Brush* brush);
    void DrawGlyph(const D2D1_RECT_F& rect, const wchar_t* glyph, float size,
                   ID2D1Brush* brush, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_CENTER);
    IDWriteTextFormat* GetGlyphFormat(float size, DWRITE_TEXT_ALIGNMENT align);
    void AddHit(const D2D1_RECT_F& rect, HitId id);
    HitId HitTest(float x, float y);
    D2D1_POINT_2F ToLogical(int px, int py) const;
    D2D1_RECT_F R(float x, float y, float w, float h) const;

    HWND hwnd_;
    HINSTANCE hinst_;
    float dpi_;
    float fit_;
    float uiScale_;
    Page page_;
    bool light_;
    bool running_;
    bool moving_;
    bool advanced_;
    bool logExpanded_;
    bool hoverAny_;
    HitId hover_;
    HitId pressed_;
    bool forceLatest_;
    bool shortcut_;
    bool launch_;
    bool repairOnly_;
    std::wstring manualProxy_;
    std::wstring localMsix_;
    std::wstring proxyInfo_;
    std::wstring logPath_;
    std::wstring error_;
    InstallSummary summary_;
    ProgressInfo progress_;
    InstallOptions options_;
    std::atomic<bool> cancel_;
    std::thread worker_;
    bool workerJoinable_;

    std::deque<LogLine> logs_;
    std::vector<HitArea> hits_;
    float checkAnim_;
    ULONGLONG lastTick_;

    ID2D1Factory* d2d_;
    IDWriteFactory* dwrite_;
    IWICImagingFactory* wic_;
    ID2D1Bitmap* logo_;
    ID2D1StrokeStyle* strokeRound_;
    ID2D1PathGeometry* geomShield_;
    ID2D1RadialGradientBrush* glow_;
    ID2D1HwndRenderTarget* rt_;
    ID2D1SolidColorBrush* brBg_;
    ID2D1SolidColorBrush* brSurface_;
    ID2D1SolidColorBrush* brSurfaceAlt_;
    ID2D1SolidColorBrush* brBorder_;
    ID2D1SolidColorBrush* brText_;
    ID2D1SolidColorBrush* brMuted_;
    ID2D1SolidColorBrush* brAccent_;
    ID2D1SolidColorBrush* brAccentHover_;
    ID2D1SolidColorBrush* brAccentPressed_;
    ID2D1SolidColorBrush* brSuccess_;
    ID2D1SolidColorBrush* brDanger_;
    ID2D1SolidColorBrush* brWarning_;
    ID2D1SolidColorBrush* brTrack_;
    ID2D1SolidColorBrush* brWhite_;
    ID2D1SolidColorBrush* brAccentSoft_;
    ID2D1SolidColorBrush* brSuccessSoft_;
    ID2D1SolidColorBrush* brWarningSoft_;
    ID2D1SolidColorBrush* brDangerSoft_;
    ID2D1SolidColorBrush* brDivider_;
    ID2D1SolidColorBrush* brShadow_;

    IDWriteTextFormat* fmtH1_;
    IDWriteTextFormat* fmtBrand_;
    IDWriteTextFormat* fmtH2_;
    IDWriteTextFormat* fmtBody_;
    IDWriteTextFormat* fmtSmall_;
    IDWriteTextFormat* fmtCaption_;
    IDWriteTextFormat* fmtBodyBold_;
    IDWriteTextFormat* fmtTiny_;
    IDWriteTextFormat* fmtMono_;
    IDWriteTextFormat* fmtButton_;
    IDWriteTextFormat* fmtPercent_;
    IDWriteTextFormat* fmtGlyph_;
    IDWriteTextFormat* fmtStepNum_;
    std::map<int, IDWriteTextFormat*> glyphCenter_;
    std::map<int, IDWriteTextFormat*> glyphTrailing_;
};

} // namespace cdi
