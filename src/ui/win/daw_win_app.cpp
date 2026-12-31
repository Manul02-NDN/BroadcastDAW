/*
 * BroadcastDAW — Windows shell: Win32 window, Direct2D (HwndRenderTarget) + DirectWrite (ui::Canvas), per-monitor DPI
 * aware, 60 FPS redraw from a high-resolution timer thread posting WM_APP (the UI thread does all drawing), the shell's
 * IFileOpenDialog (FOS_PICKFOLDERS) as the folder chooser. Own code on Windows system libraries only.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwrite.h>
#include <shellscalingapi.h>
#include <shobjidl.h>

#include "ui/daw_ui.hpp"
#include <lanvid/fs_utf8.hpp>
#include <lanvid/native_dialogs.hpp>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace daw;
using namespace daw::ui;

namespace {

template <class T> void safe_release(T *&p) {
    if (p != nullptr) { p->Release(); p = nullptr; }
}

std::wstring widen(const std::string &s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
std::string narrow(const wchar_t *w, int n) {
    const int m = WideCharToMultiByte(CP_UTF8, 0, w, n, nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(m), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, n, s.data(), m, nullptr, nullptr);
    return s;
}

std::string choose_folder(HWND owner, const char *title) {
    const std::string init = lanvid::fs::user_documents_dir("BroadcastDAW");
    return lanvid::fs::native_pick_folder_dialog(owner, title ? title : "", init);
}

std::string choose_open_file(HWND owner, const char *title, const char *filter_lbl, const char *filter_pat, const char *init_dir) {
    std::vector<lanvid::fs::FileFilter> flt;
    if (filter_lbl && filter_pat) flt.push_back({ filter_lbl, filter_pat });
    flt.push_back({ "All Files (*.*)", "*.*" });
    return lanvid::fs::native_open_file_dialog(owner, title ? title : "", init_dir ? init_dir : "", flt);
}

std::string choose_save_file(HWND owner, const char *title, const char *def_name, const char *filter_lbl, const char *filter_pat, const char *def_ext, const char *init_dir) {
    std::vector<lanvid::fs::FileFilter> flt;
    if (filter_lbl && filter_pat) flt.push_back({ filter_lbl, filter_pat });
    flt.push_back({ "All Files (*.*)", "*.*" });
    return lanvid::fs::native_save_file_dialog(owner, title ? title : "", init_dir ? init_dir : "", def_name ? def_name : "", flt, def_ext ? def_ext : "");
}

void set_win_dark_titlebar(HWND hwnd, bool dark) {
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
        using SetAttr = HRESULT(WINAPI *)(HWND, DWORD, LPCVOID, DWORD);
        if (auto f = reinterpret_cast<SetAttr>(reinterpret_cast<void *>(GetProcAddress(dwm, "DwmSetWindowAttribute")))) {
            const BOOL on = dark ? TRUE : FALSE;
            f(hwnd, 20, &on, sizeof(on));
        }
        FreeLibrary(dwm);
    }
}

class D2dCanvas final : public Canvas {
public:
    ID2D1Factory *factory = nullptr;
    ID2D1RenderTarget *rt = nullptr;
    ID2D1SolidColorBrush *brush = nullptr;
    ID2D1StrokeStyle *round_stroke = nullptr;
    IDWriteTextFormat *fmt[5] = {};

    bool init_text(IDWriteFactory *dw, ID2D1Factory *d2d_fac = nullptr) {
        factory = d2d_fac;
        if (factory != nullptr && round_stroke == nullptr) {
            D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
                D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
            factory->CreateStrokeStyle(sp, nullptr, 0, &round_stroke);
        }
        const struct { const wchar_t *face; float size; DWRITE_FONT_WEIGHT w; } spec[5] = {
            { L"Segoe UI", 11.0f, DWRITE_FONT_WEIGHT_MEDIUM },  { L"Segoe UI", 12.0f, DWRITE_FONT_WEIGHT_NORMAL },
            { L"Segoe UI", 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD }, { L"Consolas", 17.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD },
            { L"Consolas", 11.0f, DWRITE_FONT_WEIGHT_NORMAL } };
        for (int i = 0; i < 5; ++i) {
            if (FAILED(dw->CreateTextFormat(spec[i].face, nullptr, spec[i].w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, spec[i].size, L"en-us", &fmt[i])))
                return false;
            fmt[i]->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            fmt[i]->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            DWRITE_TRIMMING tr{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            IDWriteInlineObject *ell = nullptr;
            if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(fmt[i], &ell))) {
                fmt[i]->SetTrimming(&tr, ell);
                ell->Release();
            }
        }
        return true;
    }
    void release_text() {
        for (auto &f : fmt) safe_release(f);
        safe_release(round_stroke);
    }

    void set_scale(float s) override {
        if (rt == nullptr) return;
        const float sc = s > 0.1f ? s : 1.0f;
        rt->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc));
    }
    void push_clip(const Rect &r) override {
        if (rt != nullptr) rt->PushAxisAlignedClip(D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    }
    void pop_clip() override {
        if (rt != nullptr) rt->PopAxisAlignedClip();
    }
    static float snap(float v) noexcept { return std::floor(v + 0.5f); }
    void color(Color c) { brush->SetColor(D2D1::ColorF(c.r, c.g, c.b, c.a)); }
    void fill(const Rect &r, Color c) override {
        if (r.w <= 0.0f || r.h <= 0.0f || c.a <= 0.0f) return;
        color(c);
        rt->FillRectangle(D2D1::RectF(snap(r.x), snap(r.y), snap(r.x + r.w), snap(r.y + r.h)), brush);
    }
    void stroke(const Rect &r, Color c, float w) override {
        if (r.w <= 1.0f || r.h <= 1.0f || c.a <= 0.0f) return;
        color(c);
        rt->DrawRectangle(D2D1::RectF(snap(r.x) + 0.5f, snap(r.y) + 0.5f, snap(r.x + r.w) - 0.5f, snap(r.y + r.h) - 0.5f), brush, w);
    }
    void fill_rounded(const Rect &r, float radius, Color c) override {
        if (r.w <= 0.0f || r.h <= 0.0f || c.a <= 0.0f) return;
        const float rad = std::clamp(radius, 0.0f, std::min(r.w, r.h) * 0.5f);
        color(c);
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(snap(r.x), snap(r.y), snap(r.x + r.w), snap(r.y + r.h)), rad, rad), brush);
    }
    void stroke_rounded(const Rect &r, float radius, Color c, float w) override {
        if (r.w <= 1.0f || r.h <= 1.0f || c.a <= 0.0f) return;
        const float rad = std::clamp(radius, 0.0f, std::min(r.w - 1.0f, r.h - 1.0f) * 0.5f);
        color(c);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(snap(r.x) + 0.5f, snap(r.y) + 0.5f, snap(r.x + r.w) - 0.5f, snap(r.y + r.h) - 0.5f), rad, rad), brush, w);
    }
    void fill_gradient_v(const Rect &r, float radius, Color top, Color bot) override {
        if (r.w <= 0.0f || r.h <= 0.0f || rt == nullptr) return;
        D2D1_GRADIENT_STOP stops[2] = {
            { 0.0f, D2D1::ColorF(top.r, top.g, top.b, top.a) },
            { 1.0f, D2D1::ColorF(bot.r, bot.g, bot.b, bot.a) }
        };
        ID2D1GradientStopCollection *gsc = nullptr;
        ID2D1LinearGradientBrush *lgb = nullptr;
        if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &gsc))) {
            if (SUCCEEDED(rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.x, r.y), D2D1::Point2F(r.x, r.y + r.h)),
                    gsc, &lgb))) {
                const float rad = std::clamp(radius, 0.0f, std::min(r.w, r.h) * 0.5f);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(snap(r.x), snap(r.y), snap(r.x + r.w), snap(r.y + r.h)), rad, rad), lgb);
                lgb->Release();
            }
            gsc->Release();
        }
    }
    void fill_gradient_h(const Rect &r, float radius, Color left, Color right) override {
        if (r.w <= 0.0f || r.h <= 0.0f || rt == nullptr) return;
        D2D1_GRADIENT_STOP stops[2] = {
            { 0.0f, D2D1::ColorF(left.r, left.g, left.b, left.a) },
            { 1.0f, D2D1::ColorF(right.r, right.g, right.b, right.a) }
        };
        ID2D1GradientStopCollection *gsc = nullptr;
        ID2D1LinearGradientBrush *lgb = nullptr;
        if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &gsc))) {
            if (SUCCEEDED(rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.x, r.y), D2D1::Point2F(r.x + r.w, r.y)),
                    gsc, &lgb))) {
                const float rad = std::clamp(radius, 0.0f, std::min(r.w, r.h) * 0.5f);
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(snap(r.x), snap(r.y), snap(r.x + r.w), snap(r.y + r.h)), rad, rad), lgb);
                lgb->Release();
            }
            gsc->Release();
        }
    }
    void fill_shadow(const Rect &r, float radius, float blur_px, float offset_y, float alpha) override {
        if (r.w <= 0.0f || r.h <= 0.0f || alpha <= 0.0f || rt == nullptr) return;
        const int layers = 4;
        for (int i = layers; i >= 1; --i) {
            const float exp = blur_px * (static_cast<float>(i) / static_cast<float>(layers));
            const float a = alpha * (1.0f - static_cast<float>(i - 1) / static_cast<float>(layers + 1)) * 0.32f;
            color({ 0.0f, 0.0f, 0.0f, a });
            const float rad = std::clamp(radius + exp * 0.45f, 0.0f, (std::min(r.w, r.h) + exp * 2.0f) * 0.5f);
            rt->FillRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(r.x - exp, r.y - exp * 0.4f + offset_y, r.x + r.w + exp, r.y + r.h + exp + offset_y), rad, rad), brush);
        }
    }
    void fill_circle(float cx, float cy, float rad, Color c) override {
        if (rad <= 0.0f || c.a <= 0.0f || rt == nullptr) return;
        color(c);
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), brush);
    }
    void stroke_circle(float cx, float cy, float rad, Color c, float w) override {
        if (rad <= 0.0f || c.a <= 0.0f || rt == nullptr) return;
        color(c);
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad), brush, w, round_stroke);
    }
    void draw_icon(Icon ic, const Rect &r, Color c) override {
        if (ic == Icon::None || rt == nullptr || c.a <= 0.0f) return;
        color(c);
        const float cx = r.x + r.w * 0.5f;
        const float cy = r.y + r.h * 0.5f;
        const float s = std::min(r.w, r.h) * 0.36f;
        switch (ic) {
        case Icon::Headphones: {
            /* Clean vector headphones: top arc + left/right earcups */
            const float ar = s * 0.92f;
            if (factory) {
                ID2D1PathGeometry *pg = nullptr;
                if (SUCCEEDED(factory->CreatePathGeometry(&pg))) {
                    ID2D1GeometrySink *sk = nullptr;
                    if (SUCCEEDED(pg->Open(&sk))) {
                        sk->BeginFigure(D2D1::Point2F(cx - ar, cy + s * 0.15f), D2D1_FIGURE_BEGIN_HOLLOW);
                        sk->AddArc(D2D1::ArcSegment(D2D1::Point2F(cx + ar, cy + s * 0.15f), D2D1::SizeF(ar, ar * 0.95f),
                                                    0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                        sk->EndFigure(D2D1_FIGURE_END_OPEN);
                        sk->Close();
                        sk->Release();
                    }
                    rt->DrawGeometry(pg, brush, 1.5f, round_stroke);
                    pg->Release();
                }
            }
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - ar - 1.2f, cy + s * 0.05f, cx - ar + 2.6f, cy + s * 0.95f), 1.4f, 1.4f), brush);
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + ar - 2.6f, cy + s * 0.05f, cx + ar + 1.2f, cy + s * 0.95f), 1.4f, 1.4f), brush);
            break;
        }
        case Icon::Play: {
            if (factory) {
                ID2D1PathGeometry *pg = nullptr;
                if (SUCCEEDED(factory->CreatePathGeometry(&pg))) {
                    ID2D1GeometrySink *sk = nullptr;
                    if (SUCCEEDED(pg->Open(&sk))) {
                        sk->BeginFigure(D2D1::Point2F(cx - s * 0.55f, cy - s * 0.85f), D2D1_FIGURE_BEGIN_FILLED);
                        sk->AddLine(D2D1::Point2F(cx + s * 0.85f, cy));
                        sk->AddLine(D2D1::Point2F(cx - s * 0.55f, cy + s * 0.85f));
                        sk->EndFigure(D2D1_FIGURE_END_CLOSED);
                        sk->Close();
                        sk->Release();
                    }
                    rt->FillGeometry(pg, brush);
                    pg->Release();
                }
            }
            break;
        }
        case Icon::Stop:
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - s * 0.7f, cy - s * 0.7f, cx + s * 0.7f, cy + s * 0.7f), 1.5f, 1.5f), brush);
            break;
        case Icon::Record:
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), s * 0.72f, s * 0.72f), brush);
            break;
        case Icon::Lock:
        case Icon::Unlock: {
            const float bw = s * 1.3f, bh = s * 0.95f;
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - bw * 0.5f, cy - 0.5f, cx + bw * 0.5f, cy + bh), 1.6f, 1.6f), brush, 1.3f);
            const float sh = s * 0.44f;
            const float sx0 = cx - sh, sx1 = cx + sh;
            rt->DrawLine(D2D1::Point2F(sx0, cy - 0.5f), D2D1::Point2F(sx0, cy - s * 0.65f), brush, 1.3f, round_stroke);
            rt->DrawLine(D2D1::Point2F(sx0, cy - s * 0.65f), D2D1::Point2F(sx1, cy - s * 0.65f), brush, 1.3f, round_stroke);
            if (ic == Icon::Lock) rt->DrawLine(D2D1::Point2F(sx1, cy - s * 0.65f), D2D1::Point2F(sx1, cy - 0.5f), brush, 1.3f, round_stroke);
            break;
        }
        case Icon::Grip: {
            for (int row = -1; row <= 1; ++row) {
                for (int col = 0; col < 2; ++col) {
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 2.0f + col * 4.0f, cy + row * 3.5f), 1.1f, 1.1f), brush);
                }
            }
            break;
        }
        case Icon::Detach: {
            const float d = s * 0.75f;
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - d, cy - d * 0.45f, cx + d * 0.45f, cy + d), 1.5f, 1.5f), brush, 1.25f);
            rt->DrawLine(D2D1::Point2F(cx - 0.5f, cy + 0.5f), D2D1::Point2F(cx + d, cy - d), brush, 1.35f, round_stroke);
            rt->DrawLine(D2D1::Point2F(cx + d * 0.25f, cy - d), D2D1::Point2F(cx + d, cy - d), brush, 1.35f, round_stroke);
            rt->DrawLine(D2D1::Point2F(cx + d, cy - d), D2D1::Point2F(cx + d, cy - d * 0.25f), brush, 1.35f, round_stroke);
            break;
        }
        case Icon::Moon: {
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), s * 0.78f, s * 0.78f), brush, 1.4f);
            break;
        }
        case Icon::Sun: {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), s * 0.45f, s * 0.45f), brush);
            for (int a = 0; a < 8; ++a) {
                const float ang = static_cast<float>(a) * 0.785398f;
                rt->DrawLine(D2D1::Point2F(cx + std::cos(ang) * s * 0.68f, cy + std::sin(ang) * s * 0.68f),
                             D2D1::Point2F(cx + std::cos(ang) * s * 0.98f, cy + std::sin(ang) * s * 0.98f), brush, 1.2f, round_stroke);
            }
            break;
        }
        case Icon::Mono:
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), s * 0.72f, s * 0.72f), brush, 1.4f);
            break;
        case Icon::Stereo:
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx - s * 0.42f, cy), s * 0.62f, s * 0.62f), brush, 1.35f);
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx + s * 0.42f, cy), s * 0.62f, s * 0.62f), brush, 1.35f);
            break;
        case Icon::Plus:
            rt->DrawLine(D2D1::Point2F(cx - s * 0.75f, cy), D2D1::Point2F(cx + s * 0.75f, cy), brush, 1.4f, round_stroke);
            rt->DrawLine(D2D1::Point2F(cx, cy - s * 0.75f), D2D1::Point2F(cx, cy + s * 0.75f), brush, 1.4f, round_stroke);
            break;
        case Icon::Close:
            rt->DrawLine(D2D1::Point2F(cx - s * 0.65f, cy - s * 0.65f), D2D1::Point2F(cx + s * 0.65f, cy + s * 0.65f), brush, 1.4f, round_stroke);
            rt->DrawLine(D2D1::Point2F(cx + s * 0.65f, cy - s * 0.65f), D2D1::Point2F(cx - s * 0.65f, cy + s * 0.65f), brush, 1.4f, round_stroke);
            break;
        case Icon::Dots:
            for (int k = -1; k <= 1; ++k)
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + k * 4.5f, cy), 1.35f, 1.35f), brush);
            break;
        default: break;
        }
    }
    void line(float x0, float y0, float x1, float y1, Color c, float w) override {
        if (c.a <= 0.0f) return;
        color(c);
        rt->DrawLine(D2D1::Point2F(snap(x0) + 0.5f, snap(y0) + 0.5f), D2D1::Point2F(snap(x1) + 0.5f, snap(y1) + 0.5f), brush, w);
    }
    void text(const Rect &r, const std::string &s, Font f, Color c, Align a) override {
        if (s.empty() || r.w <= 2.0f || c.a <= 0.0f) return;
        IDWriteTextFormat *tf = fmt[static_cast<int>(f)];
        tf->SetTextAlignment(a == Align::Center ? DWRITE_TEXT_ALIGNMENT_CENTER : (a == Align::Right ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING));
        const std::wstring w = widen(s);
        color(c);
        rt->DrawText(w.c_str(), static_cast<UINT32>(w.size()), tf, D2D1::RectF(snap(r.x) + 2.0f, snap(r.y), snap(r.x + r.w) - 2.0f, snap(r.y + r.h)), brush,
                      D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    void text_angled(float x, float y, float angle_deg, const std::string &s, Font f, Color c) override {
        if (s.empty() || c.a <= 0.0f || rt == nullptr) return;
        D2D1_MATRIX_3X2_F prev{};
        rt->GetTransform(&prev);
        rt->SetTransform(D2D1::Matrix3x2F::Rotation(angle_deg, D2D1::Point2F(x, y)) * prev);
        IDWriteTextFormat *tf = fmt[static_cast<int>(f)];
        tf->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        const std::wstring w = widen(s);
        color(c);
        rt->DrawText(w.c_str(), static_cast<UINT32>(w.size()), tf, D2D1::RectF(x, y - 14.0f, x + 130.0f, y + 4.0f), brush,
                     D2D1_DRAW_TEXT_OPTIONS_CLIP);
        rt->SetTransform(prev);
    }
};

struct App;

struct WindowState {
    App *app = nullptr;
    HWND hwnd = nullptr;
    ID2D1HwndRenderTarget *rt = nullptr;
    D2dCanvas canvas;
    std::unique_ptr<DawUi> ui;
    float dpi = 96.0f;
    bool last_dark = true;
    std::string last_title;
    bool dragging = false;
    bool is_main = false;

    bool make_target(ID2D1Factory *d2d, IDWriteFactory *dw) {
        if (rt != nullptr) return true;
        RECT rc;
        GetClientRect(hwnd, &rc);
        const D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), dpi, dpi);
        if (FAILED(d2d->CreateHwndRenderTarget(p, D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(static_cast<UINT32>(rc.right), static_cast<UINT32>(rc.bottom))), &rt)))
            return false;
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
        IDWriteRenderingParams *def_rp = nullptr, *crisp_rp = nullptr;
        if (dw && SUCCEEDED(dw->CreateRenderingParams(&def_rp))) {
            if (SUCCEEDED(dw->CreateCustomRenderingParams(def_rp->GetGamma(), def_rp->GetEnhancedContrast(), def_rp->GetClearTypeLevel(),
                                                          def_rp->GetPixelGeometry(), DWRITE_RENDERING_MODE_CLEARTYPE_NATURAL_SYMMETRIC, &crisp_rp))) {
                rt->SetTextRenderingParams(crisp_rp);
                crisp_rp->Release();
            }
            def_rp->Release();
        }
        if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &canvas.brush))) return false;
        canvas.rt = rt;
        return true;
    }
    void drop_target() {
        safe_release(canvas.brush);
        safe_release(rt);
        canvas.rt = nullptr;
    }
    void sync_theme() {
        if (ui && ui->dark_theme() != last_dark) {
            last_dark = ui->dark_theme();
            set_win_dark_titlebar(hwnd, last_dark);
        }
        if (is_main && ui && hwnd) {
            const std::string t = ui->window_title_utf8();
            if (t != last_title) {
                last_title = t;
                const std::wstring wt = lanvid::fs::utf8_to_wide(t);
                SetWindowTextW(hwnd, wt.c_str());
            }
        }
    }
    void paint(ID2D1Factory *d2d, IDWriteFactory *dw) {
        if (!make_target(d2d, dw) || !ui) return;
        rt->BeginDraw();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->Clear(D2D1::ColorF(0.08f, 0.08f, 0.09f, 1.0f));
        ui->draw(canvas);
        if (rt->EndDraw() == D2DERR_RECREATE_TARGET) drop_target();
    }
    void resize(UINT w, UINT h) {
        if (rt != nullptr) rt->Resize(D2D1::SizeU(w, h));
        if (ui) ui->layout(static_cast<float>(w) * 96.0f / dpi, static_cast<float>(h) * 96.0f / dpi);
    }
    float dip(int v) const { return static_cast<float>(v) * 96.0f / dpi; }
};

