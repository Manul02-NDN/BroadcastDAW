/*
 * BroadcastDAW v4.3 UI — LanVid Studio platform-neutral core:
 *   - Neutral graphite Dark / Light Studio theme (exact LanVid Monitor tokens) + UI Scale (75%..140%, 5% step).
 *   - 54px Top Bar with 5 logical tabs: Mixer, Processing (DSP), Automix & FX, Master & Air, Record & Network.
 *   - Modular Multi-Pane Console Grid (1, 1|1, 1+2, 2x2, Top/Bottom) with draggable splitters, continuous horizontal
 *     scrolling, top-only header Drag & Drop between panes, UI Lock, and Panel Customizer.
 *   - Unified Strip Anatomy (100% parity across Channels, Bus/Stems, DCA, VCA, Aux, FX Returns, N-1) with separate
 *     VCA (visual fader offset + cyan ghost marker) vs DCA (engine gain scaling), Mute Groups (MG 1..4), clickable
 *     routing/sends jump-highlight, per-strip Plugin Insert Rack, and Popup Modals with Fullscreen expansion.
 *
 * Native shells (macOS Cocoa/CoreGraphics/CoreText and Windows Win32/Direct2D/DirectWrite) implement Canvas only.
 * Zero third-party libraries; RT audio thread remains 100% lock-free / allocation-free.
 */
#ifndef DAW_UI_HPP
#define DAW_UI_HPP

#include "engine/daw_engine.hpp"
#include "engine/nle_timeline.hpp"
#include "project/show_package.hpp"
#include "iem_qrcode.hpp"
#include "lanvid/suite_auto_updater.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace daw::cfx { class CfxShellInstance; }

namespace daw::matrix { class DawPatchMatrix; }

namespace daw::ui {

struct CfxStudioWindow;

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

struct Color { float r, g, b, a; };

enum class Font : uint8_t { Small = 0, Normal = 1, Bold = 2, Big = 3, Mono = 4 };
enum class Align : uint8_t { Left = 0, Center = 1, Right = 2 };
enum class Icon : uint8_t {
    None = 0, Headphones, Lock, Unlock, Grip, Play, Stop, Record,
    Detach, Moon, Sun, Mono, Stereo, Plus, Close, Dots
};
enum class CursorShape : uint8_t { Arrow = 0, Hand = 1, SizeWE = 2, SizeNS = 3 };

class Canvas {
public:
    virtual ~Canvas() = default;
    virtual void fill(const Rect &r, Color c) = 0;
    virtual void stroke(const Rect &r, Color c, float width = 1.0f) = 0;
    virtual void line(float x0, float y0, float x1, float y1, Color c, float width = 1.0f) = 0;
    virtual void text(const Rect &r, const std::string &s, Font f, Color c, Align a = Align::Left) = 0;

