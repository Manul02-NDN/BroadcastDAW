/*
 * BroadcastDAW — macOS shell: Cocoa window + NSView, drawing with CoreGraphics and CoreText (ui::Canvas), 60 FPS redraw
 * from an NSTimer on the main run loop (common modes), NSOpenPanel as the folder chooser. Own code on Apple system
 * frameworks only.
 *
 *   BroadcastDAW                                   the application
 *   BroadcastDAW --snapshot FILE.png [SECONDS] [--clips DIR] [--shm-name NAME] [--patch N] [--light] [--tab NAME]
 */
#import <Cocoa/Cocoa.h>
#import <CoreText/CoreText.h>

#include "ui/daw_ui.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <unistd.h>
#include <vector>

using namespace daw;
using namespace daw::ui;

namespace {
using URect = daw::ui::Rect; /* MacTypes.h also declares a QuickDraw Rect */

class CgCanvas final : public Canvas {
public:
    CGContextRef cg = nullptr;
    float scale_ = 1.0f;

    CgCanvas() {
        fonts_[0] = CTFontCreateWithName(CFSTR("SF Pro Text"), 10.0, nullptr);
        fonts_[1] = CTFontCreateWithName(CFSTR("SF Pro Text"), 12.0, nullptr);
        fonts_[2] = CTFontCreateWithName(CFSTR("SF Pro Text Semibold"), 12.5, nullptr);
        fonts_[3] = CTFontCreateWithName(CFSTR("SF Mono"), 18.0, nullptr);
        fonts_[4] = CTFontCreateWithName(CFSTR("SF Mono"), 10.5, nullptr);
    }
    ~CgCanvas() override {
        for (auto f : fonts_) if (f != nullptr) CFRelease(f);
    }
    void set_scale(float s) override {
        if (cg == nullptr) return;
        scale_ = s > 0.1f ? s : 1.0f;
        CGContextScaleCTM(cg, scale_, scale_);
    }
    void push_clip(const URect &r) override {
        CGContextSaveGState(cg);
        CGContextClipToRect(cg, CGRectMake(r.x, r.y, r.w, r.h));
    }
    void pop_clip() override {
        CGContextRestoreGState(cg);
    }
    void fill(const URect &r, Color c) override {
        if (r.w <= 0.0f || r.h <= 0.0f || c.a <= 0.0f) return;
        CGContextSetRGBFillColor(cg, c.r, c.g, c.b, c.a);
        CGContextFillRect(cg, CGRectMake(r.x, r.y, r.w, r.h));
    }
    void stroke(const URect &r, Color c, float w) override {
        if (r.w <= 1.0f || r.h <= 1.0f || c.a <= 0.0f) return;
        CGContextSetRGBStrokeColor(cg, c.r, c.g, c.b, c.a);
        CGContextStrokeRectWithWidth(cg, CGRectMake(r.x + 0.5, r.y + 0.5, r.w - 1.0, r.h - 1.0), w);
    }
    void fill_rounded(const URect &r, float radius, Color c) override {
        if (r.w <= 0.0f || r.h <= 0.0f || c.a <= 0.0f) return;
        const float rad = std::clamp(radius, 0.0f, std::min(r.w, r.h) * 0.5f);
        if (rad < 0.5f) { fill(r, c); return; }
        CGPathRef path = CGPathCreateWithRoundedRect(CGRectMake(r.x, r.y, r.w, r.h), rad, rad, nullptr);
        CGContextSetRGBFillColor(cg, c.r, c.g, c.b, c.a);
        CGContextAddPath(cg, path);
        CGContextFillPath(cg);
        CGPathRelease(path);
    }
    void stroke_rounded(const URect &r, float radius, Color c, float w) override {
        if (r.w <= 1.0f || r.h <= 1.0f || c.a <= 0.0f) return;
        const CGRect cr = CGRectMake(r.x + 0.5, r.y + 0.5, r.w - 1.0, r.h - 1.0);
        const float rad = std::clamp(radius, 0.0f, static_cast<float>(std::min(cr.size.width, cr.size.height)) * 0.5f);
        if (rad < 0.5f) { stroke(r, c, w); return; }
        CGPathRef path = CGPathCreateWithRoundedRect(cr, rad, rad, nullptr);
        CGContextSetRGBStrokeColor(cg, c.r, c.g, c.b, c.a);
        CGContextSetLineWidth(cg, w);
        CGContextAddPath(cg, path);
        CGContextStrokePath(cg);
        CGPathRelease(path);
    }
    void line(float x0, float y0, float x1, float y1, Color c, float w) override {
        if (c.a <= 0.0f) return;
        CGContextSetRGBStrokeColor(cg, c.r, c.g, c.b, c.a);
        CGContextSetLineWidth(cg, w);
        CGContextSetLineCap(cg, kCGLineCapRound);
        CGContextBeginPath(cg);
        CGContextMoveToPoint(cg, x0, y0);
        CGContextAddLineToPoint(cg, x1, y1);
        CGContextStrokePath(cg);
    }
    void text(const URect &r, const std::string &s, Font f, Color c, Align a) override {
        if (s.empty() || r.w <= 2.0f || c.a <= 0.0f) return;
        CFStringRef str = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8 *>(s.data()), static_cast<CFIndex>(s.size()), kCFStringEncodingUTF8, false);
        if (str == nullptr) return;
        CGColorRef col = CGColorCreateSRGB(c.r, c.g, c.b, c.a);
        const void *keys[] = { kCTFontAttributeName, kCTForegroundColorAttributeName };
        const void *vals[] = { fonts_[static_cast<int>(f)], col };
        CFDictionaryRef attrs = CFDictionaryCreate(nullptr, keys, vals, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        CFAttributedStringRef as = CFAttributedStringCreate(nullptr, str, attrs);
        CTLineRef line = CTLineCreateWithAttributedString(as);
        CGFloat asc = 0, desc = 0, lead = 0;
        double w = CTLineGetTypographicBounds(line, &asc, &desc, &lead);
        CTLineRef draw = line;
        CTLineRef trunc = nullptr;
        if (w > r.w - 4.0 && r.w > 8.0) {
            CFAttributedStringRef ell = CFAttributedStringCreate(nullptr, CFSTR("…"), attrs);
            CTLineRef el = CTLineCreateWithAttributedString(ell);
            trunc = CTLineCreateTruncatedLine(line, r.w - 4.0, kCTLineTruncationEnd, el);
            CFRelease(el);
            CFRelease(ell);
            if (trunc != nullptr) { draw = trunc; w = CTLineGetTypographicBounds(trunc, nullptr, nullptr, nullptr); }
        }
        CGFloat x = r.x + 2.0;
        if (a == Align::Center) x = r.x + (r.w - w) * 0.5;
        if (a == Align::Right) x = r.x + r.w - w - 2.0;
        const CGFloat baseline = r.y + (r.h + asc - desc) * 0.5;
        CGContextSaveGState(cg);
        CGContextSetTextMatrix(cg, CGAffineTransformMakeScale(1.0, -1.0)); /* flipped view */
        CGContextSetTextPosition(cg, x, baseline);
        CTLineDraw(draw, cg);
        CGContextRestoreGState(cg);
        if (trunc != nullptr) CFRelease(trunc);
        CFRelease(line);
        CFRelease(as);
        CFRelease(attrs);
        CGColorRelease(col);
        CFRelease(str);
    }
    void text_angled(float x, float y, float angle_deg, const std::string &s, Font f, Color c) override {
        if (s.empty() || cg == nullptr || c.a <= 0.0f) return;
        CFStringRef str = CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8 *>(s.data()), static_cast<CFIndex>(s.size()), kCFStringEncodingUTF8, false);
        if (str == nullptr) return;
        CGColorRef col = CGColorCreateSRGB(c.r, c.g, c.b, c.a);
        const void *keys[] = { kCTFontAttributeName, kCTForegroundColorAttributeName };
        const void *vals[] = { fonts_[static_cast<int>(f)], col };
        CFDictionaryRef attrs = CFDictionaryCreate(nullptr, keys, vals, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        CFAttributedStringRef as = CFAttributedStringCreate(nullptr, str, attrs);
        CTLineRef line = CTLineCreateWithAttributedString(as);
        CGContextSaveGState(cg);
        CGContextTranslateCTM(cg, static_cast<CGFloat>(x), static_cast<CGFloat>(y));
        CGContextRotateCTM(cg, static_cast<CGFloat>(angle_deg) * static_cast<CGFloat>(3.14159265358979323846 / 180.0));
        CGContextSetTextMatrix(cg, CGAffineTransformMakeScale(1.0, -1.0));
        CGContextSetTextPosition(cg, 0.0, 0.0);
        CTLineDraw(line, cg);
        CGContextRestoreGState(cg);
        CFRelease(line);
        CFRelease(as);
        CFRelease(attrs);
        CGColorRelease(col);
        CFRelease(str);
    }

private:
    CTFontRef fonts_[5] = {};
};

std::string choose_folder(const char *title) {
    NSOpenPanel *p = [NSOpenPanel openPanel];
    p.canChooseDirectories = YES;
    p.canChooseFiles = NO;
    p.canCreateDirectories = YES;
    p.allowsMultipleSelection = NO;
    p.message = [NSString stringWithUTF8String:title];
    if ([p runModal] != NSModalResponseOK || p.URLs.count == 0) return std::string();
    return std::string(p.URLs[0].path.UTF8String);
}

} /* namespace */

