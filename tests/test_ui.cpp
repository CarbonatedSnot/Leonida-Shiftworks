// The screens, with nobody looking at them. A recorder takes the place of the overlay so the layout
// can be measured, and the menu is driven through the same keys the plugin hands it from the pad and
// the keyboard, so every row's editing, the binding capture, the layouts and the self-check panel are
// checked here rather than in a car.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../src/lsw_ui.h"

namespace {

using namespace lsw;

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "[ok]  " : "[FAIL]", what);
    if (!ok) ++g_failures;
}

// --- the overlay that is not an overlay -----------------------------------------------------------

struct Rec {
    int rects = 0;
    int lines = 0;
    int texts = 0;
    float lo = 1e9f, hi = -1e9f;  // how far down the frame anything was drawn
    float xlo = 1e9f, xhi = -1e9f;
    char words[8192];
    int len = 0;
    // The boxes themselves, kept as well as counted, so a shape can be tested and not only its extent:
    // a rounded plate and a smaller square plate have different silhouettes and the same words on them.
    ui::Rect box[768];
    uint32_t tint[768];
    int spriteOf[768];  // which picture, if any, was stretched over this box
    int nbox = 0;
    // --- only for the offline preview (LSW_PREVIEW), not for any assertion ---
    struct Word {
        float x, y, size;
        int align;
        uint32_t tint;
        char s[64];
    };
    Word drawn[256];
    int nword = 0;
    // --- the baked chrome ---
    // Whether a shape asked for a picture and got one. A layer with no createTexture answers -1 and the ui
    // builds the same shape out of rectangles, so the two passes have to be checked against each other.
    bool wantChrome = false;
    int looks = 0;    // lookups made, whether or not they hit
    int images = 0;   // pictures actually drawn
    int bad = 0;      // a picture asked for with no texture, or with a box nothing can be stretched over
    struct Sprite {
        char file[40];
        ui::Rect box;
        float op;
    };
    Sprite sprites[96];
    int nsprite = 0;
    char file[64][40];  // the names a texture id was handed out for, in the order they were asked
    int nfile = 0;
};
Rec g_rec;

void r_rect(void*, const ui::Rect& r, uint32_t argb) {
    ++g_rec.rects;
    if (g_rec.nbox < static_cast<int>(sizeof(g_rec.box) / sizeof(g_rec.box[0]))) {
        g_rec.box[g_rec.nbox] = r;
        g_rec.tint[g_rec.nbox] = argb;
        g_rec.spriteOf[g_rec.nbox] = -1;
        ++g_rec.nbox;
    }
    if (r.y < g_rec.lo) g_rec.lo = r.y;
    if (r.y + r.h > g_rec.hi) g_rec.hi = r.y + r.h;
    if (r.x < g_rec.xlo) g_rec.xlo = r.x;
    if (r.x + r.w > g_rec.xhi) g_rec.xhi = r.x + r.w;
}
void r_line(void*, float x1, float y1, float x2, float y2, float, uint32_t) {
    ++g_rec.lines;
    const float lo = y1 < y2 ? y1 : y2, hi = y1 > y2 ? y1 : y2;
    const float xl = x1 < x2 ? x1 : x2, xh = x1 > x2 ? x1 : x2;
    if (lo < g_rec.lo) g_rec.lo = lo;
    if (hi > g_rec.hi) g_rec.hi = hi;
    if (xl < g_rec.xlo) g_rec.xlo = xl;
    if (xh > g_rec.xhi) g_rec.xhi = xh;
}
void r_text(void*, float x, float y, float size, ui::Align a, const char* s, uint32_t argb) {
    ++g_rec.texts;
    const int n = static_cast<int>(std::strlen(s));
    if (g_rec.len + n + 3 < static_cast<int>(sizeof(g_rec.words))) {
        g_rec.words[g_rec.len++] = '|';
        std::memcpy(g_rec.words + g_rec.len, s, n);
        g_rec.len += n;
        g_rec.words[g_rec.len++] = '|';
        g_rec.words[g_rec.len] = 0;
    }
    (void)x;
    (void)y;
    (void)size;
    if (g_rec.nword < static_cast<int>(sizeof(g_rec.drawn) / sizeof(g_rec.drawn[0]))) {
        Rec::Word& w = g_rec.drawn[g_rec.nword++];
        w.x = x;
        w.y = y;
        w.size = size;
        w.align = static_cast<int>(a);
        w.tint = argb;
        std::snprintf(w.s, sizeof(w.s), "%s", s);
    }
}

// Lay the last recorded frame out as a page, so the gauge can be looked at rather than only measured. The
// overlay's units are shares of the frame and a browser's are pixels, so the stage is one frame at
// 1919x1079 - the size the layout was measured against.
void previewHtml(const char* path) {
    std::FILE* f = std::fopen(path, "wb");
    if (!f) return;
    std::fprintf(f,
                 "<html><head><meta charset='utf-8'><style>"
                 "body{margin:0;background:#111;font-family:Segoe UI,Arial,sans-serif}"
                 "#s{position:relative;width:1919px;height:1079px;overflow:hidden;"
                 "background:linear-gradient(160deg,#2b3a4a 0%%,#5a6f80 45%%,#171d24 100%%)}"
                 "#m{position:absolute;left:%.2fpx;top:%.2fpx;width:%.2fpx;height:%.2fpx;"
                 "border:2px solid #2ce0c8;box-sizing:border-box;background:#0d1a20}"
                 ".b{position:absolute}.t{position:absolute;white-space:nowrap;line-height:1}"
                 "</style></head><body><div id='s'><div id='m'></div>",
                 ui::kRadarLeft * 1919.0f, ui::kRadarTop * 1079.0f,
                 (ui::kRadarRight - ui::kRadarLeft) * 1919.0f, ui::kRadarH * 1079.0f);
    for (int i = 0; i < g_rec.nbox; ++i) {
        const ui::Rect& r = g_rec.box[i];
        if (r.w >= 0.999f && r.h >= 0.999f) continue;  // the overlay's own backdrop, not the gauge
        if (g_rec.spriteOf[i] >= 0 && g_rec.spriteOf[i] < g_rec.nsprite) {
            // The picture itself, at the size the frame asked for it: what the browser scales is what the
            // overlay scales, so a curve that reads here is a curve the layer can only have drawn the same
            // way. The files sit in the repo, beside the build folder this page is written into.
            const Rec::Sprite& s = g_rec.sprites[g_rec.spriteOf[i]];
            std::fprintf(f,
                         "<img src='../assets/chrome/%s' style='position:absolute;left:%.2fpx;top:%.2fpx;"
                         "width:%.2fpx;height:%.2fpx;opacity:%.3f'>",
                         s.file, r.x * 1919.0f, r.y * 1079.0f, r.w * 1919.0f, r.h * 1079.0f, s.op);
            continue;
        }
        const uint32_t c = g_rec.tint[i];
        std::fprintf(f,
                     "<div class='b' style='left:%.2fpx;top:%.2fpx;width:%.2fpx;height:%.2fpx;"
                     "background:rgba(%d,%d,%d,%.3f)'></div>",
                     r.x * 1919.0f, r.y * 1079.0f, r.w * 1919.0f, r.h * 1079.0f,
                     static_cast<int>((c >> 16) & 0xFF), static_cast<int>((c >> 8) & 0xFF),
                     static_cast<int>(c & 0xFF), static_cast<int>((c >> 24) & 0xFF) / 255.0);
    }
    for (int i = 0; i < g_rec.nword; ++i) {
        const Rec::Word& w = g_rec.drawn[i];
        const uint32_t c = w.tint;
        std::fprintf(f,
                     "<div class='t' style='top:%.2fpx;left:%.2fpx;font-size:%.2fpx;"
                     "color:rgba(%d,%d,%d,%.3f);transform:%s'>%s</div>",
                     w.y * 1079.0f, w.x * 1919.0f, w.size * 1079.0f,
                     (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF,
                     static_cast<int>((c >> 24) & 0xFF) / 255.0,
                     w.align == 1 ? "translateX(-50%)" : (w.align == 2 ? "translateX(-100%)" : "none"),
                     w.s);
    }
    std::fprintf(f, "</div></body></html>");
    std::fclose(f);
}
float r_width(void*, const char* s, float size) {
    return static_cast<float>(std::strlen(s)) * size * 0.5f;
}
// The two the baked chrome asks through. A lookup answers with the texture a file was loaded into; this rig
// hands back the shape's own index, because nothing here decodes a PNG - what is under test is which shapes
// ask, how big a box they ask for, and whether the frame still comes out the same when nothing answers.
int r_chrome(void*, const char* kind, uint32_t argb) {
    ++g_rec.looks;
    if (!g_rec.wantChrome) return -1;
    bool inPalette = false;
    for (int i = 0; i < 8; ++i)
        if ((ui::kPalette[i] & 0x00FFFFFFu) == (argb & 0x00FFFFFFu)) inPalette = true;
    // The three colours tools/make-chrome.py bakes beside the palette, because a settings file written before
    // the palette existed can still hold them, and the one grey the shifter is machined in, which no colour row
    // can be set to and every gate needs. The rig knows the shipped file set, not just the row.
    static const uint32_t kShipped[] = {0x000C0F13u, 0x002CE0C8u, 0x00FF6E9Cu,
                                        ui::kGateMetal & 0x00FFFFFFu};
    for (int i = 0; i < 4; ++i)
        if (kShipped[i] == (argb & 0x00FFFFFFu)) inPalette = true;
    if (!inPalette) return -1;  // the bake is one file per colour a gauge can be drawn in, and no other
    static const char* const kKinds[] = {"plate", "ringL", "ringR", "ringT", "ringB", "fillL", "fillR",
                                         "fillT", "fillB", "corTL", "corTR", "corBL", "corBR",
                                         "solTL", "solTR", "solBL", "solBR",
                                         "edgeH", "edgeV", "disc",
                                         "ball", "capL", "capR", "capT", "capB"};
    bool known = false;
    for (int i = 0; i < static_cast<int>(sizeof(kKinds) / sizeof(kKinds[0])); ++i)
        if (std::strcmp(kind, kKinds[i]) == 0) known = true;
    if (!known) return -1;  // a shape nobody baked: the ui has to fall back rather than draw a hole
    char file[40];
    std::snprintf(file, sizeof(file), "lsw-%s-%02X%02X%02X.png", kind, (argb >> 16) & 0xFFu,
                  (argb >> 8) & 0xFFu, argb & 0xFFu);
    for (int i = 0; i < g_rec.nfile; ++i)
        if (std::strcmp(g_rec.file[i], file) == 0) return 400 + i;
    if (g_rec.nfile >= static_cast<int>(sizeof(g_rec.file) / sizeof(g_rec.file[0]))) return -1;
    std::snprintf(g_rec.file[g_rec.nfile], sizeof(g_rec.file[0]), "%s", file);
    return 400 + g_rec.nfile++;
}
void r_image(void*, int tex, const ui::Rect& r, float op) {
    ++g_rec.images;
    if (tex < 400 || r.w <= 0.0f || r.h <= 0.0f) ++g_rec.bad;
    if (g_rec.nsprite < static_cast<int>(sizeof(g_rec.sprites) / sizeof(g_rec.sprites[0]))) {
        Rec::Sprite& s = g_rec.sprites[g_rec.nsprite];
        s.box = r;
        s.op = op;
        std::snprintf(s.file, sizeof(s.file), "%s",
                      tex >= 400 && tex - 400 < g_rec.nfile ? g_rec.file[tex - 400] : "?");
        const int before = g_rec.nbox;
        r_rect(nullptr, r, 0xFFFFFFFFu);  // a picture covers ground, so it counts toward the frame's extent
        if (g_rec.nbox > before) g_rec.spriteOf[before] = g_rec.nsprite;
        ++g_rec.nsprite;
    }
}

void record() { g_rec = Rec{}; }

ui::Painter painter() {
    ui::Painter p;
    p.ctx = &g_rec;
    p.rect = r_rect;
    p.line = r_line;
    p.text = r_text;
    p.width = r_width;
    p.chrome = r_chrome;
    p.image = r_image;
    return p;
}
// The same layer, with the chrome folder present: every shape that wants a curve takes one. record() has to
// come first, because the flag lives on the recorder it clears.
void bake() { g_rec.wantChrome = true; }

bool saw(const char* text) { return std::strstr(g_rec.words, text) != nullptr; }
// Was this point of the frame inside a box drawn since the last record()? The menu lays a dimmer over the
// whole screen first, so anything asked of that panel has to be able to tell the panels apart from it.
bool painted(float x, float y, bool skipBackdrop = false) {
    for (int i = 0; i < g_rec.nbox; ++i) {
        const ui::Rect& r = g_rec.box[i];
        if (skipBackdrop && r.w >= 0.999f && r.h >= 0.999f) continue;
        if (x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h) return true;
    }
    return false;
}
// Painted by a shape of that exact colour. The gate's sockets and its knob are the same block in the same
// places, so the colour is the only thing that tells the two apart: a hole the lever is not in and a hole
// it is, which is the whole claim the shifter makes.
bool paintedInk(float x, float y, uint32_t argb) {
    for (int i = 0; i < g_rec.nbox; ++i) {
        const ui::Rect& r = g_rec.box[i];
        if (g_rec.tint[i] != argb) continue;
        if (x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h) return true;
    }
    return false;
}
// One whole string the menu drew, rather than a fragment of a longer one.
bool sawExactly(const char* text) {
    char needle[128];
    std::snprintf(needle, sizeof(needle), "|%s|", text);
    return std::strstr(g_rec.words, needle) != nullptr;
}
// Where a word was put, so a label can be judged against the shape it belongs to and not only against the list
// of words the frame contains. `big` takes the largest copy: the gear's own number and the little 3 beside a
// gate hole are the same string drawn at two sizes, and the one being placed is the big one.
const Rec::Word* written(const char* text, bool big = false) {
    const Rec::Word* hit = nullptr;
    for (int i = 0; i < g_rec.nword; ++i) {
        if (std::strcmp(g_rec.drawn[i].s, text) != 0) continue;
        if (!hit || (big && g_rec.drawn[i].size > hit->size)) hit = &g_rec.drawn[i];
    }
    return hit;
}

// --- the caller's side of things -------------------------------------------------------------------

struct Calls {
    int manual = 0, hud = 0, save = 0, defaults = 0, probe = 0, unprobe = 0, findCar = 0;
    int saveBox = 0, forget = 0, changed = 0;
    int lastWhich = -1;
    uint32_t lastModel = 0;
};
Calls g_calls;

void h_manual(void*) { ++g_calls.manual; }
void h_hud(void*) { ++g_calls.hud; }
void h_save(void*) { ++g_calls.save; }
void h_defaults(void*) { ++g_calls.defaults; }
void h_probe(void*, int which) {
    ++g_calls.probe;
    g_calls.lastWhich = which;
}
void h_unprobe(void*) { ++g_calls.unprobe; }
void h_findCar(void*) { ++g_calls.findCar; }
void h_saveBox(void*) { ++g_calls.saveBox; }
void h_forget(void*, uint32_t model) {
    ++g_calls.forget;
    g_calls.lastModel = model;
}
void h_changed(void*, const char*) { ++g_calls.changed; }

ui::Hooks hooks() {
    ui::Hooks h;
    h.ctx = nullptr;
    h.manual = h_manual;
    h.hud = h_hud;
    h.save = h_save;
    h.defaults = h_defaults;
    h.probe = h_probe;
    h.unprobe = h_unprobe;
    h.findCar = h_findCar;
    h.saveBox = h_saveBox;
    h.forget = h_forget;
    h.changed = h_changed;
    return h;
}

gbx::Readings box(int count, float top) {
    gbx::Readings r;
    r.valid = true;
    r.gearCount = count;
    r.first = 1;
    r.reverse = 0;
    r.engaged = 1;
    r.wanted = 1;
    r.lowest = 0;
    r.highest = count - 1;
    r.limitGear = count - 1;
    r.driveState = 0;
    r.handling = 0x7FF00000u;
    r.ratioCount = count;
    for (int i = 0; i < count; ++i) r.ratio[i] = top - i * 0.4f;
    return r;
}

int indexOf(const ui::Menu& m, ui::F f, int which = -1) {
    for (int i = 0; i < m.itemCount(); ++i) {
        if (m.item(i).field == f && (which < 0 || m.item(i).which == which)) return i;
    }
    return -1;
}

}  // namespace