    /* Modern LanVid Studio primitives with safe defaults for headless/test canvases */
    virtual void fill_rounded(const Rect &r, float /*radius*/, Color c) { fill(r, c); }
    virtual void stroke_rounded(const Rect &r, float /*radius*/, Color c, float width = 1.0f) { stroke(r, c, width); }
    virtual void fill_gradient_v(const Rect &r, float radius, Color top, Color /*bot*/) { fill_rounded(r, radius, top); }
    virtual void fill_gradient_h(const Rect &r, float radius, Color left, Color /*right*/) { fill_rounded(r, radius, left); }
    virtual void fill_shadow(const Rect & /*r*/, float /*radius*/, float /*blur_px*/, float /*offset_y*/, float /*alpha*/) {}
    virtual void fill_circle(float cx, float cy, float rad, Color c) {
        fill_rounded({ cx - rad, cy - rad, rad * 2.0f, rad * 2.0f }, rad, c);
    }
    virtual void stroke_circle(float cx, float cy, float rad, Color c, float width = 1.2f) {
        stroke_rounded({ cx - rad, cy - rad, rad * 2.0f, rad * 2.0f }, rad, c, width);
    }
    virtual void draw_icon(Icon ic, const Rect &r, Color c) {
        const float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
        const float s = (r.w < r.h ? r.w : r.h) * 0.34f;
        if (ic == Icon::Record) fill_circle(cx, cy, s, c);
        else if (ic == Icon::Stop) fill_rounded({ cx - s, cy - s, s * 2.0f, s * 2.0f }, 1.5f, c);
        else if (ic == Icon::Mono) stroke_circle(cx, cy, s, c, 1.3f);
        else if (ic == Icon::Stereo) { stroke_circle(cx - s * 0.45f, cy, s * 0.78f, c, 1.2f); stroke_circle(cx + s * 0.45f, cy, s * 0.78f, c, 1.2f); }
        else if (ic == Icon::Plus) { line(cx - s, cy, cx + s, cy, c, 1.4f); line(cx, cy - s, cx, cy + s, c, 1.4f); }
        else if (ic == Icon::Close) { line(cx - s * 0.8f, cy - s * 0.8f, cx + s * 0.8f, cy + s * 0.8f, c, 1.4f); line(cx + s * 0.8f, cy - s * 0.8f, cx - s * 0.8f, cy + s * 0.8f, c, 1.4f); }
    }
    virtual void push_clip(const Rect & /*r*/) {}
    virtual void pop_clip() {}
    virtual void set_scale(float /*scale*/) {}
    virtual void text_angled(float x, float y, float /*angle_deg*/, const std::string &s, Font f, Color c) {
        text({ x, y - 14.0f, 120.0f, 16.0f }, s, f, c, Align::Left);
    }
};

enum class Kind : uint8_t { Button, Toggle, Segment, Field, Primary, Chip, Danger, Slot };

struct Control {
    std::string id;
    std::string label;
    Kind kind = Kind::Button;
    Rect rect;
    std::function<void()> action;
    std::function<bool()> active;
    Color accent{ 0, 0, 0, 0 }; /* optional custom accent color (a > 0) */
    float radius = 7.0f;
    bool overlay = false;       /* true for popovers & modal dialogs (hit-tested first) */
    Rect clip{ 0, 0, 0, 0 };    /* optional viewport clip rect (when clip.w > 0) */
    Icon icon = Icon::None;     /* crisp vector icon rendered natively via Direct2D */
};

/* 5 primary LanVid Studio sections */
enum class View : uint8_t {
    Mixer     = 0, /* Мікшер (modular multi-pane console) */
    Dsp       = 1, /* Обробка (full-screen DSP inspector) */
    Automix   = 2, /* Автомікс і FX (64-ch Automixer, Ducking, 4x Spatial FX) */
    Mastering = 3, /* Мастер та Ефір (EBU R128, 4-band LR4, 4x TP Limiter, ChronoAnchor) */
    System    = 4, /* Запис і Мережа (RF64 Poly-WAV, Pre-Roll, PolyMirror, CrossLink, SHM) */
    Arrange   = 5, /* NLE / Монтаж (Clip Timeline, Automation Lanes, Offline Bounce & Stems) */
    MobileIem = 6, /* Мобільний IEM (Wi-Fi < 5 ms CMON2, QR Pairing, 16-Bus Matrix) */
    Matrix    = 7  /* Матриця / Matrix (Unified Channel Matrix Pro) */
};

enum class GridLayout : uint8_t {
    One       = 0, /* 1 Вікно */
    TwoCol    = 1, /* 1 | 1 */
    OnePlus2  = 2, /* 1 + 2 */
    TwoByTwo  = 3, /* 2 x 2 */
    TwoRow    = 4  /* Верх/Низ */
};

enum class StripType : uint8_t {
    Channel  = 0,
    Stem     = 1,
    Dca      = 2,
    Vca      = 3,
    Aux      = 4,
    Return   = 5,
    MixMinus = 6
};

enum class StripWidth : uint8_t { Compact = 0, Normal = 1, Wide = 2 };

enum class ModalKind : uint8_t {
    None    = 0,
    Dsp     = 1, /* 8-Band EQ / Input / Delay */
    Clean   = 2, /* Speech Clean / De-Hum / Gate / De-Esser */
    Comp    = 3, /* VCA / Opto Dynamics & Bus Glue */
    Automix = 4, /* Automixer / Ducking / Spatial FX */
    Master  = 5, /* EBU R128 / 4-Band Finalizer / ChronoAnchor A/V */
    System  = 6  /* RF64 Recording & CrossLink Network */
};

enum class PopoverKind : uint8_t {
    None           = 0,
    Overflow       = 1, /* ••• menu */
    AddStrip       = 2, /* + Додати menu */
    Customizer     = 3, /* Панелі customizer */
    FileMenu       = 4, /* Файл ▾ menu */
    RecentProjects = 5, /* Останні проєкти ▸ submenu */
    ConfirmNew     = 6, /* Підтвердження нового проєкту при dirty */
    AudioMenu      = 7, /* Вибір аудіопристрою ASIO / WASAPI / CrossLink */
    TrackInMenu    = 8, /* Вибір входу доріжки (IN ▾) */
    TrackOutMenu   = 9, /* Вибір виходу доріжки (OUT ▾) */
    MasterOutMenu  = 10, /* Вибір фізичного виходу Майстра (HW OUT ▾) */
    AddFxMenu      = 11, /* Додати плагін на доріжку (+ Плагін ▾) */
    AddSendMenu    = 12, /* Додати посил на доріжку (+ Посил ▾) */
    TrackModMenu   = 13  /* Додати/прибрати модулі каналу (+ Модуль) */
};

enum class SendTargetKind : uint8_t {
    Aux      = 0, /* Aux 1..16 */
    MixMinus = 1, /* Mix-Minus 1..8 */
    Stem     = 2, /* Sub / Stem 1..8 */
    Iem      = 3  /* IEM 1..16 (maps to Aux 0..15) */
};

struct TrackFxSlot {
    std::string name;
    bool bypassed = false;
    std::shared_ptr<Engine::TrackCfxSlotRt> rt_slot;
};

struct TrackSendSlot {
    SendTargetKind kind = SendTargetKind::Aux;
    uint32_t bus_idx = 0u;
    bool pre_fader = false;
    float level_db = -6.0f;
};

struct StripItem {
    StripType type = StripType::Channel;
    uint32_t index = 0u; /* track 0..255, stem 0..7, dca 0..15, vca 0..7, aux 0..15, ret 0..3, mm 0..7 */
    uint8_t pane = 0u;   /* assigned grid pane 0..3 */
    bool visible = true;
};

constexpr uint32_t kMaxVcas = 8u;
constexpr uint32_t kMuteGroups = 4u;

class DawUi {
public:
    explicit DawUi(Engine &e);
    ~DawUi();

