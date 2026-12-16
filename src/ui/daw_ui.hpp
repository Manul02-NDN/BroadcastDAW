/*
 * BroadcastDAW UI — platform-neutral core: control registry, layout, input and drawing through an abstract Canvas.
 * The macOS (Cocoa + CoreGraphics + CoreText) and Windows (Win32 + Direct2D + DirectWrite) shells only implement the
 * Canvas, a folder picker, and forward mouse / keyboard / 60 FPS timer events. Every control has an action bound to
 * the engine (or to the view: bank paging, track selection); test_daw_ui_all_controls_bound presses all of them
 * through the same click path as a user and checks that each one changes the engine / view fingerprint.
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

class DawUi {
public:
    explicit DawUi(Engine &e);

    void layout(float w, float h);
    void draw(Canvas &c);
    void tick(); /* 60 FPS: status snapshot + meters */

    bool click(float x, float y);
    void key_text(const std::string &utf8);
    void key_backspace();
    void key_enter();
    void key_escape();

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
    uint32_t bank() const { return bank_; }
    uint32_t selected() const { return sel_; }
    std::string pill_text() const;      /* the Link Pill's text as drawn */
    uint32_t pill_state() const { return st_.link.engine_state; }

private:
    void build();
    void add(const std::string &id, const std::string &label, Kind k, Rect r, std::function<void()> act, std::function<bool()> active = nullptr);
    void say(const std::string &s);
    void restart(); /* applies session_ (power cycle when running) */
    void draw_transport(Canvas &c);
    void draw_strips(Canvas &c);
    void draw_side(Canvas &c);
    void draw_control(Canvas &c, const Control &k);

    Engine &e_;
    SessionConfig session_;
    EngineStatus st_{};
    std::vector<Control> controls_;
    float w_ = 1440, h_ = 900;
    uint32_t bank_ = 0u;   /* 16 banks of 16 tracks */
    uint32_t sel_ = 0u;    /* selected track for the detail panel */
    std::string focus_, peer_text_;
    int node_mode_ = 0;    /* 0 tx, 1 rx, 2 duplex */
    std::vector<io::DeviceInfo> devices_;
    size_t device_idx_ = 0u;
    std::function<std::string(const char *)> pick_folder_;
    std::function<bool(std::string &)> open_studio_;
    uint32_t studio_opens_ = 0u;
    std::string toast_;
    int toast_ticks_ = 0;
    uint64_t view_epoch_ = 0u;
    float meters_[kMaxTracks] = {};
    float master_m_[2] = {};
};

} /* namespace daw::ui */
#endif