int main() {
    std::printf("lsw_ui\n");

    cfg::Settings set;
    input::Map map;
    cfg::Store store;
    nat::Controls controls;
    nat::Scene scene;
    nat::Engine engine;
    ui::Live live;
    live.controls = &controls;
    live.scene = &scene;
    live.engine = &engine;
    live.natives = true;
    live.driving = true;
    // The rig is a driver in the seat; the gauge's own gate is checked both ways below.
    live.inVehicle = true;
    live.manual = true;
    live.hooked = true;
    live.boxSeen = true;
    live.model = 0x55AA;
    live.gears = 8;
    live.gearTop = 7;
    // The box indexes eight gears because its zeroth is reverse; the driver counts seven, and it is the seven
    // the shifter's gate has holes for. A seven-speed is what the reference plate is drawn for, and the widest
    // pattern the layout has to keep legible in a column of the minimap's own width.
    live.gateGears = 7;
    live.hasReverse = true;
    live.fromGame = true;
    live.carName = "a sports car";
    live.device = "controller";
    live.analogClutch = true;

    ui::Menu menu(set, map, store);
    menu.setHooks(hooks());
    const input::PadRaw nopad;
    uint8_t nokeys[256] = {0};

    // --- shut, and nothing happens -------------------------------------------------------------
    {
        float t = 0.0f;
        check(!menu.step(t, ui::Keys{}, nopad, nokeys, live) && !menu.open(),
              "a closed menu does not ask to be given the controls");
        record();
        menu.draw(painter());
        check(g_rec.rects == 0 && g_rec.texts == 0, "and draws nothing at all");
        menu.toggle();
        check(menu.open(), "the same button opens it");
        t += 0.016f;
        menu.step(t, ui::Keys{}, nopad, nokeys, live);
        check(menu.itemCount() > 0 && menu.section() == ui::Section::kDashboard,
              "and it comes up on the screen the driver was last on");
        check(menu.item(0).field == ui::F::kInfo && std::strstr(menu.item(0).value, "on") != nullptr,
              "whose first line is whether manual mode is in");
    }

    // --- the eight screens §10 asks for ------------------------------------------------------------
    {
        float t = 0.2f;
        int rows[8] = {0};
        for (int i = 0; i < 8; ++i) {
            ui::Keys k;
            k.tabNext = true;
            t += 0.016f;
            menu.step(t, k, nopad, nokeys, live);
            rows[i] = menu.itemCount();
        }
        check(menu.section() == ui::Section::kDashboard,
              "and it comes round to the first screen rather than off the end");
        bool everyOne = true;
        for (int i = 0; i < 8; ++i) {
            if (rows[i] <= 0) everyOne = false;
        }
        check(everyOne, "every one of the eight has rows on it");
        check(set.tab == 0, "the page number is kept, for the next time the game starts");

        const char* titles[8] = {"Dashboard",    "Transmission", "Clutch Settings",
                                 "Controller Bindings", "Keyboard Bindings", "Vehicle Profiles",
                                 "HUD Settings",          "Advanced Settings"};
        bool named = true;
        for (int i = 0; i < 8; ++i) {
            const ui::Section s = static_cast<ui::Section>(i);
            if (std::strcmp(ui::nameOf(s), titles[i]) != 0) named = false;
            if (std::strlen(ui::blurbOf(s)) == 0) named = false;
        }
        check(named, "in the order the brief listed them, each with a line about itself");

        record();
        menu.draw(painter());
        bool allHere = true;
        for (int i = 0; i < 8; ++i) {
            if (!saw(titles[i])) allHere = false;
        }
        check(allHere && sawExactly("LEONIDA SHIFTWORKS"),
              "the rail names all eight, under the mod's own name");
        check(g_rec.xlo >= 0.0f && g_rec.xhi <= 1.0f && g_rec.lo >= 0.0f && g_rec.hi <= 1.0f,
              "and not one line is drawn off the frame");

        // The corners. A rounded shape here is built out of boxes, so the only thing that distinguishes it
        // from a square is which points are covered: the middle of each side still reaches the panel's own
        // shares, and the corner does not. The dimmer over the whole frame is skipped, because the panel
        // sits on it rather than on the game, and its bbox is read back out of the boxes rather than written
        // down again here, so this fails if the silhouette shrinks even after the panel's numbers move.
        float px0 = 1e9f, px1 = -1e9f, py0 = 1e9f, py1 = -1e9f;
        for (int i = 0; i < g_rec.nbox; ++i) {
            const ui::Rect& r = g_rec.box[i];
            if (r.w >= 0.999f || r.h >= 0.999f) continue;
            if (r.x < px0) px0 = r.x;
            if (r.x + r.w > px1) px1 = r.x + r.w;
            if (r.y < py0) py0 = r.y;
            if (r.y + r.h > py1) py1 = r.y + r.h;
        }
        const float edgeIn = 0.001f;   // a band's corner cut is several times this deep
        check(std::fabs(px0 - ui::menuPanel().x) < 1e-4f &&
                  std::fabs(px1 - (ui::menuPanel().x + ui::menuPanel().w)) < 1e-4f &&
                  std::fabs(py0 - ui::menuPanel().y) < 1e-4f &&
                  std::fabs(py1 - (ui::menuPanel().y + ui::menuPanel().h)) < 1e-4f,
              "the rounded panel is the same size as the one it replaces, not a smaller square");
        check(painted(px0 + edgeIn, (py0 + py1) * 0.5f, true) &&
                  painted((px0 + px1) * 0.5f, py1 - edgeIn, true),
              "its sides still reach the edges they were laid out at");
        check(!painted(px0 + edgeIn, py0 + edgeIn, true) && !painted(px1 - edgeIn, py0 + edgeIn, true) &&
                  !painted(px0 + edgeIn, py1 - edgeIn, true) && !painted(px1 - edgeIn, py1 - edgeIn, true),
              "and all four of its corners are empty");
        check(g_rec.rects < 400,
              "and it costs boxes, not one per pixel: the bands are counted, not drawn as an image");
    }

    // --- editing what the screens hold -------------------------------------------------------------
    {
        float t = 1.0f;
        auto tick = [&](const ui::Keys& k) {
            t += 0.016f;
            menu.step(t, k, nopad, nokeys, live);
        };
        menu.setSection(ui::Section::kTransmission);
        tick(ui::Keys{});
        const int delay = indexOf(menu, ui::F::kShiftDelay);
        ui::Keys right, left, enter;
        right.right = true;
        left.left = true;
        enter.enter = true;
        check(delay >= 0, "the shift delay is a row on the transmission screen");
        menu.select(delay);
        const int before = set.sim.shiftDelayMs;
        const int told = g_calls.changed;
        tick(right);
        check(set.sim.shiftDelayMs == before + 10 && g_calls.changed == told + 1,
              "one press of right is one step, and the caller is told to apply it and save it");
        check(std::strstr(menu.item(delay).value, "ms") != nullptr, "written with its unit");
        for (int i = 0; i < 200; ++i) tick(right);
        check(set.sim.shiftDelayMs == 600, "and it stops at the top of its range");
        for (int i = 0; i < 200; ++i) tick(left);
        check(set.sim.shiftDelayMs == 0, "and at the bottom");

        const int lim = indexOf(menu, ui::F::kGearLimit);
        menu.select(lim);
        for (int i = 0; i < 60; ++i) tick(right);
        check(set.sim.gearLimit == 10 && std::strcmp(menu.item(lim).value, "10") == 0,
              "the gear ceiling cannot be talked past ten");

        const int seq = indexOf(menu, ui::F::kSequential);
        menu.select(seq);
        check(std::strcmp(menu.item(seq).value, "off") == 0, "a switch says which way it is");
        tick(right);
        check(set.sim.sequentialOnly && std::strcmp(menu.item(seq).value, "on") == 0,
              "and left or right throws it");
        tick(left);
        check(!set.sim.sequentialOnly, "and back again");
        tick(enter);
        check(set.sim.sequentialOnly,
              "enter works on a switch too, for a thumb that has one button free");

        const int needed = indexOf(menu, ui::F::kClutchNeeded);
        menu.select(needed);
        const float was = set.sim.clutchNeeded;
        tick(right);
        check(std::fabs(set.sim.clutchNeeded - (was + 0.05f)) < 0.001f &&
                  std::strstr(menu.item(needed).value, "%") != nullptr,
              "a share of the pedal is edited in whole percent and shown that way");

        const int fb = indexOf(menu, ui::F::kActFallback);
        menu.select(fb);
        set.fallback = 1;
        tick(ui::Keys{});
        check(std::strcmp(menu.item(fb).value, cfg::fallbackName(1)) == 0,
              "the fallback shape is a name, not a number the driver has to remember");
        tick(right);
        check(set.fallback == 2, "one step is the next shape");
        set.fallback = 0;
        tick(ui::Keys{});
        tick(left);
        check(set.fallback == cfg::kFallbackCount - 1, "and it goes past zero rather than stopping");
        tick(right);
        check(set.fallback == 0, "and the same the other way");

        // One screen back to how it shipped, the others left alone.
        menu.select(indexOf(menu, ui::F::kActResetSection));
        set.sim.bitePoint = 0.75f;  // a clutch-screen knob
        set.fallback = 3;
        const int changed = g_calls.changed;
        tick(enter);
        check(set.sim.shiftDelayMs == cfg::Settings{}.sim.shiftDelayMs &&
                  set.sim.gearLimit == cfg::Settings{}.sim.gearLimit &&
                  set.sim.clutchNeeded == cfg::Settings{}.sim.clutchNeeded &&
                  set.fallback == 0,
              "restore this screen puts this screen back, its own knobs and all");
        check(std::fabs(set.sim.bitePoint - 0.75f) < 0.001f,
              "and touches no other screen's");
        check(g_calls.changed > changed, "and says so, so the settings are applied again");

        menu.setSection(ui::Section::kHud);
        tick(ui::Keys{});
        const int x = indexOf(menu, ui::F::kHudX);
        menu.select(x);
        for (int i = 0; i < 300; ++i) tick(right);
        check(set.hud.x <= 1.0f && set.hud.x >= 0.0f, "the gauge cannot be parked off the screen");
        const int col = indexOf(menu, ui::F::kHudEdge);
        menu.select(col);
        set.hud.edge = 0xFF2CE0C8u;
        tick(ui::Keys{});
        const uint32_t alpha = set.hud.edge & 0xFF000000u;
        tick(right);
        check((set.hud.edge & 0xFF000000u) == alpha &&
                  std::strstr(menu.item(col).value, "#") == menu.item(col).value,
              "a colour row changes the hue, keeps the transparency, shows it as hex");
        bool fromPalette = false;
        for (int i = 0; i < 8; ++i) {
            if ((ui::kPalette[i] & 0xFFFFFFu) == (set.hud.edge & 0xFFFFFFu)) fromPalette = true;
        }
        check(fromPalette, "out of the set that goes with the mod, not one conjured up");

        const int back = indexOf(menu, ui::F::kActResetSection);
        menu.select(back);
        tick(enter);
        check(set.hud.x == cfg::Settings{}.hud.x && set.hud.edge == cfg::Settings{}.hud.edge,
              "and the hud screen has its own way back to how it shipped");
    }

    // --- the rows that stand between a shift and a jam, and the dump --------------------------------
    {
        float t = 1.0f;
        auto tick = [&](const ui::Keys& k) {
            t += 0.016f;
            menu.step(t, k, nopad, nokeys, live);
        };
        ui::Keys right, left, enter;
        right.right = true;
        left.left = true;
        enter.enter = true;

        menu.setSection(ui::Section::kTransmission);
        tick(ui::Keys{});
        const int patience = indexOf(menu, ui::F::kShiftPatience);
        check(patience >= 0, "a stuck gearbox is given up on from a row on the transmission screen");
        menu.select(patience);
        const float wasPatience = set.sim.shiftPatience;
        tick(right);
        check(std::fabs(set.sim.shiftPatience - (wasPatience + 0.25f)) < 0.001f &&
                  std::strstr(menu.item(patience).value, "s") != nullptr,
              "one press is a quarter of a second, written out in seconds");
        for (int i = 0; i < 300; ++i) tick(right);
        check(set.sim.shiftPatience <= 6.001f, "and it cannot be talked past six seconds");
        for (int i = 0; i < 300; ++i) tick(left);
        check(set.sim.shiftPatience >= 0.249f,
              "nor below the shortest shift the mod can actually be asked for");

        menu.setSection(ui::Section::kClutch);
        tick(ui::Keys{});
        const int dump = indexOf(menu, ui::F::kDump);
        const int window = indexOf(menu, ui::F::kDumpWindow);
        const int hold = indexOf(menu, ui::F::kDumpHold);
        check(dump >= 0 && window >= 0 && hold >= 0,
              "the dump is a switch on the clutch screen with its two timings beside it");
        check(std::strcmp(menu.item(dump).label, "clutch dump") == 0 &&
                  std::strstr(menu.item(dump).hint, "wheels") != nullptr,
              "named for what the driver asked for, and the line says the wheels break away");
        menu.select(dump);
        check(std::strcmp(menu.item(dump).value, "on") == 0, "it ships on, so it can be found by driving");
        tick(left);
        check(!set.sim.clutchDump && std::strcmp(menu.item(dump).value, "off") == 0,
              "and a driver who does not want it can turn it off");
        tick(right);
        check(set.sim.clutchDump, "back on with the same button");

        menu.select(window);
        const float wasWindow = set.sim.dumpWindow;
        tick(right);
        check(std::fabs(set.sim.dumpWindow - (wasWindow + 0.05f)) < 0.001f,
              "how fast the foot has to move is a timing the driver can set");
        for (int i = 0; i < 300; ++i) tick(right);
        const float widest = set.sim.dumpWindow;
        for (int i = 0; i < 300; ++i) tick(left);
        check(widest <= 1.001f && set.sim.dumpWindow >= 0.049f,
              "a window wider than a second is not a dump, so it stops at a second");

        menu.select(hold);
        for (int i = 0; i < 300; ++i) tick(right);
        check(set.sim.dumpHold <= 2.001f && std::strcmp(menu.item(hold).value, "2.0 s") == 0,
              "the revs are given at most two seconds to come up, and the row says so");

        // Restoring the clutch screen takes the dump timings with it and leaves the other screen alone.
        set.sim.shiftPatience = 4.25f;
        set.sim.clutchDump = false;
        set.sim.dumpWindow = 0.9f;
        set.sim.dumpHold = 1.8f;
        menu.select(indexOf(menu, ui::F::kActResetSection));
        const int told = g_calls.changed;
        tick(enter);
        check(set.sim.clutchDump && std::fabs(set.sim.dumpWindow - cfg::Settings{}.sim.dumpWindow) < 0.001f &&
                  std::fabs(set.sim.dumpHold - cfg::Settings{}.sim.dumpHold) < 0.001f,
              "restore this screen returns the dump rows too");
        check(std::fabs(set.sim.shiftPatience - 4.25f) < 0.001f,
              "and leaves the transmission screen's patience where the driver set it");
        check(g_calls.changed > told, "and says so, so the timings reach the model this frame");

        menu.setSection(ui::Section::kTransmission);
        tick(ui::Keys{});
        set.sim.shiftPatience = 0.25f;
        menu.select(indexOf(menu, ui::F::kActResetSection));
        tick(enter);
        check(std::fabs(set.sim.shiftPatience - cfg::Settings{}.sim.shiftPatience) < 0.001f,
              "and the transmission screen has its own way back");
    }

    // --- the bindings screens ----------------------------------------------------------------------
    {
        float t = 2.0f;
        input::PadRaw pad;
        pad.present = true;
        uint8_t keys[256] = {0};
        auto tick = [&](const ui::Keys& k) {
            t += 0.016f;
            menu.step(t, k, pad, keys, live);
        };
        menu.setSection(ui::Section::kPadBinds);
        tick(ui::Keys{});
        const int manual = indexOf(menu, ui::F::kBind, static_cast<int>(input::Fn::kManual));
        const int clutch = indexOf(menu, ui::F::kBind, static_cast<int>(input::Fn::kClutch));
        const int eighth = indexOf(menu, ui::F::kBind, static_cast<int>(input::Fn::kGear8));
        check(manual >= 0 && eighth >= 0 && clutch >= 0,
              "every function has a row of its own on the controller screen");
        check(std::strcmp(menu.item(clutch).label, "clutch") == 0 &&
                  std::strlen(menu.item(clutch).hint) > 0,
              "named, with a line about what it does");
        check(std::strstr(menu.item(clutch).value, "lb") != nullptr &&
                  std::strstr(menu.item(clutch).value, "hold") != nullptr,
              "showing what it is bound to now, and that the pedal is held down");

        ui::Keys right, left, enter, back;
        right.right = true;
        left.left = true;
        enter.enter = true;
        back.back = true;
        menu.select(clutch);
        tick(right);
        check(map.bind(input::Fn::kClutch).pad.toggle &&
                  std::strstr(menu.item(clutch).value, "press") != nullptr,
              "left or right on a row switches hold for press, on that row alone");
        check(!map.bind(input::Fn::kUp).pad.toggle, "and no other row's");
        tick(left);
        check(!map.bind(input::Fn::kClutch).pad.toggle, "and back the way it came");

        // Take the clutch off LB and put it on the left stick with the right shoulder held.
        pad.buttons = input::kPadRB;
        tick(ui::Keys{});  // RB is in before the capture opens, so it reads as held, not asked for
        menu.select(clutch);
        tick(enter);
        check(menu.capturing() && std::strlen(menu.capture().ask) > 0,
              "enter asks the driver to press something, and says what on the row itself");
        check(std::strstr(menu.item(clutch).value, "press it now") != nullptr,
              "so the row being captured is the one showing the question");
        pad.buttons = input::kPadRB | input::kPadLS;
        tick(ui::Keys{});
        check(!menu.capturing() && map.bind(input::Fn::kClutch).pad.pad == input::kPadLS &&
                  map.bind(input::Fn::kClutch).pad.mods[0] == input::kPadRB &&
                  map.bind(input::Fn::kClutch).pad.mods[1] == 0,
              "the button that moved last is the binding; the one already held is the modifier");
        check(std::strstr(menu.message(), "l3+rb") != nullptr, "and it says what it took");
        check(map.bind(input::Fn::kReverse).pad.pad == input::kPadX,
              "the shape of what was taken is the shape §6 shipped with");

        // Already someone else's: refused, with the name of who has it.
        pad.buttons = 0;
        tick(ui::Keys{});
        menu.select(clutch);
        tick(enter);
        pad.buttons = input::kPadA;  // A is neutral
        tick(ui::Keys{});
        check(menu.capturing() && map.bind(input::Fn::kClutch).pad.pad == input::kPadLS &&
                  std::strstr(menu.message(), "already") != nullptr &&
                  std::strstr(menu.message(), "neutral") != nullptr,
              "a button another function has is refused, and the line says whose it is");
        pad.buttons = 0;
        tick(ui::Keys{});
        tick(back);
        check(!menu.capturing(), "back lets go of it without anything having moved");

        // A round nobody answers ends by itself rather than waiting forever.
        menu.select(clutch);
        tick(enter);
        for (int i = 0; i < 14; ++i) {
            t += 1.0f;
            menu.step(t, ui::Keys{}, pad, keys, live);
        }
        check(!menu.capturing() && std::strstr(menu.message(), "nothing was pressed") != nullptr,
              "and a capture nobody answers times out, saying that is what happened");

        // The keyboard is a screen of its own, and a pad button is not an answer there.
        menu.setSection(ui::Section::kKbBinds);
        tick(ui::Keys{});
        const int kbClutch = indexOf(menu, ui::F::kBind, static_cast<int>(input::Fn::kClutch));
        menu.select(kbClutch);
        tick(enter);
        pad.buttons = input::kPadX;
        tick(ui::Keys{});
        pad.buttons = 0;
        check(menu.capturing() && map.bind(input::Fn::kClutch).kb.key == 0xA2,
              "a controller button is not a keyboard answer");
        keys['Z'] = 1;
        tick(ui::Keys{});
        keys['Z'] = 0;
        check(!menu.capturing() && map.bind(input::Fn::kClutch).kb.key == 'Z',
              "a key is, and lands on the keyboard side only");
        check(map.bind(input::Fn::kClutch).pad.pad == input::kPadLS,
              "the controller's own layout untouched by it");
        tick(ui::Keys{});
        keys[0x10] = 1;  // shift, held while the next key goes down
        tick(ui::Keys{});
        menu.select(kbClutch);
        tick(enter);
        keys['K'] = 1;
        tick(ui::Keys{});
        check(map.bind(input::Fn::kClutch).kb.key == 'K' &&
                  map.bind(input::Fn::kClutch).kb.mods[0] == (input::kKbBase | 0x10),
              "a modifier held with it rides along into the binding");
        keys['K'] = 0;
        keys[0x10] = 0;
        tick(ui::Keys{});
        check(map.bind(input::Fn::kUp).kb.key == 0x21,
              "and the rest of the keyboard layout is still the one that shipped");

        // Two layouts, put away and brought back, on one device only.
        menu.setSection(ui::Section::kPadBinds);
        tick(ui::Keys{});
        const input::Chord hold = map.bind(input::Fn::kUp).pad;
        map.bind(input::Fn::kUp).pad.pad = input::kPadRS;
        menu.select(indexOf(menu, ui::F::kActSlotSave, 2));
        tick(enter);
        check(std::strstr(store.text().c_str(), "[bindings_pad_2]") != nullptr,
              "saving a layout writes that device's bindings under a section of their own");
        map.bind(input::Fn::kUp).pad = hold;
        tick(ui::Keys{});
        menu.select(indexOf(menu, ui::F::kActSlotLoad, 2));
        check(!menu.item(menu.selected()).grey, "a layout that is there can be asked for");
        tick(enter);
        check(map.bind(input::Fn::kUp).pad.pad == input::kPadRS,
              "and bringing it back puts them on");
        menu.select(indexOf(menu, ui::F::kActSlotClear, 2));
        tick(enter);
        check(!cfg::slotFilled(store, true, 2), "and a layout can be thrown away");
        const int empty = indexOf(menu, ui::F::kActSlotLoad, 4);
        check(empty >= 0 && menu.item(empty).grey, "an empty one is shown but offered quietly");
        menu.select(empty);
        const int calls = g_calls.changed;
        tick(enter);
        check(g_calls.changed == calls && std::strstr(menu.message(), "empty") != nullptr,
              "and asking for it changes nothing and says why");
        menu.select(indexOf(menu, ui::F::kActResetSection));
        map.bind(input::Fn::kClutch).pad.pad = input::kPadUp;
        tick(enter);
        check(map.bind(input::Fn::kClutch).pad.pad == input::kPadLB &&
                  map.bind(input::Fn::kClutch).pad.mods[0] == 0,
              "restore this screen puts the shipped controller layout back, modifier and all");
        check(map.bind(input::Fn::kClutch).kb.key == 'K',
              "and leaves the keyboard's own bindings where they are");

        // What a button is worth beyond which button it is: how long it may be kept, and whether at all.
        const int upRow = indexOf(menu, ui::F::kBind, static_cast<int>(input::Fn::kUp));
        menu.select(upRow);
        tick(ui::Keys{});
        const int ownerRow = indexOf(menu, ui::F::kBindOwner);
        const int throughRow = indexOf(menu, ui::F::kBindThrough);
        const int unbindRow = indexOf(menu, ui::F::kActUnbind);
        check(menu.bindOwner() == static_cast<int>(input::Fn::kUp) && ownerRow >= 0 &&
                  throughRow >= 0 && unbindRow >= 0,
              "the rows under the list belong to whatever row the cursor is reading");
        check(std::strcmp(menu.item(ownerRow).value, "shift up") == 0,
              "and the first of them says which in the same words the row above it uses");
        check(std::strcmp(menu.item(throughRow).value, "250 ms") == 0,
              "a shift button starts out handed back after a quarter of a second");
        menu.select(throughRow);
        tick(right);
        check(map.bind(input::Fn::kUp).pad.holdThroughMs == 300 &&
                  std::strcmp(menu.item(throughRow).value, "300 ms") == 0,
              "left and right move that window, and the row reads back what it is now");
        check(std::strstr(menu.message(), "shift up") != nullptr, "and it says which button it changed");
        map.bind(input::Fn::kUp).pad.holdThroughMs = 0;
        tick(ui::Keys{});
        check(std::strcmp(menu.item(throughRow).value, "kept while you hold it") == 0,
              "zero is not a short window, it is the button staying LSW's while it is down");
        tick(left);
        check(map.bind(input::Fn::kUp).pad.holdThroughMs == 0, "and it is the bottom of the range");
        map.bind(input::Fn::kUp).pad.holdThroughMs = 250;
        menu.select(ownerRow);
        tick(right);
        check(menu.bindOwner() == static_cast<int>(input::Fn::kDown),
              "the row above steps through the functions for when the list has scrolled out of sight");
        check(std::strcmp(menu.item(ownerRow).value, "shift down") == 0,
              "and says where it got to");
        menu.select(upRow);
        tick(ui::Keys{});
        const int callsBefore = g_calls.changed;
        menu.select(unbindRow);
        tick(enter);
        check(g_calls.changed == callsBefore + 1 && !map.bind(input::Fn::kUp).pad.pad &&
                  map.bind(input::Fn::kUp).pad.mods[0] == 0 &&
                  map.bind(input::Fn::kUp).pad.mods[1] == 0 &&
                  map.bind(input::Fn::kUp).pad.holdThroughMs == 0,
              "give this button back clears the chord, modifiers and window included");
        check(map.bind(input::Fn::kUp).kb.key == 0x21,
              "and only on the device whose screen the driver is on");
        check(std::strstr(menu.item(unbindRow).value, "none") != nullptr &&
                  std::strcmp(menu.item(throughRow).value, "kept while you hold it") == 0,
              "the rows then show the button is nobody's");
        const int calls2 = g_calls.changed;
        menu.select(unbindRow);
        tick(enter);
        check(g_calls.changed == calls2 &&
                  std::strstr(menu.message(), "no controller button") != nullptr,
              "asking for it again changes nothing and says so");
        map.bind(input::Fn::kUp).pad = input::Map{}.bind(input::Fn::kUp).pad;
        tick(ui::Keys{});
    }

    // --- the cars, and the shapes standing in for the ones that cannot be read -------------------------
    {
        float t = 3.0f;
        auto tick = [&](const ui::Keys& k) {
            t += 0.016f;
            menu.step(t, k, nopad, nokeys, live);
        };
        cfg::saveBox(store, 0x55AA, box(6, 3.4f));
        cfg::saveBox(store, 0x55BB, box(8, 4.1f));
        ui::Keys enter;
        enter.enter = true;
        menu.setSection(ui::Section::kVehicles);
        tick(ui::Keys{});
        const int keep = indexOf(menu, ui::F::kActSaveBox);
        check(keep >= 0 && !menu.item(keep).grey, "a gearbox that has been read can be kept");
        menu.select(keep);
        tick(enter);
        check(g_calls.saveBox == 1, "keeping it is the caller's job, asked for once");
        const int forget = indexOf(menu, ui::F::kActForgetBox);
        menu.select(forget);
        tick(enter);
        check(g_calls.forget == 1 && g_calls.lastModel == live.model,
              "forgetting this car hands the model over to be dropped");
        tick(ui::Keys{});
        const int other = indexOf(menu, ui::F::kActForgetCar, static_cast<int>(0x55BBu));
        check(other >= 0, "and each remembered car is on the list with its own way off it");
        menu.select(other);
        tick(enter);
        check(g_calls.lastModel == 0x55BB, "the right one, not whichever was listed first");
        cfg::SavedBox sb;
        check(cfg::readBox(store, 0x55AA, sb) && sb.count == 6,
              "what was kept is what the file holds");
        live.boxSeen = false;
        live.model = 0x55AC;
        tick(ui::Keys{});
        check(menu.item(indexOf(menu, ui::F::kActSaveBox)).grey,
              "with nothing read there is nothing to keep, and the row is quiet about it");
        live.boxSeen = true;
        live.model = 0x55AA;
        tick(ui::Keys{});
    }

    // --- what the build can prove --------------------------------------------------------------------
    {
        float t = 4.0f;
        auto tick = [&](const ui::Keys& k) {
            t += 0.016f;
            menu.step(t, k, nopad, nokeys, live);
        };
        ui::Keys enter;
        enter.enter = true;
        menu.setSection(ui::Section::kDashboard);
        live.padKept = "a, b, dpad_up";
        live.padAlso = "lb, rb, l3";
        tick(ui::Keys{});
        menu.select(indexOf(menu, ui::F::kActSelfCheck));
        tick(enter);
        check(menu.checksOpen() && std::strstr(menu.message(), "prove") != nullptr,
              "the self-check panel opens from the dashboard, and says what it is for");
        {
            // Appended under the dashboard's rows the panel started past the twelfth, where nothing
            // draws it: the driver activated the row and read a screen that looked untouched.
            check(menu.scroll() == 0 && menu.selected() == 0,
                  "and it opens at the top of itself, not on a row that is no longer in the list");
            bool mixed = false;
            for (int i = 0; i < menu.itemCount(); ++i) {
                const char* lb = menu.item(i).label;
                if (std::strstr(lb, "switch manual mode") != nullptr ||
                    std::strstr(lb, "what this build can prove") != nullptr ||
                    std::strstr(lb, "hide the gauge") != nullptr)
                    mixed = true;
            }
            check(!mixed, "the screen it was opened from is not mixed in with it");
            check(std::strcmp(menu.item(0).label, "the gearbox update") == 0,
                  "the first row is the one everything else on the panel depends on");
            int shown = 0;
            for (int i = 0; i < ui::kVisibleRows && i < menu.itemCount(); ++i) {
                if (menu.rowBox(i).y < 0) continue;
                const char* lb = menu.item(i).label;
                if (std::strstr(lb, "control calls") != nullptr || std::strcmp(lb, "accelerator") == 0)
                    ++shown;
            }
            check(shown == 2,
                  "the two rows that answer whether the game can be asked anything are on the first "
                  "screen, with no scrolling");  // §12
        }
        {
            int kept = -1, also = -1;
            for (int i = 0; i < menu.itemCount(); ++i) {
                if (std::strstr(menu.item(i).label, "kept from the game")) kept = i;
                if (std::strstr(menu.item(i).label, "still the game's")) also = i;
            }
            check(kept >= 0 && std::strcmp(menu.item(kept).value, "a, b, dpad_up") == 0,
                  "the panel names the bound buttons this layer keeps from the game");  // §12
            check(also >= 0 && std::strcmp(menu.item(also).value, "lb, rb, l3") == 0 &&
                      menu.item(also).warn,
                  "and says, in the warning colour, the ones the game goes on seeing");
        }
        {
            int row = -1;
            for (int i = 0; i < menu.itemCount(); ++i)
                if (std::strstr(menu.item(i).label, "pedal reaching the wheels")) row = i;
            check(row >= 0 && menu.item(row).grey &&
                      std::strcmp(menu.item(row).value, "not asked yet - drive in manual mode") == 0,
                  "it admits outright when nothing has proved the clutch reaching the wheels");  // §12
            live.gateFought = 14;
            tick(ui::Keys{});
            check(row >= 0 && std::strstr(menu.item(row).value, "14 rewritten by the game") != nullptr &&
                      !menu.item(row).warn,
                  "and a build that recomputes the gate is counted as one LSW holds back, not as a fault");
            live.gateKept = 3;
            tick(ui::Keys{});
            check(row >= 0 && std::strstr(menu.item(row).value, "3 kept") == menu.item(row).value,
                  "both halves are shown, and the panel moves with them");
            live.gateKept = live.gateFought = 0;
        }
        check(indexOf(menu, ui::F::kInfo) >= 0 && menu.itemCount() > 12,
              "it is a list of the things this build has stood up, not a promise");
        const int probe = indexOf(menu, ui::F::kActProbe, static_cast<int>(nat::Which::kBrake));
        check(probe >= 0, "a control nobody has named yet is offered to be asked about");
        menu.select(probe);
        tick(enter);
        check(g_calls.probe == 1 && g_calls.lastWhich == static_cast<int>(nat::Which::kBrake),
              "asking is done by the caller, with the right control named");
        controls.set(nat::Which::kAccel, 0x16EE8F81, 0, "veh_accelerate", false);
        live.model = 0x55AD;  // the panel is rebuilt when the world changes
        tick(ui::Keys{});
        bool shown = false;
        for (int i = 0; i < menu.itemCount(); ++i) {
            if (std::strcmp(menu.item(i).label, "accelerator") == 0 &&
                std::strstr(menu.item(i).value, "veh_accelerate") != nullptr)
                shown = true;
        }
        check(shown, "once the game has answered for a control, the panel says which one");
        check(indexOf(menu, ui::F::kActProbe, static_cast<int>(nat::Which::kAccel)) < 0,
              "and it is not offered again");
        const int find = indexOf(menu, ui::F::kActFindCar);
        check(find >= 0 && menu.item(find).grey,
              "with nothing read out of the gearbox, the handle search waits rather than guessing");
        live.offeredCount = 3;
        live.model = 0x55AE;
        tick(ui::Keys{});
        check(!menu.item(indexOf(menu, ui::F::kActFindCar)).grey,
              "pointers read out of the gearbox are what make it able to ask");
        menu.select(indexOf(menu, ui::F::kActFindCar));
        tick(enter);
        check(g_calls.findCar == 1, "and one press asks the caller to start");
        ui::Keys back;
        back.back = true;
        tick(back);
        check(!menu.checksOpen() && menu.section() == ui::Section::kDashboard,
              "back closes the panel and leaves the driver on the screen they came from");
        menu.select(indexOf(menu, ui::F::kActSelfCheck));
        tick(enter);
        // A question can only be open where the game can be asked, so the rig hands in a stand-in read
        // that answers nothing: enough for the panel to know one is running.
        nat::Ops o;
        o.pressed = [](void*, int, uint32_t) -> bool { return false; };
        nat::setOps(o);
        controls.arm(nat::Which::kAccel, 0);
        check(controls.probing(), "a question is open");
        ui::Keys away;
        away.back = true;
        tick(away);
        check(!menu.checksOpen() && std::strstr(menu.message(), "still open") != nullptr,
              "and closing the panel while one is open says so, because B is the pad's shift-up button "
              "as well as the menu's back");  // §12
        controls.cancel();
        nat::setOps(nat::Ops{});
        menu.select(indexOf(menu, ui::F::kActManual));
        check(std::strstr(menu.item(menu.selected()).value, "turn it off") != nullptr,
              "and its button says which way it would go");
        tick(enter);
        check(g_calls.manual == 1,
              "manual mode from the menu is the caller's own activation, not a second one");
    }

    // --- where the rows land -------------------------------------------------------------------------
    {
        float t = 5.0f;
        auto tick = [&](const ui::Keys& k) {
            t += 0.016f;
            menu.step(t, k, nopad, nokeys, live);
        };
        menu.setSection(ui::Section::kClutch);
        tick(ui::Keys{});
        check(menu.contentBox().w > 0.3f && menu.contentBox().h > 0.3f,
              "the rows have a real area to sit in");
        bool inside = true, ordered = true;
        for (int i = 0; i < menu.itemCount(); ++i) {
            const ui::Rect r = menu.rowBox(i);
            if (r.y < 0) continue;  // scrolled off the window, deliberately not placed
            if (!menu.contentBox().contains(r.x, r.y) || r.y + r.h > menu.contentBox().y +
                                                            menu.contentBox().h + 0.001f)
                inside = false;
            if (i > 0 && menu.rowBox(i - 1).y >= 0 && menu.rowBox(i - 1).y + 0.03f > r.y)
                ordered = false;
        }
        check(inside, "every row that is on the screen is inside the panel");
        check(ordered, "and one below the last, with room between them");

        menu.setSection(ui::Section::kPadBinds);
        tick(ui::Keys{});
        check(menu.itemCount() > ui::kVisibleRows, "the bindings screen has more rows than fit");
        check(menu.scroll() == 0, "and it starts at the top");
        ui::Keys down;
        down.down = true;
        const int steps = ui::kVisibleRows + 3;
        for (int i = 0; i < steps; ++i) tick(down);
        check(menu.scroll() > 0, "moving past the bottom scrolls the window, not the pointer off");
        const ui::Rect sel = menu.rowBox(menu.selected());
        check(sel.y >= menu.contentBox().y &&
                  sel.y + sel.h <= menu.contentBox().y + menu.contentBox().h + 0.001f,
              "so the row the driver is on is always one they can see");
        ui::Keys up;
        up.up = true;
        for (int i = 0; i < steps; ++i) tick(up);
        check(menu.scroll() == 0 && menu.selected() == 0,
              "and it comes back to the top without running off the end");
        for (int i = 0; i < 400; ++i) tick(down);
        check(menu.selected() >= 0 && menu.selected() < menu.itemCount(),
              "however much the driver scrolls, a row is picked");
    }

    // --- the gauge (§9) ------------------------------------------------------------------------------
    {
        cfg::Hud h;
        ui::Live g = live;
        g.display = sim::Display::kDigit;
        g.gear = 3;
        g.rpm = 6400;
        g.rpmShare = 0.8f;
        g.clutch = 0.35f;
        const ui::Gauge a = ui::gaugeOf(h, g);
        check(a.panel.w > 0 && a.gear.w > 0 && a.rpm.w > 0 && a.clutch.w > 0 && a.mode.w > 0,
              "the dial has a plate, a number, two bars and the mode sign");
        check(a.panel.x >= 0 && a.panel.x + a.panel.w <= 1.0f && a.panel.y >= 0 &&
                  a.panel.y + a.panel.h <= 1.0f,
              "and it all sits inside the frame where the driver put it");
        // The radar's own box, measured off a full 1919x1079 frame of the shipped HUD: x 0.0167..0.1735,
        // y 0.8193..0.9741. The cluster is that box moved to the right of it: the map's width, the map's
        // height, its foot on the map's foot - beside the radar rather than over it, because the game keeps
        // the space above the map for its own warnings. Lining up with the HUD furniture is what makes it
        // read as part of the game, and gaugeOf is asked rather than the pixels, so a test can say it
        // happened rather than that it looks roughly right.
        ui::Live parked = g;
        parked.note = "";
        const ui::Gauge home = ui::gaugeOf(h, parked);
        const float mapW = ui::kRadarRight - ui::kRadarLeft;
        const float mapH = ui::kRadarBottom - ui::kRadarTop;
        check(home.panel.x > ui::kRadarRight && home.panel.x - ui::kRadarRight < 0.02f &&
                  home.panel.y + home.panel.h <= ui::kRadarBottom + 0.001f &&
                  ui::kRadarBottom - (home.panel.y + home.panel.h) < 0.006f,
              "and the home this build ships with stands beside the map, on the map's own bottom");
        check(home.panel.w > mapW - 0.0005f && home.panel.w < mapW + 0.0005f &&
                  home.panel.h > mapH - 0.0005f && home.panel.h < mapH + 0.0005f &&
                  home.panel.x + home.panel.w < 1.0f,
              "and it is the map's own width and the map's own height, inside the frame and never over it");
        check(home.gear.x < home.rpm.x && home.rpm.x + home.rpm.w <= home.speed.x + 0.0001f &&
                  home.speed.x - home.mode.x < 0.0005f && home.mode.x - home.speed.x < 0.0005f,
              "gear and pedal down the left, revs over the shifter in the middle, speed over mode right");
        check(ui::stacked(a.gear, a.gate) && ui::stacked(a.gear, a.rpm) && ui::stacked(a.rpm, a.gate) &&
                  ui::stacked(a.rpm, a.clutch) && ui::stacked(a.speed, a.mode),
              "with the elements beside each other, not one on top of another");
        // Sharing an edge is a real defect, not a style preference: two shapes that meet read as one at
        // driving speed, and a layout built by adding widths drifts into it by a float. So the air is checked
        // in both directions, between the columns and between the two blocks that share one.
        check(a.gear.x + a.gear.w < a.rpm.x && a.rpm.x + a.rpm.w < a.speed.x &&
                  a.gear.y + a.gear.h < a.clutch.y,
              "with actual air between every column, and between the number and the pedal under it");
        check(a.rev.y + a.rev.h <= a.rpm.y && a.rpm.y + a.rpm.h <= a.gate.y,
              "and the rev count, the dial and the shifter stacked in their own column with room between");
        check(a.rpm.h < a.rpm.w && a.clutch.h < a.clutch.w,
              "the bars lie down rather than stand up, so a bar's width is its reading");
        h.gear = false;
        const ui::Gauge noGear = ui::gaugeOf(h, g);
        check(noGear.gear.w == 0 && noGear.clutch.w > 0 && noGear.panel.w > 0.1f,
              "switching an element off takes its pixels out of the plate, but not the plate off the map");
        check(noGear.rpm.x - a.rpm.x < 0.0005f && a.rpm.x - noGear.rpm.x < 0.0005f &&
                  noGear.speed.x - a.speed.x < 0.0005f && a.speed.x - noGear.speed.x < 0.0005f,
              "and the columns beside it hold their places, so nothing on the plate jumps when a number goes");
        check(noGear.panel.h - a.panel.h < 0.001f && a.panel.h - noGear.panel.h < 0.001f &&
                  noGear.panel.y - a.panel.y < 0.001f && a.panel.y - noGear.panel.y < 0.001f,
              "while the plate itself stays the size it was cut to, rather than leaving a hole");
        h.gear = true;
        cfg::Hud noBars = h;
        noBars.rpm = noBars.clutch = false;
        const ui::Gauge flat = ui::gaugeOf(noBars, g);
        check(flat.rpm.w == 0 && flat.clutch.w == 0 && flat.rev.w == 0 &&
                  flat.panel.w - a.panel.w < 0.0005f && a.panel.w - flat.panel.w < 0.0005f,
              "and with both bars off the tach takes up no room at all, its number included");
        check(flat.gate.y < a.gate.y && flat.gate.h > a.gate.h && flat.gate.w > 0.0f,
              "and the shifter grows into the room the dial left, rather than leaving a band of blank plate");
        h.rpm = h.clutch = h.mode = h.note = h.speed = false;
        check(ui::gaugeOf(h, g).gate.w > 0 && ui::gaugeOf(h, g).gear.w > 0,
              "down to the elements still asked for");
        h.rpm = h.clutch = h.mode = h.note = h.speed = true;

        cfg::Hud big = h;
        big.scale = 1.6f;
        check(ui::gaugeOf(big, g).panel.w > ui::gaugeOf(h, g).panel.w &&
                  ui::gaugeOf(big, g).digit > ui::gaugeOf(h, g).digit,
              "the size setting makes it bigger, not merely further off");
        cfg::Hud edge = h;
        edge.x = 0.99f;
        const ui::Gauge shoved = ui::gaugeOf(edge, g);
        check(shoved.panel.x + shoved.panel.w <= 1.0001f && shoved.panel.x > 0.0f,
              "near the right edge it is pulled back rather than hung off the screen");
        cfg::Hud top = h;
        top.y = 0.01f;
        check(ui::gaugeOf(top, g).panel.y >= 0.0f, "and the same at the top of the frame");
        cfg::Hud strip = h;
        strip.bar = true;
        const ui::Gauge bar = ui::gaugeOf(strip, g);
        check(bar.panel.h < a.panel.h && bar.gate.w == 0.0f,
              "the strip stays the short line along the bottom, with no shifter drawn in it");

        // The gate is the part of the cluster that makes a claim: it says which hole the lever stands in, in
        // this car's own pattern. So the holes are counted off the box rather than drawn from a picture of a
        // five-speed, and a box that has not answered gets no gate at all.
        {
            const ui::Rect one = ui::gateSlot(a, 1);
            const ui::Rect two = ui::gateSlot(a, 2);
            const ui::Rect five = ui::gateSlot(a, 5);
            const ui::Rect seven = ui::gateSlot(a, 7);
            const ui::Rect eight = ui::gateSlot(a, 8);
            check(one.w > 0.0f && two.w > 0.0f && one.y < two.y &&
                      one.x + one.w - two.x - two.w < 0.0005f &&
                      two.x + two.w - one.x - one.w < 0.0005f,
                  "first sits above second in one column, the way an H is cut");
            check(five.w > 0.0f && seven.w > 0.0f && seven.x > five.x && eight.w == 0.0f,
                  "and a seven-speed's gate stops at seven, whatever the box indexed");
            const ui::Rect dog = ui::gateSlot(a, ui::kGateReverse);
            check(dog.w > 0.0f && dog.x - seven.x < 0.0005f && seven.x - dog.x < 0.0005f &&
                      dog.y > seven.y && a.cols == 4 && !a.revCol && a.revShared,
                  "reverse drops into the last column's empty lower hole rather than asking for a column");
            const ui::Rect rest = ui::gateSlot(a, ui::kGateNeutral);
            const ui::Rect three = ui::gateSlot(a, 3);
            const ui::Rect four = ui::gateSlot(a, 4);
            check(rest.w > 0.0f && rest.x > a.gate.x && rest.x + rest.w < dog.x &&
                      rest.y > five.y && rest.y + rest.h < two.y + two.h,
                  "and neutral is the rail between them, not a hole of its own");
            check(rest.x - three.x < 0.0005f && three.x - rest.x < 0.0005f && rest.y > three.y &&
                      rest.y + rest.h < four.y + four.h,
                  "and the lever rests in the column carrying third and fourth, between the two rows");
            check(one.y > a.gate.y && one.y + one.h < a.gate.y + a.gate.h &&
                      one.h > 0.004f && one.h < a.gate.h * 0.6f,
                  "the sockets stay inside their own block, and are no bigger than the gate they belong to");

            ui::Live bike = g;
            bike.hasReverse = false;
            bike.gateGears = 6;
            const ui::Gauge mt = ui::gaugeOf(h, bike);
            check(ui::gateSlot(mt, ui::kGateReverse).w == 0.0f && !mt.revCol && mt.cols == 3 &&
                      mt.gates == 6,
                  "a box with no reverse has no hole for it, so its gate is a column narrower");
            ui::Live blind = g;
            blind.gateGears = 0;
            const ui::Gauge unread = ui::gaugeOf(h, blind);
            check(unread.gate.w == 0.0f && unread.cols == 0 &&
                      unread.panel.w - a.panel.w < 0.0005f && a.panel.w - unread.panel.w < 0.0005f,
                  "and a car whose box has not been read gets no shifter at all, rather than a guessed one");
            ui::Live many = g;
            many.gateGears = 13;
            const ui::Gauge twelve = ui::gaugeOf(h, many);
            check(twelve.cols == ui::kGateMaxCols && twelve.gates == 13 &&
                      ui::gateSlot(twelve, 12).w > 0.0f && ui::gateSlot(twelve, 13).w == 0.0f,
                  "past the cap the gate draws the holes it kept room for and stops, rather than running off");
        }

        g.note = "clutch not in";
        {
            const ui::Gauge said = ui::gaugeOf(h, g);
            check(said.note.h > 0 && said.note.y >= said.panel.y + said.panel.h,
                  "a refusal gets a line of its own underneath the plate");
            check(said.note.y + said.note.h <= 0.998f,
                  "and it stays on the screen rather than running off the bottom of it");
            check(said.note.x >= said.panel.x - 0.0005f && said.note.x <= said.panel.x + 0.0005f,
                  "and it stands under the plate's own left edge rather than beside it");
            // The bars are centred in the plate, so a width that moved with the message would move them
            // too - and a bar jumping sideways as the mod starts talking is a false reading.
            check(said.panel.w - home.panel.w < 0.0005f && home.panel.w - said.panel.w < 0.0005f &&
                      said.rpm.x - home.rpm.x < 0.0005f && home.rpm.x - said.rpm.x < 0.0005f,
                  "and the plate is the same shape whether or not there is anything to say");
            const float gearBottom = said.gear.y + (said.gear.h - said.digit) * 0.5f + said.digit;
            check(said.gear.y >= said.panel.y && gearBottom <= said.panel.y + said.panel.h + 0.0005f,
                  "and the number itself is inside the plate it belongs to");
        }
        g.note = "";
        check(ui::gaugeOf(h, g).note.h == 0, "and it takes up nothing when there is nothing to say");

        check(!ui::showGauge(h, ui::Live{}), "nothing shows when the driver is out of a car");
        h.show = false;
        g.manual = true;
        check(!ui::showGauge(h, g), "nor when the gauge has been switched off");
        h.show = true;
        check(ui::showGauge(h, g), "and it comes back");
        // The seat, not the switch: a driver who leaves manual mode on and walks away is standing next
        // to a plate about a car they are not in.
        g.inVehicle = false;
        check(!ui::showGauge(h, g),
              "and it is not drawn on the pavement, manual mode or not");
        g.driving = false;
        check(!ui::showGauge(h, g), "nor on foot with the mode off");
        g.inVehicle = true;
        g.driving = true;
        check(ui::showGauge(h, g), "and it returns the frame they sit down");
        // Sitting in a car whose gearbox LSW has not got hold of: the plate still has the mode to say.
        g.driving = false;
        check(ui::showGauge(h, g), "a car the mod has not found yet still shows it is in manual");
        g.driving = true;
        // And with the mode off in a car it cannot drive, there is nothing left on the plate.
        g.manual = false;
        g.driving = false;
        check(!ui::showGauge(h, g), "with nothing being driven and no mode to name, nothing shows");
        g.manual = true;
        g.driving = true;
        cfg::Hud bare = h;
        bare.gear = bare.rpm = bare.clutch = bare.mode = bare.note = bare.speed = false;
        check(!ui::showGauge(bare, g), "a gauge with every element hidden hides itself");

        record();
        ui::drawGauge(painter(), h, g, ui::themeFor(h));
        check(g_rec.rects > 0 && g_rec.texts > 0 && sawExactly("3") && sawExactly("6400 RPM") &&
                  sawExactly("MANUAL") && sawExactly("MPH") && sawExactly("R"),
              "the numbers drawn are the ones the model is at, and the mode says manual");
        // The knob is the one mark on the plate that says where the lever is, so the test follows it: a gear
        // change has to move it, and it has to move to the hole that gear has in this car's gate.
        const ui::Rect three = ui::gateSlot(a, 3);
        const ui::Gauge fifth = ui::gaugeOf(h, g);
        const ui::Rect five = ui::gateSlot(fifth, 5);
        const uint32_t knobInk = ui::themeFor(h).edge;  // the accent is what the knob wears in manual
        check(three.w > 0.0f && paintedInk(three.x + three.w * 0.5f, three.y + three.h * 0.5f, knobInk),
              "and the knob of the shifter stands in the gear the model is in");
        g.gear = 5;
        record();
        ui::drawGauge(painter(), h, g, ui::themeFor(h));
        check(five.w > 0.0f &&
                  paintedInk(five.x + five.w * 0.5f, five.y + five.h * 0.5f, knobInk) &&
                  !paintedInk(three.x + three.w * 0.5f, three.y + three.h * 0.5f, knobInk),
              "and it moves to the next hole when the gear does, leaving the old one to the rail");
        g.gear = 3;
        // Drawn again rather than judged off the gear-5 frame above: the checks under here are about where a
        // word stands, and the word is the gear.
        record();
        ui::drawGauge(painter(), h, g, ui::themeFor(h));
        // The plate, rounded. This is the one the driver looks at while shifting, so the test is about what
        // they would notice: the column has not gotten narrower or shorter, and the game's HUD still shows
        // through where its corners used to be. gaugeOf is asked rather than the recorder, because the plate
        // is the thing laid out there and the bars sit inside it.
        const ui::Gauge cut = ui::gaugeOf(h, g);
        const float in = 0.0004f;  // shallower than the plate's corner cut, and nowhere near its radius
        check(painted(cut.panel.x, cut.panel.y + cut.panel.h * 0.5f) &&
                  painted(cut.panel.x + cut.panel.w, cut.panel.y + cut.panel.h * 0.5f) &&
                  painted(cut.panel.x + cut.panel.w * 0.5f, cut.panel.y + cut.panel.h),
              "the rounded plate still reaches its own left, right and bottom where it is not curved");
        check(!painted(cut.panel.x + in, cut.panel.y + in) &&
                  !painted(cut.panel.x + cut.panel.w - in, cut.panel.y + in) &&
                  !painted(cut.panel.x + in, cut.panel.y + cut.panel.h - in) &&
                  !painted(cut.panel.x + cut.panel.w - in, cut.panel.y + cut.panel.h - in),
              "and none of the four corners of it is filled in");
        // The header is a band the words are placed inside of, not a height someone guessed at twice. Measured
        // off the plate rather than off the recorder, because what breaks is the layout: a strip that overlaps
        // the frame above it or a well below it puts a line through a number, which is what it used to do.
        check(cut.head.w == cut.panel.w && cut.head.y == cut.panel.y &&
                  cut.head.h > 0.010f && cut.head.h < cut.panel.h * 0.25f,
              "the header strip is the plate's own top, and no deeper than a row of words");
        check(cut.head.y + cut.head.h <= cut.gear.y + 0.0002f &&
                  cut.head.y + cut.head.h <= cut.speed.y + 0.0002f,
              "and it closes above the wells, so the rule under it cannot fall across a number");
        check(cut.rev.w > 0.0f && cut.rev.h == cut.head.h && cut.rev.y == cut.head.y,
              "and the rev counter wears that same strip, centred the same way");
        // The two words the driver asked to have moved. What is measured is the label's own line rather than the
        // band it was handed, because a caption centred on the plate above its capsule is the same word at a
        // different height - and the height is the whole of the complaint.
        const Rec::Word* gearWord = written("GEAR");
        const Rec::Word* speedWord = written("SPEED");
        const Rec::Word* digit = written("3", true);  // the gear's own number, not the little one beside a hole
        check(gearWord && digit && gearWord->y > cut.gear.y &&
                  gearWord->y + gearWord->size < cut.gear.y + cut.gear.h &&
                  gearWord->x > cut.gear.x && gearWord->x < cut.gear.x + cut.gear.w,
              "the word GEAR is written inside the capsule the gear stands in");
        // What has to clear the caption is the ink, not the y the host was handed: the overlay lays a line
        // taller than the size it is given, so a figure centred on its y alone sits a quarter of itself low.
        // That is the live frame's complaint exactly - an A standing on the bottom of its capsule with dead
        // space under the word - and it is only visible to a check that works in ink.
        const float capTop = gearWord->y + ui::kInkTop * gearWord->size;
        const float capBot = capTop + ui::kInkCap * gearWord->size;
        const float inkTop = digit->y + ui::kInkTop * cut.digit;
        const float inkBot = inkTop + ui::kInkCap * cut.digit;
        check(inkTop > capBot && inkBot < cut.gear.y + cut.gear.h && inkTop > cut.gear.y,
              "and the number's ink is under the word's, clear of the capsule it is written inside of");
        check((inkTop - capBot) > (cut.gear.y + cut.gear.h - inkBot) * 0.45f &&
                  (cut.gear.y + cut.gear.h - inkBot) > cut.gear.h * 0.06f,
              "and it has room to spare below it, because a mark touching an edge reads as one dropped there");
        check(speedWord && speedWord->y > cut.speed.y &&
                  speedWord->y + speedWord->size < cut.speed.y + cut.speed.h,
              "and SPEED inside the panel the speed stands in");
        check(gearWord && gearWord->y > cut.head.y + cut.head.h &&
                  speedWord && speedWord->y > cut.head.y + cut.head.h,
              "and neither of them is left up in the header strip, which the revs alone now wear");
        // The count is the frame built out of bands, which is what a layer that cannot load the chrome draws.
        // Every hole in the gate is a circle, and a circle made of boxes is a stack of them, so the money a
        // seven-speed costs is paid here rather than on the plate the mod ships with.
        char budget[96];
        std::snprintf(budget, sizeof(budget),
                      "and the whole gauge is %d rectangles a frame, under the 360 this build budgets",
                      g_rec.rects);
        check(g_rec.rects < 360, budget);
        // The same frame on a layer that can load the chrome. A curve is a way of drawing, not a redesign, so
        // everything the band-built frame said and stood on has to hold here too - and the pictures have to be
        // asked for in boxes the size of the shapes they replace, not in ones of their own devising.
        char bands[4096];
        record();
        ui::drawGauge(painter(), h, g, ui::themeFor(h));
        std::snprintf(bands, sizeof(bands), "%s", g_rec.words);
        const float blo = g_rec.lo, bhi = g_rec.hi, bxlo = g_rec.xlo, bxhi = g_rec.xhi;
        const int bandRects = g_rec.rects;
        record();
        bake();
        ui::drawGauge(painter(), h, g, ui::themeFor(h));
        check(g_rec.images > 0, "with the chrome present the plate's curves come in as pictures");
        check(g_rec.bad == 0, "and not one of them is drawn from a lookup that came back empty");
        check(std::strcmp(bands, g_rec.words) == 0, "and the frame still says exactly the same words");
        bool onFrame = g_rec.nsprite > 0;
        for (int i = 0; i < g_rec.nsprite; ++i) {
            const ui::Rect& r = g_rec.sprites[i].box;
            if (r.w <= 0.0f || r.h <= 0.0f) onFrame = false;
            if (r.x < -0.06f || r.y < -0.06f || r.x + r.w > 1.06f || r.y + r.h > 1.06f) onFrame = false;
            if (g_rec.sprites[i].op <= 0.0f || g_rec.sprites[i].op > 1.0f) onFrame = false;
        }
        check(onFrame, "every picture is a real box on the frame, drawn at a real opacity");
        // The gate is one piece of metal rather than a stack of parts that happen to share a colour, and there
        // are two ways for that to come apart: a shape laid down half there deepens every time another lands on
        // it, and a second colour in the block puts a seam back where the two meet. So the shapes standing in
        // the gate's own box are counted, and the hues their file names carry are gathered - a picture has no
        // tint, so the six digits at the end of its name are the only colour it has.
        const ui::Gauge here = ui::gaugeOf(h, g);
        int inGate = 0, halfLaid = 0, hues = 0;
        char hue[4][8];
        bool metalCaps = false, metalBalls = false;
        for (int i = 0; i < g_rec.nsprite; ++i) {
            const ui::Rect& b = g_rec.sprites[i].box;
            if (b.w > here.gate.w || b.h > here.gate.h) continue;  // the plate's frame, not a part of the gate
            const float cx = b.x + b.w * 0.5f, cy = b.y + b.h * 0.5f;
            if (cx < here.gate.x || cx > here.gate.x + here.gate.w) continue;
            if (cy < here.gate.y || cy > here.gate.y + here.gate.h) continue;
            const char* f = g_rec.sprites[i].file;
            ++inGate;
            if (g_rec.sprites[i].op < 0.999f) ++halfLaid;
            if (std::strncmp(f, "lsw-cap", 7) == 0 && std::strstr(f, "-8C909B.")) metalCaps = true;
            if (std::strncmp(f, "lsw-ball", 8) == 0 && std::strstr(f, "-8C909B.")) metalBalls = true;
            const char* dot = std::strrchr(f, '.');
            if (!dot || dot - f < 6) continue;
            bool known = false;
            for (int k = 0; k < hues; ++k)
                if (std::strncmp(hue[k], dot - 6, 6) == 0) known = true;
            if (!known && hues < static_cast<int>(sizeof(hue) / sizeof(hue[0]))) {
                std::memcpy(hue[hues], dot - 6, 6);
                hue[hues][6] = 0;
                ++hues;
            }
        }
        char cast[112];
        std::snprintf(cast, sizeof(cast),
                      "and the %d shapes the gate is built from are cut in %d colours, rails and sockets "
                      "both in its metal", inGate, hues);
        check(inGate > 6 && hues == 2 && metalCaps && metalBalls, cast);
        check(halfLaid == 0,
              "and not one of them is laid down half there, so where two cross the plate cannot show through");
        // A straight run has to be as thick as the tube it joins. Both come off one bake, and the ratios are the
        // tile's own: a corner is 54 pixels of picture around a radius of 40 and throws 14 of light past the
        // tangent, so the band laid over it is 28/54 of that tile; a cap is 108 around a circle 80 across, so
        // its band is 14/54 of the tile. Measuring one of them the way the other is, or converting the margin as
        // though it were a width, leaves a panel's runs a hairline under its own corners - which is the kind of
        // thing a picture shows and a bounding box does not.
        auto curved = [](const char* f) {
            if (std::strncmp(f, "lsw-cor", 7) == 0) return 1;
            return std::strncmp(f, "lsw-ring", 8) == 0 ? 2 : 0;
        };
        auto meets = [](const ui::Rect& a, const ui::Rect& b) {
            const float eps = 1e-5f;
            return a.x <= b.x + b.w + eps && b.x <= a.x + a.w + eps && a.y <= b.y + b.h + eps &&
                   b.y <= a.y + a.h + eps;
        };
        int strips = 0, thick = 0;
        for (int i = 0; i < g_rec.nsprite; ++i) {
            const char* f = g_rec.sprites[i].file;
            const bool lying = std::strncmp(f, "lsw-edgeH-", 10) == 0;
            if (!lying && std::strncmp(f, "lsw-edgeV-", 10) != 0) continue;
            ++strips;
            const ui::Rect& b = g_rec.sprites[i].box;
            for (int j = 0; j < g_rec.nsprite; ++j) {
                const int kind = curved(g_rec.sprites[j].file);
                if (kind == 0) continue;
                const ui::Rect& c = g_rec.sprites[j].box;
                if (!meets(b, c)) continue;  // not a curve this run was laid between
                const float want = (lying ? b.h : b.w) * (kind == 1 ? 54.0f / 28.0f : 54.0f / 14.0f);
                if (std::fabs((lying ? c.h : c.w) - want) < 0.0004f) {
                    ++thick;
                    break;
                }
            }
        }
        char tube[120];
        std::snprintf(tube, sizeof(tube),
                      "and all %d straight runs are as thick as the curve each one joins", thick);
        check(strips > 0 && thick == strips, tube);
        const float drift = 0.06f;  // the light a baked edge throws hangs past the shape it belongs to
        check(g_rec.lo - blo < drift && blo - g_rec.lo < drift && g_rec.hi - bhi < drift &&
                  bhi - g_rec.hi < drift && g_rec.xlo - bxlo < drift && bxlo - g_rec.xlo < drift &&
                  g_rec.xhi - bxhi < drift && bxhi - g_rec.xhi < drift,
              "and the cluster stands on the same ground either way it is drawn");
        char spent[96];
        std::snprintf(spent, sizeof(spent),
                      "the baked frame is %d rectangles and %d pictures, against %d rectangles of bands",
                      g_rec.rects, g_rec.images, bandRects);
        check(g_rec.rects < bandRects, spent);
        char told[96];
        std::snprintf(told, sizeof(told),
                      "and the self-check tells the driver about the %d pictures it counted, not about a "
                      "render it hopes ran",
                      g_rec.images);
        check(ui::curvesBaked() == g_rec.images && g_rec.images > 0, told);
        if (const char* pv = std::getenv("LSW_PREVIEW")) {
            record();
            bake();
            ui::drawGauge(painter(), h, g, ui::themeFor(h));
            previewHtml(pv);
            // And the same plate with the box left to the game, which is the frame the driver photographed:
            // the automatic letter owns the capsule on its own, so its centring is worth being able to see.
            if (const char* pa = std::getenv("LSW_PREVIEW_AUTO")) {
                const bool wasManual = g.manual;
                const sim::Display wasDisplay = g.display;
                g.manual = false;
                g.display = sim::Display::kOff;
                record();
                ui::drawGauge(painter(), h, g, ui::themeFor(h));
                previewHtml(pa);
                g.manual = wasManual;
                g.display = wasDisplay;
            }
        }
        g.display = sim::Display::kNeutral;
        record();
        ui::drawGauge(painter(), h, g, ui::themeFor(h));
        check(sawExactly("N"), "neutral is a letter, not a zero");
        // The recorder went back to a layer that cannot load a file, and the count has to follow it: a driver
        // reading "stacked rectangles" in the menu has to be looking at a frame that really is one.
        check(ui::curvesBaked() == 0, "and a frame with no chrome to ask for reports no pictures");
        g.display = sim::Display::kReverse;
        record();
        ui::drawGauge(painter(), h, g, ui::themeFor(h));
        check(sawExactly("R"), "and so is reverse");
        g.stalled = true;
        g.display = sim::Display::kDigit;
        record();
        ui::drawGauge(painter(), h, g, ui::themeFor(h));
        check(sawExactly("STALLED"), "and a stalled engine says so where the revs were");
        record();
        h.show = false;
        ui::drawGauge(painter(), h, g, ui::themeFor(h));
        check(g_rec.rects == 0 && g_rec.texts == 0, "with the gauge off, not one call is made");
        h.show = true;
    }

    // --- the plate's motion: a shift that is thrown rather than replaced -------------------------------
    {
        cfg::Hud ah;
        ui::Live a = live;
        a.display = sim::Display::kDigit;
        a.gear = 3;
        a.rpm = 3200.0f;
        a.rpmShare = 0.4f;
        a.speed = 20.0f;
        a.nowMs = 1000;
        const ui::Gauge gg = ui::gaugeOf(ah, a);
        const ui::Rect hole3 = ui::gateSlot(gg, 3), hole5 = ui::gateSlot(gg, 5);
        const float cx3 = hole3.x + hole3.w * 0.5f, cy3 = hole3.y + hole3.h * 0.5f;
        const float cx5 = hole5.x + hole5.w * 0.5f, cy5 = hole5.y + hole5.h * 0.5f;
        const float rail = gg.gate.y + gg.gate.h * 0.5f;
        check(hole3.w > 0.0f && hole5.w > 0.0f && cx3 != cx5 && cy3 == cy5,
              "the two gears a throw is measured between are holes there are, in columns apart");
        // The head's centre as it was actually painted. Only the recorder knows that: gateSlot says where a
        // hole is and the plate says where it put the lever, which is the whole thing under test. The lit head
        // is the one disc in the gate cut in the accent rather than in the rail's metal, so its file name
        // picks it out of a frame that also carries seven sockets and a plate's worth of curves.
        const uint32_t lit = ui::themeFor(ah).edge;
        char hue[24];
        std::snprintf(hue, sizeof(hue), "lsw-disc-%02X%02X%02X", (lit >> 16) & 0xFFu, (lit >> 8) & 0xFFu,
                      lit & 0xFFu);
        auto head = [&](int ms, int gear, ui::Rect* out) {
            a.nowMs = ms;
            a.gear = gear;
            record();
            bake();
            ui::drawGauge(painter(), ah, a, ui::themeFor(ah));
            for (int i = 0; i < g_rec.nsprite; ++i) {
                if (std::strstr(g_rec.sprites[i].file, hue) == nullptr) continue;
                const ui::Rect& b = g_rec.sprites[i].box;
                if (b.x + b.w * 0.5f < gg.gate.x || b.x + b.w * 0.5f > gg.gate.x + gg.gate.w) continue;
                *out = b;
                return true;
            }
            return false;
        };
        auto centre = [](const ui::Rect& r) { return ui::Rect{r.x + r.w * 0.5f, r.y + r.h * 0.5f, 0, 0}; };
        // The number a well is printing, read off the frame rather than off the readings it is made from: the
        // largest word standing inside the band is the figure, whatever it happens to say this frame.
        auto figure = [](const ui::Rect& band) {
            int best = -1;
            float size = 0.0f;
            for (int i = 0; i < g_rec.nword; ++i) {
                const Rec::Word& w = g_rec.drawn[i];
                if (w.x < band.x || w.x > band.x + band.w) continue;
                if (w.y < band.y || w.y > band.y + band.h) continue;
                if (w.size <= size) continue;
                size = w.size;
                best = std::atoi(w.s);
            }
            return best;
        };
        // ...settled, then thrown ------------------------------------------------------------------------
        ui::resetGaugeAnim();
        ui::Rect k;
        check(head(1000, 3, &k), "a plate given a clock paints the lever as one of its own pictures");
        ui::Rect p0 = centre(k);
        check(std::fabs(p0.x - cx3) < 0.0006f && std::fabs(p0.y - cy3) < 0.0006f,
              "and the frame it starts on lands it in the hole the gear is in, because nothing has left yet");
        ui::Rect p1 = centre(head(1016, 5, &k) ? k : p0);
        const float left3 = std::hypot(p1.x - cx3, p1.y - cy3), short5 = std::hypot(p1.x - cx5, p1.y - cy5);
        check(left3 < 0.0004f && short5 > 0.0008f,
              "the frame a change is seen on still paints the old hole rather than teleporting into the new one");
        ui::Rect p2 = centre(head(1060, 5, &k) ? k : p1);
        const bool onCol = std::fabs(p2.x - cx3) < 0.0006f || std::fabs(p2.x - cx5) < 0.0006f;
        const bool onRail = std::fabs(p2.y - rail) < 0.0006f;
        check((onCol || onRail) && p2.y - cy3 > 0.0015f &&
                  std::hypot(p2.x - cx3, p2.y - cy3) > 0.0008f &&
                  std::hypot(p2.x - cx5, p2.y - cy5) > 0.0008f,
              "and mid-throw it is on a rail and down out of the row the two holes share, which is the only way "
              "across a gate that has one cross rail and a hole per pair");
        ui::Rect p3 = centre(head(1166, 5, &k) ? k : p2);
        check(std::fabs(p3.x - cx5) < 0.0004f && std::fabs(p3.y - cy5) < 0.0004f,
              "and a sixth of a second after the change it is seated in the new hole, so the plate is never "
              "still moving when the car has long since arrived");
        // The gate has to stay one piece of machined metal while any of this is happening: the throw is a lever
        // painted in a different place, not a second set of shapes laid over the first.
        int hues = 0, halfLaid = 0;
        char seen[4][8];
        for (int i = 0; i < g_rec.nsprite; ++i) {
            const ui::Rect& b = g_rec.sprites[i].box;
            if (b.w > gg.gate.w || b.h > gg.gate.h) continue;  // the plate's own frame, not a part of the gate
            const float cx = b.x + b.w * 0.5f, cy = b.y + b.h * 0.5f;
            if (cx < gg.gate.x || cx > gg.gate.x + gg.gate.w) continue;
            if (cy < gg.gate.y || cy > gg.gate.y + gg.gate.h) continue;
            const char* f = g_rec.sprites[i].file;
            if (g_rec.sprites[i].op < 0.999f) ++halfLaid;
            const char* dot = std::strrchr(f, '.');
            if (!dot || dot - f < 6) continue;
            bool known = false;
            for (int k2 = 0; k2 < hues; ++k2)
                if (std::strncmp(seen[k2], dot - 6, 6) == 0) known = true;
            if (!known && hues < 4) {
                std::memcpy(seen[hues], dot - 6, 6);
                seen[hues][6] = 0;
                ++hues;
            }
        }
        check(hues == 2 && halfLaid == 0,
              "and a frame caught mid-throw is still the gate's two colours with nothing laid half there");
        // A second change, asked for while the first is still in the air. The frame that sees it has to paint
        // the head exactly where the last one put it: a throw that restarted from the hole being left would
        // drag the lever backwards through a gear the driver never held, which is the one way an animation of
        // a shifter can lie about a shift.
        ui::resetGaugeAnim();
        head(2000, 2, &k);
        const ui::Rect was = centre(k);
        head(2016, 4, &k);
        ui::Rect held = centre(k);
        head(2166, 4, &k);
        ui::Rect now = centre(k);
        const float dHeld = std::hypot(held.x - was.x, held.y - was.y);
        const float dNow = std::hypot(now.x - held.x, now.y - held.y);
        check(dHeld < 0.0004f && dNow > 0.0008f,
              "the frame a change is first seen on still shows where the lever was, and the next one moves");
        // ...the figure punched --------------------------------------------------------------------------
        ui::resetGaugeAnim();
        a.nowMs = 3000;
        a.gear = 5;
        record();
        bake();
        ui::drawGauge(painter(), ah, a, ui::themeFor(ah));
        const Rec::Word* s5 = written("5", true);
        const float settled = s5 ? s5->size : 0.0f;
        a.gear = 6;
        a.nowMs = 3016;
        record();
        bake();
        ui::drawGauge(painter(), ah, a, ui::themeFor(ah));
        const Rec::Word* p6 = written("6", true);
        check(settled > 0.0f && p6 && p6->size > settled * 1.08f,
              "the gear figure is struck oversized in the frame it changes in, so a shift shows up in the eye");
        a.nowMs = 3200;
        record();
        bake();
        ui::drawGauge(painter(), ah, a, ui::themeFor(ah));
        const Rec::Word* q6 = written("6", true);
        check(q6 && std::fabs(q6->size - settled) < 0.00002f,
              "and back to the settled size inside a fifth of a second, no bigger than the capsule it is in");
        // ...the revs and the road speed winding on ------------------------------------------------------
        ui::resetGaugeAnim();
        a.nowMs = 4000;
        a.gear = 6;
        a.rpm = 3200.0f;
        a.rpmShare = 0.4f;
        a.speed = 20.0f;
        record();
        bake();
        ui::drawGauge(painter(), ah, a, ui::themeFor(ah));
        check(figure(gg.rev) == 3200 && figure(gg.speed) == 45,
              "a plate that has been standing prints the revs and the speed it is standing on");
        a.nowMs = 4016;
        a.rpm = 7600.0f;
        a.rpmShare = 0.95f;
        a.speed = 60.0f;
        record();
        bake();
        ui::drawGauge(painter(), ah, a, ui::themeFor(ah));
        const int rev1 = figure(gg.rev), mph1 = figure(gg.speed);
        char trail[112];
        std::snprintf(trail, sizeof(trail),
                      "one frame after the engine climbs to 7600 and the car to 134 the dial is on %d and the "
                      "speed well on %d, between what it was and what it is", rev1, mph1);
        check(rev1 > 3200 && rev1 < 7600 && mph1 > 45 && mph1 < 134, trail);
        a.nowMs = 4420;
        record();
        bake();
        ui::drawGauge(painter(), ah, a, ui::themeFor(ah));
        check(figure(gg.rev) == 7600 && figure(gg.speed) == 134,
              "and both are the car's own numbers again inside half a second, which is all the motion costs");
        // ...and the two ways of being drawn as the readings stand ----------------------------------------
        // A caller that hands no clock, a driver who switched the motion off, and a frame that arrives long
        // after the plate was last painted all have to come out the same way: no half-finished change left
        // standing on the screen, and nothing a rig has to run a clock behind in order to measure a shape.
        ui::resetGaugeAnim();
        a.nowMs = 5000;
        a.gear = 1;
        head(5000, 1, &k);
        a.gear = 7;
        a.nowMs = 0;
        head(0, 7, &k);
        ui::Rect off = centre(k);
        const ui::Rect hole7 = ui::gateSlot(gg, 7);
        check(std::fabs(off.x - (hole7.x + hole7.w * 0.5f)) < 0.0004f &&
                  std::fabs(off.y - (hole7.y + hole7.h * 0.5f)) < 0.0004f,
              "a plate given no clock at all is drawn on its readings, which is what every rig here has been");
        a.nowMs = 6000;
        a.gear = 2;
        head(6000, 2, &k);
        a.gear = 4;
        head(9000, 4, &k);
        ui::Rect hitch = centre(k);
        const ui::Rect hole4 = ui::gateSlot(gg, 4);
        check(std::fabs(hitch.x - (hole4.x + hole4.w * 0.5f)) < 0.0004f &&
                  std::fabs(hitch.y - (hole4.y + hole4.h * 0.5f)) < 0.0004f,
              "and one that comes back after the plate was off finishes nothing it was not there for");
        ah.anim = false;
        a.nowMs = 10000;
        head(10000, 6, &k);
        a.nowMs = 10016;
        head(10016, 3, &k);
        ui::Rect plain = centre(k);
        check(std::fabs(plain.x - cx3) < 0.0004f && std::fabs(plain.y - cy3) < 0.0004f,
              "and with shift animation off a moving clock still paints the settled plate, frame for frame");
        a.rpm = 3200.0f;
        a.rpmShare = 0.4f;
        a.speed = 20.0f;
        a.nowMs = 10032;
        record();
        bake();
        ui::drawGauge(painter(), ah, a, ui::themeFor(ah));
        check(figure(gg.rev) == 3200 && figure(gg.speed) == 45,
              "so the revs and the speed come back exactly as the car has them, with nothing trailed");
        ui::resetGaugeAnim();
    }

    // --- an overlay that cannot do everything ----------------------------------------------------------
    {
        float t = 6.0f;
        menu.setSection(ui::Section::kTransmission);
        t += 0.016f;
        menu.step(t, ui::Keys{}, nopad, nokeys, live);
        ui::Painter bare;
        bare.ctx = &g_rec;
        record();
        menu.draw(bare);
        check(g_rec.rects == 0 && g_rec.texts == 0,
              "a build whose overlay calls are missing draws nothing, and does not fall over");
        ui::Painter noWidth = painter();
        noWidth.width = nullptr;
        record();
        menu.draw(noWidth);
        check(g_rec.texts > 0, "and one that cannot measure a string still writes the rows out");
        ui::Painter noText = painter();
        noText.text = nullptr;
        record();
        menu.draw(noText);
        check(g_rec.texts == 0 && g_rec.rects > 0,
              "and one that cannot write at all still lays the panel down");
    }

    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