    void open_cfx_window(const std::string &plugin_name, daw::cfx::CfxShellInstance *inst = nullptr);
    void open_track_cfx_window(uint32_t track_idx, size_t slot_idx);
    void close_all_cfx_windows();
    size_t open_cfx_window_count() const { return cfx_windows_.size(); }
    CfxStudioWindow *active_cfx_window();

    void layout(float w, float h);
    void draw(Canvas &c);
    void tick(); /* 60 FPS: status snapshot + meters (+ routing flush) */

    /* Input events (physical DIP coordinates; DawUi converts by ui_scale_ internally) */
    bool click(float x, float y);
    bool pointer_down(float x, float y, int click_count = 1, bool shift = false);
    void pointer_move(float x, float y, bool dragging, bool shift = false);
    void pointer_up(float x, float y);
    void scroll(float x, float y, float dx, float dy, bool shift = false);
    void key_text(const std::string &utf8);
    void key_backspace();
    void key_enter();
    void key_escape();
    bool key_shortcut(char ch, bool cmd_or_ctrl, bool shift = false); /* Cmd/Ctrl + '+', '-', '0', N/O/S/I/E */

    /* The shell asks before closing the window: refused while ON AIR (a toast says why) */
    bool request_close();

    void set_folder_picker(std::function<std::string(const char *title)> f) { pick_folder_ = std::move(f); }
    void set_open_file_picker(std::function<std::string(const char *title, const char *filter_lbl, const char *filter_pat, const char *initial_dir)> f) { open_file_picker_ = std::move(f); }
    void set_save_file_picker(std::function<std::string(const char *title, const char *default_name, const char *filter_lbl, const char *filter_pat, const char *default_ext, const char *initial_dir)> f) { save_file_picker_ = std::move(f); }
    void set_explorer_opener(std::function<void(const std::string &utf8_dir)> f) { open_explorer_ = std::move(f); }
    void handle_dropped_files(const std::vector<std::string> &utf8_paths);
    void set_studio_opener(std::function<bool(std::string &)> f) { open_studio_ = std::move(f); }
    void set_detach_handler(std::function<void(View)> f) { detach_handler_ = std::move(f); }
    void enable_audio_pref_persistence();
    bool start_live_audio_on_launch();

    /* Last-Session Auto-Save & Auto-Restore (LocalAppData\LanVid\BroadcastDAW\last_session) */
    struct WindowGeometry {
        int  x = -1, y = -1, w = 1600, h = 940;
        bool maximized = false;
        bool valid = false;
    };
    void enable_session_persistence(const std::string &custom_session_dir = "");
    bool save_last_session(std::string &err);
    bool restore_last_session(std::string &err);
    void set_window_geometry(const WindowGeometry &g) { win_geom_ = g; }
    const WindowGeometry &window_geometry() const { return win_geom_; }
    bool is_demo_mode() const noexcept { return false; }
    void set_audio_endpoints_for_test(std::vector<io::DeviceInfo> in_eps, std::vector<io::DeviceInfo> out_eps) {
        input_devices_ = std::move(in_eps);
        output_devices_ = std::move(out_eps);
        aud_in_scroll_ = 0u;
        aud_out_scroll_ = 0u;
        build();
    }
    void open_view(View v) { set_view(v); }
    SessionConfig &session() { return session_; }

    /* Step 3: 1-Click CrossLink (256×256) Master Pair & Auto-Track Live Air Integration */
    uint16_t master_crosslink_pair_ch() const noexcept { return master_cl_pair_ch_; }
    void set_master_crosslink_pair_ch(uint16_t even_ch);
    uint32_t detect_crosslink_air_channels(std::array<std::string, kMaxTracks> *out_names = nullptr) const;
    uint32_t import_tracks_from_crosslink_air();