struct App {
    ID2D1Factory *d2d = nullptr;
    IDWriteFactory *dw = nullptr;
    std::unique_ptr<Engine> engine;
    WindowState main_win;
    std::vector<std::unique_ptr<WindowState>> detached;
    std::atomic<bool> quit{ false };
    std::thread ticker;
    HINSTANCE hinst = nullptr;
    const wchar_t *wnd_class = L"BroadcastDAWNative";

    void spawn_detached_window(View v);
};
App *g_app = nullptr;

struct MonitorPick {
    HMONITOR primary = nullptr;
    RECT target{};
    bool found_secondary = false;
};

BOOL CALLBACK enum_monitors_proc(HMONITOR mon, HDC, LPRECT rc, LPARAM lp) {
    auto *mp = reinterpret_cast<MonitorPick *>(lp);
    if (mp && mon != mp->primary && !mp->found_secondary && rc) {
        mp->target = *rc;
        mp->found_secondary = true;
        return FALSE;
    }
    return TRUE;
}

void App::spawn_detached_window(View v) {
    auto ws = std::make_unique<WindowState>();
    ws->app = this;
    ws->is_main = false;
    if (!ws->canvas.init_text(dw, d2d)) return;
    ws->ui = std::make_unique<DawUi>(*engine);
    ws->ui->open_view(v);
    ws->ui->set_detach_handler([this](View nv) { this->spawn_detached_window(nv); });
    WindowState *raw_ws = ws.get();
    ws->ui->set_folder_picker([raw_ws](const char *t) { raw_ws->dragging = false; return choose_folder(raw_ws->hwnd, t); });
    ws->ui->set_open_file_picker([raw_ws](const char *t, const char *fl, const char *fp, const char *id) { raw_ws->dragging = false; return choose_open_file(raw_ws->hwnd, t, fl, fp, id); });
    ws->ui->set_save_file_picker([raw_ws](const char *t, const char *dn, const char *fl, const char *fp, const char *de, const char *id) { raw_ws->dragging = false; return choose_save_file(raw_ws->hwnd, t, dn, fl, fp, de, id); });
    ws->ui->set_explorer_opener([raw_ws](const std::string &dir) {
        const std::wstring wdir = lanvid::fs::utf8_to_wide(dir);
        ShellExecuteW(raw_ws->hwnd, L"open", wdir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    });

    const UINT sys_dpi = GetDpiForSystem();
    ws->dpi = static_cast<float>(sys_dpi);
    int w = MulDiv(1280, static_cast<int>(sys_dpi), 96);
    int h = MulDiv(820, static_cast<int>(sys_dpi), 96);
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;

    MonitorPick mp{};
    mp.primary = MonitorFromWindow(main_win.hwnd, MONITOR_DEFAULTTOPRIMARY);
    EnumDisplayMonitors(nullptr, nullptr, enum_monitors_proc, reinterpret_cast<LPARAM>(&mp));
    if (mp.found_secondary) {
        const int mw = mp.target.right - mp.target.left;
        const int mh = mp.target.bottom - mp.target.top;
        x = mp.target.left + (mw > w ? (mw - w) / 2 : 24);
        y = mp.target.top + (mh > h ? (mh - h) / 2 : 24);
    } else if (main_win.hwnd != nullptr) {
        RECT mr{};
        GetWindowRect(main_win.hwnd, &mr);
        const int off = static_cast<int>(detached.size() + 1) * 36;
        x = mr.left + off;
        y = mr.top + off;
    }

    const wchar_t *title = L"BroadcastDAW — Окреме вікно моніторингу";
    if (v == View::Mixer) title = L"BroadcastDAW — Пульт мікшера (Окреме вікно)";
    else if (v == View::Matrix) title = L"BroadcastDAW — Матриця комутації (Окреме вікно)";
    else if (v == View::Dsp) title = L"BroadcastDAW — Канал і FX (Окреме вікно)";
    else if (v == View::Mastering) title = L"BroadcastDAW — Мастер і Ефір (Окреме вікно)";
    else if (v == View::Arrange) title = L"BroadcastDAW — Монтаж NLE (Окреме вікно)";
    else if (v == View::MobileIem) title = L"BroadcastDAW — Персональний IEM (Окреме вікно)";

    ws->hwnd = CreateWindowExW(0, wnd_class, title, WS_OVERLAPPEDWINDOW, x, y, w, h,
                               nullptr, nullptr, hinst, ws.get());
    if (ws->hwnd) DragAcceptFiles(ws->hwnd, TRUE);
    if (ws->hwnd == nullptr) {
        ws->canvas.release_text();
        return;
    }
    ws->dpi = static_cast<float>(GetDpiForWindow(ws->hwnd));
    set_win_dark_titlebar(ws->hwnd, ws->ui->dark_theme());
    ShowWindow(ws->hwnd, SW_SHOWDEFAULT);
    RECT rc{};
    GetClientRect(ws->hwnd, &rc);
    ws->resize(static_cast<UINT>(rc.right), static_cast<UINT>(rc.bottom));
    detached.push_back(std::move(ws));
}

LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_NCCREATE) {
        const auto *cs = reinterpret_cast<const CREATESTRUCTW *>(lp);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(h, m, wp, lp);
    }
    auto *ws = reinterpret_cast<WindowState *>(GetWindowLongPtrW(h, GWLP_USERDATA));
    App *a = ws ? ws->app : g_app;
    switch (m) {
    case WM_APP:
        if (ws != nullptr && ws->ui) {
            ws->ui->tick();
            ws->sync_theme();
            InvalidateRect(h, nullptr, FALSE);
        }
        if (ws != nullptr && ws->is_main && a != nullptr) {
            for (auto &dw_win : a->detached) {
                if (dw_win && dw_win->hwnd && dw_win->ui) {
                    dw_win->ui->tick();
                    dw_win->sync_theme();
                    InvalidateRect(dw_win->hwnd, nullptr, FALSE);
                }
            }
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(h, &ps);
        if (ws != nullptr && a != nullptr && ws->ui) ws->paint(a->d2d, a->dw);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE:
        if (ws != nullptr && ws->ui) ws->resize(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_DPICHANGED: {
        if (ws != nullptr) {
            ws->dpi = static_cast<float>(HIWORD(wp));
            ws->drop_target();
            const RECT *r = reinterpret_cast<const RECT *>(lp);
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto *mm = reinterpret_cast<MINMAXINFO *>(lp);
        const float s = ws != nullptr ? ws->dpi / 96.0f : 1.0f;
        mm->ptMinTrackSize.x = static_cast<LONG>(900 * s);
        mm->ptMinTrackSize.y = static_cast<LONG>(620 * s);
        return 0;
    }
    case WM_DROPFILES: {
        HDROP hd = reinterpret_cast<HDROP>(wp);
        if (ws != nullptr && ws->ui && hd != nullptr) {
            const UINT n = DragQueryFileW(hd, 0xFFFFFFFFu, nullptr, 0u);
            std::vector<std::string> paths;
            paths.reserve(n);
            for (UINT i = 0u; i < n; ++i) {
                const UINT len = DragQueryFileW(hd, i, nullptr, 0u);
                if (len > 0u) {
                    std::wstring wbuf(len + 1u, L'\0');
                    DragQueryFileW(hd, i, wbuf.data(), len + 1u);
                    wbuf.resize(len);
                    paths.push_back(lanvid::fs::wide_to_utf8(wbuf));
                }
            }
            DragFinish(hd);
            ws->ui->handle_dropped_files(paths);
            InvalidateRect(h, nullptr, FALSE);
        } else if (hd != nullptr) {
            DragFinish(hd);
        }
        return 0;
    }
    case WM_LBUTTONDOWN:
        if (ws != nullptr && ws->ui) {
            ws->dragging = true;
            SetCapture(h);
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            ws->ui->pointer_down(ws->dip(GET_X_LPARAM(lp)), ws->dip(GET_Y_LPARAM(lp)), 1, shift);
            ws->sync_theme();
            InvalidateRect(h, nullptr, FALSE);
        }
        SetFocus(h);
        return 0;
    case WM_RBUTTONDOWN:
        if (ws != nullptr && ws->ui) {
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            ws->ui->pointer_down(ws->dip(GET_X_LPARAM(lp)), ws->dip(GET_Y_LPARAM(lp)), 1, shift);
            InvalidateRect(h, nullptr, FALSE);
        }
        SetFocus(h);
        return 0;
    case WM_LBUTTONDBLCLK:
        if (ws != nullptr && ws->ui) {
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            ws->ui->pointer_down(ws->dip(GET_X_LPARAM(lp)), ws->dip(GET_Y_LPARAM(lp)), 2, shift);
            ws->sync_theme();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_SETCURSOR:
        if (ws != nullptr && ws->ui && LOWORD(lp) == HTCLIENT) {
            LPCSTR cid = IDC_ARROW;
            switch (ws->ui->cursor_shape()) {
            case CursorShape::Hand:   cid = IDC_HAND;   break;
            case CursorShape::SizeWE: cid = IDC_SIZEWE; break;
            case CursorShape::SizeNS: cid = IDC_SIZENS; break;
            default: break;
            }
            SetCursor(LoadCursorA(nullptr, cid));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE:
        if (ws != nullptr && ws->ui) {
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            ws->ui->pointer_move(ws->dip(GET_X_LPARAM(lp)), ws->dip(GET_Y_LPARAM(lp)), ws->dragging && ((wp & MK_LBUTTON) != 0), shift);
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
        if (ws != nullptr && ws->ui) {
            ws->dragging = false;
            ReleaseCapture();
            ws->ui->pointer_up(ws->dip(GET_X_LPARAM(lp)), ws->dip(GET_Y_LPARAM(lp)));
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (ws != nullptr && ws->ui) {
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ScreenToClient(h, &pt);
            const float dy = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / 3.0f;
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            ws->ui->scroll(ws->dip(pt.x), ws->dip(pt.y), 0.0f, dy, shift);
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEHWHEEL:
        if (ws != nullptr && ws->ui) {
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ScreenToClient(h, &pt);
            const float dx = -static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / 3.0f;
            ws->ui->scroll(ws->dip(pt.x), ws->dip(pt.y), dx, 0.0f);
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if (ws != nullptr && ws->ui) {
            if (wp == VK_SPACE && !ws->ui->has_text_focus() && (GetKeyState(VK_CONTROL) & 0x8000) == 0) {
                if (ws->ui->toggle_transport_space()) {
                    InvalidateRect(h, nullptr, FALSE);
                    return 0;
                }
            }
            if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) {
                const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                char ch = 0;
                if (wp == '0' || wp == VK_NUMPAD0) ch = '0';
                else if (wp == VK_OEM_PLUS || wp == VK_ADD) ch = '+';
                else if (wp == VK_OEM_MINUS || wp == VK_SUBTRACT) ch = '-';
                else if (wp == 'N' || wp == 'O' || wp == 'S' || wp == 'I' || wp == 'E') ch = static_cast<char>(wp);
                if (ch != 0 && ws->ui->key_shortcut(ch, true, shift)) {
                    ws->sync_theme();
                    InvalidateRect(h, nullptr, FALSE);
                    return 0;
                }
            }
        }
        break;
    case WM_CHAR:
        if (ws != nullptr && ws->ui) {
            const wchar_t ch = static_cast<wchar_t>(wp);
            if (ch == L' ' && !ws->ui->has_text_focus()) return 0; /* Handled as transport Space in WM_KEYDOWN */
            if (ch == L'\b') ws->ui->key_backspace();
            else if (ch == L'\r') ws->ui->key_enter();
            else if (ch == 27) ws->ui->key_escape();
            else if (ch >= 32) ws->ui->key_text(narrow(&ch, 1));
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_CLOSE:
        if (ws != nullptr && ws->is_main && ws->ui && !ws->ui->request_close()) { InvalidateRect(h, nullptr, FALSE); return 0; }
        if (ws != nullptr && ws->is_main && ws->ui) {
            WINDOWPLACEMENT wp_info{};
            wp_info.length = sizeof(wp_info);
            if (GetWindowPlacement(h, &wp_info)) {
                DawUi::WindowGeometry g{};
                g.x = wp_info.rcNormalPosition.left;
                g.y = wp_info.rcNormalPosition.top;
                g.w = wp_info.rcNormalPosition.right - wp_info.rcNormalPosition.left;
                g.h = wp_info.rcNormalPosition.bottom - wp_info.rcNormalPosition.top;
                g.maximized = (wp_info.showCmd == SW_SHOWMAXIMIZED);
                g.valid = (g.w >= 640 && g.h >= 480);
                ws->ui->set_window_geometry(g);
            }
            std::string serr;
            (void)ws->ui->save_last_session(serr);
        }
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        if (ws != nullptr && ws->is_main) {
            if (a != nullptr) {
                auto subs = std::move(a->detached);
                a->detached.clear();
                for (auto &dw_win : subs) {
                    if (dw_win && dw_win->hwnd) {
                        HWND sh = dw_win->hwnd;
                        dw_win->hwnd = nullptr;
                        DestroyWindow(sh);
                    }
                    if (dw_win) {
                        dw_win->drop_target();
                        dw_win->canvas.release_text();
                    }
                }
            }
            PostQuitMessage(0);
        } else if (ws != nullptr && a != nullptr) {
            ws->drop_target();
            ws->canvas.release_text();
            ws->hwnd = nullptr;
            for (auto it = a->detached.begin(); it != a->detached.end(); ++it) {
                if (it->get() == ws) {
                    a->detached.erase(it);
                    break;
                }
            }
        }
        return 0;
    default: break;
    }
    return DefWindowProcW(h, m, wp, lp);
}

/* 32-bit top-down BMP writer for --snapshot (no WIC / GDI+ dependency) */
bool write_bmp(const char *path, const void *bgra, int w, int h) {
    FILE *f = lanvid::fs::wfopen_utf8(path, "wb");
    if (f == nullptr) return false;
    BITMAPFILEHEADER fh{};
    BITMAPINFOHEADER ih{};
    ih.biSize = sizeof(ih);
    ih.biWidth = w;
    ih.biHeight = -h;
    ih.biPlanes = 1;
    ih.biBitCount = 32;
    ih.biCompression = BI_RGB;
    const DWORD img = static_cast<DWORD>(w) * static_cast<DWORD>(h) * 4u;
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + img;
    std::fwrite(&fh, sizeof(fh), 1, f);
    std::fwrite(&ih, sizeof(ih), 1, f);
    std::fwrite(bgra, 1, img, f);
    std::fclose(f);
    return true;
}

int snapshot(const char *path, double seconds, int argc, char **argv) {
    auto ep = std::make_unique<Engine>();
    Engine &e = *ep;
    DawUi ui(e);
    std::string clips;
    uint32_t patch = 0u;
    for (int i = 0; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--clips") == 0) clips = argv[i + 1];
        if (std::strcmp(argv[i], "--shm-name") == 0) ui.session().cl_slot = argv[i + 1];
        if (std::strcmp(argv[i], "--patch") == 0) patch = static_cast<uint32_t>(std::atoi(argv[i + 1]));
    }
    std::string err;
    if (seconds > 0.0) {
        if (!e.start(ui.session(), err)) std::fprintf(stderr, "engine: %s\n", err.c_str());
        if (!clips.empty()) {
            e.load_clips(clips, err);
            e.patch_cl_outputs(patch != 0u ? patch : 256u);
            e.play();
        }
    }
    ui.layout(1600, 940);
    for (int i = 0; i < static_cast<int>(seconds * 60.0); ++i) { ui.tick(); Sleep(16); }
    ui.tick();
    const int W = 1600, H = 940;
    ID2D1Factory *d2d = nullptr;
    IDWriteFactory *dw = nullptr;
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown **>(&dw));
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = W;
    bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void *bits = nullptr;
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    SelectObject(mem, bmp);
    ID2D1DCRenderTarget *rt = nullptr;
    const D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                                                         D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
    bool ok = SUCCEEDED(d2d->CreateDCRenderTarget(&p, &rt));
    D2dCanvas cv;
    if (ok) {
        RECT rc{ 0, 0, W, H };
        rt->BindDC(mem, &rc);
        rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &cv.brush);
        cv.rt = rt;
        ok = cv.init_text(dw, d2d);
        rt->BeginDraw();
        ui.draw(cv);
        ok = ok && SUCCEEDED(rt->EndDraw());
        GdiFlush();
        ok = ok && write_bmp(path, bits, W, H);
    }
    std::printf("SNAPSHOT %s pill=\"%s\" written=%d\n", path, ui.pill_text().c_str(), ok ? 1 : 0);
    cv.release_text();
    safe_release(cv.brush);
    safe_release(rt);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    safe_release(dw);
    safe_release(d2d);
    e.stop();
    return ok ? 0 : 1;
}

} /* namespace */

int main(int argc, char **argv) {
    if (HMODULE u32 = GetModuleHandleW(L"user32.dll")) {
        using SetDpiCtx = BOOL(WINAPI *)(DPI_AWARENESS_CONTEXT);
        if (auto fn = reinterpret_cast<SetDpiCtx>(reinterpret_cast<void *>(GetProcAddress(u32, "SetProcessDpiAwarenessContext")))) {
            fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        } else {
            SetProcessDpiAwareness(PROCESS_PER_MONITOR_DPI_AWARE);
        }
    } else {
        SetProcessDpiAwareness(PROCESS_PER_MONITOR_DPI_AWARE);
    }
    for (int i = 1; i + 1 < argc; ++i)
        if (std::strcmp(argv[i], "--snapshot") == 0) return snapshot(argv[i + 1], i + 2 < argc ? std::atof(argv[i + 2]) : 0.0, argc, argv);

    App app;
    g_app = &app;
    app.hinst = GetModuleHandleW(nullptr);
    app.main_win.app = &app;
    app.main_win.is_main = true;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &app.d2d))) return 1;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown **>(&app.dw)))) return 1;
    if (!app.main_win.canvas.init_text(app.dw, app.d2d)) return 1;
    app.engine = std::make_unique<Engine>();
    app.main_win.ui = std::make_unique<DawUi>(*app.engine);
    app.main_win.ui->enable_audio_pref_persistence();
    app.main_win.ui->enable_session_persistence();
    (void)app.main_win.ui->start_live_audio_on_launch();
    {
        std::string cli_show;
        for (int i = 1; i < argc; ++i) {
            if (argv[i] && argv[i][0] != '-') { cli_show = argv[i]; break; }
        }
        std::string serr;
        if (!cli_show.empty()) {
            (void)app.main_win.ui->load_project_from(cli_show, serr);
        } else {
            (void)app.main_win.ui->restore_last_session(serr);
        }
    }
    app.main_win.ui->set_folder_picker([&app](const char *t) { app.main_win.dragging = false; return choose_folder(app.main_win.hwnd, t); });
    app.main_win.ui->set_open_file_picker([&app](const char *t, const char *fl, const char *fp, const char *id) { app.main_win.dragging = false; return choose_open_file(app.main_win.hwnd, t, fl, fp, id); });
    app.main_win.ui->set_save_file_picker([&app](const char *t, const char *dn, const char *fl, const char *fp, const char *de, const char *id) { app.main_win.dragging = false; return choose_save_file(app.main_win.hwnd, t, dn, fl, fp, de, id); });
    app.main_win.ui->set_explorer_opener([&app](const std::string &dir) {
        const std::wstring wdir = lanvid::fs::utf8_to_wide(dir);
        ShellExecuteW(app.main_win.hwnd, L"open", wdir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    });
    app.main_win.ui->set_detach_handler([&app](View v) { app.spawn_detached_window(v); });

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = wndproc;
    wc.hInstance = app.hinst;
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    wc.lpszClassName = app.wnd_class;
    HICON h_icon_big = static_cast<HICON>(LoadImageW(app.hinst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    HICON h_icon_sm  = static_cast<HICON>(LoadImageW(app.hinst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    wc.hIcon   = h_icon_big ? h_icon_big : LoadIconA(nullptr, IDI_APPLICATION);
    wc.hIconSm = h_icon_sm  ? h_icon_sm  : wc.hIcon;
    RegisterClassExW(&wc);
    const UINT sys_dpi = GetDpiForSystem();
    app.main_win.dpi = static_cast<float>(sys_dpi);
    const auto &wg = app.main_win.ui->window_geometry();
    const int win_x = wg.valid ? wg.x : CW_USEDEFAULT;
    const int win_y = wg.valid ? wg.y : CW_USEDEFAULT;
    const int w = wg.valid ? wg.w : MulDiv(1600, static_cast<int>(sys_dpi), 96);
    const int h = wg.valid ? wg.h : MulDiv(940, static_cast<int>(sys_dpi), 96);
    app.main_win.hwnd = CreateWindowExW(0, wc.lpszClassName, L"BroadcastDAW v6.0 — LanVid Studio", WS_OVERLAPPEDWINDOW, win_x, win_y, w, h,
                                        nullptr, nullptr, wc.hInstance, &app.main_win);
    if (app.main_win.hwnd == nullptr) return 1;
    if (h_icon_big) SendMessageW(app.main_win.hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(h_icon_big));
    if (h_icon_sm)  SendMessageW(app.main_win.hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(h_icon_sm));
    DragAcceptFiles(app.main_win.hwnd, TRUE);
    app.main_win.dpi = static_cast<float>(GetDpiForWindow(app.main_win.hwnd));
    set_win_dark_titlebar(app.main_win.hwnd, app.main_win.ui->dark_theme());
    ShowWindow(app.main_win.hwnd, (wg.valid && wg.maximized) ? SW_SHOWMAXIMIZED : SW_SHOWDEFAULT);
    RECT rc;
    GetClientRect(app.main_win.hwnd, &rc);
    app.main_win.resize(static_cast<UINT>(rc.right), static_cast<UINT>(rc.bottom));
    HWND hw = app.main_win.hwnd;
    app.ticker = std::thread([&app, hw] {
        HANDLE t = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        LARGE_INTEGER due;
        due.QuadPart = -166667; /* 16.67 ms */
        while (!app.quit.load()) {
            if (t != nullptr && SetWaitableTimer(t, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(t, 100);
            else Sleep(16);
            PostMessageW(hw, WM_APP, 0, 0);
        }
        if (t != nullptr) CloseHandle(t);
    });
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    app.quit = true;
    if (app.ticker.joinable()) app.ticker.join();
    app.engine->stop();
    app.engine->stop_node();
    app.main_win.drop_target();
    app.main_win.canvas.release_text();
    safe_release(app.dw);
    safe_release(app.d2d);
    CoUninitialize();
    return 0;
}
