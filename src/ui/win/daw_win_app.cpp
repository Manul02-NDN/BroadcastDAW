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
    std::string out;
    IFileOpenDialog *d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return out;
    DWORD o = 0;
    d->GetOptions(&o);
    d->SetOptions(o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    const std::wstring t = widen(title);
    d->SetTitle(t.c_str());
    if (SUCCEEDED(d->Show(owner))) {
        IShellItem *it = nullptr;
        if (SUCCEEDED(d->GetResult(&it))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
                out = narrow(p, static_cast<int>(wcslen(p)));
                CoTaskMemFree(p);
            }
            it->Release();
        }
    }
    d->Release();
    return out;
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
    ID2D1RenderTarget *rt = nullptr;
    ID2D1SolidColorBrush *brush = nullptr;
    IDWriteTextFormat *fmt[5] = {};

    bool init_text(IDWriteFactory *dw) {
        const struct { const wchar_t *face; float size; DWRITE_FONT_WEIGHT w; } spec[5] = {
            { L"Segoe UI", 11.5f, DWRITE_FONT_WEIGHT_NORMAL },  { L"Segoe UI", 12.5f, DWRITE_FONT_WEIGHT_NORMAL },
            { L"Segoe UI", 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD }, { L"Consolas", 18.0f, DWRITE_FONT_WEIGHT_NORMAL },
            { L"Consolas", 11.5f, DWRITE_FONT_WEIGHT_NORMAL } };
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
    void release_text() { for (auto &f : fmt) safe_release(f); }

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
        rt->DrawText(w.c_str(), static_cast<UINT32>(w.size()), tf, D2D1::RectF(x, y - 14.0f, x + 130.0f, y + 4.0f), brush);
        rt->SetTransform(prev);
    }
};

struct App {
    HWND hwnd = nullptr;
    ID2D1Factory *d2d = nullptr;
    IDWriteFactory *dw = nullptr;
    ID2D1HwndRenderTarget *rt = nullptr;
    D2dCanvas canvas;
    std::unique_ptr<Engine> engine;
    std::unique_ptr<DawUi> ui;
    float dpi = 96.0f;
    bool last_dark = true;
    bool dragging = false;
    std::atomic<bool> quit{ false };
    std::thread ticker;

    bool make_target() {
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
    }
    void paint() {
        if (!make_target()) return;
        rt->BeginDraw();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        ui->draw(canvas);
        if (rt->EndDraw() == D2DERR_RECREATE_TARGET) drop_target();
    }
    void resize(UINT w, UINT h) {
        if (rt != nullptr) rt->Resize(D2D1::SizeU(w, h));
        ui->layout(static_cast<float>(w) * 96.0f / dpi, static_cast<float>(h) * 96.0f / dpi);
    }
    float dip(int v) const { return static_cast<float>(v) * 96.0f / dpi; }
};
App *g_app = nullptr;

LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    App *a = g_app;
    switch (m) {
    case WM_APP:
        if (a != nullptr && a->ui) { a->ui->tick(); a->sync_theme(); InvalidateRect(h, nullptr, FALSE); }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(h, &ps);
        if (a != nullptr && a->ui) a->paint();
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE:
        if (a != nullptr && a->ui) a->resize(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_DPICHANGED: {
        if (a != nullptr) {
            a->dpi = static_cast<float>(HIWORD(wp));
            a->drop_target();
            const RECT *r = reinterpret_cast<const RECT *>(lp);
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto *mm = reinterpret_cast<MINMAXINFO *>(lp);
        const float s = a != nullptr ? a->dpi / 96.0f : 1.0f;
        mm->ptMinTrackSize.x = static_cast<LONG>(900 * s);
        mm->ptMinTrackSize.y = static_cast<LONG>(620 * s);
        return 0;
    }
    case WM_LBUTTONDOWN:
        if (a != nullptr && a->ui) {
            a->dragging = true;
            SetCapture(h);
            a->ui->pointer_down(a->dip(GET_X_LPARAM(lp)), a->dip(GET_Y_LPARAM(lp)), 1);
            a->sync_theme();
            InvalidateRect(h, nullptr, FALSE);
        }
        SetFocus(h);
        return 0;
    case WM_LBUTTONDBLCLK:
        if (a != nullptr && a->ui) {
            a->ui->pointer_down(a->dip(GET_X_LPARAM(lp)), a->dip(GET_Y_LPARAM(lp)), 2);
            a->sync_theme();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (a != nullptr && a->ui) {
            a->ui->pointer_move(a->dip(GET_X_LPARAM(lp)), a->dip(GET_Y_LPARAM(lp)), a->dragging && ((wp & MK_LBUTTON) != 0));
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (a != nullptr && a->ui) {
            a->dragging = false;
            ReleaseCapture();
            a->ui->pointer_up(a->dip(GET_X_LPARAM(lp)), a->dip(GET_Y_LPARAM(lp)));
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (a != nullptr && a->ui) {
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ScreenToClient(h, &pt);
            const float dy = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / 3.0f;
            a->ui->scroll(a->dip(pt.x), a->dip(pt.y), 0.0f, dy);
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEHWHEEL:
        if (a != nullptr && a->ui) {
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ScreenToClient(h, &pt);
            const float dx = -static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / 3.0f;
            a->ui->scroll(a->dip(pt.x), a->dip(pt.y), dx, 0.0f);
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        if (a != nullptr && a->ui && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            char ch = 0;
            if (wp == '0' || wp == VK_NUMPAD0) ch = '0';
            else if (wp == VK_OEM_PLUS || wp == VK_ADD) ch = '+';
            else if (wp == VK_OEM_MINUS || wp == VK_SUBTRACT) ch = '-';
            if (ch != 0 && a->ui->key_shortcut(ch, true)) { InvalidateRect(h, nullptr, FALSE); return 0; }
        }
        break;
    case WM_CHAR:
        if (a != nullptr && a->ui) {
            const wchar_t ch = static_cast<wchar_t>(wp);
            if (ch == L'\b') a->ui->key_backspace();
            else if (ch == L'\r') a->ui->key_enter();
            else if (ch == 27) a->ui->key_escape();
            else if (ch >= 32) a->ui->key_text(narrow(&ch, 1));
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_CLOSE:
        if (a != nullptr && a->ui && !a->ui->request_close()) { InvalidateRect(h, nullptr, FALSE); return 0; }
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default: break;
    }
    return DefWindowProcW(h, m, wp, lp);
}

/* 32-bit top-down BMP writer for --snapshot (no WIC / GDI+ dependency) */
bool write_bmp(const char *path, const void *bgra, int w, int h) {
    FILE *f = std::fopen(path, "wb");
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
        ok = cv.init_text(dw);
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
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &app.d2d))) return 1;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown **>(&app.dw)))) return 1;
    if (!app.canvas.init_text(app.dw)) return 1;
    app.engine = std::make_unique<Engine>();
    app.ui = std::make_unique<DawUi>(*app.engine);
    app.ui->set_folder_picker([&app](const char *t) { return choose_folder(app.hwnd, t); });

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    wc.lpszClassName = L"BroadcastDAWNative";
    wc.hIcon = LoadIconA(nullptr, IDI_APPLICATION);
    RegisterClassExW(&wc);
    const UINT sys_dpi = GetDpiForSystem();
    app.dpi = static_cast<float>(sys_dpi);
    const int w = MulDiv(1600, static_cast<int>(sys_dpi), 96), h = MulDiv(940, static_cast<int>(sys_dpi), 96);
    app.hwnd = CreateWindowExW(0, wc.lpszClassName, L"BroadcastDAW v6.0 — LanVid Studio", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, w, h,
                               nullptr, nullptr, wc.hInstance, nullptr);
    if (app.hwnd == nullptr) return 1;
    app.dpi = static_cast<float>(GetDpiForWindow(app.hwnd));
    set_win_dark_titlebar(app.hwnd, app.ui->dark_theme());
    ShowWindow(app.hwnd, SW_SHOWDEFAULT);
    RECT rc;
    GetClientRect(app.hwnd, &rc);
    app.resize(static_cast<UINT>(rc.right), static_cast<UINT>(rc.bottom));
    HWND hw = app.hwnd;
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
    app.drop_target();
    app.canvas.release_text();
    safe_release(app.dw);
    safe_release(app.d2d);
    CoUninitialize();
    return 0;
}