    /* Project & File Management API */
    std::string window_title_utf8() const;
    const std::string &project_name() const { return project_name_; }
    const std::string &project_path() const { return project_path_; }
    bool project_dirty() const { return project_dirty_; }
    void mark_project_dirty() { project_dirty_ = true; ++view_epoch_; }
    const std::vector<std::string> &recent_projects() const { return recent_projects_; }
    bool save_project_to(const std::string &show_dir, std::string &err);
    bool load_project_from(const std::string &show_dir_or_manifest, std::string &err);
    bool collect_and_copy_project_media(uint32_t &copied_out, std::string &err);
    void new_project_reset();
    bool has_text_focus() const noexcept { return !focus_.empty(); }
    bool toggle_transport_space();
    daw::nle::NleTimelineEngine &nle_timeline();
    daw::matrix::DawPatchMatrix &patch_matrix();
    std::vector<daw::show::ShowCartwallPadState> &cartwall_pads() { return cartwall_pads_; }
    void set_grid_layout(GridLayout gl) { grid_layout_ = gl; project_dirty_ = true; ++view_epoch_; build(); }

    const std::vector<Control> &controls() const { return controls_; }
    bool press(const std::string &id);
    std::string fingerprint(bool with_epochs = true) const;
    const std::string &toast() const { return toast_; }

    /* View & state accessors */
    View view() const { return view_; }
    bool dark_theme() const { return dark_theme_; }
    float ui_scale() const { return ui_scale_; }
    bool ui_locked() const { return ui_locked_; }
    CursorShape cursor_shape() const { return cursor_shape_; }
    GridLayout grid_layout() const { return grid_layout_; }
    ModalKind active_modal() const { return modal_; }
    PopoverKind active_popover() const { return popover_; }
    uint32_t selected() const { return sel_; }
    uint32_t eq_band_selected() const { return eq_band_; }
    bool dsp_bus_mode() const { return dsp_bus_mode_; }
    uint32_t dsp_bus_index() const { return dsp_bus_idx_; }
    bool mastering_clean_mode() const { return mast_clean_mode_; }
    std::string pill_text() const;
    uint32_t pill_state() const { return st_.link.engine_state; }
    std::vector<uint32_t> visible_tracks() const;

    /* Per-track clean naming, dynamic FX, Sends & Modules API */
    std::string track_name(uint32_t idx) const;
    void set_track_name(uint32_t idx, const std::string &utf8_name);
    void begin_rename_track(uint32_t idx);
    bool is_renaming_track(uint32_t idx) const { return focus_ == "rename.ch" && rename_track_idx_ == static_cast<int32_t>(idx); }
    size_t track_fx_count(uint32_t idx) const { return (idx < kMaxTracks) ? track_fx_[idx].size() : 0u; }
    size_t track_send_count(uint32_t idx) const { return (idx < kMaxTracks) ? track_sends_[idx].size() : 0u; }
    const std::vector<TrackFxSlot> &track_fx_slots(uint32_t idx) const { return track_fx_[idx % kMaxTracks]; }
    const std::vector<TrackSendSlot> &track_send_slots(uint32_t idx) const { return track_sends_[idx % kMaxTracks]; }
    bool add_track_fx_cfx(uint32_t idx, const std::string &cfx_name);
    bool remove_track_fx(uint32_t idx, size_t slot_idx);
    bool toggle_track_fx_bypass(uint32_t idx, size_t slot_idx);
    std::vector<std::string> filtered_cfx_menu_names() const;
    bool add_track_send(uint32_t idx, SendTargetKind kind, uint32_t bus_idx, float db = -6.0f, bool pre = false);
    bool remove_track_send(uint32_t idx, size_t slot_idx);
    void adjust_track_send_db(uint32_t idx, size_t slot_idx, float delta_db);
    void toggle_track_send_pre(uint32_t idx, size_t slot_idx);
    void reset_track_to_empty(uint32_t idx);

private:
    struct FaderZone {
        Rect track_rect;
        StripType type = StripType::Channel;
        uint32_t index = 0u;
        bool is_master = false;
        uint32_t master_bus = 0u; /* kBusPgm / kBusClean / kBusCue */
    };
    struct PanZone {
        Rect rect;
        uint32_t track = 0u;
    };
    struct UiRipple {
        float x = 0.0f, y = 0.0f, life = 0.0f;
        Color col{ 0.35f, 0.56f, 0.85f, 1.0f };
    };
    struct DragHeaderZone {
        Rect rect;
        StripType type = StripType::Channel;
        uint32_t index = 0u;
        uint8_t pane = 0u;
    };
    struct SplitterZone {
        Rect rect;
        bool vertical = true; /* true = col_split_, false = row_split_ */
    };

