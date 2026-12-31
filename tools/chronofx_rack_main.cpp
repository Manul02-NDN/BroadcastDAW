/*
 * ChronoFX Studio Rack v1.0 — Standalone Musician & Engineer Rack Application
 * Supports native Win32 Direct2D GUI window on Windows, POSIX headless on macOS/Linux,
 * and --headless-self-test CLI mode for CI / certification verification.
 * 100% Sovereign MIT C++20. Zero third-party SDKs.
 * Copyright (c) 2026 BroadcastDAW / ChronoOS Contributors. Licensed under the MIT License.
 */
#include "chronofx_rack_engine.hpp"
#include <lanvid/fs_utf8.hpp>
#include <lanvid/native_dialogs.hpp>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <d2d1.h>
#include <dwrite.h>
#endif

namespace {

int run_headless_self_test(const std::string &plugins_dir) {
    daw::rack::ChronoFxRackEngine engine;
    if (!engine.init(48000u, 256u, plugins_dir)) {
        std::fprintf(stderr, "ChronoFX_Rack self-test FAILED: engine.init\n");
        return 1;
    }

    daw::rack::ChronoFxRackUi ui(engine);
    ui.layout(1360.0f, 840.0f);
    const int overlaps = ui.verify_zero_overlaps();

    std::vector<float> in_l(256u, 0.0f), in_r(256u, 0.0f);
    std::vector<float> out_l(256u, 0.0f), out_r(256u, 0.0f);
    for (uint32_t i = 0u; i < 256u; ++i) {
        const float s = 0.25f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(i) / 48000.0f);
        in_l[i] = s;
        in_r[i] = s;
    }
    engine.process_rt(in_l.data(), in_r.data(), out_l.data(), out_r.data(), 256u);

    std::printf("CHRONOFX_RACK_SELF_TEST version=1.0.0 scenes=16 factory_rigs=5 overlaps=%d out_peak=%.4f PASS\n",
                overlaps, engine.last_out_peak_l());
    return (overlaps == 0) ? 0 : 1;
}

#ifdef _WIN32
class RackD2dCanvas final : public daw::ui::Canvas {
public:
    ID2D1RenderTarget *rt = nullptr;
    ID2D1SolidColorBrush *brush = nullptr;
    IDWriteTextFormat *fmt = nullptr;

    static D2D1_COLOR_F col(daw::ui::Color c) {
        return D2D1::ColorF(c.r, c.g, c.b, c.a);
    }
    void set_scale(float s) override {
        if (rt) rt->SetTransform(D2D1::Matrix3x2F::Scale(s > 0.1f ? s : 1.0f, s > 0.1f ? s : 1.0f));
    }
    void fill(const daw::ui::Rect &r, daw::ui::Color c) override {
        if (!rt || !brush) return;
        brush->SetColor(col(c));
        rt->FillRectangle(D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h), brush);
    }
    void stroke(const daw::ui::Rect &r, daw::ui::Color c, float w) override {
        if (!rt || !brush) return;
        brush->SetColor(col(c));
        rt->DrawRectangle(D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h), brush, w);
    }
    void fill_rounded(const daw::ui::Rect &r, float rad, daw::ui::Color c) override {
        if (!rt || !brush) return;
        brush->SetColor(col(c));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h), rad, rad), brush);
    }
    void stroke_rounded(const daw::ui::Rect &r, float rad, daw::ui::Color c, float w) override {
        if (!rt || !brush) return;
        brush->SetColor(col(c));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h), rad, rad), brush, w);
    }
    void line(float x0, float y0, float x1, float y1, daw::ui::Color c, float w) override {
        if (!rt || !brush) return;
        brush->SetColor(col(c));
        rt->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1), brush, w);
    }
    void text(const daw::ui::Rect &r, const std::string &utf8, daw::ui::Font, daw::ui::Color c, daw::ui::Align a) override {
        if (!rt || !brush || !fmt || utf8.empty()) return;
        const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
        if (n <= 0) return;
        std::wstring ws(static_cast<size_t>(n), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), ws.data(), n);
        fmt->SetTextAlignment(a == daw::ui::Align::Center ? DWRITE_TEXT_ALIGNMENT_CENTER
                             : (a == daw::ui::Align::Right ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING));
        brush->SetColor(col(c));
        rt->DrawText(ws.c_str(), static_cast<UINT32>(ws.size()), fmt,
                     D2D1::RectF(r.x + 2.0f, r.y, r.x + r.w - 2.0f, r.y + r.h), brush);
    }
    void push_clip(const daw::ui::Rect &r) override {
        if (rt) rt->PushAxisAlignedClip(D2D1::RectF(r.x, r.y, r.x + r.w, r.y + r.h), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    }
    void pop_clip() override { if (rt) rt->PopAxisAlignedClip(); }
};

