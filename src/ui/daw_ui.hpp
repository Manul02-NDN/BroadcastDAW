/*
 * BroadcastDAW UI — platform-neutral core: control registry, layout, input and drawing through an abstract Canvas.
 * The macOS (Cocoa + CoreGraphics + CoreText) and Windows (Win32 + Direct2D + DirectWrite) shells only implement the
 * Canvas, a folder picker, and forward mouse / keyboard / 60 FPS timer / close events. Every control has an action
 * bound to the engine (or to the view: navigation, selection); test_daw_ui_all_controls_bound presses all of them in
 * every view through the same click path as a user and checks that each one changes the engine / view fingerprint.
 *
 * Broadcast HUD: ON AIR (with its timer; the lock that refuses destructive actions and the window close), Link Pill,
 * CUE ACTIVE + CLEAR CUE, LIVE / VIRTUAL SOUNDCHECK, RF64 black-box panel (pre-roll, MB/s, primary + mirror, overruns).
 * Views (DCA Spill navigation): Overview 256, channel banks 1-32 .. 225-256, DCA 1..16 spill, Stems 1..8,
 * Aux / IEM 1..16, Mix-Minus 1..8, Masters (PGM / Clean / Cue).
 */
#ifndef DAW_UI_HPP
#define DAW_UI_HPP

#include "engine/daw_engine.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace daw::ui {

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};
struct Color { float r, g, b, a; };
enum class Font : uint8_t { Small = 0, Normal = 1, Bold = 2, Big = 3, Mono = 4 };
enum class Align : uint8_t { Left = 0, Center = 1, Right = 2 };

class Canvas {
public:
    virtual ~Canvas() = default;
    virtual void fill(const Rect &r, Color c) = 0;
    virtual void stroke(const Rect &r, Color c, float width = 1.0f) = 0;
    virtual void line(float x0, float y0, float x1, float y1, Color c, float width = 1.0f) = 0;
    virtual void text(const Rect &r, const std::string &s, Font f, Color c, Align a = Align::Left) = 0;
};

enum class Kind : uint8_t { Button, Toggle, Segment, Field };

struct Control {
    std::string id;
    std::string label;
    Kind kind = Kind::Button;
    Rect rect;
    std::function<void()> action;
    std::function<bool()> active;
};

enum class View : uint8_t { Overview = 0, Bank = 1, Dca = 2, Stems = 3, Aux = 4, MixMinus = 5, Masters = 6, Dsp = 7, Automix = 8, Mastering = 9 };

constexpr uint32_t kBankSize = 32u;
constexpr uint32_t kBanks = kMaxTracks / kBankSize;

class DawUi {
public:
    explicit DawUi(Engine &e);

    void layout(float w, float h);
    void draw(Canvas &c);
    void tick(); /* 60 FPS: status snapshot + meters (+ the routing flush) */

    bool click(float x, float y);
    void key_text(const std::string &utf8);
    void key_backspace();
    void key_enter();
    void key_escape();
    /* the shell asks before closing the window: refused while ON AIR (a toast says why) */
    bool request_close();

    /* the shell's native folder chooser (NSOpenPanel / IFileOpenDialog); returns "" when cancelled */
    void set_folder_picker(std::function<std::string(const char *title)> f) { pick_folder_ = std::move(f); }
    /* opens CrossLink Studio (default: the engine's launcher); tests install a counter */
    void set_studio_opener(std::function<bool(std::string &)> f) { open_studio_ = std::move(f); }
    /* the session the power / clock / rate controls start */
    SessionConfig &session() { return session_; }

    const std::vector<Control> &controls() const { return controls_; }
    bool press(const std::string &id);
    /* everything a control can change; with_epochs = false drops the change counters (the bound-control test) */
    std::string fingerprint(bool with_epochs = true) const;
    const std::string &toast() const { return toast_; }
    View view() const { return view_; }
    uint32_t bank() const { return bank_; }
    uint32_t dca_view() const { return dca_sel_; }
    uint32_t selected() const { return sel_; }
    uint32_t aux_selected() const { return aux_sel_; }
    uint32_t eq_band_selected() const { return eq_band_; }
    bool dsp_bus_mode() const { return dsp_bus_mode_; }
    uint32_t dsp_bus_index() const { return dsp_bus_idx_; }
    bool mastering_clean_mode() const { return mast_clean_mode_; }
    std::string pill_text() const;      /* the Link Pill's text as drawn */
    uint32_t pill_state() const { return st_.link.engine_state; }
    std::vector<uint32_t> visible_tracks() const; /* the channel strips of the current view */

private:
    void build();
    void add(const std::string &id, const std::string &label, Kind k, Rect r, std::function<void()> act, std::function<bool()> active = nullptr);
    void say(const std::string &s);
    void restart(); /* applies session_ (power cycle when running) */
    void set_view(View v, uint32_t arg = 0u);
    void build_strip(uint32_t t, float x, float cw);
    void build_bus_strip(uint32_t b, float x, float cw);
    void build_dsp_inspector(float mx0, float mw);
    void build_automix_matrix(float mx0, float mw);
    void build_mastering_view(float mx0, float mw);
    void draw_hud(Canvas &c);
    void draw_overview(Canvas &c);
    void draw_strips(Canvas &c);
    void draw_buses(Canvas &c);
    void draw_dsp_inspector(Canvas &c);
    void draw_automix_matrix(Canvas &c);
    void draw_mastering_view(Canvas &c);
    void draw_side(Canvas &c);
    void draw_control(Canvas &c, const Control &k);
    std::vector<uint32_t> view_buses() const;
    uint32_t current_glue_bus() const;

    Engine &e_;
    SessionConfig session_;
    EngineStatus st_{};
    RoutingPlan plan_{};     /* routing snapshot for drawing (refreshed per tick and per draw) */
    std::vector<Control> controls_;
    float w_ = 1600, h_ = 940;
    View view_ = View::Bank;
    uint32_t bank_ = 0u;     /* 8 banks of 32 channels */
    uint32_t dca_sel_ = 0u;  /* DCA spilled in View::Dca */
    uint32_t sel_ = 0u;      /* selected channel (detail panel & DSP Inspector) */
    uint32_t aux_sel_ = 0u;  /* the Aux / IEM send shown on the channel strips */
    uint32_t eq_band_ = 0u;  /* selected band (0..7) in Channel DSP Inspector */
    bool dsp_bus_mode_ = false; /* false = Channel DSP, true = Stereo Bus Glue */
    uint32_t dsp_bus_idx_ = 0u; /* 0 = PGM, 1 = Clean, 2..9 = Stems 1..8 */
    bool mast_clean_mode_ = false; /* false = PGM Master, true = Clean Feed (M&E) */
    Rect eq_graph_rect_{};
    dsp::ChannelDspSnapshot dsp_clip_{};
    uint64_t dsp_clip_gen_ = 0u;
    std::string focus_, peer_text_;
    int node_mode_ = 0;      /* 0 tx, 1 rx, 2 duplex */
    std::vector<io::DeviceInfo> devices_;
    size_t device_idx_ = 0u;
    std::function<std::string(const char *)> pick_folder_;
    std::function<bool(std::string &)> open_studio_;
    uint32_t studio_opens_ = 0u;
    std::string toast_;
    int toast_ticks_ = 0;
    uint64_t view_epoch_ = 0u;
    uint32_t close_refusals_ = 0u;
    float meters_[kMaxTracks] = {};
    float bus_m_[kBusCount][2] = {};
    float master_m_[2] = {};
};

} /* namespace daw::ui */
#endif