    void init_default_strips();
    void build();
    void add(const std::string &id, const std::string &label, Kind k, Rect r, std::function<void()> act,
             std::function<bool()> active = nullptr, Color accent = { 0, 0, 0, 0 }, float radius = 7.0f, bool overlay = false,
             Rect clip = { 0, 0, 0, 0 });
    void say(const std::string &s);
    void restart();
    void set_view(View v);
    void set_scale(float s);
    void toggle_mute_group(uint32_t mg);
    void set_vca_level(uint32_t vca, float db);
    void set_channel_effective_fader(uint32_t t, float eff_db);
    float channel_vca_offset(uint32_t t) const;
    void jump_to_strip(StripType type, uint32_t index);
    void add_new_strip(StripType type);
    void add_new_channel(bool stereo);
    void remove_strip(StripType type, uint32_t index);
    void compute_pane_rects(const Rect &grid_r, std::vector<Rect> &panes, std::vector<SplitterZone> &splitters) const;
    float strip_px_width() const;
    float strip_upper_height(const StripItem &it, bool compact_v = false) const;
    float pane_synced_fader_top(const std::vector<size_t> &idxs, float strip_y, bool compact_v = false) const;
    std::vector<size_t> pane_strip_indices(uint8_t pane) const;

    /* Layout builders */
    void build_topbar();
    void build_mixer_view();
    void build_mixer_subbar(float y);
    void build_strip_controls(const StripItem &it, const Rect &sr, const Rect &clip_r, float fader_top_y);
    void build_master_dock(const Rect &r);
    void build_bottom_docks(const Rect &r);
    void build_dsp_view(const Rect &r, bool modal_mode);
    void build_automix_view(const Rect &r, bool modal_mode);
    void build_mastering_view(const Rect &r, bool modal_mode);
    void build_system_view(const Rect &r, bool modal_mode);
    void build_arrange_view(const Rect &body);
    void draw_arrange_view(Canvas &c, const Rect &body);
    void build_matrix_view(const Rect &body);
    void build_mobile_iem_view(const Rect &body);
    void build_popover();
    void build_modal();

    /* Renderers */
    void draw_topbar(Canvas &c);
    void draw_mixer_view(Canvas &c);
    void draw_strip(Canvas &c, const StripItem &it, const Rect &sr, float fader_top_y);
    void draw_master_dock(Canvas &c, const Rect &r);
    void draw_bottom_docks(Canvas &c, const Rect &r);
    void draw_dsp_view(Canvas &c, const Rect &r, bool modal_mode);
    void draw_automix_view(Canvas &c, const Rect &r, bool modal_mode);
    void draw_mastering_view(Canvas &c, const Rect &r, bool modal_mode);
    void draw_system_view(Canvas &c, const Rect &r, bool modal_mode);
    void draw_mobile_iem_view(Canvas &c, const Rect &r);
    void draw_popover(Canvas &c);
    void draw_modal(Canvas &c);
    void draw_control(Canvas &c, const Control &k);
    void draw_meter_bar(Canvas &c, const Rect &r, float lin, float peak_lin, bool vertical);

    uint32_t current_glue_bus() const;
    std::string strip_title(const StripItem &it) const;
    Color strip_type_color(StripType t) const;
    bool strip_type_shown(StripType t) const;

    Engine &e_;
    SessionConfig session_;
    EngineStatus st_{};
    RoutingPlan plan_{};
    std::vector<Control> controls_;
    std::vector<FaderZone> fader_zones_;
    std::vector<PanZone> pan_zones_;
    std::vector<DragHeaderZone> drag_zones_;
    std::vector<Rect> pane_rects_;
    std::vector<SplitterZone> splitters_;

    /* Physical window size vs logical (scaled) size */
    float phys_w_ = 1600.0f, phys_h_ = 940.0f;
    float w_ = 1600.0f, h_ = 940.0f;
    float ui_scale_ = 1.0f;
    bool dark_theme_ = true;
    bool ui_locked_ = false;

    /* Navigation & overlays */
    View view_ = View::Mixer;
    ModalKind modal_ = ModalKind::None;
    PopoverKind popover_ = PopoverKind::None;
    Rect popover_rect_{};
    Rect modal_rect_{};

    /* Modular Console Grid & Panels */
    GridLayout grid_layout_ = GridLayout::One;
    float col_split_ = 0.58f;
    float row_split_ = 0.52f;
    float master_w_ = 296.0f;
    float bridge_h_ = 78.0f;
    std::array<float, 4> pane_scroll_{ 0.0f, 0.0f, 0.0f, 0.0f };
    std::array<float, 4> pane_scroll_target_{ 0.0f, 0.0f, 0.0f, 0.0f };
    std::array<Rect, 4> pane_scrollbar_rects_{};
    std::array<bool, 7> show_types_{ true, true, true, true, true, true, false }; /* Ch, Stem, DCA, VCA, Aux, Ret, N-1 */
    bool panel_master_dock_ = true;
    bool panel_dock_dsp_ = false;
    bool panel_dock_r128_ = false;
    bool panel_dock_fx_ = false;
    bool panel_dock_rec_ = false;
    bool strip_show_trim_ = false;
    bool strip_show_routing_ = true;
    bool strip_show_sends_ = true;
    bool strip_show_plugins_ = true;
    bool strip_show_gr_ = true;
    bool strip_show_arm_ = true;
    StripWidth strip_width_ = StripWidth::Normal;
    uint8_t layout_preset_ = 1u; /* 0 = Minimal, 1 = Studio, 2 = Full */

