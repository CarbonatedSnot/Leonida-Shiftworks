#include "lsw_ui.h"

#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace lsw::ui {
namespace {

// A menu round is a screen the driver is reading, not a search that runs forever: after this the
// row comes back on its own so a held control cannot be left half-probed (§11).
constexpr int kCaptureMs = 12000;
constexpr int kEsc = 0x1B;
constexpr int kBack = 0x08;
#define NELEMS(a) static_cast<int>(sizeof(a) / sizeof(a[0]))

constexpr float clampF(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Twelve rows, evenly spaced, and the height they have to be so the last one still sits inside the
// panel rather than running past its bottom.
constexpr float kRowGap = 0.006f;
float rowHeight(float contentH) {
    return contentH > 0.0f ? (contentH - kRowGap * (kVisibleRows - 1)) / kVisibleRows : 0.0f;
}

// Which function, if any, already has this chord on this device. takenBy answers yes or no; the
// screen has to say which one it collides with.
bool ownerOf(const input::Map& map, const input::Chord& c, bool forPad, input::Fn& out) {
    for (int i = 0; i < static_cast<int>(input::Fn::kCount); ++i) {
        const input::Fn f = static_cast<input::Fn>(i);
        const input::Chord& has = forPad ? map.bind(f).pad : map.bind(f).kb;
        if (input::sameChord(has, c)) {
            out = f;
            return true;
        }
    }
    return false;
}

float textWidth(const char* s, float size) {
    // A rough share of the frame, for the rows where the painter cannot say: about half an
    // em per character, which is what the overlay's font measures.
    int n = 0;
    for (; s && *s; ++s) ++n;
    return static_cast<float>(n) * size * 0.5f;
}

void fill(const Painter& p, const Rect& r, uint32_t argb) {
    if (p.rect && r.w > 0 && r.h > 0) p.rect(p.ctx, r, argb);
}
// --- rounded corners ------------------------------------------------------------------------------
// What a curve costs when the host has no arcs: the body of the shape in one box, and a few rows over each end
// whose inset follows the arc. Four bands is enough at these sizes to read as a curve and cheap enough to draw
// every frame. Worth the calls because the game's own HUD plates are rounded, and the square ones are what made
// this look like a menu parked on the screen.
//
// This is the fallback. Where the mod's own pictures can be loaded - the chrome block below, and the twenty shapes
// tools/make-chrome.py bakes - the same silhouette arrives as an anti-aliased image instead of a staircase, and the
// callers ask for that first.
//
// The radius is given vertically and converted, because the two axes are shares of the same frame and a frame
// is wider than it is tall: the same number of shares curves further across the screen than down it. Measured
// off the 1919x1079 frame the gauge was laid out against.
constexpr float kAspect = 1919.0f / 1079.0f;
// How many bands a corner is cut into. Five is the point where the steps stop being visible at the sizes on
// this plate: fewer and a corner reads as a staircase, more and it is boxes for a difference nobody sees.
constexpr int kCornerBands = 5;
// One radius for the plate and its bars, a slightly larger one for a screen the driver sits in. Both are
// generous: a small radius on a shape this big reads as a cut corner, and the whole interface is meant to
// look like it was moulded rather than cropped.
constexpr float kPlateCorner = 0.0180f;
constexpr float kMenuCorner = 0.0220f;

void roundFill(const Painter& p, const Rect& r, uint32_t argb, float ry) {
    if (r.w <= 0 || r.h <= 0) return;
    float rx = ry / kAspect;
    if (rx > r.w * 0.5f) rx = r.w * 0.5f;
    if (ry > r.h * 0.5f) ry = r.h * 0.5f;
    if (rx < 1e-4f || ry < 1e-4f) {
        fill(p, r, argb);
        return;
    }
    const float band = ry / static_cast<float>(kCornerBands);
    if (r.h > 2.0f * ry) fill(p, Rect{r.x, r.y + ry, r.w, r.h - 2.0f * ry}, argb);
    for (int i = 0; i < kCornerBands; ++i) {
        // The middle of the band, measured from the arc's centre: the outermost row is the most cut back.
        const float v = 1.0f - (static_cast<float>(i) + 0.5f) / static_cast<float>(kCornerBands);
        const float inset = rx * (1.0f - std::sqrt(1.0f - v * v));
        const float w = r.w - 2.0f * inset;
        if (w <= 0.0f) continue;
        fill(p, Rect{r.x + inset, r.y + i * band, w, band}, argb);
        fill(p, Rect{r.x + inset, r.y + r.h - (i + 1) * band, w, band}, argb);
    }
}
// A rounded shape with an edge: the border is the same silhouette a line-thicker larger, with the body laid
// over it. Four straight lines around a rounded body would only put the corners back.
void roundPanel(const Painter& p, const Rect& r, uint32_t back, uint32_t edge, float thick, float ry) {
    roundFill(p, r, edge, ry);
    const Rect inner{r.x + thick, r.y + thick, r.w - 2.0f * thick, r.h - 2.0f * thick};
    roundFill(p, inner, back, ry > thick ? ry - thick : ry);
}
// Stated up here because the helpers that place a mark are written above the ones that draw it: a caption
// has to know what drawing a line of text costs before it decides where the line goes.
void label(const Painter&, float, float, float, Align, const char*, uint32_t);
void labelBold(const Painter&, float, float, float, Align, const char*, uint32_t);
// A disc, which is what a knob is. Built the only way this overlay allows: bands whose half-width follows the
// circle. The band count is the resolution of that circle - nine is enough for a mark a few pixels across,
// fifteen is what the knob needs before its edge stops reading as the corners of a box.
void discFill(const Painter& p, float cx, float cy, float side, uint32_t argb, int bands) {
    const float ry = side * 0.5f;
    if (ry <= 0.0f || bands < 1) return;
    const float rx = ry / kAspect;
    const float step = side / static_cast<float>(bands);
    for (int i = 0; i < bands; ++i) {
        const float t = ((static_cast<float>(i) + 0.5f) * step - ry) / ry;  // the band's middle, -1..1
        if (t <= -1.0f || t >= 1.0f) continue;
        const float half = rx * std::sqrt(1.0f - t * t);
        fill(p, Rect{cx - half, cy - ry + static_cast<float>(i) * step, half * 2.0f, step}, argb);
    }
}
// Two of the driver's colours, blended. The overlay has no gradients, so the only way a tach goes from the
// cyan at the bottom of its travel to the pink at the top without being one flat colour is for something to
// work out what the colour in between is. The alpha of the result is the first colour's: a dim accent stays
// dim when it is blended, so a mix of two translucent inks does not come out opaque.
uint32_t mixc(uint32_t from, uint32_t to, float at) {
    if (at <= 0.0f) return from;
    if (at >= 1.0f) return to;
    const auto part = [&](int shift) {
        const float a = static_cast<float>((from >> shift) & 0xFFu);
        const float b = static_cast<float>((to >> shift) & 0xFFu);
        return static_cast<uint32_t>(a + (b - a) * at + 0.5f) << shift;
    };
    return (from & 0xFF000000u) | part(16) | part(8) | part(0);
}
// A colour with its own opacity forced on it, for marks that are the same hue as an accent and only differ
// in how loudly they are shouting.
uint32_t inkWith(uint32_t argb, uint32_t alpha) {
    return (alpha << 24) | (argb & 0x00FFFFFFu);
}
// A plate with a neon edge on it, and the light that edge throws. Three passes of the same silhouette at
// three sizes: a larger, dim copy for the glow, the frame itself, and the body laid over the middle of the
// frame. A border has to be an outer shape with an inner one on top of it, and a glow has to be a third
// shape bigger than both, because a band is the only thing drawRect can make. Which is why this is the
// fallback: where the mod's own pictures are available, plateFrame, pillPanel and capsuleFill replace the
// curve with one that has no steps in it at all.
void neonPanel(const Painter& p, const Rect& r, uint32_t back, uint32_t edge, float thick, float ry,
               float glow, uint32_t glowAlpha) {
    if (glow > 0.0f) {
        const float across = glow / kAspect;
        roundFill(p, Rect{r.x - across, r.y - glow, r.w + 2.0f * across, r.h + 2.0f * glow},
                  inkWith(edge, glowAlpha), ry + glow);
    }
    roundFill(p, r, edge, ry);
    roundFill(p, Rect{r.x + thick, r.y + thick, r.w - 2.0f * thick, r.h - 2.0f * thick}, back,
              ry > thick ? ry - thick : ry);
}
// --- the baked chrome ---------------------------------------------------------------------------
// Everything above this line builds a curve out of stacked rectangles, because that is all an overlay with
// one primitive can do. This is how the layer stops doing it.
//
// ViceHook 0.3.3 exports createTexture and drawImage next to drawRect, and a PNG is the only thing on that
// list that arrives at the screen with an anti-aliased edge already on it. tools/make-chrome.py rasterises
// the curves this interface is made of - the plate's frame, the pills a figure sits in, a bar's ends, the
// shifter's knob and its holes - at eight times the size they are drawn at, and the overlay stretches the
// picture. They are baked in the eight colours kPalette offers because drawImage has no tint: a magenta rail
// and a cyan rail are two files, not one file and a colour.
//
// Every helper here answers false when its sprites are not there - a layer with no image path, a folder that
// never got deployed, a colour off the palette, or the driver's own [hud] chrome = 0 - and the caller draws
// the band-built shape from above instead. So the plate is readable either way and the smooth one is an
// upgrade rather than a dependency. Whether 0.3.3 composites a PNG's alpha rather than painting its box is
// not something a host test can settle; the self-check screen says which of the two the frame is using.

// The generator's own proportions, as fractions of the shape they are baked around. A tile is the shape plus
// the light around it, and the neon tube is a twentieth of the radius it runs along - one screen pixel at the
// size the plate is baked at, which is the weight the reference's borders are drawn with.
constexpr float kChromeTile = 54.0f / 40.0f;   // (radius + bleed) over radius
constexpr float kChromeLine = 2.0f / 40.0f;    // the tube, as a fraction of the shape's radius
constexpr float kPlateBleed = 14.0f / 167.0f;  // the plate's frame, as a fraction of its own height

// A sprite's texture, or -1. Kept apart from drawing it so a shape can ask for every piece it needs before it
// commits any of them to the frame: half a pill is worse than a band-built one.
int chromeId(const Painter& p, const char* kind, uint32_t argb) {
    return p.chrome && p.image ? p.chrome(p.ctx, kind, argb) : -1;
}
// What the plate's most recent frame did, rather than what the session has managed in total: on screen, a host
// that will not composite a PNG and a mod that never asked for one look identical, and the only way to tell them
// apart from the driver's seat is a line that says which of the two is on the screen right now.
static int g_bakedThisFrame = 0;
static int g_bakedGauge = 0;
void chromeDraw(const Painter& p, int id, uint32_t argb, const Rect& box) {
    // A panel whose width is exactly twice its radius has no straight run along the top for a strip to cover,
    // and a strip of no length is nothing to stretch a picture over.
    if (id < 0 || box.w <= 0.0f || box.h <= 0.0f) return;
    ++g_bakedThisFrame;
    // The colour's own alpha is the picture's opacity, so a dim sprite and a dim rectangle are written the
    // same way and nothing about how loud a mark is has to be kept in two places.
    p.image(p.ctx, id, box, static_cast<float>((argb >> 24) & 0xFFu) / 255.0f);
}
// Distances are shares of the window, and a share of x covers less ground than a share of y. Every tile the
// chrome bakes is square in pixels, so a radius is stated once in the units it was baked in - down the screen
// - and converted here wherever it is laid along x.
constexpr float across(float down) { return down / kAspect; }
// The box a whole or half round mark is drawn into. `side` is measured down the screen and converted, because
// a frame is wider than it is tall and the same number of shares across would turn the circle into an
// ellipse. cx, cy is the curve's centre, which is also where a straight body takes over from it.
Rect tileBox(float cx, float cy, float side) {
    const float ax = across(side);
    return Rect{cx - ax * 0.5f, cy - side * 0.5f, ax, side};
}
// And the box for a quarter of one, which is the same tile with the centre at its corner instead of its
// middle: a panel's corner is where the arc's two tangent lines meet, and the tile reaches outward from
// there by exactly as far as the light does.
Rect cornerBox(float cx, float cy, float side, bool left, bool top) {
    const float ax = across(side);
    return Rect{left ? cx - ax : cx, top ? cy - side : cy, ax, side};
}
// A filled rounded rect with no staircase in it: four solid quarter tiles and three rectangles. The tiles are
// baked around the same radius as the outline's and placed the same way, so a body sits under a baked border
// with the two curves agreeing. Without them the inside of a panel keeps the corners the border was baked to
// get rid of, and a notch just inside a neon line is exactly what an eye trained on the game's own HUD reads.
bool solidPanel(const Painter& p, const Rect& r, uint32_t argb, float rad) {
    const float rx = across(rad);
    if (r.w <= 0.0f || r.h <= 0.0f || rad <= 0.0f) return false;
    // The tiles are squares set at the rect's four corners, so a box narrower than two of them has nowhere to
    // put one; that shape is a strip, and a strip is drawn by its own code.
    if (r.w < rx * 2.0f || r.h < rad * 2.0f) return false;
    const int tl = chromeId(p, "solTL", argb);
    const int tr = chromeId(p, "solTR", argb);
    const int bl = chromeId(p, "solBL", argb);
    const int br = chromeId(p, "solBR", argb);
    if (tl < 0 || tr < 0 || bl < 0 || br < 0) return false;
    const float side = rad * kChromeTile;
    const float lx = r.x + rx, rt = r.x + r.w - rx;
    chromeDraw(p, tl, argb, cornerBox(lx, r.y + rad, side, true, true));
    chromeDraw(p, tr, argb, cornerBox(rt, r.y + rad, side, false, true));
    chromeDraw(p, bl, argb, cornerBox(lx, r.y + r.h - rad, side, true, false));
    chromeDraw(p, br, argb, cornerBox(rt, r.y + r.h - rad, side, false, false));
    fill(p, Rect{lx, r.y, rt - lx, rad}, argb);
    fill(p, Rect{lx, r.y + r.h - rad, rt - lx, rad}, argb);
    fill(p, Rect{r.x, r.y + rad, r.w, r.h - 2.0f * rad}, argb);
    return true;
}
// A bar of any length that ends in true semicircles: two baked ends with a plain rectangle of the same
// colour between them. `r` is the whole bar, ends included, standing or lying - the overlay cannot rotate a
// picture, which is why a standing bar is baked its own caps.
//
// `matte` asks for the ends with no light thrown off them, which is the shape the gate is cut from. Two sets
// exist because a neon bar and a machined rail are not the same object: the first is allowed to bloom past its
// own edge and the second may not, since a rail that blooms over the socket it runs through paints a ring of a
// third colour around it. A matte end has no tube in it either, so it can be drawn narrower than six pixels.
bool capsuleFill(const Painter& p, const Rect& r, uint32_t argb, bool matte = false) {
    const bool up = r.h > r.w;
    const float thick = up ? r.w * kAspect : r.h;
    const float half = up ? thick * 0.5f : across(thick) * 0.5f;
    const float run = up ? r.h : r.w;
    if (thick <= 0.0f || run <= half * 2.0f) return false;
    // Below about six pixels across, the tile's own neon tube is thicker than the bar it caps: the picture
    // would be a smear where a rectangle is a line. Those marks - a needle, a slash - stay drawn. A matte end
    // is all body and no tube, so it holds together down to the size a rail actually is.
    if (thick < (matte ? 0.0022f : 0.006f)) return false;
    const int a = chromeId(p, matte ? (up ? "capB" : "capL") : (up ? "fillB" : "fillL"), argb);
    const int b = chromeId(p, matte ? (up ? "capT" : "capR") : (up ? "fillT" : "fillR"), argb);
    if (a < 0 || b < 0) return false;
    const float side = thick * kChromeTile;
    const float cx = r.x + r.w * 0.5f;
    if (up) {
        chromeDraw(p, a, argb, tileBox(cx, r.y + r.h - half, side));
        chromeDraw(p, b, argb, tileBox(cx, r.y + half, side));
        fill(p, Rect{r.x, r.y + half, r.w, run - half * 2.0f}, argb);
    } else {
        chromeDraw(p, a, argb, tileBox(r.x + half, r.y + r.h * 0.5f, side));
        chromeDraw(p, b, argb, tileBox(r.x + r.w - half, r.y + r.h * 0.5f, side));
        fill(p, Rect{r.x + half, r.y, run - half * 2.0f, r.h}, argb);
    }
    return true;
}
// The well a figure sits in: a pill with a body inside it. The same pieces as a lit bar, twice over - the
// body filled with the plate colour pushed down, the outline in an accent - and the fill laid first so the
// tube sits on top of it, which is how the reference's panels read.
bool pillPanel(const Painter& p, const Rect& r, uint32_t back, uint32_t edge) {
    const bool up = r.h > r.w;
    const float thick = up ? r.w * kAspect : r.h;
    const float half = up ? thick * 0.5f : across(thick) * 0.5f;
    const float run = up ? r.h : r.w;
    if (thick <= 0.0f || run < half * 2.0f) return false;
    const int fa = chromeId(p, up ? "fillB" : "fillL", back);
    const int fb = chromeId(p, up ? "fillT" : "fillR", back);
    const int ra = chromeId(p, up ? "ringB" : "ringL", edge);
    const int rb = chromeId(p, up ? "ringT" : "ringR", edge);
    // The straight runs come from the same baked tube the caps do. Laying them down as rectangles was the
    // mistake: a pill's thickness is two radii, so a tube measured as a tenth of it is twice the width of the
    // arc it joins, and what the driver sees is a fat bar with a thin curve between two of them.
    const int ev = chromeId(p, up ? "edgeV" : "edgeH", edge);
    if (fa < 0 || fb < 0 || ra < 0 || rb < 0 || ev < 0) return false;
    const float rad = thick * 0.5f;             // the cap's radius, which is half of what the pill is wide
    // A round tile is baked around the whole circle: 108 pixels of picture for a shape 80 across. So the box a
    // cap is drawn into is measured off the diameter, and the light it hangs past the edge is the leftover.
    const float side = thick * kChromeTile;
    const float bb = side * 0.5f - rad;         // how far that light hangs past the edge, measured down
    const float bt = across(bb);                // ... and across, which is how a standing run is wide
    const float cx = r.x + r.w * 0.5f;
    const float body = run - half * 2.0f;
    if (up) {
        chromeDraw(p, fa, back, tileBox(cx, r.y + r.h - half, side));
        chromeDraw(p, fb, back, tileBox(cx, r.y + half, side));
        fill(p, Rect{r.x, r.y + half, r.w, body}, back);
        chromeDraw(p, ra, edge, tileBox(cx, r.y + r.h - half, side));
        chromeDraw(p, rb, edge, tileBox(cx, r.y + half, side));
        chromeDraw(p, ev, edge, Rect{r.x - bt, r.y + half, 2.0f * bt, body});
        chromeDraw(p, ev, edge, Rect{r.x + r.w - bt, r.y + half, 2.0f * bt, body});
    } else {
        chromeDraw(p, fa, back, tileBox(r.x + half, r.y + r.h * 0.5f, side));
        chromeDraw(p, fb, back, tileBox(r.x + r.w - half, r.y + r.h * 0.5f, side));
        fill(p, Rect{r.x + half, r.y, body, r.h}, back);
        chromeDraw(p, ra, edge, tileBox(r.x + half, r.y + r.h * 0.5f, side));
        chromeDraw(p, rb, edge, tileBox(r.x + r.w - half, r.y + r.h * 0.5f, side));
        chromeDraw(p, ev, edge, Rect{r.x + half, r.y - bb, body, 2.0f * bb});
        chromeDraw(p, ev, edge, Rect{r.x + half, r.y + r.h - bb, body, 2.0f * bb});
    }
    return true;
}
// A rounded outline with nothing inside it: four corner tiles and four strips. This is half of `neonRect`, and
// it is on its own because a plate carries a second line just inside its border - the reference's hairline,
// which is a ring and not a panel, and would otherwise lay a filled box over the body it is meant to sit on.
bool neonRing(const Painter& p, const Rect& r, uint32_t edge, float rad) {
    const float rx = across(rad);
    if (r.w <= 0.0f || r.h <= 0.0f || rad <= 0.0f) return false;
    if (r.w < rx * 2.0f || r.h < rad * 2.0f) return false;
    int id[6];
    id[0] = chromeId(p, "corTL", edge);
    id[1] = chromeId(p, "corTR", edge);
    id[2] = chromeId(p, "corBL", edge);
    id[3] = chromeId(p, "corBR", edge);
    id[4] = chromeId(p, "edgeH", edge);
    id[5] = chromeId(p, "edgeV", edge);
    for (int i = 0; i < 6; ++i)
        if (id[i] < 0) return false;
    const float side = rad * kChromeTile;
    const float bt = across(side - rad);   // the tile's light, measured across - what a standing edge is wide by
    const float bb = side - rad;           // ... and the same margin measured down, which a lying one is tall by
    chromeDraw(p, id[0], edge, cornerBox(r.x + rx, r.y + rad, side, true, true));
    chromeDraw(p, id[1], edge, cornerBox(r.x + r.w - rx, r.y + rad, side, false, true));
    chromeDraw(p, id[2], edge, cornerBox(r.x + rx, r.y + r.h - rad, side, true, false));
    chromeDraw(p, id[3], edge, cornerBox(r.x + r.w - rx, r.y + r.h - rad, side, false, false));
    // A lying edge keeps its thickness down the screen, which is the axis the tile was baked on: the same
    // margin the corners throw, not that margin converted across. Converting it here is what left the straight
    // runs of a panel a hairline and its corners a tube.
    chromeDraw(p, id[4], edge, Rect{r.x + rx, r.y - bb, r.w - 2.0f * rx, 2.0f * bb});
    chromeDraw(p, id[4], edge, Rect{r.x + rx, r.y + r.h - bb, r.w - 2.0f * rx, 2.0f * bb});
    chromeDraw(p, id[5], edge, Rect{r.x - bt, r.y + rad, 2.0f * bt, r.h - 2.0f * rad});
    chromeDraw(p, id[5], edge, Rect{r.x + r.w - bt, r.y + rad, 2.0f * bt, r.h - 2.0f * rad});
    return true;
}
// A big panel with a rounded, lit border: the ring above and a body inside it. This is what a shape whose size
// changes is made with - the menu's frame, the self-check card - where one baked picture would have to be
// re-baked for every window. The strips pull along their length without bending, because the light off a
// straight edge only ever varies across it. A box exactly twice its own radius wide has no straight run left
// between its corners, and that is fine rather than broken: the two quarters on a side meet on the middle and
// fill each other's missing half, so a standing pill comes out of the same six files as a panel does.
bool neonRect(const Painter& p, const Rect& r, uint32_t back, uint32_t edge, float rad) {
    const float rx = across(rad);
    if (r.w <= 0.0f || r.h <= 0.0f || rad <= 0.0f) return false;
    if (r.w < rx * 2.0f || r.h < rad * 2.0f) return false;
    if (chromeId(p, "corTL", edge) < 0 || chromeId(p, "edgeH", edge) < 0 ||
        chromeId(p, "edgeV", edge) < 0)
        return false;
    // The body first, kept inside the tube, and baked like the tube is: a fill made of bands would put the
    // staircase back on the inside of a border that was drawn to be free of one.
    const float th = rad * kChromeLine, thx = across(th);
    const float ir = rad > th ? rad - th : rad;
    const Rect inner{r.x + thx, r.y + th, r.w - 2.0f * thx, r.h - 2.0f * th};
    if (!solidPanel(p, inner, back, ir)) roundFill(p, inner, back, ir);
    return neonRing(p, r, edge, rad);
}
// The cluster's own frame, which is the one shape baked whole: the plate is the minimap's size, so its aspect
// never changes, and a single picture of it is both smoother and cheaper than eight pieces. The file is a ring
// with its middle left clear, so the plate's colour goes down first - inset under the tube, because a fill that
// reached the rect's own corners would put squares outside the curve it is meant to be inside, and filled with
// solid tiles rather than bands, because the middle of a panel is the part a staircase shows worst on.
constexpr float kPlateRound = 48.0f / 167.0f;  // the corner the frame was baked with, off its own height
bool plateFrame(const Painter& p, const Rect& r, uint32_t back, uint32_t edge) {
    const int id = chromeId(p, "plate", edge);
    if (id < 0) return false;
    const float by = r.h * kPlateBleed, bx = across(by);
    const float th = r.h * 0.5f * kChromeLine, thx = across(th);
    const float ir = r.h * kPlateRound > th ? r.h * kPlateRound - th : r.h * kPlateRound;
    const Rect inner{r.x + thx, r.y + th, r.w - 2.0f * thx, r.h - 2.0f * th};
    if (!solidPanel(p, inner, back, ir)) roundFill(p, inner, back, ir);
    chromeDraw(p, id, edge, Rect{r.x - bx, r.y - by, r.w + 2.0f * bx, r.h + 2.0f * by});
    return true;
}
// A round mark: the knob, and the hole it drops into. `matte` is the same question capsuleFill asks - lit and
// throwing, or machined and flat - and the two sets are the same tile at the same centre, so a socket and the
// rail running through it agree on the curve they meet on.
bool discSprite(const Painter& p, float cx, float cy, float side, uint32_t argb, bool matte = false) {
    const int id = chromeId(p, matte ? "ball" : "disc", argb);
    if (id < 0) return false;
    chromeDraw(p, id, argb, tileBox(cx, cy, side * kChromeTile));
    return true;
}
void label(const Painter& p, float x, float y, float size, Align a, const char* s, uint32_t argb) {
    if (p.text && s && *s) p.text(p.ctx, x, y, size, a, s, argb);
}
// The same string printed twice a hair apart, which is the only weight this layer has: the game's face
// cannot be switched for a bolder one - drawTextFont is an 0.11 function this build does not carry - and the
// numerals the reference is written in are heavy. Two prints an arm's breadth apart put the stroke back.
void labelBold(const Painter& p, float x, float y, float size, Align a, const char* s, uint32_t argb) {
    const float nudge = size * 0.030f;
    label(p, x + nudge, y, size, a, s, argb);
    label(p, x, y, size, a, s, argb);
}
// The overlay's drawText is given the top of the line, not its baseline, so a mark placed by a band has to be
// centred in it by hand. It also lays a line taller than the size it is handed - see ui::kInkTop and
// ui::kInkCap, measured off a live frame at three sizes - so centring a box of `size` leaves the ink about a
// quarter of itself low, which on the gear capsule is the difference between a letter with air around it and
// one standing on the capsule's bottom edge. The mark's own ink is centred instead of its line box.
float lineTop(const Rect& band, float size) {
    return band.y + band.h * 0.5f - (kInkTop + kInkCap * 0.5f) * size;
}
float wof(const Painter& p, const char* s, float size) {
    return p.width ? p.width(p.ctx, s, size) : textWidth(s, size);
}

// --- what each field is, and what it can be set to ---------------------------------------------

struct Entry {
    F f;
    Kind kind;
    Unit unit;
    const char* label;
    const char* hint;
    float lo, hi, inc;
};

#define NUM(field, unit, lo, hi, step, text, help) \
    { F::field, Kind::kNumber, unit, text, help, lo, hi, step }
#define SW(field, text, help) \
    { F::field, Kind::kToggle, Unit::kPlain, text, help, 0, 1, 1 }
#define LST(field, text, help) \
    { F::field, Kind::kList, Unit::kPlain, text, help, 0, 0, 1 }
#define COL(field, text, help) \
    { F::field, Kind::kColor, Unit::kPlain, text, help, 0, 0, 1 }
#define ACT(field, text, help) \
    { F::field, Kind::kAction, Unit::kPlain, text, help, 0, 0, 1 }
#define TXT(field, text, help) \
    { F::field, Kind::kText, Unit::kPlain, text, help, 0, 0, 1 }

const Entry kEntries[] = {
    // transmission
    NUM(kShiftDelay, Unit::kMs, 0, 600, 10, "shift delay",
        "how long the box stays empty between two gears"),
    NUM(kGearLimit, Unit::kGears, 2, 10, 1, "highest gear",
        "never offer more gears than this, whatever the car has"),
    SW(kSequential, "sequential only",
       "one gear at a time: the direct gear buttons are ignored"),
    SW(kAllowReverse, "allow reverse", "let the driver select reverse, below neutral or by its binding"),
    SW(kAllowNeutral, "allow neutral",
       "let the driver put it in neutral on purpose: a tap down from first, or its own binding"),
    SW(kClutchless, "clutchless shifts",
       "let a shift through without the pedal, at the price of the box"),
    NUM(kClutchNeeded, Unit::kPercent, 0, 100, 5, "clutch needed",
        "how far in the pedal has to be before a shift is accepted"),
    SW(kRevMatch, "rev matching", "hold the shift until the engine is in range"),
    NUM(kRevWindow, Unit::kPercent, 2, 40, 1, "rev window",
        "how far out of range still counts as in range"),
    NUM(kOverRev, Unit::kTimes, 1.0f, 2.0f, 0.01f, "over-rev limit",
        "refuse a downshift that would take the engine past this share of redline"),
    NUM(kShiftPatience, Unit::kSec, 0.25f, 6.0f, 0.25f, "how long a shift is believed",
        "the gearbox says it is changing gear; after this it is taken to have stopped, and the next tap "
        "is answered instead of waiting forever on a change that is not coming"),

    // clutch
    NUM(kBite, Unit::kPercent, 0, 90, 1, "bite point",
        "pedal travel before the clutch starts to hold anything"),
    NUM(kBiteRange, Unit::kPercent, 5, 80, 1, "bite range",
        "travel over which it goes from slipping to locked up"),
    NUM(kSensitivity, Unit::kTimes, 0.2f, 3.0f, 0.05f, "pedal feel",
        "shapes pedal travel into clutch position; higher is a sharper pickup"),
    NUM(kEngageRate, Unit::kPerSec, 0.2f, 8.0f, 0.1f, "engagement speed",
        "how fast the pedal is taken up while you hold it in"),
    NUM(kReleaseRate, Unit::kPerSec, 0.2f, 8.0f, 0.1f, "release speed",
        "how fast it comes back out when you let go"),
    SW(kAssist, "clutch assist", "LSW works the pedal itself while a shift is in progress"),
    NUM(kAssistDepth, Unit::kPercent, 0, 100, 5, "assist depth",
        "how far the assist takes the pedal for you"),
    SW(kGrind, "grind a missed clutch",
        "shift without touching the pedal and the gear goes in through the synchros: it takes seconds "
        "and it is not quiet"),
    NUM(kGrindTime, Unit::kSec, 0.5f, 8.0f, 0.25f, "how long a grind lasts",
        "seconds the box is held half-engaged while the gear is forced through"),
    SW(kClutchAtRest, "clutch required at a standstill",
        "stopped, a gear only goes in with the pedal held down - no assist, no exceptions"),
    SW(kDump, "clutch dump",
        "hold the gas and the pedal to the floor, let the pedal go fast, and the drivetrain is thrown "
        "back in with the revs up: the wheels break away rather than the car pulling"),
    NUM(kDumpWindow, Unit::kSec, 0.05f, 1.0f, 0.05f, "how fast it has to be",
        "the pedal has to come off this quickly after it was down"),
    NUM(kDumpHold, Unit::kSec, 0.0f, 2.0f, 0.05f, "how long it stays open",
        "seconds the drivetrain is left apart for the revs to climb - nought means it is back the moment "
        "your foot is"),
    SW(kLaunch, "launch assist", "cap the grip rising while you are still off the line"),
    NUM(kLaunchSpeed, Unit::kSpeed, 0, 30, 0.5f, "launch under",
        "assist is active below this speed"),
    NUM(kLaunchSlip, Unit::kPercent, 0, 100, 5, "launch slip",
        "how much grip is allowed to come back per second while launching"),
    SW(kAnalog, "analog slip", "read the trigger as a distance rather than in or out"),

    // engine
    SW(kStalling, "stalling", "a clutch dropped at a standstill kills the engine"),
    NUM(kStallRpm, Unit::kPercent, 10, 150, 5, "stall rpm",
        "below this share of idle there is not enough engine to hold the car"),
    NUM(kStallGrip, Unit::kPercent, 0, 100, 5, "stall grip",
        "how much of the engine's torque a starved clutch can still ask for"),
    NUM(kStallThrottle, Unit::kPercent, 0, 100, 5, "stall throttle",
        "throttle above this keeps it alive whatever else is happening"),
    SW(kRestart, "restart after a stall", "crank it for the driver once the pedal is in"),
    NUM(kRestartDelay, Unit::kSec, 0, 5, 0.1f, "starter delay",
        "how long the engine stays out before the starter is asked"),
    SW(kBraking, "engine braking", "lift off and the drivetrain slows the car down"),
    LST(kKillInstant, "engine cut", "the first unnamed argument of the game's engine call"),
    LST(kKillLast, "cut leaves it off", "the second unnamed argument, for a stall that stays"),

    // general
    LST(kDevice, "device", "which set of bindings is in play"),
    SW(kIntercept, "take over the game's controls",
       "while manual mode is on, the buttons LSW uses do nothing else"),
    SW(kPerVehicle, "remember each car", "keep a gearbox and a tune-up per vehicle"),
    SW(kLogFile, "write a log file", "for when something is wrong and you want it said out loud"),

    // hud
    SW(kHudShow, "show the gauge", "on and off, and up only while you are sitting in a car"),
    SW(kHudGear, "gear", "the number you are in"),
    SW(kHudRpm, "engine speed", "the revs"),
    SW(kHudClutch, "clutch", "how far the pedal is down, and how much is slipping"),
    SW(kHudMode, "manual mode", "the small sign that says LSW is driving"),
    SW(kHudNote, "refusals", "why a shift did not happen, for a moment when it does not"),
    SW(kHudSpeed, "road speed", "miles an hour, over the mode sign"),
    SW(kHudBar, "strip instead of dial", "a line along the bottom rather than a block"),
    SW(kHudChrome, "baked curves", "the rounded shapes come from pictures the mod ships, not stacked rects"),
    SW(kHudAnim, "shift animation", "the lever is thrown along its rails and the revs wind onto their new value"),
    NUM(kHudX, Unit::kPercent, 0, 100, 1, "left", "across the screen"),
    NUM(kHudY, Unit::kPercent, 0, 100, 1, "up from the bottom", "the gauge's own height aside"),
    NUM(kHudScale, Unit::kTimes, 0.5f, 2.5f, 0.05f, "size", ""),
    COL(kHudBack, "background", "the plate the gauge is drawn on"),
    COL(kHudEdge, "accent", "the knob, the lit revs, the speed's panel"),
    COL(kHudCool, "cool accent", "the bottom of the tach, the gear's capsule, the plate's hairline"),
    COL(kHudViolet, "third accent", "the plate's border, the mode sign, the middle of the tach"),
    COL(kHudInk, "text", "the numbers and the shifter's gate"),
    COL(kHudWarn, "warning", "redline, a stall, a refusal"),

    // things the driver does rather than sets
    ACT(kActManual, "manual mode", "the same as the activation button, for when it is bound elsewhere"),
    ACT(kActHud, "hide the gauge", "take a screenshot, or stop looking at it"),
    ACT(kActSelfCheck, "what this build can prove", "the list of everything LSW has managed to do"),
    ACT(kActSave, "write the settings now", "the file is written on changes too, if you want it"),
    ACT(kActDefaults, "restore every screen", "back to how LSW shipped, bindings included"),
    ACT(kActProbe, "find it", "hold the control and let go when the screen says"),
    ACT(kActStopProbe, "stop asking", ""),
    ACT(kActFindCar, "find my car", "one question a frame to the game, and it stops at the answer"),
    ACT(kActSaveBox, "keep this gearbox", "so the next time in this car the ratios are already right"),
    ACT(kActForgetBox, "forget this gearbox", ""),
    LST(kActFallback, "fallback shape", "what to use for a car whose box cannot be read"),
    ACT(kActForgetCar, "forget", ""),
    ACT(kActResetSection, "restore this screen", ""),
    ACT(kActSlotSave, "save layout", ""),
    ACT(kActSlotLoad, "load layout", ""),
    ACT(kActSlotClear, "clear layout", ""),
    TXT(kInfo, "", ""),
    TXT(kBind, "", ""),
    LST(kBindOwner, "these rows change",
        "which function the two rows under the list belong to"),
    NUM(kBindThrough, Unit::kMs, 0, 1500, 50, "give the button back after",
        "held past this, the press goes to the game as well as to LSW; 0 keeps it while you hold it"),
    ACT(kActUnbind, "give this button back",
        "the function is left with no binding on this device, and the game has it all to itself"),
};

const Entry* entryOf(F f) {
    for (size_t i = 0; i < sizeof(kEntries) / sizeof(kEntries[0]); ++i) {
        if (kEntries[i].f == f) return &kEntries[i];
    }
    return nullptr;
}

// --- the values behind the fields ---------------------------------------------------------------

double truth(F f, const cfg::Settings& s) {
    const sim::Config& c = s.sim;
    const cfg::Hud& h = s.hud;
    switch (f) {
    case F::kSequential: return c.sequentialOnly;
    case F::kAllowReverse: return c.allowReverse;
    case F::kAllowNeutral: return c.allowNeutral;
    case F::kClutchless: return c.clutchlessShifts;
    case F::kRevMatch: return c.revMatch;
    case F::kAssist: return c.clutchAssist;
    case F::kGrind: return c.grindClutchless;
    case F::kClutchAtRest: return c.clutchAtStandstill;
    case F::kDump: return c.clutchDump;
    case F::kLaunch: return c.launchAssist;
    case F::kAnalog: return s.analogWanted;
    case F::kStalling: return c.stalling;
    case F::kRestart: return c.restartAfterStall;
    case F::kBraking: return c.engineBraking;
    case F::kKillInstant: return s.killInstant;
    case F::kKillLast: return s.killLast;
    case F::kIntercept: return s.intercept;
    case F::kPerVehicle: return s.perVehicle;
    case F::kLogFile: return s.logFile;
    case F::kHudShow: return h.show;
    case F::kHudGear: return h.gear;
    case F::kHudRpm: return h.rpm;
    case F::kHudClutch: return h.clutch;
    case F::kHudMode: return h.mode;
    case F::kHudNote: return h.note;
    case F::kHudSpeed: return h.speed;
    case F::kHudBar: return h.bar;
    case F::kHudChrome: return h.chrome;
    case F::kHudAnim: return h.anim;
    default: return 0;
    }
}

void setTruth(F f, cfg::Settings& s, double v) {
    sim::Config& c = s.sim;
    cfg::Hud& h = s.hud;
    const bool on = v != 0;
    switch (f) {
    case F::kSequential: c.sequentialOnly = on; break;
    case F::kAllowReverse: c.allowReverse = on; break;
    case F::kAllowNeutral: c.allowNeutral = on; break;
    case F::kClutchless: c.clutchlessShifts = on; break;
    case F::kRevMatch: c.revMatch = on; break;
    case F::kAssist: c.clutchAssist = on; break;
    case F::kGrind: c.grindClutchless = on; break;
    case F::kClutchAtRest: c.clutchAtStandstill = on; break;
    case F::kDump: c.clutchDump = on; break;
    case F::kLaunch: c.launchAssist = on; break;
    case F::kAnalog: s.analogWanted = on; break;
    case F::kStalling: c.stalling = on; break;
    case F::kRestart: c.restartAfterStall = on; break;
    case F::kBraking: c.engineBraking = on; break;
    case F::kKillInstant: s.killInstant = on ? 1 : 0; break;
    case F::kKillLast: s.killLast = on ? 1 : 0; break;
    case F::kIntercept: s.intercept = on; break;
    case F::kPerVehicle: s.perVehicle = on; break;
    case F::kLogFile: s.logFile = on; break;
    case F::kHudShow: h.show = on; break;
    case F::kHudGear: h.gear = on; break;
    case F::kHudRpm: h.rpm = on; break;
    case F::kHudClutch: h.clutch = on; break;
    case F::kHudMode: h.mode = on; break;
    case F::kHudNote: h.note = on; break;
    case F::kHudSpeed: h.speed = on; break;
    case F::kHudBar: h.bar = on; break;
    case F::kHudChrome: h.chrome = on; break;
    case F::kHudAnim: h.anim = on; break;
    default: break;
    }
}

double number(F f, const cfg::Settings& s) {
    const sim::Config& c = s.sim;
    const cfg::Hud& h = s.hud;
    switch (f) {
    case F::kShiftDelay: return c.shiftDelayMs;
    case F::kGearLimit: return c.gearLimit;
    case F::kClutchNeeded: return c.clutchNeeded * 100.0;
    case F::kRevWindow: return c.revMatchWindow * 100.0;
    case F::kOverRev: return c.overRevFactor;
    case F::kShiftPatience: return c.shiftPatience;
    case F::kBite: return c.bitePoint * 100.0;
    case F::kBiteRange: return c.biteRange * 100.0;
    case F::kSensitivity: return c.sensitivity;
    case F::kEngageRate: return c.engageRate;
    case F::kReleaseRate: return c.releaseRate;
    case F::kAssistDepth: return c.assistDepth * 100.0;
    case F::kGrindTime: return c.grindSeconds;
    case F::kDumpWindow: return c.dumpWindow;
    case F::kDumpHold: return c.dumpHold;
    case F::kLaunchSpeed: return c.launchAssistSpeed;
    case F::kLaunchSlip: return c.launchSlipLimit * 100.0;
    case F::kStallRpm: return c.stallRpmFactor * 100.0;
    case F::kStallGrip: return c.stallGrip * 100.0;
    case F::kStallThrottle: return c.stallThrottle * 100.0;
    case F::kRestartDelay: return c.restartDelay;
    case F::kHudX: return s.hud.x * 100.0;
    case F::kHudY: return (1.0f - s.hud.y) * 100.0;  // the screen says how low it sits
    case F::kHudScale: return s.hud.scale;
    default: return 0;
    }
    (void)h;
}

void setNumber(F f, cfg::Settings& s, double v) {
    sim::Config& c = s.sim;
    switch (f) {
    case F::kShiftDelay: c.shiftDelayMs = static_cast<int>(v + 0.5); break;
    case F::kGearLimit: c.gearLimit = static_cast<int>(v + 0.5); break;
    case F::kClutchNeeded: c.clutchNeeded = static_cast<float>(v / 100.0); break;
    case F::kRevWindow: c.revMatchWindow = static_cast<float>(v / 100.0); break;
    case F::kOverRev: c.overRevFactor = static_cast<float>(v); break;
    case F::kShiftPatience: c.shiftPatience = static_cast<float>(v); break;
    case F::kBite: c.bitePoint = static_cast<float>(v / 100.0); break;
    case F::kBiteRange: c.biteRange = static_cast<float>(v / 100.0); break;
    case F::kSensitivity: c.sensitivity = static_cast<float>(v); break;
    case F::kEngageRate: c.engageRate = static_cast<float>(v); break;
    case F::kReleaseRate: c.releaseRate = static_cast<float>(v); break;
    case F::kAssistDepth: c.assistDepth = static_cast<float>(v / 100.0); break;
    case F::kGrindTime: c.grindSeconds = static_cast<float>(v); break;
    case F::kDumpWindow: c.dumpWindow = static_cast<float>(v); break;
    case F::kDumpHold: c.dumpHold = static_cast<float>(v); break;
    case F::kLaunchSpeed: c.launchAssistSpeed = static_cast<float>(v); break;
    case F::kLaunchSlip: c.launchSlipLimit = static_cast<float>(v / 100.0); break;
    case F::kStallRpm: c.stallRpmFactor = static_cast<float>(v / 100.0); break;
    case F::kStallGrip: c.stallGrip = static_cast<float>(v / 100.0); break;
    case F::kStallThrottle: c.stallThrottle = static_cast<float>(v / 100.0); break;
    case F::kRestartDelay: c.restartDelay = static_cast<float>(v); break;
    case F::kHudX: s.hud.x = static_cast<float>(v / 100.0); break;
    case F::kHudY: s.hud.y = static_cast<float>(1.0 - v / 100.0); break;
    case F::kHudScale: s.hud.scale = static_cast<float>(v); break;
    default: break;
    }
}

uint32_t colorOf(F f, const cfg::Settings& s) {
    switch (f) {
    case F::kHudBack: return s.hud.back;
    case F::kHudEdge: return s.hud.edge;
    case F::kHudCool: return s.hud.cool;
    case F::kHudViolet: return s.hud.violet;
    case F::kHudInk: return s.hud.ink;
    case F::kHudWarn: return s.hud.warn;
    default: return 0xFFFFFFFFu;
    }
}
void setColor(F f, cfg::Settings& s, uint32_t v) {
    switch (f) {
    case F::kHudBack: s.hud.back = v; break;
    case F::kHudEdge: s.hud.edge = v; break;
    case F::kHudCool: s.hud.cool = v; break;
    case F::kHudViolet: s.hud.violet = v; break;
    case F::kHudInk: s.hud.ink = v; break;
    case F::kHudWarn: s.hud.warn = v; break;
    default: break;
    }
}

int listOf(F f, const cfg::Settings& s) {
    switch (f) {
    case F::kDevice: return s.device;
    case F::kKillInstant: return s.killInstant ? 1 : 0;
    case F::kKillLast: return s.killLast ? 1 : 0;
    default: return 0;
    }
}
int listCount(F f) {
    switch (f) {
    case F::kDevice: return 3;
    default: return 2;
    }
}
void setList(F f, cfg::Settings& s, int v) {
    switch (f) {
    case F::kDevice: s.device = v; break;
    case F::kKillInstant: s.killInstant = v ? 1 : 0; break;
    case F::kKillLast: s.killLast = v ? 1 : 0; break;
    default: break;
    }
}
const char* listItem(F f, int i) {
    if (f == F::kDevice) {
        static const char* kDevices[3] = {"last one used", "controller", "keyboard"};
        return i >= 0 && i < 3 ? kDevices[i] : "?";
    }
    return i ? "yes" : "no";
}

void unitText(Unit u, double v, char* out, int cap) {
    switch (u) {
    case Unit::kMs: std::snprintf(out, cap, "%d ms", static_cast<int>(v + 0.5)); break;
    case Unit::kPercent: std::snprintf(out, cap, "%.0f%%", v); break;
    case Unit::kSec: std::snprintf(out, cap, "%.1f s", v); break;
    case Unit::kTimes: std::snprintf(out, cap, "%.2f x", v); break;
    case Unit::kPerSec: std::snprintf(out, cap, "%.1f /s", v); break;
    case Unit::kSpeed: std::snprintf(out, cap, "%.1f m/s", v); break;
    case Unit::kGears: std::snprintf(out, cap, "%d", static_cast<int>(v + 0.5)); break;
    default: std::snprintf(out, cap, "%.2f", v); break;
    }
}

// The rows each screen is made of. A screen that needs the live state - the dashboard, the
// verification panel, the vehicle list - adds those rows itself in Menu::addSection.
struct Plan {
    F f;
    int which;  // an Fn for a binding row, a slot for a layout row
};

const Plan kPlanTransmission[] = {
    {F::kShiftDelay, 0}, {F::kGearLimit, 0}, {F::kSequential, 0}, {F::kAllowReverse, 0},
    {F::kAllowNeutral, 0}, {F::kClutchNeeded, 0}, {F::kClutchless, 0}, {F::kRevMatch, 0},
    {F::kRevWindow, 0}, {F::kOverRev, 0}, {F::kShiftPatience, 0}, {F::kPerVehicle, 0},
    {F::kActFallback, 0},
    {F::kActResetSection, 0},
};
const Plan kPlanClutch[] = {
    {F::kAnalog, 0},   {F::kBite, 0},       {F::kBiteRange, 0},  {F::kSensitivity, 0},
    {F::kEngageRate, 0}, {F::kReleaseRate, 0}, {F::kAssist, 0},   {F::kAssistDepth, 0},
    {F::kGrind, 0},     {F::kGrindTime, 0},   {F::kClutchAtRest, 0},
    {F::kDump, 0},      {F::kDumpWindow, 0}, {F::kDumpHold, 0},
    {F::kLaunch, 0},    {F::kLaunchSpeed, 0}, {F::kLaunchSlip, 0}, {F::kClutchNeeded, 0},
    {F::kActResetSection, 0},
};
const Plan kPlanHud[] = {
    {F::kHudShow, 0},  {F::kHudBar, 0},    {F::kHudChrome, 0}, {F::kHudAnim, 0},  {F::kHudGear, 0},
    {F::kHudRpm, 0},   {F::kHudClutch, 0}, {F::kHudMode, 0},   {F::kHudNote, 0},  {F::kHudSpeed, 0},
    {F::kHudX, 0},     {F::kHudY, 0},      {F::kHudScale, 0},  {F::kHudBack, 0},
    {F::kHudEdge, 0},  {F::kHudCool, 0},   {F::kHudViolet, 0}, {F::kHudInk, 0},    {F::kHudWarn, 0},
    {F::kActResetSection, 0},
};
const Plan kPlanAdvanced[] = {
    {F::kDevice, 0},     {F::kIntercept, 0},   {F::kStalling, 0},   {F::kStallRpm, 0},
    {F::kStallGrip, 0},  {F::kStallThrottle, 0}, {F::kRestart, 0},  {F::kRestartDelay, 0},
    {F::kBraking, 0},    {F::kKillInstant, 0}, {F::kKillLast, 0},   {F::kLogFile, 0},
    {F::kActSelfCheck, 0}, {F::kActSave, 0},   {F::kActDefaults, 0}, {F::kActResetSection, 0},
};

const char* fnHint(input::Fn f) {
    switch (f) {
    case input::Fn::kManual: return "the button that puts the car in manual and takes it out";
    case input::Fn::kClutch: return "hold it and the pedal is down; let go and it comes up";
    case input::Fn::kUp: return "one gear up";
    case input::Fn::kDown: return "one gear down";
    case input::Fn::kNeutral: return "pop it out of gear";
    case input::Fn::kReverse: return "reverse, on its own or with a modifier held";
    case input::Fn::kThrottle: return "only needed to drive with the keyboard";
    case input::Fn::kBrake: return "only needed to drive with the keyboard";
    case input::Fn::kRestart: return "crank it after a stall";
    case input::Fn::kMenu: return "this screen";
    case input::Fn::kHud: return "hide the gauge and show it again";
    default: return "one of the eight gears, picked directly";
    }
}

// The half of a binding a bindings screen is editing: the pad screen takes the pad chord, the
// keyboard screen the key chord. Both screens show the same functions.
input::Chord& chordOf(input::Map& m, int fn, bool forPad) {
    input::Bind& b = m.bind(static_cast<input::Fn>(fn));
    return forPad ? b.pad : b.kb;
}

}  // namespace

// The one fact from the chrome block the driver can see: what the plate's last frame was made of.
int curvesBaked() { return g_bakedGauge; }

// The colours a driver can cycle a gauge row through on the pad. Kept to hues the game's own palette can
// carry on a near-black plate: white, the magenta and cyan the reference is drawn in, a violet between them,
// the red the redline wears, and the near-black a plate is.
const uint32_t kPalette[8] = {
    0xFFFFFFFFu, 0xFFFF2E88u, 0xFF22D3EEu, 0xFFBFF1FFu,
    0xFFFF4D5Eu, 0xFF9D5CFFu, 0xFFDDE2E8u, 0xE6121417u,
};

Theme themeFor(const cfg::Hud& h) {
    Theme t;
    // The scrim is the panel's own colour at half the opacity, so a driver who picks a
    // translucent plate gets a menu that floats over the game instead of a second solid box.
    t.back = ((h.back & 0xFF000000u) >> 1) | (h.back & 0x00FFFFFFu);
    t.panel = h.back;
    t.edge = h.edge;
    t.ink = h.ink;
    t.warn = h.warn;
    t.good = h.edge;
    t.cool = h.cool;
    t.violet = h.violet;
    // The plate's border and its inner hairline, both at the quietness the reference carries them at: the frame
    // is a lit line, the hairline is barely there, and neither is the loudest thing on the plate.
    t.plate = inkWith(h.violet, 0xB8);
    t.hair = inkWith(h.cool, 0x44);
    // The gate is machined metal, and it is the one mark on the plate a driver does not repaint. Not because
    // the idea of a shifter in the text colour is wrong, but because it cannot be drawn translucent: rails,
    // sockets and a cross bar laid over each other at 55% come out three shades of the same grey, and the
    // driver reads the seams rather than the gate. Opaque, the only grey with a baked file behind every shape
    // in it is one the bake carries on purpose - so the tone is fixed, and it is fixed at the tone the old
    // single layer of ink over the plate's black already settled at.
    t.metal = kGateMetal;
    t.parked = 0xFF121417;
    // The recesses - a bar's empty track, the sunken box a figure sits in - are the plate darkened rather
    // than tinted, so they read as cut into it instead of as stickers laid on top.
    t.pick = (h.edge & 0x00FFFFFFu) | 0x2A000000u;
    t.well = inkWith(h.ink, 0x1F);
    // The outline is the two accents met halfway and kept quiet: enough to say where the plate ends, not
    // enough to be the first thing the driver's eye is drawn to.
    t.frame = inkWith(mixc(h.edge, h.cool, 0.45f), 0x80);
    // The same edge for the shapes that come out of a PNG. The bake carries one file per palette colour and a
    // mix of two is a hue none of them has, so a curve has to be asked for in a colour the bake knows: the hot
    // accent on its own, held back to the same quietness.
    t.curve = inkWith(h.edge, 0x80);
    t.dim = inkWith(h.ink, 0xB3);
    return t;
}

const char* nameOf(Section s) {
    switch (s) {
    case Section::kDashboard: return "Dashboard";
    case Section::kTransmission: return "Transmission";
    case Section::kClutch: return "Clutch Settings";
    case Section::kPadBinds: return "Controller Bindings";
    case Section::kKbBinds: return "Keyboard Bindings";
    case Section::kVehicles: return "Vehicle Profiles";
    case Section::kHud: return "HUD Settings";
    case Section::kAdvanced: return "Advanced Settings";
    default: return "?";
    }
}

const char* blurbOf(Section s) {
    switch (s) {
    case Section::kDashboard: return "how the car is doing, and what LSW has been able to prove";
    case Section::kTransmission: return "the gears themselves: how many, how fast, what is refused";
    case Section::kClutch: return "where the pedal bites and how it is let out";
    case Section::kPadBinds: return "every function, on the controller, one button at a time";
    case Section::kKbBinds: return "every function, on the keyboard";
    case Section::kVehicles: return "what each car's gearbox turned out to be";
    case Section::kHud: return "what the gauge shows, where it sits, and what colour it is";
    case Section::kAdvanced: return "the engine, the game's own controls, and the file";
    default: return "";
    }
}

bool stacked(const Rect& a, const Rect& b) {
    if (a.w <= 0 || a.h <= 0 || b.w <= 0 || b.h <= 0) return true;
    return !a.contains(b.x, b.y) && !b.contains(a.x, a.y) &&
           (a.y + a.h <= b.y || b.y + b.h <= a.y || a.x + a.w <= b.x || b.x + b.w <= a.x);
}

// --- the menu -----------------------------------------------------------------------------------

void Menu::setOpen(bool on) {
    if (open_ == on) return;
    open_ = on;
    if (!on) {
        cancelCapture("the screen closed");
        checks_ = false;
        havePrev_ = false;
        struct_ = -1;
    } else {
        clock_ = 0;  // the caller's clock keeps running; the first dt is dropped
        struct_ = -1;
        havePrev_ = false;
        section_ = static_cast<Section>(clampF(static_cast<float>(set_.tab), 0,
                                              static_cast<float>(Section::kCount) - 1));
        say("%s", blurbOf(section_));
    }
}

void Menu::toggle() { setOpen(!open_); }

void Menu::setSection(Section s) {
    if (static_cast<int>(s) < 0 || static_cast<int>(s) >= static_cast<int>(Section::kCount)) return;
    if (section_ == s) return;
    section_ = s;
    set_.tab = static_cast<int>(s);
    sel_ = 0;
    selField_ = -1;
    top_ = 0;
    struct_ = -1;
    if (cap_.live) cancelCapture("you left the bindings screen");
    say("%s - %s", nameOf(s), blurbOf(s));
    if (hooks_.changed) hooks_.changed(hooks_.ctx, "page");
}

void Menu::select(int i) {
    if (i < 0) i = 0;
    if (i >= nitems_) i = nitems_ > 0 ? nitems_ - 1 : 0;
    sel_ = i;
    if (i >= 0 && i < nitems_) {
        selField_ = static_cast<int>(items_[i].field);
        selWhich_ = items_[i].which;
        // Whatever function the cursor is reading is the one the rows under the list are about.
        if (items_[i].kind == Kind::kBind) setOwner(items_[i].which);
    }
}

void Menu::setOwner(int fn) {
    const int n = static_cast<int>(input::Fn::kCount);
    bindSel_ = fn < 0 ? 0 : (fn >= n ? n - 1 : fn);
}

void Menu::say(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(msg_, sizeof(msg_), fmt, ap);
    va_end(ap);
}

void Menu::rebuild(const Live& live) {
    // The rows are built again whenever the screen's shape changes, so the highlight has to be
    // found by what it is rather than by where it was.
    const int keepField = selField_;
    const int keepWhich = selWhich_;
    const int keepIndex = sel_;
    nitems_ = 0;
    // The panel is the screen while it is open, not a tail hung under the one it was opened from.
    // Appended below the section's rows it starts past the twelfth, where nothing draws it and no key
    // can reach it, so the driver reads a screen that looks untouched. Back puts them back.
    if (checks_) addChecks(live);
    else switch (section_) {
    case Section::kDashboard: {
        char buf[96];
        add(F::kInfo, Kind::kText, "manual mode",
            "the activation button, wherever you put it");
        items_[nitems_ - 1].value[0] = 0;
        std::snprintf(items_[nitems_ - 1].value, sizeof(items_[nitems_ - 1].value),
                      live.manual ? "on - the car is yours" : "off - the game is driving");
        items_[nitems_ - 1].warn = !live.manual;
        add(F::kInfo, Kind::kText, "gearbox", "the game's own update, held while you shift");
        std::snprintf(buf, sizeof(buf), live.hooked ? "reading it" : "not holding");
        std::snprintf(items_[nitems_ - 1].value, sizeof(items_[nitems_ - 1].value), "%s", buf);
        items_[nitems_ - 1].warn = !live.hooked;
        add(F::kInfo, Kind::kText, "car", live.carName && *live.carName ? live.carName
                                                                        : "what you are sitting in");
        if (live.model)
            std::snprintf(items_[nitems_ - 1].value, sizeof(items_[nitems_ - 1].value),
                          "%s  %u gears from %s", live.carName, live.gears,
                          live.fromGame ? "the car" : cfg::fallbackName(set_.fallback));
        else
            std::strcpy(items_[nitems_ - 1].value, "not in one");
        add(F::kInfo, Kind::kText, "right now", "what the model thinks the car is doing");
        char gear[8];
        if (live.display == sim::Display::kNeutral)
            std::strcpy(gear, "N");
        else if (live.display == sim::Display::kReverse)
            std::strcpy(gear, "R");
        else if (live.display == sim::Display::kOff)
            std::strcpy(gear, live.manual ? "-" : "A");
        else
            std::snprintf(gear, sizeof(gear), "%d", live.gear);
        std::snprintf(items_[nitems_ - 1].value, sizeof(items_[nitems_ - 1].value),
                      "%s  %4.0f rpm  clutch %.0f%%  grip %.0f%%", gear, live.rpm,
                      live.clutch * 100.0f, live.grip * 100.0f);
        items_[nitems_ - 1].warn = live.stalled;
        add(F::kInfo, Kind::kText, "input", "which device LSW is answering");
        std::snprintf(items_[nitems_ - 1].value, sizeof(items_[nitems_ - 1].value), "%s",
                      live.device);
        add(F::kActManual, Kind::kAction, "switch manual mode", entryOf(F::kActManual)->hint);
        add(F::kActSelfCheck, Kind::kAction, "what this build can prove", "");
        add(F::kActHud, Kind::kAction, "hide the gauge", "");
        add(F::kActSave, Kind::kAction, "write the settings now", "");
        break;
    }
    case Section::kHud:
    case Section::kTransmission:
    case Section::kClutch:
    case Section::kAdvanced: {
        const Plan* plan = nullptr;
        int n = 0;
        switch (section_) {
        case Section::kTransmission: plan = kPlanTransmission; n = NELEMS(kPlanTransmission); break;
        case Section::kClutch: plan = kPlanClutch; n = NELEMS(kPlanClutch); break;
        case Section::kHud: plan = kPlanHud; n = NELEMS(kPlanHud); break;
        default: plan = kPlanAdvanced; n = NELEMS(kPlanAdvanced); break;
        }
        for (int i = 0; i < n; ++i) {
            const Entry* e = entryOf(plan[i].f);
            if (!e) continue;
            add(e->f, e->kind, e->label, e->hint);
        }
        break;
    }
    case Section::kPadBinds: addBinds(true, live); break;
    case Section::kKbBinds: addBinds(false, live); break;
    case Section::kVehicles: {
        char buf[96];
        add(F::kInfo, Kind::kText, "this car", "what LSW managed to read out of it");
        if (live.model)
            std::snprintf(items_[nitems_ - 1].value, sizeof(items_[nitems_ - 1].value), "%s",
                          live.source && *live.source ? live.source : "read from the gearbox");
        else
            std::strcpy(items_[nitems_ - 1].value, "not in one");
        add(F::kInfo, Kind::kText, "gears", "what the model will let you select");
        std::snprintf(items_[nitems_ - 1].value, sizeof(items_[nitems_ - 1].value), "%d up to %d%s",
                      live.gears, live.gearTop, live.fromGame ? "" : "  (from the fallback shape)");
        items_[nitems_ - 1].warn = !live.fromGame;
        add(F::kActSaveBox, Kind::kAction, "keep this gearbox", entryOf(F::kActSaveBox)->hint);
        items_[nitems_ - 1].grey = !live.boxSeen || live.model == 0;
        add(F::kActForgetBox, Kind::kAction, "forget this gearbox", "");
        add(F::kActFallback, Kind::kList, "fallback shape", entryOf(F::kActFallback)->hint);
        // Everything the file remembers, newest first, each one with a way to drop it.
        int shown = 0;
        const std::vector<cfg::Store::Section>& secs = store_.sections();
        for (size_t i = secs.size(); i > 0 && shown < 12; --i) {
            const std::string& name = secs[i - 1].name;
            if (name.compare(0, std::strlen(cfg::kVehicle), cfg::kVehicle) != 0) continue;
            const uint32_t model =
                static_cast<uint32_t>(std::strtoul(name.c_str() + std::strlen(cfg::kVehicle), 0, 10));
            if (!model) continue;
            cfg::SavedBox sb;
            cfg::readBox(store_, model, sb);
            add(F::kActForgetCar, Kind::kAction, "a car you have driven",
                "kept from the last time you drove it");
            std::snprintf(buf, sizeof(buf), "%u gears", sb.count);
            std::snprintf(items_[nitems_ - 1].value, sizeof(items_[nitems_ - 1].value), "%s", buf);
            items_[nitems_ - 1].which = static_cast<int>(model);
            ++shown;
        }
        if (shown == 0) {
            add(F::kInfo, Kind::kText, "remembered cars", "they appear here once you have driven one");
            std::strcpy(items_[nitems_ - 1].value, "none yet");
        }
        add(F::kInfo, Kind::kText, "", "");
        break;
    }
    default: break;
    }
    if (keepField >= 0) {
        int at = -1;
        for (int i = 0; i < nitems_; ++i) {
            if (static_cast<int>(items_[i].field) == keepField && items_[i].which == keepWhich) {
                at = i;
                break;
            }
        }
        if (at >= 0) {
            sel_ = at;
        } else if (nitems_ > 0) {
            sel_ = keepIndex < nitems_ ? keepIndex : nitems_ - 1;
            selField_ = static_cast<int>(items_[sel_].field);
            selWhich_ = items_[sel_].which;
        } else {
            sel_ = 0;
        }
    } else if (sel_ >= nitems_) {
        sel_ = nitems_ > 0 ? nitems_ - 1 : 0;
    }
    refresh(live);
}

void Menu::add(F f, Kind k, const char* text, const char* help, int which) {
    if (nitems_ >= kMaxItems) return;
    Item& it = items_[nitems_++];
    it = Item{};
    it.field = f;
    it.kind = k;
    it.label = text;
    it.hint = help;
    it.which = which;
    if (const Entry* e = entryOf(f)) it.unit = e->unit;
}

void Menu::addBinds(bool forPad, const Live& live) {
    (void)live;
    for (int i = 0; i < static_cast<int>(input::Fn::kCount); ++i) {
        const input::Fn f = static_cast<input::Fn>(i);
        add(F::kBind, Kind::kBind, input::labelOf(f), fnHint(f), i);
    }
    // A chord is more than the button on it: how long LSW may keep it before the game is handed the
    // press back, and whether it keeps it at all. Nineteen functions cannot each carry two more rows
    // on a screen this size, so the pair sits under the list and follows the row the cursor last read.
    const int owner = bindSel_;
    add(F::kBindOwner, Kind::kList, "these rows change",
        fnHint(static_cast<input::Fn>(owner)), owner);
    add(F::kBindThrough, Kind::kNumber, "give the button back after", "", owner);
    add(F::kActUnbind, Kind::kAction, "give this button back", "", owner);
    for (int slot = 1; slot <= cfg::kBindSlots; ++slot) {
        add(F::kActSlotSave, Kind::kAction, "save this layout",
            "the bindings on this screen only, put away under a number");
        items_[nitems_ - 1].which = slot;
        add(F::kActSlotLoad, Kind::kAction, "load a layout", "");
        items_[nitems_ - 1].which = slot;
        if (cfg::slotFilled(store_, forPad, slot)) {
            add(F::kActSlotClear, Kind::kAction, "clear a layout", "");
            items_[nitems_ - 1].which = slot;
        }
    }
    add(F::kActResetSection, Kind::kAction, "restore this screen", "back to the shipped layout");
}

void Menu::addChecks(const Live& live) {
    char buf[96];
    auto line = [&](const char* text, const char* help, bool ok, bool pending) {
        add(F::kInfo, Kind::kText, text, help);
        Item& it = items_[nitems_ - 1];
        it.warn = !ok;
        it.grey = pending;
        return &it;
    };
    Item* hook = line("the gearbox update", "everything else depends on this one", live.hooked,
                      false);
    std::strcpy(hook->value, live.hooked ? "being held, and read" : "not being held");
    if (live.hookNote && *live.hookNote) {
        add(F::kInfo, Kind::kText, "", live.hookNote);
        std::strcpy(items_[nitems_ - 1].value, live.hookNote);
        items_[nitems_ - 1].warn = true;
    }
    Item* nat = line("the game's control calls", "so LSW can ask what a button does", live.natives,
                     false);
    std::strcpy(nat->value, live.natives ? "answering" : "not available in this build");
    for (int w = 0; w < static_cast<int>(nat::Which::kCount); ++w) {
        const nat::Which which = static_cast<nat::Which>(w);
        const bool known = live.controls && live.controls->known(which);
        const bool probing = live.controls && live.controls->probing() &&
                             live.controls->probe() == which;
        Item* it = line(nat::labelOf(which), known ? "found by asking the game, this build"
                                                   : "LSW has not been able to name it",
                        known, probing);
        if (known) {
            const nat::Controls::Found& fd = live.controls->found(which);
            std::snprintf(buf, sizeof(buf), "%s  group %d%s", fd.name, fd.group,
                          fd.cached ? "  (from the file)" : "");
            std::strcpy(it->value, buf);
        } else if (probing) {
            std::strcpy(it->value, live.controls->why());
        } else {
            std::strcpy(it->value, live.controls && live.controls->gaveUp(which)
                                       ? "not answered for"
                                       : "not asked yet");
        }
        if (!known && !probing && live.natives) {
            add(F::kActProbe, Kind::kAction, "", nat::hintOf(which));
            items_[nitems_ - 1].which = w;
        }
    }
    if (live.controls && live.controls->probing()) {
        add(F::kActStopProbe, Kind::kAction, "stop asking",
            live.controls->why() && *live.controls->why() ? live.controls->why() : "");
    }
    const bool car = live.scene && live.scene->proven();
    Item* handle = line("which car you are in", "the handle the game answers for", car,
                        live.scene && live.scene->searching());
    if (car)
        std::snprintf(handle->value, sizeof(handle->value), "proven, model %u",
                      live.scene->model());
    else if (live.scene)
        std::snprintf(handle->value, sizeof(handle->value), "%s", live.scene->why());
    else
        std::strcpy(handle->value, "not asked");
    if (!car) {
        add(F::kActFindCar, Kind::kAction, "find my car",
            live.offeredCount > 0
                ? "one question a frame to the pointers read out of the gearbox"
                : "nothing to ask yet - drive the car for a second first");
        items_[nitems_ - 1].grey = live.offeredCount <= 0;
    }
    // Which of the driver's own buttons the game is being kept from is the layer's answer, not LSW's,
    // and it is the first thing they want to know when a press seems to do two things.
    Item* take = line("your buttons, kept from the game",
                      "asked for the frames you hold them, so the game never sees a press LSW took",
                      *live.padKept, false);
    if (*live.padKept) std::snprintf(take->value, sizeof(take->value), "%s", live.padKept);
    else std::strcpy(take->value, "not said yet - switch manual mode on");
    // The buttons outside the layer's pad group are reached a different way: the layer forwards them to the
    // game as keyboard, so LSW takes that key for the frames it is the button's press and gives it back when
    // the button is let go. Which buttons work that way is watched for, never read out of the layer's file.
    Item* viaKey = line("your buttons, kept as their key",
                        live.keyRoute
                            ? "the layer sends these buttons to the game as keyboard, so LSW takes just that "
                              "key while you hold them; steering, camera and the triggers are never in it"
                            : "the layer sends these buttons to the game as keyboard, and this ViceHook "
                              "predates taking one key at a time: LSW keeps the keyboard from the game for "
                              "the frame of the press instead, and only while no key the car is driven with "
                              "is down",
                        *live.padKeys, false);
    if (*live.padKeys) std::snprintf(viaKey->value, sizeof(viaKey->value), "%s", live.padKeys);
    else std::strcpy(viaKey->value, "none proved yet - press them as you drive");
    // And the third route, which is the one that reaches a button the layer sends to the game as nothing at
    // all: the game's own action behind the button, told to it as disabled by control id for the frames the
    // driver has it in hand. Learned the same way the key above is - two presses, alone, agreeing on what the
    // game answered for - and never on a name that was assumed.
    Item* held = line("your buttons, masked or held by game action",
                      "LB is masked on the game's SDL/XInput reads when that mask is installed and manual "
                      "driving is active; other buttons here use a control id proved by two matching presses. "
                      "Both routes lapse when they are no longer claimed",
                      *live.padHeld, false);
    if (*live.padHeld) std::snprintf(held->value, sizeof(held->value), "%s", live.padHeld);
    else std::strcpy(held->value, "none proved yet - press each one alone, twice");
    Item* also = line("your buttons, still the game's",
                      "no lever this build has reaches them: either they have not been pressed enough for "
                      "their key to be proved, or the layer sends them as a mouse button or a pad action - "
                      "or hands the game nothing at all, which needs no taking back",
                      !*live.padAlso, false);
    if (*live.padAlso) std::snprintf(also->value, sizeof(also->value), "%s", live.padAlso);
    else std::strcpy(also->value, "none bound");
    Item* path = line("the clutch", "how far the pedal is, rather than whether it is in",
                      live.analogClutch, !live.analogClutch);
    std::strcpy(path->value, live.analogClutch ? "reading it as a distance"
                                               : "in or out, which still shifts and still stalls");
    // Whether the game leaves the gate down at all: the difference between a pedal that slips and a
    // pedal that does nothing, said with numbers rather than in the driver's own words. Both answers are
    // ones LSW acts on, so neither is a warning - only having no evidence yet is.
    Item* gate = line("the pedal reaching the wheels",
                      "the update ends with LSW's clutch flag in the box and the game drives its wheels "
                      "from what the box holds then; rewritten is a build that works its own clutch out "
                      "during the update, which LSW answers by putting its gate back after every one",
                      live.gateKept || live.gateFought, !live.gateKept && !live.gateFought);
    if (live.gateKept || live.gateFought) {
        std::snprintf(buf, sizeof(buf), "%d kept, %d rewritten by the game", live.gateKept,
                      live.gateFought);
        std::strcpy(gate->value, buf);
    } else {
        std::strcpy(gate->value, "not asked yet - drive in manual mode");
    }
    const bool stalled = live.engine && live.engine->killsHeld() > 0;
    Item* kill = line("cutting the engine", "the stall at the end of §13's list", stalled, false);
    if (stalled) {
        const int cranks = live.engine->cranksHeld();
        std::snprintf(kill->value, sizeof(kill->value), "%d held, %d started again",
                      live.engine->killsHeld(), cranks);
        kill->warn = cranks == 0;
    } else {
        std::strcpy(kill->value, live.natives ? "has not happened yet - try one in a car"
                                              : "the game's engine call is not there");
    }
    if (live.engine && live.engine->cranksFailed() > 0) {
        add(F::kInfo, Kind::kText, "starting it again", "the game would not catch");
        std::snprintf(buf, sizeof(buf), "%d attempts refused", live.engine->cranksFailed());
        std::strcpy(items_[nitems_ - 1].value, buf);
        items_[nitems_ - 1].warn = true;
    }
    // Which of the two renderers the plate is using, said plainly. Neither answer is a fault: the bands are a
    // supported look and `[hud] chrome` exists to choose between them, so the row never warns and the only thing
    // it claims is what the last frame drew.
    const int baked = curvesBaked();
    Item* chrome = line("how the plate's curves are made",
                        "the round shapes come from pictures the mod ships. Rectangles here means the files "
                        "never reached this frame, so what you are looking at is the band-built fallback",
                        true, false);
    if (baked > 0)
        std::snprintf(chrome->value, sizeof(chrome->value), "%d pictures on the last frame", baked);
    else
        std::strcpy(chrome->value, "stacked rectangles");
    add(F::kActSave, Kind::kAction, "write the settings now", "");
}

void Menu::refresh(const Live& live) {
    for (int i = 0; i < nitems_; ++i) format(items_[i], live);
}

void Menu::format(Item& it, const Live& live) {
    const Entry* e = entryOf(it.field);
    // A text row's warning belongs to whoever wrote the row, and this runs every frame.
    if (it.kind != Kind::kText) it.warn = false;
    // The rows under a bindings list speak about whatever the cursor last read, and the list is not
    // rebuilt when that changes - only this is.
    if (it.field == F::kBindOwner || it.field == F::kBindThrough || it.field == F::kActUnbind)
        it.which = bindSel_;
    switch (it.kind) {
    case Kind::kToggle: {
        const bool on = truth(it.field, set_) != 0;
        std::strcpy(it.value, on ? "on" : "off");
        break;
    }
    case Kind::kNumber:
        if (it.field == F::kBindThrough) {
            // The window lives on the chord, not in the sim settings, and 0 is not "no window": it is
            // "as long as you hold it", which is what the row has to say.
            const input::Chord& c = chordOf(map_, it.which, section_ == Section::kPadBinds);
            if (c.holdThroughMs > 0)
                std::snprintf(it.value, sizeof(it.value), "%d ms", c.holdThroughMs);
            else
                std::strcpy(it.value, "kept while you hold it");
        } else if (e) {
            unitText(e->unit, number(it.field, set_), it.value, sizeof(it.value));
        }
        break;
    case Kind::kList:
        if (it.field == F::kBindOwner) {
            std::snprintf(it.value, sizeof(it.value), "%s",
                          input::labelOf(static_cast<input::Fn>(it.which)));
        } else if (it.field == F::kActFallback) {
            std::strcpy(it.value, cfg::fallbackName(set_.fallback));
        } else {
            std::strcpy(it.value, listItem(it.field, listOf(it.field, set_)));
        }
        break;
    case Kind::kColor:
        std::snprintf(it.value, sizeof(it.value), "#%06X", colorOf(it.field, set_) & 0xFFFFFFu);
        break;
    case Kind::kBind: {
        const input::Fn f = static_cast<input::Fn>(it.which);
        const bool forPad = section_ == Section::kPadBinds;
        const input::Chord& c = forPad ? map_.bind(f).pad : map_.bind(f).kb;
        char chord[64];
        input::chordText(c, forPad, chord, sizeof(chord));
        std::snprintf(it.value, sizeof(it.value), "%s  %s", chord,
                      c.toggle ? "press" : "hold");
        it.warn = c.pad == input::kPadNone && !forPad;
        it.warn = it.warn || (forPad && c.pad == input::kPadNone);
        if (cap_.live && static_cast<int>(cap_.fn) == it.which) {
            std::snprintf(it.value, sizeof(it.value), "%s", cap_.ask);
            it.warn = true;
        }
        break;
    }
    case Kind::kAction: {
        switch (it.field) {
        case F::kActManual:
            std::strcpy(it.value, live.manual ? "turn it off" : "turn it on");
            break;
        case F::kActHud:
            std::strcpy(it.value, set_.hud.show ? "hide" : "show");
            break;
        case F::kActSlotSave:
        case F::kActSlotLoad:
        case F::kActSlotClear: {
            const bool forPad = section_ == Section::kPadBinds;
            std::snprintf(it.value, sizeof(it.value), "%d  %s", it.which,
                          cfg::slotFilled(store_, forPad, it.which) ? "in use" : "empty");
            if (it.field == F::kActSlotLoad)
                it.grey = !cfg::slotFilled(store_, forPad, it.which);
            break;
        }
        case F::kActUnbind: {
            // The row says what pressing it costs, in the driver's own words for the button.
            const bool forPad = section_ == Section::kPadBinds;
            const input::Chord& c = chordOf(map_, it.which, forPad);
            char chord[48];
            input::chordText(c, forPad, chord, sizeof(chord));
            std::snprintf(it.value, sizeof(it.value), "%s", chord);
            it.grey = !c.pad && !c.key;
            break;
        }
        default: break;
        }
        break;
    }
    default: break;
    }
}

bool Menu::adjust(Item& it, int dir) {
    char buf[96];
    switch (it.kind) {
    case Kind::kToggle: {
        setTruth(it.field, set_, truth(it.field, set_) ? 0 : 1);
        std::snprintf(buf, sizeof(buf), "%s %s", it.label, truth(it.field, set_) ? "on" : "off");
        if (hooks_.changed) hooks_.changed(hooks_.ctx, buf);
        return true;
    }
    case Kind::kNumber: {
        const Entry* e = entryOf(it.field);
        if (!e) return false;
        if (it.field == F::kBindThrough) {
            // Not a setting of the gearbox but of the button, so it lives on the chord and only this
            // screen edits it. 0 is a real choice: the button stays LSW's for as long as it is down.
            input::Chord& c = chordOf(map_, it.which, section_ == Section::kPadBinds);
            int v = c.holdThroughMs + dir * static_cast<int>(e->inc);
            if (v < static_cast<int>(e->lo)) v = static_cast<int>(e->lo);
            if (v > static_cast<int>(e->hi)) v = static_cast<int>(e->hi);
            c.holdThroughMs = v;
            const char* who = input::labelOf(static_cast<input::Fn>(it.which));
            if (v > 0) say("%s: held past %d ms the game gets the press too", who, v);
            else say("%s: kept for as long as you hold it", who);
            if (hooks_.changed) hooks_.changed(hooks_.ctx, who);
            return true;
        }
        double v = number(it.field, set_) + dir * e->inc;
        if (v < e->lo) v = e->lo;
        if (v > e->hi) v = e->hi;
        setNumber(it.field, set_, v);
        if (e->unit == Unit::kMs || e->unit == Unit::kGears) v = number(it.field, set_);
        unitText(e->unit, v, buf, sizeof(buf));
        say("%s: %s", it.label, buf);
        if (hooks_.changed) hooks_.changed(hooks_.ctx, it.label);
        return true;
    }
    case Kind::kList: {
        if (it.field == F::kBindOwner) {
            // The cursor is on the row, not on a function, so the list of functions is stepped here.
            const int n = static_cast<int>(input::Fn::kCount);
            const int next = (bindSel_ + (dir > 0 ? 1 : n - 1)) % n;
            setOwner(next);
            say("now about %s", input::labelOf(static_cast<input::Fn>(next)));
            return true;
        }
        if (it.field == F::kActFallback) {
            int v = set_.fallback + dir;
            if (v < 0) v = cfg::kFallbackCount - 1;
            if (v >= cfg::kFallbackCount) v = 0;
            set_.fallback = v;
            say("fallback shape: %s", cfg::fallbackName(v));
            if (hooks_.changed) hooks_.changed(hooks_.ctx, "fallback");
            return true;
        }
        int v = listOf(it.field, set_) + dir;
        const int n = listCount(it.field);
        if (v < 0) v = n - 1;
        if (v >= n) v = 0;
        setList(it.field, set_, v);
        say("%s: %s", it.label, listItem(it.field, v));
        if (it.field == F::kDevice) map_.setDevice(v == 2 ? input::Device::kKeyboard
                                                          : input::Device::kPad);
        if (hooks_.changed) hooks_.changed(hooks_.ctx, it.label);
        return true;
    }
    case Kind::kColor: {
        const uint32_t now = colorOf(it.field, set_) & 0xFFFFFFu;
        int at = 0;
        for (int i = 0; i < 8; ++i) {
            if ((kPalette[i] & 0xFFFFFFu) == now) at = i;
        }
        at = (at + (dir > 0 ? 1 : 7)) % 8;
        setColor(it.field, set_, (set_.hud.back & 0xFF000000u) | (kPalette[at] & 0xFFFFFFu) |
                                     ((it.field == F::kHudBack) ? 0xE6000000u : 0xFF000000u));
        std::snprintf(buf, sizeof(buf), "%s", it.label);
        if (hooks_.changed) hooks_.changed(hooks_.ctx, buf);
        return true;
    }
    case Kind::kBind: {
        const input::Fn f = static_cast<input::Fn>(it.which);
        const bool forPad = section_ == Section::kPadBinds;
        input::Chord& c = forPad ? map_.bind(f).pad : map_.bind(f).kb;
        c.toggle = !c.toggle;
        say("%s: %s", input::labelOf(f), c.toggle ? "a press, which you can let go of"
                                                 : "held while you hold it");
        if (hooks_.changed) hooks_.changed(hooks_.ctx, input::labelOf(f));
        return true;
    }
    default: return false;
    }
}

void Menu::activate(Item& it, const Live& live) {
    const bool forPad = section_ == Section::kPadBinds;
    switch (it.field) {
    case F::kActManual:
        if (hooks_.manual) hooks_.manual(hooks_.ctx);
        break;
    case F::kActHud:
        if (hooks_.hud) hooks_.hud(hooks_.ctx);
        break;
    case F::kActSelfCheck:
        checks_ = true;
        // The panel is its own list, so the row it was opened from is not in it: start at the top of
        // the evidence rather than landing on whatever happens to sit at the old place in the list.
        selField_ = -1;
        sel_ = 0;
        say("everything LSW has been able to prove on this build");
        break;
    case F::kActSave:
        if (hooks_.save) hooks_.save(hooks_.ctx);
        say("the settings are on disk");
        break;
    case F::kActDefaults:
        if (hooks_.defaults) hooks_.defaults(hooks_.ctx);
        struct_ = -1;
        say("every screen is back to how LSW shipped");
        break;
    case F::kActProbe:
        if (hooks_.probe) hooks_.probe(hooks_.ctx, it.which);
        break;
    case F::kActStopProbe:
        if (hooks_.unprobe) hooks_.unprobe(hooks_.ctx);
        break;
    case F::kActFindCar:
        if (hooks_.findCar) hooks_.findCar(hooks_.ctx);
        break;
    case F::kActSaveBox:
        if (hooks_.saveBox) hooks_.saveBox(hooks_.ctx);
        say("kept for this model");
        break;
    case F::kActForgetBox:
        if (hooks_.forget) hooks_.forget(hooks_.ctx, live.model);
        struct_ = -1;
        say("this car's gearbox is forgotten; the next read starts a new one");
        break;
    case F::kActForgetCar:
        if (hooks_.forget) hooks_.forget(hooks_.ctx, static_cast<uint32_t>(it.which));
        struct_ = -1;
        break;
    case F::kActResetSection:
        resetSection();
        break;
    case F::kActSlotSave:
        cfg::saveSlot(store_, forPad, it.which, map_);
        struct_ = -1;
        say("layout %d written for the %s", it.which, forPad ? "controller" : "keyboard");
        if (hooks_.changed) hooks_.changed(hooks_.ctx, "bindings");
        break;
    case F::kActSlotLoad: {
        if (!cfg::slotFilled(store_, forPad, it.which)) {
            say("layout %d is empty", it.which);
            break;
        }
        if (cfg::loadSlot(store_, forPad, it.which, map_)) {
            say("layout %d loaded; the other device is untouched", it.which);
            if (hooks_.changed) hooks_.changed(hooks_.ctx, "bindings");
        } else {
            say("layout %d could not be read, so nothing changed", it.which);
        }
        break;
    }
    case F::kActSlotClear: {
        char sec[32];
        cfg::slotSection(forPad, it.which, sec, sizeof(sec));
        cfg::dropSection(store_, sec);
        struct_ = -1;
        say("layout %d cleared", it.which);
        if (hooks_.changed) hooks_.changed(hooks_.ctx, "bindings");
        break;
    }
    case F::kActUnbind: {
        input::Chord& c = chordOf(map_, it.which, forPad);
        const char* who = input::labelOf(static_cast<input::Fn>(it.which));
        if (!c.pad && !c.key) {
            say("%s has no %s button to give back", who, forPad ? "controller" : "keyboard");
            break;
        }
        // Whole chord, modifiers included: what the row promises is that the game has the button all
        // to itself again, and a leftover modifier would still be LSW's to watch.
        c = input::Chord{};
        say("%s: that button is the game's again", who);
        if (hooks_.changed) hooks_.changed(hooks_.ctx, who);
        break;
    }
    case F::kBind:
        if (!cap_.live || static_cast<int>(cap_.fn) != it.which || cap_.forPad != forPad) {
            cap_.live = true;
            cap_.fn = static_cast<input::Fn>(it.which);
            cap_.forPad = forPad;
            cap_.ms = 0;
            std::snprintf(cap_.ask, sizeof(cap_.ask), "press it now, %d s", kCaptureMs / 1000);
            say("%s: %s", input::labelOf(cap_.fn),
                forPad ? "press the button you want; hold a modifier with it and LSW takes that too"
                       : "press the key you want");
        } else {
            cancelCapture("cancelled");
        }
        break;
    default: break;
    }
}

void Menu::resetSection() {
    const cfg::Settings def;
    switch (section_) {
    case Section::kTransmission: {
        sim::Config& c = set_.sim;
        const sim::Config& d = def.sim;
        c.shiftDelayMs = d.shiftDelayMs;
        c.gearLimit = d.gearLimit;
        c.sequentialOnly = d.sequentialOnly;
        c.allowReverse = d.allowReverse;
        c.allowNeutral = d.allowNeutral;
        c.clutchlessShifts = d.clutchlessShifts;
        c.clutchNeeded = d.clutchNeeded;
        c.revMatch = d.revMatch;
        c.revMatchWindow = d.revMatchWindow;
        c.overRevFactor = d.overRevFactor;
        c.shiftPatience = d.shiftPatience;
        set_.perVehicle = def.perVehicle;
        set_.fallback = def.fallback;
        break;
    }
    case Section::kClutch: {
        sim::Config& c = set_.sim;
        const sim::Config& d = def.sim;
        c.bitePoint = d.bitePoint;
        c.biteRange = d.biteRange;
        c.sensitivity = d.sensitivity;
        c.engageRate = d.engageRate;
        c.releaseRate = d.releaseRate;
        c.clutchAssist = d.clutchAssist;
        c.assistDepth = d.assistDepth;
        c.grindClutchless = d.grindClutchless;
        c.grindSeconds = d.grindSeconds;
        c.clutchAtStandstill = d.clutchAtStandstill;
        c.clutchDump = d.clutchDump;
        c.dumpPedal = d.dumpPedal;
        c.dumpWindow = d.dumpWindow;
        c.dumpThrottle = d.dumpThrottle;
        c.dumpHold = d.dumpHold;
        c.launchAssist = d.launchAssist;
        c.launchAssistSpeed = d.launchAssistSpeed;
        c.launchSlipLimit = d.launchSlipLimit;
        c.clutchNeeded = d.clutchNeeded;
        set_.analogWanted = def.analogWanted;
        break;
    }
    case Section::kHud:
        set_.hud = def.hud;
        break;
    case Section::kAdvanced: {
        sim::Config& c = set_.sim;
        const sim::Config& d = def.sim;
        c.stalling = d.stalling;
        c.stallRpmFactor = d.stallRpmFactor;
        c.stallGrip = d.stallGrip;
        c.stallThrottle = d.stallThrottle;
        c.restartAfterStall = d.restartAfterStall;
        c.restartDelay = d.restartDelay;
        c.engineBraking = d.engineBraking;
        set_.device = def.device;
        set_.intercept = def.intercept;
        set_.logFile = def.logFile;
        set_.killInstant = def.killInstant;
        set_.killLast = def.killLast;
        break;
    }
    case Section::kPadBinds:
    case Section::kKbBinds: {
        const bool forPad = section_ == Section::kPadBinds;
        const input::Map fresh;
        for (int i = 0; i < static_cast<int>(input::Fn::kCount); ++i) {
            const input::Fn f = static_cast<input::Fn>(i);
            if (forPad)
                map_.bind(f).pad = fresh.bind(f).pad;
            else
                map_.bind(f).kb = fresh.bind(f).kb;
        }
        break;
    }
    default: break;
    }
    if (cap_.live) cancelCapture("the screen was reset");
    say("this screen is back to how LSW shipped");
    if (hooks_.changed) hooks_.changed(hooks_.ctx, "reset");
}

void Menu::cancelCapture(const char* why) {
    if (!cap_.live) return;
    const char* fn = input::labelOf(cap_.fn);
    cap_.live = false;
    cap_.ms = 0;
    cap_.ask[0] = 0;
    say("%s: %s", fn, why);
}

// The first thing that moved becomes the binding. A modifier already held when it moves rides
// along with it, which is how x+rb for reverse gets taken without a keyboard.
bool Menu::takeChord(int ms, const input::PadRaw& pad, const uint8_t* keys) {
    (void)ms;
    // The frame the screen opened has no previous state to compare against, and a button the
    // driver was already holding is not them asking for it to mean something new.
    if (!havePrev_) return false;
    input::Chord old;
    const input::Chord& cur = cap_.forPad ? map_.bind(cap_.fn).pad : map_.bind(cap_.fn).kb;
    old = cur;

    if (cap_.forPad) {
        const uint16_t now = pad.buttons | (pad.lt > 0.5f ? input::kPadLT : 0) |
                             (pad.rt > 0.5f ? input::kPadRT : 0);
        const uint16_t fresh = static_cast<uint16_t>(now & ~prevPad_);
        int mainBit = 0;
        for (int i = 0; i < input::kPadCount; ++i) {
            if (fresh & input::kPadBits[i]) {
                mainBit = input::kPadBits[i];
                break;
            }
        }
        if (!mainBit) return false;
        input::Chord c;
        c.pad = mainBit;
        c.analog = (mainBit == input::kPadLT || mainBit == input::kPadRT) && pad.present;
        int at = 0;
        for (int i = 0; i < input::kPadCount && at < 2; ++i) {
            const int bit = input::kPadBits[i];
            if (bit == mainBit || !(now & bit)) continue;
            c.mods[at++] = bit;
        }
        if (c.mods[0] == input::kPadMenu || c.mods[0] == input::kPadView) c.mods[0] = 0;
        c.toggle = old.toggle;
        c.holdThroughMs = old.holdThroughMs;
        return commit(c);
    }

    for (int vk = 1; vk < 256; ++vk) {
        if (!keys[vk] || prevKeys_[vk]) continue;
        if (vk == kEsc || vk == kBack) {
            cancelCapture("cancelled");
            return true;
        }
        input::Chord c;
        c.key = static_cast<uint16_t>(vk);
        int at = 0;
        const uint16_t mods[5] = {0x10, 0x11, 0x12, 0xA0, 0xA1};  // shift, ctrl, alt and friends
        for (int i = 0; i < 5 && at < 2; ++i) {
            if (mods[i] == vk || !keys[mods[i]]) continue;
            c.mods[at++] = input::kKbBase | mods[i];
        }
        c.toggle = old.toggle;
        c.holdThroughMs = old.holdThroughMs;
        return commit(c);
    }
    return false;
}

bool Menu::commit(const input::Chord& c) {
    char buf[96];
    const bool forPad = cap_.forPad;
    input::Fn other = cap_.fn;
    if (ownerOf(map_, c, forPad, other) && other != cap_.fn) {
        input::chordText(c, forPad, buf, sizeof(buf));
        say("%s: that is already %s. Nothing moved - back cancels.", input::labelOf(cap_.fn),
            input::labelOf(other));
        return true;  // handled, even refused: the capture stays open for a different button
    }
    input::Chord& dst = forPad ? map_.bind(cap_.fn).pad : map_.bind(cap_.fn).kb;
    dst = c;
    input::chordText(c, forPad, buf, sizeof(buf));
    say("%s is now %s", input::labelOf(cap_.fn), buf);
    cap_.live = false;
    cap_.ask[0] = 0;
    if (hooks_.changed) hooks_.changed(hooks_.ctx, input::labelOf(cap_.fn));
    return true;
}

int Menu::structKey(const Live& live) const {
    // Anything that changes the list of rows, rather than what a row says.
    int h = static_cast<int>(section_) * 131;
    h += checks_ ? 17 : 0;
    h += cap_.live ? 29 : 0;
    h += live.profileCount * 7;
    h += live.model;
    h += (live.controls && live.controls->probing()) ? 3 : 0;
    h += live.hooked ? 5 : 0;
    // The evidence rows have to move with the evidence they count, or a driver standing on the pedal
    // reads the number that was there when they opened the panel.
    h += (live.gateKept + live.gateFought) * 3;
    // Same for the renderer: a text row is written when the list is built, and this is the one number on the
    // screen that can change under a driver who is reading it.
    h += curvesBaked() * 2;
    return h;
}

bool Menu::step(float seconds, const Keys& k, const input::PadRaw& pad, const uint8_t* keys,
                const Live& live) {
    float dt = seconds - clock_;
    if (dt < 0 || dt > 1.0f) dt = 1.0f / 60.0f;
    clock_ = seconds;
    theme_ = themeFor(set_.hud);
    if (!open_) {
        havePrev_ = false;
        return false;
    }

    if (cap_.live) {
        cap_.ms += static_cast<int>(dt * 1000.0f);
        if (k.back) {
            cancelCapture("cancelled");
        } else if (takeChord(cap_.ms, pad, keys)) {
            // taken, or refused with a message
        }
        if (cap_.live && cap_.ms >= kCaptureMs) cancelCapture("nothing was pressed, so nothing moved");
    } else if (checks_ && k.back) {
        checks_ = false;
        // A question outlives the screen it was asked from: B is the pad's shift-up button as well as
        // the menu's back, so one press answers the question and closes the panel at the same time.
        if (live.controls && live.controls->probing())
            say("the question is still open - the panel is closed, so open it again to read the answer");
        else
            say("%s", blurbOf(section_));
    } else {
        if (k.tabNext || k.pageDown) setSection(static_cast<Section>(
            (static_cast<int>(section_) + 1) % static_cast<int>(Section::kCount)));
        if (k.tabPrev || k.pageUp) setSection(static_cast<Section>(
            (static_cast<int>(section_) + static_cast<int>(Section::kCount) - 1) %
            static_cast<int>(Section::kCount)));
        if (k.up || k.down) {
            const int dir = k.down ? 1 : -1;
            int at = sel_;
            for (int guard = 0; guard < kMaxItems; ++guard) {
                at += dir;
                if (at < 0) at = nitems_ - 1;
                if (at >= nitems_) at = 0;
                if (items_[at].kind != Kind::kText || at == sel_) break;
            }
            select(at);
        }
        if (k.left || k.right) {
            if (sel_ >= 0 && sel_ < nitems_) adjust(items_[sel_], k.right ? 1 : -1);
        }
        if (k.enter && sel_ >= 0 && sel_ < nitems_) {
            Item& it = items_[sel_];
            if (it.kind == Kind::kAction || it.kind == Kind::kBind) activate(it, live);
            else if (it.kind == Kind::kToggle || it.kind == Kind::kList) adjust(it, 1);
        }
        if (k.back && section_ == Section::kDashboard) {
            setOpen(false);
            return false;
        }
        if (k.back) setSection(Section::kDashboard);
    }

    const int key = structKey(live);
    if (key != struct_ || nitems_ == 0) {
        struct_ = key;
        rebuild(live);
    } else {
        refresh(live);
    }
    layout(live);

    // Remember what was in, so the next frame's edges mean something to the capture.
    prevPad_ = pad.buttons | (pad.lt > 0.5f ? input::kPadLT : 0) |
               (pad.rt > 0.5f ? input::kPadRT : 0);
    if (keys) {
        for (int i = 0; i < 256; ++i) prevKeys_[i] = keys[i];
    }
    havePrev_ = true;
    return true;
}

// --- where everything goes -----------------------------------------------------------------------

void Menu::layout(const Live&) {
    content_ = Rect{0.30f, 0.19f, 0.62f, 0.60f};
    const float rowH = rowHeight(content_.h);
    // Keep the selection on screen by moving the window, not the pointer.
    if (sel_ < top_) top_ = sel_;
    if (sel_ >= top_ + kVisibleRows) top_ = sel_ - kVisibleRows + 1;
    if (top_ < 0) top_ = 0;
    for (int i = 0; i < nitems_; ++i) {
        const int row = i - top_;
        if (row < 0 || row >= kVisibleRows) {
            items_[i].box = Rect{content_.x, -1, content_.w, rowH};
            continue;
        }
        items_[i].box = Rect{content_.x, content_.y + row * (rowH + kRowGap), content_.w, rowH};
    }
}

Rect menuPanel() { return Rect{0.04f, 0.05f, 0.92f, 0.90f}; }

void Menu::draw(const Painter& p) const {
    if (!open_) return;
    const Theme& t = theme_;
    fill(p, Rect{0, 0, 1, 1}, t.back);
    const Rect panel = menuPanel();
    // The biggest curve on the screen, and the one a driver reads text against, so it comes from the corner
    // tiles rather than from bands: four quarters and four strips make a border of this radius at any window
    // size, where one baked picture would only fit the size it was baked at.
    if (!neonRect(p, panel, t.panel, t.edge, kMenuCorner)) {
        roundPanel(p, panel, t.panel, t.edge, 0.0016f, kMenuCorner);
    }

    label(p, panel.x + 0.02f, panel.y + 0.018f, 0.030f, Align::kLeft, "LEONIDA SHIFTWORKS", t.ink);
    label(p, panel.x + 0.02f, panel.y + 0.052f, 0.018f, Align::kLeft,
          checks_ ? "What this build can prove" : blurbOf(section_), t.edge);
    // A rule under the title: the pink only ever means something is wrong, so the line is the
    // accent and the warning colour stays free.
    if (p.line)
        p.line(p.ctx, panel.x + 0.02f, panel.y + 0.082f, panel.x + panel.w - 0.02f,
               panel.y + 0.082f, 0.0012f, t.pick);

    // The eight screens, in a rail down the left, in the order §10 lists them.
    const Rect rail{panel.x + 0.014f, panel.y + 0.10f, 0.24f, 0.72f};
    const float tabH = rail.h / static_cast<float>(Section::kCount);
    for (int i = 0; i < static_cast<int>(Section::kCount); ++i) {
        Rect box{rail.x, rail.y + i * tabH, rail.w, tabH * 0.86f};
        const bool here = static_cast<int>(section_) == i && !checks_;
        // The picked tab's highlight is a lit pill, and the marker beside it a capsule: the menu is the screen
        // a driver stares at longest, so it is the one place a rounded corner is read at close range.
        if (here && !capsuleFill(p, box, t.pick)) roundFill(p, box, t.pick, box.h * 0.5f);
        label(p, box.x + 0.012f, box.y + tabH * 0.24f, 0.019f, Align::kLeft,
              nameOf(static_cast<Section>(i)), here ? t.edge : t.dim);
        const Rect mark{box.x - 0.008f, box.y, 0.004f, box.h};
        if (here && !capsuleFill(p, mark, t.edge)) roundFill(p, mark, t.edge, box.h * 0.5f);
    }

    const float rowH = rowHeight(content_.h);
    for (int i = top_; i < nitems_ && i < top_ + kVisibleRows; ++i) {
        const Item& it = items_[i];
        const Rect box = it.box;
        const bool here = i == sel_;
        if (here && !capsuleFill(p, box, t.pick)) roundFill(p, box, t.pick, box.h * 0.5f);
        const uint32_t ink = it.warn ? t.warn : (it.grey ? t.dim : t.ink);
        const float ty = box.y + rowH * 0.30f;
        label(p, box.x + 0.010f, ty, 0.020f, Align::kLeft, it.label, here ? t.edge : t.dim);
        if (it.value[0]) {
            label(p, box.x + box.w - 0.010f, ty, 0.020f, Align::kRight, it.value, ink);
        }
        if (it.kind == Kind::kToggle || it.kind == Kind::kList || it.kind == Kind::kNumber) {
            // The two arrows either side of a value say it can be moved, on a screen with no mouse.
            label(p, box.x + box.w - 0.010f - wof(p, it.value, 0.020f) - 0.016f, ty, 0.016f,
                  Align::kRight, "<", t.dim);
            label(p, box.x + box.w - 0.006f, ty, 0.016f, Align::kLeft, ">", t.dim);
        }
        if (here && !capsuleFill(p, Rect{box.x, box.y, 0.0035f, box.h}, t.edge)) {
            roundFill(p, Rect{box.x, box.y, 0.0035f, box.h}, t.edge, box.h * 0.5f);
        }
    }

    // The hint for whatever is picked, then the line of what just happened, then the keys.
    if (sel_ >= 0 && sel_ < nitems_ && items_[sel_].hint && *items_[sel_].hint) {
        label(p, content_.x, content_.y + content_.h + 0.026f, 0.017f, Align::kLeft,
              items_[sel_].hint, t.dim);
    }
    if (msg_[0]) {
        label(p, content_.x, content_.y + content_.h + 0.052f, 0.018f, Align::kLeft, msg_, t.edge);
    }
    label(p, panel.x + 0.02f, panel.y + panel.h - 0.040f, 0.016f, Align::kLeft,
          "up down  move   left right  change   enter  do it   back  out", t.dim);
    label(p, panel.x + panel.w - 0.02f, panel.y + panel.h - 0.040f, 0.016f, Align::kRight,
          "page  screens", t.dim);
}

// --- the gauge ------------------------------------------------------------------------------------

Gauge gaugeOf(const cfg::Hud& h, const Live& live) {
    Gauge g;
    const float s = clampF(h.scale, 0.4f, 4.0f);
    float x = clampF(h.x, 0.0f, 0.98f);
    float y = clampF(h.y, 0.02f, 0.99f);
    if (h.bar) {
        g.panel = Rect{x, y - 0.045f * s, 0.40f * s, 0.045f * s};
        g.gear = h.gear ? Rect{g.panel.x + 0.004f, g.panel.y, 0.05f * s, g.panel.h} : Rect{};
        g.rpm = h.rpm ? Rect{g.panel.x + 0.06f * s, g.panel.y + g.panel.h * 0.30f,
                             0.22f * s, g.panel.h * 0.40f}
                      : Rect{};
        g.clutch = h.clutch ? Rect{g.panel.x + 0.29f * s, g.panel.y + g.panel.h * 0.30f,
                                   0.10f * s, g.panel.h * 0.40f}
                            : Rect{};
        g.mode = h.mode ? Rect{g.panel.x + g.panel.w + 0.006f, g.panel.y, 0.06f * s, g.panel.h}
                        : Rect{};
        g.digit = 0.028f * s;
    } else {
        // The cluster. It is the game's minimap duplicated and stood to the right of it: the map's own width,
        // the map's own height, its foot on the map's foot. A plate that is the same size as the HUD furniture
        // it sits against reads as part of the game; one twice as wide reads as something bolted on. It never
        // goes above the map, because that is where the game puts its own warnings.
        //
        // Inside it the blocks go where the reference puts them - the gear and the pedal down the left, the
        // tach over the shifter in the middle, the speed and the mode down the right - because that is the
        // order a driver's eye moves in, and because the picture handed over is the specification.
        //
        // ViceHook 0.3.3 hands the plugin drawRect, drawText and an image path - createTexture and drawImage,
        // read out of the host's own export table - and nothing else: no lines, no polygons, no way to slant,
        // tint, rotate or stroke anything. So every curve here is a picture the mod ships, baked with real
        // anti-aliasing and stretched into place by the code above, and the band-built shape stays behind it
        // for a host that cannot load the files. What the pictures cannot carry is left as it was: the tach's
        // dial is a row of marks whose heights trace an arc and the gradients are colours mixed by hand.
        // What is not a compromise is the H: the knob stands in the gate of the gear the box is actually in,
        // in this car's own pattern, and a car whose gearbox has not been read gets no shifter rather than a
        // guessed one.
        const float w = (kRadarRight - kRadarLeft) * s;   // the map's width, at the driver's size
        const float hh = (kRadarBottom - kRadarTop) * s;  // ... and its height
        const float padX = 0.005f * s;
        const float padY = 0.008f * s;
        const float capH = 0.026f * s;   // the caption line across the top of every column
        const float gapX = 0.005f * s;
        const float noteH = 0.018f * s;

        // Two forward gears to a column, odds up top the way an H is cut. A box with an odd count leaves the
        // last column's lower hole empty, and reverse is put in that hole rather than in a column of its own:
        // a fifth rail for one mark is what made the gate sprawl sideways off the plate. Only when every column
        // is full - an even count, or a count the layout had to cut short - does reverse get the extra column,
        // and a motorcycle's box reports no reverse at all.
        const int fwd = live.gateGears > 0 ? live.gateGears : 0;
        int cols = fwd > 0 ? (fwd + 1) / 2 : 0;
        if (cols > kGateMaxCols) cols = kGateMaxCols;
        const bool revShared = fwd > 0 && live.hasReverse && cols * 2 > fwd;
        const bool revCol = fwd > 0 && live.hasReverse && !revShared;
        const bool hasGate = h.gear && fwd > 0;

        // Three columns. One the driver turned off gives its share of the width back to the others, so a
        // cluster with the speed hidden is not a plate with a hole where the speed was.
        float share[3] = {0.0f, 0.0f, 0.0f};
        if (h.gear || h.clutch) share[0] = 0.19f;
        if (h.rpm || hasGate) share[1] = 0.44f;
        if (h.speed || h.mode) share[2] = 0.37f;
        int shown = 0;
        float total = 0.0f;
        for (int i = 0; i < 3; ++i) {
            if (share[i] <= 0.0f) continue;
            ++shown;
            total += share[i];
        }
        if (total <= 0.0f) total = 1.0f;
        float inner = w - padX * 2.0f - gapX * static_cast<float>(shown > 0 ? shown - 1 : 0);
        if (inner < 0.02f) inner = 0.02f;
        if (x + w > 0.995f) x = 0.995f - w;  // pulled back rather than left hanging off the edge
        if (x < 0.005f) x = 0.005f;
        if (y - hh < 0.005f) y = 0.005f + hh;
        if (y > 0.995f) y = 0.995f;
        g.panel = Rect{x, y - hh, w, hh};
        // The header is a band of the plate rather than a line of text laid wherever it lands: the words sit
        // inside it and the rule closes it, so the three cannot drift apart when the plate is resized.
        g.head = Rect{x, y - hh, w, capH};
        const float top = g.panel.y;
        const float bodyY = top + capH;
        const float bodyH = hh - capH - padY * 1.5f;
        float colX[3] = {g.panel.x + padX, g.panel.x + padX, g.panel.x + padX};
        float colW[3] = {0.0f, 0.0f, 0.0f};
        {
            float at = colX[0];
            for (int i = 0; i < 3; ++i) {
                if (share[i] <= 0.0f) continue;
                colW[i] = inner * share[i] / total;
                colX[i] = at;
                at += colW[i] + gapX;
            }
        }
        // Left: the number a driver reads without looking, with the pedal's travel under it. The capsule is deep
        // enough to carry the word GEAR above the number as well, which is where the driver asked for it - a label
        // outside the shape it names makes the eye draw the link a second time on every glance.
        if (h.gear) g.gear = Rect{colX[0], bodyY, colW[0], bodyH * 0.74f};
        if (h.clutch) g.clutch = Rect{colX[0], bodyY + bodyH * 0.86f, colW[0], 0.012f * s};
        // Middle: the revs as a figure over a bar, and the shifter under them. Turn the tach off and the
        // shifter takes its room rather than leaving a band of empty plate where the dial was.
        if (share[1] > 0.0f) {
            if (h.rpm) {
                g.rev = Rect{colX[1], top, colW[1], capH};
                g.rpm = Rect{colX[1], bodyY + bodyH * 0.06f, colW[1], 0.020f * s};
            }
            if (hasGate) {
                const float at = h.rpm ? bodyY + bodyH * 0.34f : bodyY;
                const float tall = h.rpm ? bodyH * 0.66f : bodyH;
                g.gate = Rect{colX[1], at, colW[1], tall};
            }
        }
        // Right: how fast, and in what mode the plate is being read. Both of these are deep enough to hold their
        // own word inside them, the same reason the gear capsule is: the speed panel carries SPEED, the number and
        // the unit, and the mode pill's word is the label, so it needs no caption of its own.
        if (h.speed) g.speed = Rect{colX[2], bodyY, colW[2], bodyH * 0.64f};
        if (h.mode) g.mode = Rect{colX[2], bodyY + bodyH * 0.70f, colW[2], bodyH * 0.30f};
        g.cols = fwd > 0 ? cols : 0;
        g.gates = fwd;
        g.revCol = revCol && fwd > 0;
        g.revShared = revShared && fwd > 0;
        // Underneath the plate, level with its left edge: the warnings belong to the instrument they came off,
        // and beside it they read as a separate thing floating over the game. The width is the sentence's own,
        // and only the drawer knows how wide the game's font makes it.
        if (h.note && live.note && *live.note) {
            g.note = Rect{x, top + hh + 0.004f * s, 0.0f, noteH};
        }
        // A third of the plate's own height, which is where the reference's numeral sits: big enough that the
        // gear is read before the eye has found it, small enough that the capsule still has air around it.
        g.digit = 0.050f * s;
    }
    return g;
}

// A block whose side is settled by the screen's height rather than its width, centred on a point. The
// overlay's units are shares of the frame and a frame is wider than it is tall, so one number cannot be
// both: taken straight, a knob that is meant to look square comes out a brick.
static Rect squareOn(float cx, float cy, float side) {
    const float across = side / kAspect;
    return Rect{cx - across * 0.5f, cy - side * 0.5f, across, side};
}

// The side of one gate, so the socket, the knob and the rail are all cut from the same measure. The holes
// have to leave room above and below them for their numbers, which is where the labels go: there is none
// beside them, because the columns are as wide as a hole and nothing else.
static float gateSide(const Gauge& g, float& colW) {
    const int total = g.cols + (g.revCol ? 1 : 0);
    colW = total > 0 ? g.gate.w / static_cast<float>(total) : 0.0f;
    float side = g.gate.h * 0.24f;
    const float narrow = colW * kAspect * 0.58f;
    return narrow < side ? narrow : side;
}

// The two rows of the gate, and the rail between them: odds on top, evens below, the way an H is cut.
constexpr float kGateTop = 0.30f;
constexpr float kGateBot = 0.70f;
// Neutral is not a column of its own - it is the gap the lever sits in between two of them, and on a box with
// at least two columns that is the one carrying 3 and 4. A single column has nowhere between to put it, so it
// rests in that column instead.
constexpr int kGateNeutralCol = 1;

Rect gateSlot(const Gauge& g, int gear) {
    const int total = g.cols + (g.revCol ? 1 : 0);
    if (g.gate.w <= 0.0f || g.gate.h <= 0.0f || total <= 0) return Rect{};
    float colW = 0.0f;
    const float side = gateSide(g, colW);
    if (gear == kGateNeutral) {
        // Where the lever rests: on the cross rail, in the column between the third and the fourth.
        const int col = g.cols > kGateNeutralCol ? kGateNeutralCol : 0;
        return squareOn(g.gate.x + colW * (static_cast<float>(col) + 0.5f),
                        g.gate.y + g.gate.h * (kGateTop + kGateBot) * 0.5f, side);
    }
    int col = 0;
    float row = 0.5f;
    if (gear == kGateReverse) {
        // Either the free lower hole of the last column, or a column of its own when none was left free. A box
        // that reports no reverse - a motorcycle's - has neither, and so no socket to sit in.
        if (!g.revCol && !g.revShared) return Rect{};
        col = g.revCol ? g.cols : g.cols - 1;
        row = kGateBot;
    } else if (gear >= 1 && gear <= g.gates) {
        col = (gear - 1) / 2;
        if (col >= g.cols) return Rect{};  // past the cap the gate keeps, so no socket to sit in
        row = (gear % 2) ? kGateTop : kGateBot;
    } else {
        return Rect{};
    }
    return squareOn(g.gate.x + colW * (static_cast<float>(col) + 0.5f), g.gate.y + g.gate.h * row, side);
}

// Which gate the knob is standing in. It is the gear the gauge is allowed to claim, which is the gear the
// simulation settled on - not whatever the box last answered for, and not a gear the car does not have.
static int knobGear(const Gauge& g, const Live& live) {
    if (live.display == sim::Display::kReverse) return kGateReverse;
    if (live.display != sim::Display::kDigit) return kGateNeutral;
    if (live.gear < 1 || live.gear > g.gates) return kGateNeutral;
    return live.gear;
}

// --- the plate's motion ---------------------------------------------------------------------------
//
// A plate that changes in one frame does not change: two different plates are painted, one after the other. The
// reference cluster is drawn the way the car's own is - the lever crosses the gate, the needle climbs, the
// digits roll - and every one of those takes a few frames, which is what lets an eye trained on cars read it
// without being pointed at it. Nothing here can be leaned on for that: this layer is handed a rectangle, a
// string and a picture, and no native exists that moves the game's shifter, so a change has to be painted a
// frame at a time out of the readings it is travelling between.
//
// Three rules are what keep that honest.
//   * None of it is a reading. What arrives in `live` is the car and stays the car: it is only ever *drawn*
//     somewhere along the way to where it belongs. The menu, the self-check and the note line are painted from
//     the numbers themselves, and the gear the gate's labels light is the gear the model is standing on, so
//     nothing LSW reports on its own account is ever the trailing one. What trails is the needle and the lever.
//   * Nothing runs long. A throw across the gate and a wind onto a new figure both finish inside a quarter of a
//     second, which is quicker than the shortest shift this gearbox has ever taken - so the plate can never be
//     caught showing a car from half a second ago, which is the one way an animated gauge turns into a lying one.
//   * And it is state between frames, not state about the car. It is thrown away the moment the plate stops
//     being painted, a frame arriving later than a whole trip takes starts from the readings rather than from
//     wherever the last one left off, and a caller that hands no clock at all is drawn settled every time. That
//     last one is what lets a rig measure a shape without having to run a clock behind it first.
struct Motion {
    bool seen = false;        // a plate has been painted since the last reset, so there is somewhere to come from
    int ms = 0;               // and the clock that frame arrived at
    // The lever head, in the gate's own units: a share of its width from its left, a share of its height from
    // its top. Fractions rather than a box, because the plate moves and re-fits while a throw is in the air -
    // the driver drags it, the ride changes, a box reports a different number of holes - and the socket being
    // thrown to moves with it, so a head stored as a point would be left behind by its own gate.
    float fx = 0.5f, fy = 0.5f;   // where it is painted this frame
    float bx = 0.5f, by = 0.5f;   // where it belongs, and is on its way to
    float ax = 0.5f, ay = 0.5f;   // where this throw set out from
    float leg[3] = {0.0f, 0.0f, 0.0f};  // the three rail runs between the two, measured alike
    int el = 0;               // ms into the throw
    bool flying = false;      // ...and whether one is still running
    int pop = 170;            // how long the gear figure has been standing on what it says
    int shown = 0;            // ...the gear it was saying when that clock started
    float revs = 0.0f;        // the share of redline the dial and its figure are both drawn at
    float pace = 0.0f;        // and the road speed the speed well prints, in miles an hour
    // What each of the two figures was last heading for, and how long it has been on its way. The pair is what
    // gives a follow a deadline: an exponential alone never does arrive, and a plate still creeping towards a
    // reading a second after the car took it has stopped being an instrument and started being a lag.
    float revW = -1.0f;
    float paceW = -1.0f;
    int revEl = 0;
    int paceEl = 0;
};
static Motion g_motion;

// The lengths the motion is made of, all short on purpose: this is an instrument a driver glances at mid-corner,
// and a needle that arrives late is worse than a needle that arrives in one frame.
constexpr int kThrowMs = 150;  // a lever from one hole to the next
constexpr int kPopMs = 170;    // a gear figure punched as it lands
constexpr int kRevsMs = 70;    // the tach's time constant, and the speedo's: three frames at sixty apiece
constexpr int kPaceMs = 100;   // ...and the speedo's, slower because a car's own speed does move slower
constexpr int kRevSettleMs = 280;  // four time constants: the point the plate stops moving, whatever the
constexpr int kPaceSettleMs = 400; // ...arithmetic's tail would have it doing
constexpr int kAwayMs = 500;   // a longer gap is the plate having been off: start from the readings
constexpr float kLandFrac = 0.0015f;  // nearer to a hole than this is standing in it, about three pixels
// The road speed the plate is written in, spelled out where it is used rather than buried in a helper nothing
// else calls, the same way the settled frame has always done it.
constexpr float kMphPerMs = 2.23694f;

// Thrown rather than slid. A lever leaves a hole fast and is caught as it seats, and that is the whole
// difference between a shifter and a progress bar - one ease, applied to the share of the trip done.
constexpr float thrown(float t) {
    const float u = 1.0f - t;
    return 1.0f - u * u * u;
}

// One frame of a figure winding onto its reading, and the deadline under it. The exponential is what a real
// instrument's needle does - quick off the mark, easing in as it arrives - and `setMs` is what keeps that
// honest: the whole move is over inside it, so a value can never be caught creeping towards a reading the car
// took a second ago. `eps` is how far from the reading counts as standing on it, stated in the figure's own
// units against how finely that figure is printed - a share of redline, a mile an hour.
static float followTo(float at, float want, int gapMs, int tauMs, int& el, int setMs, float eps) {
    el += gapMs;
    const float a = 1.0f - std::exp(-static_cast<float>(gapMs) / static_cast<float>(tauMs));
    const float step = at + (want - at) * a;
    return (el >= setMs || std::fabs(want - step) < eps) ? want : step;
}

// A throw does not follow the shortest distance between two holes, because the shortest distance is not on the
// gate. The only horizontal rail is the one the lever rests on between the rows, so a head that crossed
// diagonally would be painted flying over bare plate, and a driver reads that as a sticker sliding rather than
// a shifter working. Three legs, in the order a hand works them: out of the hole down its own column to the
// cross rail, along the rail to the column being aimed at, and off the rail into it.
static void planThrow(Motion& m, const Gauge& g, float tx, float ty) {
    const float mid = (kGateTop + kGateBot) * 0.5f;
    m.ax = m.fx;
    m.ay = m.fy;
    m.bx = tx;
    m.by = ty;
    // A share of the gate's height covers less ground than the same share of its width, so the three runs are
    // measured in width shares before they are added up. Planned in raw shares, a throw across the rows would
    // spend its whole time on the vertical and none on the rail the driver is watching it travel along.
    const float wide = g.gate.w;
    const float tall = g.gate.h / kAspect;
    m.leg[0] = std::fabs(m.ay - mid) * tall;
    m.leg[1] = std::fabs(tx - m.ax) * wide;
    m.leg[2] = std::fabs(ty - mid) * tall;
}

// Where along the planned route the head stands, `at` being the share of the way through it. The share is of
// the *distance*, not of the time, so a hole next door and a hole at the far end of the gate both take the
// lever the same number of pixels a frame and the trip keeps one speed instead of one duration.
static void routePoint(const Motion& m, float at, float& ox, float& oy) {
    const float mid = (kGateTop + kGateBot) * 0.5f;
    const float total = m.leg[0] + m.leg[1] + m.leg[2];
    if (total <= 0.0f) {
        ox = m.bx;
        oy = m.by;
        return;
    }
    float s = clampF(at, 0.0f, 1.0f) * total;
    if (s <= m.leg[0]) {
        ox = m.ax;
        oy = m.ay + (mid - m.ay) * (m.leg[0] > 0.0f ? s / m.leg[0] : 1.0f);
        return;
    }
    s -= m.leg[0];
    if (s <= m.leg[1]) {
        ox = m.ax + (m.bx - m.ax) * (m.leg[1] > 0.0f ? s / m.leg[1] : 1.0f);
        oy = mid;
        return;
    }
    s -= m.leg[1];
    const float k = m.leg[2] > 0.0f ? s / m.leg[2] : 1.0f;
    ox = m.bx;
    oy = mid + (m.by - mid) * k;
}

// One frame of it, taken before anything on the plate is painted so every shape in the frame agrees on how far
// into a change the plate is. `gear` is the gate id the lever is claimed to be in, which is the one thing on the
// plate a driver asked to see move; the two figures are the ones the wells print.
static void stepMotion(const cfg::Hud& h, const Live& live, const Gauge& g, int gear) {
    Motion& m = g_motion;
    const Rect hole = gateSlot(g, gear);
    const bool laid = hole.w > 0.0f && g.gate.w > 0.0f && g.gate.h > 0.0f;
    const int gap = live.nowMs - m.ms;
    // No clock handed in, the same frame twice, or a gap longer than a throw and a pop together: the plate is
    // drawn as the readings stand rather than finishing a change nobody saw the beginning of.
    const bool ticking = h.anim && live.nowMs > 0 && m.seen && gap > 0 && gap <= kAwayMs;
    if (laid) {
        const float tx = (hole.x + hole.w * 0.5f - g.gate.x) / g.gate.w;
        const float ty = (hole.y + hole.h * 0.5f - g.gate.y) / g.gate.h;
        if (!ticking) {
            m.fx = m.bx = tx;
            m.fy = m.by = ty;
            m.leg[0] = m.leg[1] = m.leg[2] = 0.0f;
            m.el = kThrowMs;
            m.flying = false;
        } else if (std::fabs(tx - m.bx) > kLandFrac || std::fabs(ty - m.by) > kLandFrac) {
            // A new hole to be in, or the gate having moved out from under the head. Either way the throw is
            // planned from where the lever actually is, which is what lets a driver working two gears in the
            // time one takes land on the second without the head being yanked back through the first.
            planThrow(m, g, tx, ty);
            m.el = 0;
            m.flying = true;
            m.fx = m.ax;
            m.fy = m.ay;
        } else if (m.flying) {
            m.el += gap;
            if (m.el >= kThrowMs) {
                m.el = kThrowMs;
                m.flying = false;
                m.fx = m.bx;
                m.fy = m.by;
            } else {
                routePoint(m, thrown(static_cast<float>(m.el) / static_cast<float>(kThrowMs)), m.fx, m.fy);
            }
        }
    }
    // The figure punched once as it lands, and the two that wind onto their new values. The revs and their
    // printed count are made of the same number below, which is what keeps a needle caught mid-sweep and the
    // revs written over it from ever disagreeing about how far into a change the plate is standing.
    const bool geared = live.rpmShare > 0.004f && live.rpm > 1.0f;
    const float want = geared ? clampF(live.rpmShare, 0.0f, 1.0f) : 0.0f;
    const float mph = clampF(live.speed, 0.0f, 400.0f) * kMphPerMs;
    if (gear != m.shown || !ticking) m.pop = ticking ? 0 : kPopMs;
    else if (m.pop < kPopMs) m.pop += gap;
    m.shown = gear;
    if (want != m.revW) {
        m.revW = want;
        m.revEl = 0;
    }
    if (mph != m.paceW) {
        m.paceW = mph;
        m.paceEl = 0;
    }
    if (!ticking) {
        m.revs = want;
        m.pace = mph;
    } else {
        m.revs = followTo(m.revs, want, gap, kRevsMs, m.revEl, kRevSettleMs, 0.0008f);
        m.pace = followTo(m.pace, mph, gap, kPaceMs, m.paceEl, kPaceSettleMs, 0.05f);
    }
    m.ms = live.nowMs;
    m.seen = true;
}

// The head's own centre, wherever in the gate the throw has got to. Asked for rather than recomputed by the
// caller, because the plate and the shifter have to agree on it to the pixel.
static float knobX(const Gauge& g) { return g.gate.x + g_motion.fx * g.gate.w; }
static float knobY(const Gauge& g) { return g.gate.y + g_motion.fy * g.gate.h; }
// Whether the lever is mid-throw, which is the only time the rail's own socket has got to stay: the hole it
// came out of is already behind it and the one it is going to is ahead, and for the length of the trip the
// head is standing in neither.
static bool knobFlying() { return g_motion.flying; }
// How far into the gear figure's punch the plate is, 0 at the moment it changed and 1 once it has settled.
static float digitPop() { return clampF(static_cast<float>(g_motion.pop) / static_cast<float>(kPopMs), 0.0f, 1.0f); }

// Defined here rather than up with the other gauge answers because it is the motion above it that is being
// thrown away: every field goes back to its starting value, so the next frame is drawn as the readings stand.
void resetGaugeAnim() { g_motion = Motion{}; }


// The shifter, built out of the only primitive there is: a rail per column of gates, one cross rail joining
// them, a hole and a number per gear this car has, and a round knob in the one it is in. The rails stay
// square because a rail is a line and a line's rounding is its own ends; everything you actually look at -
// the holes and the knob - is a disc. And the whole track is one colour, laid down opaque: a gate drawn in
// translucent metal is a different shade everywhere its parts cross, and a driver who is watching the lever
// sees that rather than the gate.
void drawGate(const Painter& p, const Gauge& g, float scale, const Live& live, const Theme& th) {
    const int total = g.cols + (g.revCol ? 1 : 0);
    if (total <= 0 || g.gate.w <= 0.0f) return;
    float colW = 0.0f;
    const float side = gateSide(g, colW);
    const float thick = side * 0.26f;          // a rail's thickness, measured down the screen
    const float railW = across(thick);         // ... and the same thickness measured across it
    const float topY = g.gate.y + g.gate.h * kGateTop;
    const float midY = g.gate.y + g.gate.h * (kGateTop + kGateBot) * 0.5f;
    const float botY = g.gate.y + g.gate.h * kGateBot;
    const float firstCx = g.gate.x + colW * 0.5f;
    const float lastCx = g.gate.x + colW * (static_cast<float>(total) - 0.5f);
    for (int i = 0; i < total; ++i) {
        const float cx = g.gate.x + colW * (static_cast<float>(i) + 0.5f);
        const Rect rail{cx - railW * 0.5f, topY, railW, botY - topY};
        if (!capsuleFill(p, rail, th.metal, true)) {
            roundFill(p, rail, th.metal, thick * 0.5f);
        }
    }
    const Rect cross{firstCx, midY - thick * 0.5f, lastCx - firstCx, thick};
    if (!capsuleFill(p, cross, th.metal, true)) {
        roundFill(p, cross, th.metal, thick * 0.5f);
    }

    char buf[8];
    const float num = 0.011f * scale;
    const auto mid = [](const Rect& r) { return r.x + r.w * 0.5f; };
    const auto level = [](const Rect& r) { return r.y + r.h * 0.5f; };
    // A number over the odd holes and under the even ones, which is where a driver reads an H from, and
    // which keeps every label clear of the knob: the lever head covers the hole it is standing in, and the
    // gear it covers is the one the driver already knows they are in.
    const int liveGear = knobGear(g, live);
    for (int gear = 1; gear <= g.gates; ++gear) {
        const Rect slot = gateSlot(g, gear);
        if (slot.w <= 0.0f) continue;
        if (!discSprite(p, mid(slot), level(slot), side, th.metal, true)) {
            discFill(p, mid(slot), level(slot), side, th.metal, 9);
        }
        std::snprintf(buf, sizeof(buf), "%d", gear);
        const bool odd = (gear % 2) != 0;
        const float at = odd ? g.gate.y + num * 0.10f : g.gate.y + g.gate.h - num * 1.10f;
        label(p, mid(slot), at, num, Align::kCenter, buf, gear == liveGear ? th.ink : th.dim);
    }
    if (g.revCol || g.revShared) {
        const Rect slot = gateSlot(g, kGateReverse);
        if (slot.w > 0.0f) {
            if (!discSprite(p, mid(slot), level(slot), side, th.metal, true)) {
                discFill(p, mid(slot), level(slot), side, th.metal, 9);
            }
            label(p, mid(slot), g.gate.y + g.gate.h - num * 1.10f, num, Align::kCenter, "R",
                  liveGear == kGateReverse ? th.edge : th.dim);
        }
    }
    // Neutral gets a socket too, so the rest position is somewhere the eye can find rather than a gap in the
    // rails. It carries no number: the band between the rows is a rail's thickness from the holes on either
    // side of it, and a label there is a smudge. The gear field already spells N out, and the knob is in it.
    const Rect rest = gateSlot(g, kGateNeutral);
    if (rest.w > 0.0f && (liveGear == kGateNeutral || knobFlying())) {
        if (!discSprite(p, mid(rest), level(rest), side, th.metal, true)) {
            discFill(p, mid(rest), level(rest), side, th.metal, 9);
        }
    }
    const Rect knob = gateSlot(g, liveGear);
    if (knob.w > 0.0f) {
        // One mark rather than the two it used to be. A ring cannot be stroked on this layer, so the head was
        // drawn as a solid disc laid over a larger translucent one - and that outer disc ran past the hole it was
        // standing in and crossed the rails on its way, which is the crispest seam the plate had. A lit lever
        // keeps the light its own sprite is baked with, because light falls off instead of ending; a lever
        // nothing is driving is cut out of the plate's own black, so the socket it rests in still reads.
        const float head = side * 1.34f;
        // Where the head actually is, which is the hole above when nothing is moving and somewhere along the
        // rails on its way there when something is. The throw was planned in the gate's own fractions and the
        // plate may have moved or re-fits since, so it is read back through the gate it is being drawn on
        // rather than through the box the hole used to have.
        const float cx = knobX(g), cy = knobY(g);
        if (live.manual) {
            const uint32_t lit = inkWith(th.edge, 0xFF);  // the accent, laid down with nothing showing through
            if (!discSprite(p, cx, cy, head, lit)) {
                discFill(p, cx, cy, head, lit, 15);
            }
        } else if (!discSprite(p, cx, cy, head, th.parked, true)) {
            discFill(p, cx, cy, head, th.parked, 15);
        }
    }
}

bool showGauge(const cfg::Hud& h, const Live& live) {
    if (!h.show) return false;
    // Nothing would be standing there: every element is off, or the car is not being driven and
    // only the mode sign was left, which is what the mode line is for.
    const bool any = h.gear || h.rpm || h.clutch || h.mode || h.note || h.speed;
    if (!any) return false;
    // A gear number, a rev bar and a clutch plate are information about a car the driver is in.
    // Out of the seat there is nothing for them to be about, whatever mode the switch is left in.
    if (!live.inVehicle) return false;
    if (!live.driving && !live.manual) return false;
    return true;
}

// The colour of one mark on the dial, measured as a share of its length. The reference's tach walks four: cyan
// at the bottom, a blue between it and the violet, the violet through the middle, the hot pink at the top. A
// straight mix of the two accents runs through grey, which is why the middle of the ramp is a colour the driver
// set rather than one this function invented, and why the blue is the cyan and the violet met halfway.
static uint32_t tachInk(const Theme& th, float at) {
    const uint32_t stop[4] = {th.cool, mixc(th.cool, th.violet, 0.5f), th.violet, th.edge};
    float t = at * 3.0f;
    if (t <= 0.0f) return stop[0];
    if (t >= 3.0f) return stop[3];
    const int i = static_cast<int>(t);
    return mixc(stop[i], stop[i + 1], t - static_cast<float>(i));
}

void drawGauge(const Painter& p, const cfg::Hud& h, const Live& live, const Theme& th) {
    if (!showGauge(h, live)) return;
    // The menu is painted before this, so clearing here leaves the count as the plate's own.
    g_bakedThisFrame = 0;
    const Gauge g = gaugeOf(h, live);
    // Where the motion stands for this frame, taken before a line of it is painted: the lever's throw, the
    // gear figure's punch and the two that wind onto a new value all read the one step, so the plate cannot
    // show a needle halfway through a change and a number that has already arrived.
    stepMotion(h, live, g, knobGear(g, live));
    if (h.bar) {
        // The strip stays a pill: a line that thin cannot carry a cut corner, it just loses the end of it.
        roundFill(p, g.panel, h.back, kPlateCorner);
    } else {
        // The cluster is a rounded plate edged in neon, with the light from that edge falling outside it. The
        // frame is a baked curve where this build can load one; the bands below are what is left when it
        // cannot, and they are kept because a plate with no frame at all is a plate nobody can read.
        if (!plateFrame(p, g.panel, h.back, th.plate)) {
            neonPanel(p, g.panel, h.back, th.frame, 0.0016f * h.scale, g.panel.h * kPlateRound,
                      0.0042f * h.scale, 0x33);
        }
        // The second line, set just inside the frame the way the reference carries it: a hair's width of the
        // cool accent, following the plate's own corner at a smaller radius. It is the thing that makes the
        // border read as a bezel with depth rather than as one stroke of paint, and it is drawn as a ring so
        // it puts no second body under the plate it is meant to be inside of.
        const float inset = g.panel.h * 0.030f;
        const Rect inner{g.panel.x + across(inset), g.panel.y + inset,
                         g.panel.w - 2.0f * across(inset), g.panel.h - 2.0f * inset};
        if (!neonRing(p, inner, th.hair, g.panel.h * kPlateRound * 0.72f)) {
            neonPanel(p, inner, 0x00000000u, th.hair, 0.0008f * h.scale,
                      g.panel.h * kPlateRound * 0.72f, 0.0f, 0);
        }
        // The rule under the row of words, which is where the reference separates the header from the
        // instruments. It closes the header band, so it can never fall across a well the way a fixed share of
        // the plate's height could. A line has no curve in it, so this one is honestly a rectangle.
        const float rule = g.head.y + g.head.h * 0.86f;
        fill(p, Rect{g.panel.x + g.panel.w * 0.05f, rule, g.panel.w * 0.90f, g.panel.h * 0.006f},
             inkWith(th.violet, 0x3A));
        // No wash. The reference's plate is lit from above by a radial gradient that has no edge to find, and
        // this host has no gradient, no mask and no alpha ramp on a rectangle - only a colour and a box. Three
        // stacked bands were tried and the driver read them for what they are: three boxes, the topmost one
        // standing out behind the revs. A flat field of the third accent would need a baked gradient sprite, which
        // is a fixed-art file rather than a shape in a colour (see the loader note above), so the plate stays dark
        // and carries its violet in the frame, the hairline and the rule instead.
    }
    // No straight outline. A border drawn as four lines is what makes an overlay look like a window parked
    // on the game; the glow that fades out into it is what makes it look like part of the dashboard.

    char buf[32];
    // The word inside the shape it names, along that shape's top, and the room left under it for the figure to be
    // centred in. A bare bar and a bare number have to be remembered rather than read, and the whole point of the
    // cluster is that it is read without thinking - which is why the word moved in with its number instead of
    // staying on the plate above it, where the eye had to carry it down at every glance. It is laid after the well,
    // or the well's body would paint over it. The strip is too short to carry one, so it hands the band back whole.
    const float capSize = 0.010f * h.scale;
    const auto caption = [&](const Rect& band, const char* word, uint32_t tint) {
        if (h.bar || band.w <= 0.0f) return band;
        const float at = band.y + band.h * 0.105f;
        label(p, band.x + band.w * 0.5f, at, capSize, Align::kCenter, word, tint);
        const float under = at + capSize * 0.85f;
        return Rect{band.x, under, band.w, band.y + band.h - under};
    };
    // A figure sunk into the plate in a rounded well, edged in one of the accents. The corners are a good
    // fraction of the block's own height, because a radius small enough to be polite on a shape this size is
    // also small enough to read as a cut corner. The bottom is the plate colour pushed darker rather than a
    // colour of its own, so a driver who repaints the plate repaints the wells with it and the cluster stays
    // one object instead of a set of tiles.
    //
    // `round` is the corner as a fraction of the band's own height, and half of it is a capsule: a pill has no
    // straight run at its corner left over, which is why the gear block and the mode sign are asked for as
    // pills and the speed panel as a rounded rect. Where a baked curve cannot be loaded the same box is built
    // out of bands, and a band-built corner on a block this size is the one thing on the plate that shows it.
    const auto well = [&](const Rect& band, uint32_t tint, float round) {
        if (h.bar || band.w <= 0.0f) return;
        // The body has to be a colour the bake carries a picture for, and the plate's own is the one a driver
        // sets: a well tinted out of two colours is a hue no file has, and the whole capsule would fall back to
        // bands. The violet the reference's wells are cast in comes down the plate as a wash instead, laid under
        // every well by the code above, which is a rectangle and so costs nothing in curves.
        const uint32_t back = inkWith(th.panel, 0x80);
        if (round >= 0.5f && pillPanel(p, band, back, tint)) return;
        if (neonRect(p, band, back, tint, band.h * round)) return;
        neonPanel(p, band, back, tint, 0.0011f * h.scale, band.h * round, 0.0f, 0);
    };
    if (g.gear.w > 0) {
        well(g.gear, inkWith(th.cool, 0x88), 0.5f);  // the capsule the gear sits in, the roundest thing on the plate
        // The word is tinted the way the reference tints it - the capsule's own accent, so the eye finds the
        // number by the colour it already knows it by - and the number is centred in the room left under it.
        const Rect slot = caption(g.gear, "GEAR", th.cool);
        const char* text = "?";
        switch (live.display) {
        case sim::Display::kNeutral: text = "N"; break;
        case sim::Display::kReverse: text = "R"; break;
        // A dash says the mod has nothing to report; in automatic the mod is not the one picking gears,
        // and the driver wants to see that rather than a blank.
        case sim::Display::kOff: text = live.manual ? "-" : "A"; break;
        default: break;
        }
        if (live.display == sim::Display::kDigit) {
            std::snprintf(buf, sizeof(buf), "%d", live.gear);
            text = buf;
        }
        // The gear is the one thing a driver reads while looking at the road, so it is the biggest
        // mark on the plate and it wears the mod's colour when the mod is the one driving. Printed twice,
        // because the heavy numerals in the reference are the whole reason the plate reads at a glance.
        // The punch. A gear that arrives in the same frame the last one left is two unrelated numbers, and the
        // one thing a shift a driver cannot see has to give them is the proof that it happened - so the figure is
        // set down oversized and struck back to its own size over a fifth of a second, out of the plate's white
        // and into the accent it settles in. The number itself never moves or blurs: size and brightness are the
        // whole of it, and both are back to the settled mark inside kPopMs, which is shorter than any gear this
        // box has ever taken to answer.
        const uint32_t gearInk = live.stalled ? th.warn : (live.manual ? th.edge : th.ink);
        const float pop = digitPop();
        const float big = g.digit * (1.0f + 0.22f * (1.0f - pop));
        labelBold(p, g.gear.x + g.gear.w * 0.5f, lineTop(slot, big), big,
                  Align::kCenter, text, mixc(th.ink, gearInk, pop));
    }
    if (g.gate.w > 0) drawGate(p, g, h.scale, live, th);
    if (g.rpm.w > 0) {
        // The dial's own share, which is the engine's trailed by three frames at sixty and is the settled value
        // whenever the plate is not animating. It is read rather than live.rpmShare because the figure printed
        // over it below is made of the same number: a needle caught mid-sweep and a rev count that has already
        // landed would be two instruments disagreeing, on a plate that has only ever had one thing to say.
        const float share = clampF(g_motion.revs, 0, 1);
        const float barR = g.rpm.h * 0.5f;  // a pill: the ends are half-circles, not corners
        // The dial's face is a pill the marks sit inside, so the strip of them reads as an instrument set into
        // the plate rather than as paint laid over it.
        if (!capsuleFill(p, g.rpm, th.well)) {
            roundFill(p, g.rpm, th.well, barR);
        }
        Rect lit = g.rpm;
        // In the column the bar stands up, and the revs are its height. In the strip it lies down and
        // grows to the right, the way a tachometer sweep reads. One shape per silhouette, not one bar
        // drawn two ways.
        const bool upright = g.rpm.h > g.rpm.w;
        if (upright) {
            lit.y = g.rpm.y + g.rpm.h * (1.0f - share);
            lit.h = g.rpm.h * share;
        } else {
            lit.w = g.rpm.w * share;
        }
        if (h.bar || upright) {
            const uint32_t rev = share > 0.92f ? th.warn : th.edge;  // the limiter's own colour at the top
            if (!capsuleFill(p, lit, rev)) {
                roundFill(p, lit, rev, lit.h * 0.5f);
            }
        } else {
            // A row of marks instead of one bar, because a bar has to be looked at and marks can be seen out
            // of the corner of an eye. The colour walks the plate's two accents - the cool end at idle, the
            // hot one near the limiter, the redline's own colour over the last of them - and each mark's
            // height traces a shallow arc, so the strip of them reads as the face of a dial rather than as a
            // ruler. The pill they sit in is a baked curve; the marks themselves are rectangles because a
            // graduated dial is what the strip layout is meant to look like, not because the overlay cannot
            // draw an arc.
            const float inset = g.rpm.h * 0.5f / kAspect;  // the straight part of the well's length
            const Rect face{g.rpm.x + inset, g.rpm.y, g.rpm.w - inset * 2.0f, g.rpm.h};
            int n = face.w > 0.0f ? static_cast<int>(face.w / (0.0028f * h.scale)) : 0;
            if (n > 26) n = 26;  // the marks a dial wants, kept inside what a frame can be asked to draw
            if (n > 1) {
                const float seg = face.w / static_cast<float>(n);
                for (int i = 0; i < n; ++i) {
                    const float at = (static_cast<float>(i) + 0.5f) / static_cast<float>(n);
                    const float markH = face.h * (0.70f + 0.30f * std::sin(3.14159265f * at));
                    const bool red = at > 0.88f;
                    uint32_t c = red ? th.warn : tachInk(th, at);
                    if (at > share) c = inkWith(c, 0x2E);  // the part the engine has not reached yet
                    fill(p, Rect{face.x + seg * static_cast<float>(i) + seg * 0.22f,
                                 face.y + (face.h - markH) * 0.5f, seg * 0.56f, markH}, c);
                }
                // And the needle, in the text colour, standing over the whole face: where the engine is right
                // now, without a driver having to count marks to find out how close the limiter is.
                const float nx = face.x + face.w * share;
                const float half = seg * 0.28f;  // as wide as one of the marks, and the only one that overshoots
                const Rect needle{nx - half, g.rpm.y - g.rpm.h * 0.16f, half * 2.0f, g.rpm.h * 1.32f};
                const uint32_t ncol = live.stalled ? th.warn : th.ink;
                if (!capsuleFill(p, needle, ncol)) {
                    roundFill(p, needle, ncol, half);
                }
            } else {
                const uint32_t rev = share > 0.92f ? th.warn : th.edge;
                if (!capsuleFill(p, lit, rev)) {
                    roundFill(p, lit, rev, lit.h * 0.5f);
                }
            }
        }
    }
    if (g.rev.w > 0) {
        // The revs wear the caption line as their figure, unit and all: the bar under it has nothing else to
        // say what it is, and a bare number is a guess at one.
        const float size = 0.012f * h.scale;
        // The count the dial is drawn at rather than the count the engine is turning over: the share above times
        // the redline this frame's own readings imply. Made out of the same number as the needle, because the bar
        // and the figure over it are one instrument and a driver who reads revs off a scale has to be able to
        // trust the scale - and because a reading that trails by three frames is worth nothing if the number
        // beside it refused to. An engine with no redline implied by its readings - stalled, or not turning over
        // - has no share to trail either, and prints exactly what it is standing on.
        float shown = live.rpm;
        if (live.rpmShare > 0.004f && live.rpm > 1.0f) shown = g_motion.revs * (live.rpm / live.rpmShare);
        if (live.stalled) std::strcpy(buf, "STALLED");
        else std::snprintf(buf, sizeof(buf), "%.0f RPM", shown);
        label(p, g.rev.x + g.rev.w * 0.5f, lineTop(g.rev, size), size, Align::kCenter, buf,
              live.stalled ? th.warn : th.ink);
    }
    if (g.clutch.w > 0) {
        const float share = clampF(live.clutch, 0, 1);
        const float pill = g.clutch.h * 0.5f;
        if (!capsuleFill(p, g.clutch, th.well)) {
            roundFill(p, g.clutch, th.well, pill);
        }
        Rect lit = g.clutch;
        // A dump leaves the pedal at nothing and the needle climbing, which is what a clutch that has
        // simply failed to hold also looks like. So for the length of the hold the whole track lights in
        // the warning colour instead of the fraction the pedal has travelled: the bar says the
        // drivetrain is open because the driver asked it to be.
        if (live.dumping) {
            // the whole track, either shape
        } else if (g.clutch.h > g.clutch.w) {
            lit.y = g.clutch.y + g.clutch.h * (1.0f - share);
            lit.h = g.clutch.h * share;
        } else {
            lit.w = g.clutch.w * share;
        }
        // The pedal wears the plate's cool accent, which is the colour nothing else on this part of the
        // plate is, and turns to the warning colour while the plate is slipping: the pedal is coming up and
        // the engine is not yet the reason the wheels are turning.
        const uint32_t pedal = live.dumping || live.slip > 0.15f ? th.warn : th.cool;
        if (!capsuleFill(p, lit, pedal)) {
            roundFill(p, lit, pedal, pill);
        }
    }
    if (g.speed.w > 0) {
        well(g.speed, inkWith(th.edge, 0xAA), 0.34f);  // a panel, not a pill: it has room for corners that stop short
        const Rect slot = caption(g.speed, "SPEED", mixc(th.edge, th.ink, 0.35f));
        // Ground speed in miles an hour, which is the unit the driver asked for and the one the reference is
        // written in. The game reports metres a second, and nothing else in LSW converts, so the factor is
        // spelled out here rather than buried in a helper nobody else calls. It is the speed the plate is
        // showing rather than the speed the car is doing for the same reason the revs are: a figure that rolls
        // onto its new value can be read out of the corner of an eye, and one that jumps has to be looked at.
        // The follow is short enough that the two are the same number within a tenth of a second, and the floor
        // below is what makes a stopped car read as stopped rather than as crawling.
        float mph = g_motion.pace;
        if (mph < 0.5f) mph = 0.0f;  // a car creeping at half a mile an hour is stopped for this purpose
        std::snprintf(buf, sizeof(buf), "%.0f", mph);
        const float big = 0.024f * h.scale;
        const Rect band{slot.x, slot.y, slot.w, slot.h * 0.66f};
        labelBold(p, band.x + band.w * 0.5f, lineTop(band, big), big, Align::kCenter, buf, th.ink);
        label(p, g.speed.x + g.speed.w * 0.5f, slot.y + slot.h * 0.72f, capSize, Align::kCenter,
              "MPH", th.dim);
    }
    if (g.mode.w > 0) {
        // No caption: the word it writes is the label, and the speed above it already owns this column's
        // line of small words.
        const char* word = live.manual ? "MANUAL" : "AUTO";
        // A pill either way, and the quiet edge only while the mod is the one picking gears: in automatic the
        // sign is there to say LSW is standing by, so it keeps the plate's own colour and nothing more.
        well(g.mode, live.manual ? inkWith(th.violet, 0xAA) : inkWith(th.ink, 0x40), 0.5f);
        if (h.bar) {
            // The strip runs a left margin down its right column; there is no room in it for anything else.
            label(p, g.mode.x, lineTop(g.mode, 0.016f * h.scale), 0.016f * h.scale, Align::kLeft, word,
                  live.manual ? th.edge : th.dim);
        } else {
            // The three marks the reference sets before the mode sign, in the plate's three accents. They stand
            // upright: a rectangle cannot be slanted, and the slanted ones in the picture are drawn as art,
            // which this layer has no way to do.
            const float size = 0.014f * h.scale;
            const float barW = 0.0016f * h.scale;
            const float barGap = 0.0016f * h.scale;
            const float air = 0.004f * h.scale;
            const float total = barW * 3.0f + barGap * 2.0f + air + wof(p, word, size);
            float at = g.mode.x + (g.mode.w - total) * 0.5f;
            if (at < g.mode.x + 0.002f * h.scale) at = g.mode.x + 0.002f * h.scale;
            const float top = lineTop(g.mode, size);
            for (int i = 0; i < 3; ++i) {
                const uint32_t c = i == 0 ? th.cool : (i == 1 ? th.edge : th.violet);
                fill(p, Rect{at, top + size * 0.16f, barW, size * 0.68f},
                     live.manual ? c : inkWith(c, 0x40));
                at += barW + barGap;
            }
            label(p, at + air, top, size, Align::kLeft, word, live.manual ? th.edge : th.dim);
        }
    }
    if (g.note.h > 0 && live.note && *live.note) {
        // Its own band, its own background, measured against the font the overlay is actually using.
        // The column keeps its shape whatever this says, which is the point of keeping it out of it.
        const float size = 0.014f * h.scale;
        const float npad = 0.004f;
        const float nw = wof(p, live.note, size) + npad * 2.0f;
        float nx = g.note.x;
        if (nx + nw > 0.995f) nx = 0.995f - nw;
        if (h.bar) {
            roundFill(p, Rect{nx, g.note.y, nw, g.note.h}, h.back, kPlateCorner);
        } else {
            // The same rounded, edged language as the plate, in the colour a refusal is written in, so the
            // sentence looks like it came off the same instrument rather than from a different mod.
            const Rect box{nx, g.note.y, nw, g.note.h};
            const uint32_t edge = inkWith(th.warn, 0x8C);  // the warning hue, which is a colour the bake has
            if (!neonRect(p, box, h.back, edge, box.h * 0.42f)) {
                neonPanel(p, box, h.back, edge, 0.0011f * h.scale, box.h * 0.42f, 0.0f, 0);
            }
        }
        label(p, nx + npad, lineTop(g.note, size), size, Align::kLeft, live.note, th.warn);
    }
    // What the frame just laid down, for the self-check to read. The menu is painted before this, which is why
    // the count is taken here rather than in the row.
    g_bakedGauge = g_bakedThisFrame;
}

}  // namespace lsw::ui