@interface DawView : NSView
- (BOOL)mayClose;
- (void)shutdown;
@end

@implementation DawView {
    std::unique_ptr<Engine> _engine;
    std::unique_ptr<DawUi> _ui;
    std::unique_ptr<CgCanvas> _canvas;
    NSTimer *_timer;
    NSTrackingArea *_tracking;
    bool _lastDark;
}

- (instancetype)initWithFrame:(NSRect)r {
    if ((self = [super initWithFrame:r])) {
        _engine = std::make_unique<Engine>();
        _ui = std::make_unique<DawUi>(*_engine);
        _ui->set_folder_picker([](const char *t) { return choose_folder(t); });
        _canvas = std::make_unique<CgCanvas>();
        _lastDark = _ui->dark_theme();
        _ui->layout(static_cast<float>(r.size.width), static_cast<float>(r.size.height));
        __weak DawView *weakSelf = self;
        _timer = [NSTimer timerWithTimeInterval:1.0 / 60.0 repeats:YES block:^(NSTimer *) {
            DawView *s = weakSelf;
            if (s == nil) return;
            [s tick];
        }];
        [[NSRunLoop mainRunLoop] addTimer:_timer forMode:NSRunLoopCommonModes];
    }
    return self;
}
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_tracking != nil) [self removeTrackingArea:_tracking];
    _tracking = [[NSTrackingArea alloc] initWithRect:self.bounds
                                             options:NSTrackingMouseMoved | NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect
                                               owner:self
                                            userInfo:nil];
    [self addTrackingArea:_tracking];
}
- (void)syncAppearance {
    const bool dark = _ui->dark_theme();
    if (dark != _lastDark) {
        _lastDark = dark;
        self.window.appearance = [NSAppearance appearanceNamed:(dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua)];
    }
}
- (void)tick {
    _ui->tick();
    [self syncAppearance];
    [self setNeedsDisplay:YES];
}
- (BOOL)mayClose {
    const BOOL ok = _ui->request_close() ? YES : NO;
    [self setNeedsDisplay:YES];
    return ok;
}
- (void)shutdown {
    [_timer invalidate];
    _engine->stop();
    _engine->stop_node();
}
- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)isOpaque { return YES; }
- (void)setFrameSize:(NSSize)s {
    [super setFrameSize:s];
    _ui->layout(static_cast<float>(s.width), static_cast<float>(s.height));
}
- (void)drawRect:(NSRect)dirty {
    (void)dirty;
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    CGContextSaveGState(ctx);
    _canvas->cg = ctx;
    _ui->draw(*_canvas);
    CGContextRestoreGState(ctx);
}
- (void)mouseDown:(NSEvent *)ev {
    const NSPoint p = [self convertPoint:ev.locationInWindow fromView:nil];
    _ui->pointer_down(static_cast<float>(p.x), static_cast<float>(p.y), static_cast<int>(ev.clickCount));
    [self.window makeFirstResponder:self];
    [self syncAppearance];
    [self setNeedsDisplay:YES];
}
- (void)mouseDragged:(NSEvent *)ev {
    const NSPoint p = [self convertPoint:ev.locationInWindow fromView:nil];
    _ui->pointer_move(static_cast<float>(p.x), static_cast<float>(p.y), true);
    [self setNeedsDisplay:YES];
}
- (void)mouseMoved:(NSEvent *)ev {
    const NSPoint p = [self convertPoint:ev.locationInWindow fromView:nil];
    _ui->pointer_move(static_cast<float>(p.x), static_cast<float>(p.y), false);
    [self setNeedsDisplay:YES];
}
- (void)mouseUp:(NSEvent *)ev {
    const NSPoint p = [self convertPoint:ev.locationInWindow fromView:nil];
    _ui->pointer_up(static_cast<float>(p.x), static_cast<float>(p.y));
    [self setNeedsDisplay:YES];
}
- (void)scrollWheel:(NSEvent *)ev {
    const NSPoint p = [self convertPoint:ev.locationInWindow fromView:nil];
    const float mult = ev.hasPreciseScrollingDeltas ? 1.0f : 18.0f;
    _ui->scroll(static_cast<float>(p.x), static_cast<float>(p.y),
                static_cast<float>(ev.scrollingDeltaX) * mult, static_cast<float>(ev.scrollingDeltaY) * mult);
    [self setNeedsDisplay:YES];
}
- (void)keyDown:(NSEvent *)ev {
    const unsigned short code = ev.keyCode;
    const bool cmd = (ev.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl)) != 0;
    if (cmd && ev.charactersIgnoringModifiers.length > 0) {
        const char ch = static_cast<char>([ev.charactersIgnoringModifiers characterAtIndex:0]);
        if (_ui->key_shortcut(ch, true)) { [self setNeedsDisplay:YES]; return; }
    }
    if (code == 51) _ui->key_backspace();
    else if (code == 36 || code == 76) _ui->key_enter();
    else if (code == 53) _ui->key_escape();
    else if (!cmd && ev.characters.length > 0) _ui->key_text(ev.characters.UTF8String);
    [self setNeedsDisplay:YES];
}
@end