    /* Strip registry, VCA & Mute Group state (Clean Empty Project = 0 tracks, 0 extra buses) */
    std::vector<StripItem> strips_;
    uint32_t active_ch_count_ = 0u;
    uint32_t active_stem_count_ = 0u;
    uint32_t active_dca_count_ = 0u;
    uint32_t active_vca_count_ = 0u;
    uint32_t active_aux_count_ = 0u;
    uint32_t active_ret_count_ = 0u;
    uint32_t active_mm_count_ = 0u;

    std::array<std::string, kMaxTracks> ch_names_{};
    std::array<std::vector<TrackFxSlot>, kMaxTracks> track_fx_{};
    std::array<std::vector<TrackSendSlot>, kMaxTracks> track_sends_{};
    std::array<bool, kMaxTracks> ch_mod_eq_{};
    std::array<bool, kMaxTracks> ch_mod_dyn_{};
    std::array<bool, kMaxTracks> ch_mod_trim_{};
    int32_t rename_track_idx_ = -1;
    std::string rename_buf_;
    uint32_t fx_menu_track_ = 0u;
    size_t fx_menu_scroll_ = 0u;
    uint8_t fx_menu_cat_ = 0u; /* 0=All 50 .cfx, 1..6=category filter */
    uint32_t send_menu_track_ = 0u;
    size_t send_menu_scroll_ = 0u;
    uint32_t mod_menu_track_ = 0u;
    void sync_track_name_across_views(uint32_t idx);
    void save_track_ui_state(const std::string &show_dir, bool is_session_snap = false) const;
    void load_track_ui_state(const std::string &show_dir, bool is_session_snap = false);
    bool session_persistence_enabled_ = false;
    std::string session_dir_;
    WindowGeometry win_geom_{};
    uint64_t last_autosave_epoch_ = 0u;
    int session_autosave_countdown_ = 0;

    std::array<float, kMaxTracks> ch_base_fader_{};
    std::array<bool, kMaxTracks> ch_stereo_{};
    std::array<float, kMaxTracks> ch_pan_{};        /* -1.0 (L) .. 0.0 (C) .. +1.0 (R) */
    std::array<int8_t, kMaxTracks> ch_vca_group_{}; /* -1 = none, 0..7 = VCA 1..8 */
    std::array<int8_t, kMaxTracks> ch_mg_group_{};  /* -1 = none, 0..3 = MG 1..4 */
    std::array<bool, kMaxTracks> ch_user_mute_{};
    std::array<float, kMaxVcas> vca_db_{};
    std::array<bool, kMaxVcas> vca_mute_{};
    std::array<bool, kMaxVcas> vca_solo_{};
    std::array<bool, kMuteGroups> mg_active_{};

    /* Selection & inspector state */
    uint32_t sel_ = 0u;
    uint32_t eq_band_ = 4u;
    uint32_t amx_group_ = 0u;
    bool dsp_bus_mode_ = false;
    uint32_t dsp_bus_idx_ = 0u;
    bool mast_clean_mode_ = false;
    /* Phase C: NLE Timeline, Automation Lanes & Offline Bounce UI state */
    uint32_t nle_tool_idx_       = 0u;
    bool     nle_ripple_         = false;
    bool     nle_snap_           = true;
    uint32_t nle_auto_mode_      = 1u;
    bool     nle_auto_lanes_     = true;
    bool     nle_rider_print_    = false;
    bool     nle_bounce_open_    = false;
    uint32_t nle_bounce_preset_  = 1u;
    uint32_t nle_bounce_bits_    = 1u;
    uint32_t nle_action_clicks_  = 0u;
    float    nle_px_per_sec_     = 44.0f;
    Rect     nle_tl_card_{};
    uint64_t drag_nle_clip_id_   = 0u;
    int64_t  drag_nle_orig_start_= 0;
    int64_t  drag_nle_orig_len_  = 0;
    int64_t  drag_nle_orig_fade_ = 0;
    std::array<float, 5> nle_auto_pts_{{ 0.72f, 0.72f, 0.86f, 0.58f, 0.72f }};
    int      drag_nle_auto_idx_  = -1;
    bool     export_timeline_bounce_wav(const std::string &dst_path);
    void     reload_nle_clip_pcm_if_needed();
    Rect eq_graph_rect_{};
    Rect mixer_stage_rect_{};
    Rect meter_bridge_rect_{};
    Rect mixer_header_rect_{};
    Rect master_split_rect_{};
    Rect bridge_split_rect_{};
    uint8_t afv_cam_ = 0u;
    dsp::ChannelDspSnapshot dsp_clip_{};
    uint64_t dsp_clip_gen_ = 0u;