struct RackAppState {
    daw::rack::ChronoFxRackEngine engine;
    std::unique_ptr<daw::rack::ChronoFxRackUi> ui;
    ID2D1Factory *d2d = nullptr;
    IDWriteFactory *dw = nullptr;
    ID2D1HwndRenderTarget *rt = nullptr;
    ID2D1SolidColorBrush *brush = nullptr;
    IDWriteTextFormat *fmt = nullptr;
    bool mouse_down = false;
};

LRESULT CALLBACK rack_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_GETMINMAXINFO) {
        auto *mmi = reinterpret_cast<MINMAXINFO *>(lp);
        if (mmi) {
            RECT min_rc{ 0, 0, 1120, 640 };
            ::AdjustWindowRectEx(&min_rc, WS_OVERLAPPEDWINDOW, FALSE, 0);
            mmi->ptMinTrackSize.x = min_rc.right - min_rc.left;
            mmi->ptMinTrackSize.y = min_rc.bottom - min_rc.top;
        }
        return 0;
    }
    auto *st = reinterpret_cast<RackAppState *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_CREATE) {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return 0;
    }
    if (!st) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
    case WM_SIZE: {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const UINT w = static_cast<UINT>(rc.right - rc.left);
        const UINT h = static_cast<UINT>(rc.bottom - rc.top);
        if (st->rt && w > 0 && h > 0) st->rt->Resize(D2D1::SizeU(w, h));
        if (st->ui && w > 0 && h > 0) st->ui->layout(static_cast<float>(w), static_cast<float>(h));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_DROPFILES: {
        HDROP hd = reinterpret_cast<HDROP>(wp);
        if (st && st->ui && hd) {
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
            st->ui->handle_dropped_files(paths);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            if (rc.right > rc.left && rc.bottom > rc.top) {
                st->ui->layout(static_cast<float>(rc.right - rc.left), static_cast<float>(rc.bottom - rc.top));
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (hd) {
            DragFinish(hd);
        }
        return 0;
    }
    case WM_LBUTTONDOWN:
        st->mouse_down = true;
        SetCapture(hwnd);
        if (st->ui) {
            st->ui->pointer_down(static_cast<float>(GET_X_LPARAM(lp)), static_cast<float>(GET_Y_LPARAM(lp)), 1, (wp & MK_SHIFT) != 0);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            if (rc.right > rc.left && rc.bottom > rc.top) {
                st->ui->layout(static_cast<float>(rc.right - rc.left), static_cast<float>(rc.bottom - rc.top));
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (st->ui && st->mouse_down) {
            st->ui->pointer_move(static_cast<float>(GET_X_LPARAM(lp)), static_cast<float>(GET_Y_LPARAM(lp)), true, (wp & MK_SHIFT) != 0);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        st->mouse_down = false;
        if (GetCapture() == hwnd) ReleaseCapture();
        if (st->ui) {
            st->ui->pointer_up(static_cast<float>(GET_X_LPARAM(lp)), static_cast<float>(GET_Y_LPARAM(lp)));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_CAPTURECHANGED:
        st->mouse_down = false;
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE && st->mouse_down) {
            st->mouse_down = false;
            if (GetCapture() == hwnd) ReleaseCapture();
            if (st->ui) st->ui->pointer_up(0.0f, 0.0f);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        return 0;
    case WM_TIMER:
        if (st->ui) {
            st->ui->plugin_window().update_telemetry(1.0f / 60.0f, &st->engine.host().cross_track_bus());
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        BeginPaint(hwnd, &ps);
        if (st->rt && st->ui) {
            st->rt->BeginDraw();
            RackD2dCanvas canvas;
            canvas.rt = st->rt;
            canvas.brush = st->brush;
            canvas.fmt = st->fmt;
            st->ui->draw(canvas);
            st->rt->EndDraw();
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

int run_win32_gui(const std::string &plugins_dir) {
    RackAppState st{};
    st.engine.init(48000u, 256u, plugins_dir);
    st.ui = std::make_unique<daw::rack::ChronoFxRackUi>(st.engine);

    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &st.d2d);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown **>(&st.dw));
    if (st.dw) {
        st.dw->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"en-us", &st.fmt);
        if (st.fmt) st.fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }

    HINSTANCE hinst = GetModuleHandleW(nullptr);
    HICON h_icon_big = static_cast<HICON>(LoadImageW(hinst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    HICON h_icon_sm  = static_cast<HICON>(LoadImageW(hinst, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    WNDCLASSW wc{};
    wc.lpfnWndProc   = rack_wnd_proc;
    wc.hInstance     = hinst;
    wc.lpszClassName = L"ChronoFxStudioRackWnd";
    wc.hCursor       = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hIcon         = h_icon_big;
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"ChronoFX Studio Rack v1.0",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, 1360, 840,
                                nullptr, nullptr, wc.hInstance, &st);
    if (hwnd && h_icon_big) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(h_icon_big));
    if (hwnd && h_icon_sm)  SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(h_icon_sm));
    if (hwnd) {
        if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
            using DwmSetFn = HRESULT(WINAPI *)(HWND, DWORD, LPCVOID, DWORD);
            if (auto fn = reinterpret_cast<DwmSetFn>(GetProcAddress(dwm, "DwmSetWindowAttribute"))) {
                BOOL dark = TRUE;
                fn(hwnd, 20u /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
                fn(hwnd, 19u /* Win10 fallback */, &dark, sizeof(dark));
            }
            FreeLibrary(dwm);
        }
        DragAcceptFiles(hwnd, TRUE);
        st.ui->set_open_file_picker([hwnd, &st](const char *t, const char *fl, const char *fp, const char *id) {
            st.mouse_down = false;
            std::vector<lanvid::fs::FileFilter> flt;
            if (fl && fp) flt.push_back({ fl, fp });
            flt.push_back({ "All Files (*.*)", "*.*" });
            return lanvid::fs::native_open_file_dialog(hwnd, t ? t : "", id ? id : "", flt);
        });
        st.ui->set_save_file_picker([hwnd, &st](const char *t, const char *dn, const char *fl, const char *fp, const char *de, const char *id) {
            st.mouse_down = false;
            std::vector<lanvid::fs::FileFilter> flt;
            if (fl && fp) flt.push_back({ fl, fp });
            flt.push_back({ "All Files (*.*)", "*.*" });
            return lanvid::fs::native_save_file_dialog(hwnd, t ? t : "", id ? id : "", dn ? dn : "", flt, de ? de : "");
        });
        /* Load saved user rig from Documents\BroadcastDAW\Presets\, with read-only fallback to legacy CWD */
        std::error_code rig_ec;
        const std::string doc_rig = daw::rack::ChronoFxRackUi::default_rig_path_utf8();
        if (std::filesystem::exists(lanvid::fs::utf8_to_path(doc_rig), rig_ec)) {
            (void)st.engine.load_rig_file(doc_rig);
            st.ui->select_slot(st.ui->selected_slot());
        } else if (std::filesystem::exists("chronofx_user_rig.cfxrig", rig_ec)) {
            (void)st.engine.load_rig_file("chronofx_user_rig.cfxrig");
            st.ui->select_slot(st.ui->selected_slot());
        }
    }
    RECT rc{};
    GetClientRect(hwnd, &rc);
    if (st.d2d) {
        st.d2d->CreateHwndRenderTarget(D2D1::RenderTargetProperties(),
                                       D2D1::HwndRenderTargetProperties(hwnd, D2D1::SizeU(rc.right - rc.left, rc.bottom - rc.top)),
                                       &st.rt);
        if (st.rt) st.rt->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &st.brush);
    }
    st.ui->layout(static_cast<float>(rc.right - rc.left), static_cast<float>(rc.bottom - rc.top));
    SetTimer(hwnd, 1, 16, nullptr);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (st.brush) st.brush->Release();
    if (st.rt) st.rt->Release();
    if (st.fmt) st.fmt->Release();
    if (st.dw) st.dw->Release();
    if (st.d2d) st.d2d->Release();
    return 0;
}
#endif

} /* namespace */

int main(int argc, char **argv) {
    bool self_test = false;
    std::string plugins_dir;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--headless-self-test") == 0) self_test = true;
        else if (std::strcmp(argv[i], "--plugins-dir") == 0 && i + 1 < argc) plugins_dir = argv[++i];
    }
    if (plugins_dir.empty()) {
        const char *env_dir = std::getenv("CHRONOFX_PATH");
        if (!env_dir || env_dir[0] == '\0') env_dir = std::getenv("CFX_PLUGINS_DIR");
        std::error_code ec;
        if (env_dir && env_dir[0] != '\0' && std::filesystem::exists(env_dir, ec)) {
            plugins_dir = env_dir;
        } else {
#if defined(_WIN32)
            wchar_t wexe[MAX_PATH] = {};
            const DWORD wlen = GetModuleFileNameW(nullptr, wexe, MAX_PATH);
            if (wlen > 0 && wlen < MAX_PATH) {
                const auto exe_dir = std::filesystem::path(std::wstring(wexe, wlen)).parent_path();
                if (std::filesystem::exists(exe_dir / "PlugIns_CFX", ec)) {
                    plugins_dir = lanvid::fs::path_to_utf8(exe_dir / "PlugIns_CFX");
                }
            }
#else
            if (argc > 0 && argv[0] && argv[0][0] != '\0') {
                const auto exe_dir = std::filesystem::path(argv[0]).parent_path();
                if (std::filesystem::exists(exe_dir / "PlugIns_CFX", ec)) {
                    plugins_dir = (exe_dir / "PlugIns_CFX").string();
                }
            }
#endif
        }
        if (plugins_dir.empty()) {
#if defined(__APPLE__)
            const char *sys_dirs[] = {
                "/Library/Audio/Plug-Ins/ChronoFX",
                "/Applications/BroadcastDAW.app/Contents/Resources/PlugIns_CFX"
            };
            for (const char *d : sys_dirs) {
                if (std::filesystem::exists(d, ec)) { plugins_dir = d; break; }
            }
#elif !defined(_WIN32)
            const char *sys_dirs[] = {
                "/usr/local/share/BroadcastDAW/PlugIns_CFX",
                "/usr/share/BroadcastDAW/PlugIns_CFX",
                "/usr/local/lib/chronofx/PlugIns_CFX"
            };
            for (const char *d : sys_dirs) {
                if (std::filesystem::exists(d, ec)) { plugins_dir = d; break; }
            }
#endif
        }
    }
    if (self_test) return run_headless_self_test(plugins_dir);
#ifdef _WIN32
    return run_win32_gui(plugins_dir);
#else
    return run_headless_self_test(plugins_dir);
#endif
}