@interface DawAppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property(strong) NSWindow *window;
@property(strong) DawView *view;
@end

@implementation DawAppDelegate
- (void)applicationDidFinishLaunching:(NSNotification *)n {
    (void)n;
    const NSRect frame = NSMakeRect(0, 0, 1600, 940);
    self.window = [[NSWindow alloc] initWithContentRect:frame
                                              styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable |
                                                        NSWindowStyleMaskResizable
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    self.window.title = @"BroadcastDAW v4.3 — LanVid Studio";
    self.window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    self.window.contentMinSize = NSMakeSize(900, 620);
    self.window.delegate = self;
    self.view = [[DawView alloc] initWithFrame:frame];
    self.window.contentView = self.view;
    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}
/* ON AIR: the window close and Quit are refused until ON AIR is released */
- (BOOL)windowShouldClose:(NSWindow *)w { (void)w; return [self.view mayClose]; }
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)a {
    (void)a;
    return [self.view mayClose] ? NSTerminateNow : NSTerminateCancel;
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)a { (void)a; return YES; }
- (void)applicationWillTerminate:(NSNotification *)n { (void)n; [self.view shutdown]; }
@end

static int snapshot(const char *path, double seconds, int argc, const char **argv) {
    auto ep = std::make_unique<Engine>();
    Engine &e = *ep;
    DawUi ui(e);
    std::string clips, tab;
    uint32_t patch = 0u;
    bool light = false;
    for (int i = 0; i < argc; ++i) {
        if (std::strcmp(argv[i], "--light") == 0) light = true;
        if (i + 1 < argc) {
            if (std::strcmp(argv[i], "--clips") == 0) clips = argv[i + 1];
            if (std::strcmp(argv[i], "--shm-name") == 0) ui.session().cl_slot = argv[i + 1];
            if (std::strcmp(argv[i], "--patch") == 0) patch = static_cast<uint32_t>(std::atoi(argv[i + 1]));
            if (std::strcmp(argv[i], "--tab") == 0) tab = argv[i + 1];
        }
    }
    std::string err;
    if (seconds > 0.0) {
        if (!e.start(ui.session(), err)) std::fprintf(stderr, "engine: %s\n", err.c_str());
        if (!clips.empty()) {
            e.load_clips(clips, err);
            e.patch_cl_outputs(patch != 0u ? patch : 256u);
            e.track(1).p.eq_on = true;
            e.track(2).p.comp_on = true;
            e.track(3).p.fader_db = -6.0f;
            e.play();
        }
    }
    ui.layout(1600, 940);
    if (light) ui.press("theme.toggle");
    if (tab == "dsp") ui.press("nav.dsp");
    else if (tab == "automix") ui.press("nav.automix");
    else if (tab == "master") ui.press("nav.master");
    else if (tab == "system") ui.press("nav.system");
    const int frames = static_cast<int>(seconds * 60.0);
    for (int i = 0; i < frames; ++i) { ui.tick(); usleep(16667); }
    ui.tick();
    const size_t W = 3200, H = 1880;
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef cg = CGBitmapContextCreate(nullptr, W, H, 8, 0, cs, static_cast<uint32_t>(kCGImageAlphaPremultipliedLast));
    CGContextTranslateCTM(cg, 0, H);
    CGContextScaleCTM(cg, 2.0, -2.0);
    CgCanvas canvas;
    canvas.cg = cg;
    ui.draw(canvas);
    CGImageRef img = CGBitmapContextCreateImage(cg);
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithCGImage:img];
    NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    const BOOL ok = [png writeToFile:[NSString stringWithUTF8String:path] atomically:YES];
    CGImageRelease(img);
    CGContextRelease(cg);
    CGColorSpaceRelease(cs);
    std::printf("SNAPSHOT %s pill=\"%s\" written=%d\n", path, ui.pill_text().c_str(), ok ? 1 : 0);
    e.stop();
    return ok ? 0 : 1;
}

int main(int argc, const char **argv) {
    for (int i = 1; i + 1 < argc; ++i)
        if (std::strcmp(argv[i], "--snapshot") == 0) {
            @autoreleasepool {
                const double secs = (i + 2 < argc && argv[i + 2][0] != '-') ? std::atof(argv[i + 2]) : 0.0;
                return snapshot(argv[i + 1], secs, argc, argv);
            }
        }
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        app.activationPolicy = NSApplicationActivationPolicyRegular;
        NSMenu *bar = [NSMenu new];
        NSMenuItem *appItem = [NSMenuItem new];
        [bar addItem:appItem];
        NSMenu *appMenu = [NSMenu new];
        [appMenu addItemWithTitle:@"Quit BroadcastDAW" action:@selector(terminate:) keyEquivalent:@"q"];
        appItem.submenu = appMenu;
        app.mainMenu = bar;
        DawAppDelegate *d = [DawAppDelegate new];
        app.delegate = d;
        [app run];
    }
    return 0;
}