    /* Highlight feedback for clickable routing jumps */
    StripType flash_type_ = StripType::Channel;
    uint32_t flash_index_ = 0u;
    int flash_ticks_ = 0;

    /* Interactive drag / hover / smooth animation state */
    float hover_x_ = -1.0f, hover_y_ = -1.0f;
    std::string hover_id_;
    CursorShape cursor_shape_ = CursorShape::Arrow;
    std::unordered_map<std::string, float> anim_hover_;
    std::unordered_map<std::string, float> anim_active_;
    float tab_pill_x_ = 0.0f;
    float tab_pill_w_ = 0.0f;
    float overlay_anim_ = 0.0f;
    enum class DragKind : uint8_t {
        None = 0, Fader = 1, Splitter = 2, Strip = 3, Pan = 4, MasterSplit = 5, BridgeSplit = 6, Scrollbar = 7,
        NleClipMove = 8, NleClipTrimL = 9, NleClipTrimR = 10, NleClipFadeIn = 11, NleClipFadeOut = 12, NleAutoNode = 13,
        EqNode = 14
    };
    DragKind drag_kind_ = DragKind::None;
    FaderZone drag_fader_{};
    PanZone drag_pan_{};
    uint8_t drag_scroll_pane_ = 0u;
    bool drag_split_vertical_ = true;
    StripType drag_strip_type_ = StripType::Channel;
    uint32_t drag_strip_idx_ = 0u;
    uint8_t drag_strip_src_pane_ = 0u;
    int8_t drag_hover_pane_ = -1;
    int32_t drag_insert_slot_ = -1;
    float drag_insert_x_ = 0.0f;
    float drag_start_x_ = 0.0f;
    float drag_start_y_ = 0.0f;
    bool drag_active_ = false;

    /* Text input, devices, callbacks, telemetry */
    std::string focus_, peer_text_, tandem_ip_text_;
    int node_mode_ = 0;
    uint32_t hud_disk_clicks_ = 0u;
    std::vector<io::DeviceInfo> devices_;
    std::vector<io::DeviceInfo> input_devices_;
    std::vector<io::DeviceInfo> output_devices_;
    size_t aud_in_scroll_ = 0u;
    size_t aud_out_scroll_ = 0u;
    void refresh_audio_endpoints();
    void apply_split_audio_endpoints();
    std::function<std::string(const char *)> pick_folder_;
    std::function<std::string(const char *, const char *, const char *, const char *)> open_file_picker_;
    std::function<std::string(const char *, const char *, const char *, const char *, const char *, const char *)> save_file_picker_;
    std::function<void(const std::string &)> open_explorer_;
    std::function<bool(std::string &)> open_studio_;
    std::function<void(View)> detach_handler_;

    /* Project File System State (.bdshow + Recent Projects) */
    void load_recent_projects();
    void save_recent_projects();
    void push_recent_project(const std::string &show_dir);
    void action_file_new();
    void action_file_open();
    void action_file_open_folder();
    void action_file_save(bool force_save_as);
    void action_file_collect_media();
    void action_file_import_audio();
    void action_file_import_flm();
    void action_file_export_bounce();

    std::string project_name_ = "Без назви";
    std::string project_path_;
    bool project_dirty_ = false;
    std::vector<std::string> recent_projects_;
    float topbar_nav_end_x_ = 620.0f;
    float topbar_right_start_x_ = 800.0f;
    std::unique_ptr<daw::nle::NleTimelineEngine> nle_timeline_;
    std::vector<daw::show::ShowCartwallPadState> cartwall_pads_;
    uint32_t studio_opens_ = 0u;
    uint32_t detach_clicks_ = 0u;
    std::string toast_;
    int toast_ticks_ = 0;
    int toast_max_ticks_ = 180;
    std::vector<UiRipple> ripples_;
    float pulse_phase_ = 0.0f;
    uint64_t view_epoch_ = 0u;
    uint32_t close_refusals_ = 0u;

    /* v4.5.0 Phase 1 Console UI state & SuiteAutoUpdater */
    bool     p1_flip_ = false;
    bool     p1_spill_ = false;
    uint8_t  p1_fmt_idx_ = 1u; /* BusFormat::Stereo */
    uint8_t  p1_fx_idx_ = 0u;  /* FxType 0..29 */
    bool     p1_gen_on_ = false;
    uint32_t p1_upd_clicks_ = 0u;
    lanvid::updater::SuiteAutoUpdater suite_upd_{"BroadcastDAW.exe", "5.4.1-local"};

    /* v4.6.0 Phase 2 Solo / CR / Studio / Talkback / AFV UI state */
    uint8_t  p2_solo_mode_ = 0u;
    uint32_t p2_solo_clears_ = 0u;
    bool     p2_cr_dim_ = false;
    bool     p2_cr_bin_ = false;
    bool     p2_stu_cut_ = true;
    bool     p2_tb_on_[4]{};
    bool     p2_tb_direct_ = false;
    bool     p2_afv_master_ = false;

    /* v4.7.0 Phase 3 Show / Template / Cue Player / ISO VSC / Snapshots / Actions UI state */
    uint8_t  p3_tmpl_idx_ = 0u;
    bool     p3_vsc_on_ = false;
    uint32_t p3_cue_triggers_ = 0u;
    uint32_t p3_snap_clicks_ = 0u;
    uint32_t p3_gpi_clicks_ = 0u;

    /* v4.8.0 Phase 4 Operating Modes & Cluster Redundancy UI state */
    uint8_t  p4_mode_idx_ = 0u; /* Primary / Failsafe / Remote / Prep */
    uint32_t p4_takeover_clicks_ = 0u;
    uint32_t p4_push_clicks_ = 0u;

    /* v5.0.0 Phase 5 Modular Index + Meter Bridge + Inspector & Surfaces UI state */
    bool     p5_index_open_ = false;
    bool     p5_bridge_open_ = true;
    bool     p5_inspector_open_ = false;
    bool     p5_bridge_pre_ = false;
    uint32_t p5_clip_clears_ = 0u;
    uint32_t p5_surf_clicks_ = 0u;

    /* v5.1.0 ChronoFX v1.1 Shell & Flagship ChronoQ-24 UI state */
    uint8_t  cfx_ab_slot_ = 0u;    /* A/B/C/D */
    bool     cfx_macro_view_ = false;
    uint8_t  cfx_quality_ = 0u;    /* Stage 0-smp / Natural / HQ */
    uint32_t cfx_fb_catch_clicks_ = 0u;
    bool     cfx_mask_radar_ = false;

    /* v5.2.0 ChronoFX Wave 1 (11-plugin Great 10 Catalog) UI state */
    uint8_t  cfx_catalog_idx_ = 0u; /* 0..49 */
    uint8_t  cfx_irc_mode_ = 3u;    /* IRC 1..5 */

    /* v6.0.0 Floating/Multi-Window ChronoFX Studio Plugin Windows */
    std::vector<std::unique_ptr<CfxStudioWindow>> cfx_windows_;
    /* v6.4.0 Unified Channel Matrix Pro */
    std::unique_ptr<class DawMatrixView> matrix_view_;
    std::unique_ptr<daw::matrix::DawPatchMatrix> patch_matrix_;

    /* v6.1.0 Phase A: CTRP1 (:50216) Server Transport Lock & .mid Setlist Sync */
    bool     ctrp_transport_lock_ = false;
    size_t   selected_audio_dev_idx_ = 0u;
    uint32_t audio_panel_clicks_ = 0u;
    bool     persist_audio_pref_ = false;
    uint32_t io_menu_track_ = 0u;
    uint16_t master_cl_pair_ch_ = 0u; /* 0..254 even: Канали 1–2 .. 255–256 */
    size_t   master_out_scroll_ = 0u; /* 0..120 for 128 CrossLink stereo pairs */
    float    master_out_anchor_x_ = -1.0f;
    uint32_t cached_cl_air_ch_ = 0u;
    uint32_t cl_probe_tick_div_ = 0u;
    uint32_t cl_auto_tracks_clicks_ = 0u;

    /* v6.4.0 Integrated Mobile IEM (ChronoIEM CMON2 < 5 ms) UI state */
    uint8_t  iem_selected_bus_ = 0u;
    bool     iem_turbo_mode_   = true;
    bool     iem_talk_all_     = false;
    uint16_t iem_talk_mask_    = 0u;
    uint32_t iem_chirp_clicks_ = 0u;
    uint32_t diag_export_clicks_ = 0u;
    uint32_t diag_bundle_clicks_ = 0u;

    /* ARCH-06 Cartwall-64, Scene Morphing & Tactile Control Surfaces (MCU / OSC / HID) UI state */
    bool     lang_en_            = false; /* UA default, EN toggle */
    bool     surf_mcu_on_        = true;
    bool     surf_osc_on_        = true;
    bool     surf_hid_on_        = true;
    uint32_t cart_triggers_      = 0u;
    uint32_t scene_morph_clicks_ = 0u;
    const char *tr(const char *ua, const char *en) const noexcept { return lang_en_ ? en : ua; }
    Rect     iem_qr_rect_{};
    chrono::iem::QrMatrix iem_qr_matrix_{};
    std::string iem_qr_uri_;

    /* 60 FPS meters + peak hold */
    float meters_[kMaxTracks] = {};
    float peaks_[kMaxTracks] = {};
    float bus_m_[kBusCount][2] = {};
    float bus_pk_[kBusCount][2] = {};
    float master_m_[2] = {};
};

} /* namespace daw::ui */
#endif
