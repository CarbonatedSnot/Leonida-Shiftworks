#!/usr/bin/env python3
"""Rasterises the gauge's chrome to alpha PNGs, so the curves on screen are real curves.

ViceHook 0.3.3 hands a plugin drawRect, drawText, createTexture and drawImage. There is no polygon,
no line, no mask and no path, so anything built out of rect and text alone can only ever be a
staircase of straight edges - which is exactly what it looks like. A PNG is the one thing on that
list that brings an anti-aliased curve into the frame: the curve is computed once here at eight times
the size it is drawn at, and the overlay only stretches it.

Twenty-five shapes, each baked in every colour a gauge can be drawn in, because drawImage has no tint: a
magenta rail and a cyan rail are two pictures, not one picture and a colour. That is lsw_ui.cpp's
eight-colour kPalette - what the colour rows cycle through - plus the three colours settings files written
before the palette existed still hold, so an existing install gets curves too, plus the one grey the shifter
is machined in.

    plate      the cluster's frame, and the light it throws. Baked at the minimap's own aspect, which
               is the plate's aspect whatever the driver's scale is, so it never distorts.
    ringL/R/
    T/B        one rounded end of a panel's outline, facing each way: a pill is a ring at both ends with a
               straight run of edge between them, and the straight parts are what drawRect is good at.
    fillL/R/
    T/B        one rounded end of a lit bar, facing each way. A capsule of any length is a fill at both
               ends and a rectangle between them.
    corTL/TR/
    BL/BR      one quarter of a big rounded rect's corner, for the menu's panels: four of them and four
               strips make a border of any radius, which a single baked picture cannot be at two window
               sizes.
    edgeH/V    a straight run of the same border, with the same light on it, pulled to any length.
    solTL/TR/
    BL/BR      the same quarter, filled instead of ringed: four of them and three rectangles make a body with
               real corners, so the dark inside a panel is not the staircase the border was baked to remove.
    disc       a whole filled circle: what a lit mark looks like, with the light it throws.
    capL/R/
    T/B        a capsule end with no light on it, for shapes that have to be one flat colour where they cross.
    ball       the same, whole: the shifter's rails, its sockets and the knob parked in one of them.

The gate is why the last family exists. Every part of it is the same metal, and a track built out of
translucent parts is a different colour wherever two of them overlap: a rail over a plate, a socket over
that rail, the cross bar under both. Drawn opaque, an overlap is a no-op and the shifter reads as one piece
of hardware with a silhouette rather than a stack of stickers.

The files go to assets/chrome/ and deploy beside the .asi, into <mods>/lsw-chrome/. Geometry is stated
in 1080p pixels: the plate's size on screen is the minimap's size, measured the same way (lsw_ui.h's
kRadar* constants), and a bar's end is drawn into a square, so one bake serves every bar height.

    python tools/make-chrome.py
"""

import os
from PIL import Image, ImageDraw, ImageFilter

PLATE_W = 301    # kRadarRight - kRadarLeft, across a 1919-wide frame
PLATE_H = 167    # kRadarBottom - kRadarTop, the same way
PLATE_R = 48     # the plate's corner, which the layout takes as g.panel.h * 0.30
BLEED = 14       # how far the light is allowed past the edge it is thrown from, and the sprite's margin
RING = 2         # the neon tube itself, in 1080p pixels. The reference plate is drawn with 2px borders on a
                 # 620px panel, and the panel on screen is 301 of them, so a tube this wide is the same
                 # weight at the same size - which is what the heavier one was not.
SHAPE_R = 40     # a capsule's end, and a disc's radius, at the size they are baked at

OUT = 2          # pixels per 1080p pixel in the file, so a 4K frame still reads a curve
SS = 4           # and it is drawn at four times that, then pulled down: that is where the smoothness is
K = OUT * SS


def scaled(v):
    return int(round(v * K))


def canvas(size):
    return Image.new("RGBA", (size[0] * K, size[1] * K), (0, 0, 0, 0))


def finish(img, size):
    return img.resize((size[0] * OUT, size[1] * OUT), Image.LANCZOS)


def hexs(rgb):
    return "%02X%02X%02X" % rgb


# lsw_ui.cpp's kPalette, minus its alpha: the eight colours a colour row cycles through.
PALETTE = [
    (0xFF, 0xFF, 0xFF),
    (0xFF, 0x2E, 0x88),
    (0x22, 0xD3, 0xEE),
    (0xBF, 0xF1, 0xFF),
    (0xFF, 0x4D, 0x5E),
    (0x9D, 0x5C, 0xFF),
    (0xDD, 0xE2, 0xE8),
    (0x12, 0x14, 0x17),
]

# The three colours every Leonida ShiftWorks settings file written before the palette existed can hold: the
# plate's black, the turquoise and the pink the first releases were branded in. drawImage has no tint, so a
# colour with no file has no picture and that driver reads bands while everyone else reads curves - and a
# settings file is not something a mod gets to repaint on its own. Baked alongside the palette so an existing
# install comes out smooth the way a new one does.
LEGACY = [(0x0C, 0x0F, 0x13), (0x2C, 0xE0, 0xC8), (0xFF, 0x6E, 0x9C)]

# The shifter's metal, which is not a colour a driver cycles. The gate is drawn at full strength so the rails,
# the cross bar and the sockets all land on the plate as the same tone and no crossing of two of them shows -
# and the tone is the one the old translucent gate came out at, measured off where a rail over the plate's own
# black settled, so the fix takes the seams out without taking the brightness out with them.
METAL = (0x8C, 0x90, 0x9B)

COLOURS = PALETTE + LEGACY + [METAL]


def throw(base, shape, sigmas, alphas):
    """Stack blurred copies of a shape under itself: the light a neon edge throws.

    Two rather than one. A single blur is a flat halo; the reference's tubes have a bright band
    clinging to the line with a wide dim field behind it, and that is what reads as light."""
    for sigma, alpha in zip(sigmas, alphas):
        band = shape.copy()
        band.putalpha(band.getchannel("A").point(lambda a: (a * alpha) // 255))
        base.alpha_composite(band.filter(ImageFilter.GaussianBlur(max(1, sigma * K))), (0, 0))
    return base


def plate(rgb):
    """The frame the cluster stands in: a rounded rect drawn as a ring, its middle left clear."""
    size = (PLATE_W + 2 * BLEED, PLATE_H + 2 * BLEED)
    img = canvas(size)
    ring = Image.new("RGBA", img.size, (0, 0, 0, 0))
    ImageDraw.Draw(ring).rounded_rectangle(
        [scaled(BLEED), scaled(BLEED), scaled(BLEED + PLATE_W), scaled(BLEED + PLATE_H)],
        radius=scaled(PLATE_R), outline=rgb + (255,), width=scaled(RING))
    throw(img, ring, (7.0, 2.2), (150, 240))
    img.alpha_composite(ring, (0, 0))
    return finish(img, size)


def clip(shape_size, cut, facing):
    """Keep one half of a sprite, from its midline out - the half a bar's end is made of.

    `facing` is which way the cap points. The overlay has no way to rotate a picture, so a standing bar needs
    caps baked facing up and down as much as a lying one needs the pair, and the four are the same disc cut
    along one of two lines."""
    mask = Image.new("L", shape_size, 0)
    last0, last1 = shape_size[0] - 1, shape_size[1] - 1
    c = scaled(cut)
    box = {"l": (0, 0, c, last1), "r": (c, 0, last0, last1),
           "t": (0, 0, last0, c), "b": (0, c, last0, last1)}[facing]
    ImageDraw.Draw(mask).rectangle(list(box), fill=255)
    return mask


def ringEnd(rgb, facing):
    """One rounded end of a panel's outline, for the pill a value sits inside."""
    side = 2 * SHAPE_R + 2 * BLEED
    img = canvas((side, side))
    ring = Image.new("RGBA", img.size, (0, 0, 0, 0))
    ImageDraw.Draw(ring).ellipse(
        [scaled(BLEED), scaled(BLEED), scaled(side - BLEED), scaled(side - BLEED)],
        outline=rgb + (255,), width=scaled(RING))
    ring.putalpha(Image.composite(ring.getchannel("A"), Image.new("L", img.size, 0),
                                  clip(img.size, side * 0.5, facing)))
    throw(img, ring, (6.0, 2.0), (140, 240))
    img.alpha_composite(ring, (0, 0))
    return finish(img, (side, side))


def fillEnd(rgb, facing):
    """One rounded end of a lit bar: half a filled disc, so the bar it caps ends in a true semicircle."""
    side = 2 * SHAPE_R + 2 * BLEED
    img = canvas((side, side))
    body = Image.new("RGBA", img.size, (0, 0, 0, 0))
    ImageDraw.Draw(body).ellipse(
        [scaled(BLEED), scaled(BLEED), scaled(side - BLEED), scaled(side - BLEED)], fill=rgb + (255,))
    body.putalpha(Image.composite(body.getchannel("A"), Image.new("L", img.size, 0),
                                  clip(img.size, side * 0.5, facing)))
    throw(img, body, (6.0, 2.0), (120, 255))
    img.alpha_composite(body, (0, 0))
    return finish(img, (side, side))


def disc(rgb):
    """A filled circle with light off its rim: what a lit mark on the plate is made of."""
    side = 2 * SHAPE_R + 2 * BLEED
    img = canvas((side, side))
    body = Image.new("RGBA", img.size, (0, 0, 0, 0))
    ImageDraw.Draw(body).ellipse(
        [scaled(BLEED), scaled(BLEED), scaled(side - BLEED), scaled(side - BLEED)], fill=rgb + (255,))
    throw(img, body, (8.0, 3.0), (110, 200))
    img.alpha_composite(body, (0, 0))
    return finish(img, (side, side))


def ball(rgb):
    """A filled circle and nothing else: the gate's sockets, and the lever parked in one of them.

    The same tile as `disc`, the same centre and the same margin, with the throw left out of it. That throw is
    one of the two reasons two overlapping shapes read as three colours, and a shifter is machined hardware
    rather than a lamp. The other is a body that is only partly there: these are drawn at full strength."""
    side = 2 * SHAPE_R + 2 * BLEED
    img = canvas((side, side))
    ImageDraw.Draw(img).ellipse(
        [scaled(BLEED), scaled(BLEED), scaled(side - BLEED), scaled(side - BLEED)], fill=rgb + (255,))
    return finish(img, (side, side))


def capEnd(rgb, facing):
    """One rounded end of a matte capsule: half of `ball`, cut the way `fillEnd` is.

    For the shapes that have to come out one flat colour across a join. A rail is two of these with a rectangle
    of the same metal between them, so where the cross bar meets a rail and a socket meets both, the metal
    covers metal instead of stacking a fifth shade of it on top of the first."""
    side = 2 * SHAPE_R + 2 * BLEED
    img = canvas((side, side))
    body = Image.new("RGBA", img.size, (0, 0, 0, 0))
    ImageDraw.Draw(body).ellipse(
        [scaled(BLEED), scaled(BLEED), scaled(side - BLEED), scaled(side - BLEED)], fill=rgb + (255,))
    body.putalpha(Image.composite(body.getchannel("A"), Image.new("L", img.size, 0),
                                  clip(img.size, side * 0.5, facing)))
    img.alpha_composite(body, (0, 0))
    return finish(img, (side, side))


def solidCorner(rgb, left, top):
    """One quarter of a filled rounded rect, for the body a border is drawn over.

    A panel's edge can be baked, but the dark inside it still has corners, and a corner built from stacked
    bands is the staircase the border was meant to get rid of - it shows as a notch just inside the neon. Same
    tile, same arc centre, same placement as corner(), with the quarter filled instead of ringed and no light
    thrown: a fill is not a lamp.
    """
    side = SHAPE_R + BLEED
    img = canvas((side, side))
    cx = img.width if left else 0
    cy = img.height if top else 0
    r = scaled(SHAPE_R)
    body = Image.new("RGBA", img.size, (0, 0, 0, 0))
    ImageDraw.Draw(body).ellipse([cx - r, cy - r, cx + r, cy + r], fill=rgb + (255,))
    img.alpha_composite(body, (0, 0))
    return finish(img, (side, side))


def corner(rgb, left, top):
    """A quarter of a panel's rounded corner: the outline and the light it throws.

    Four of these and four straight strips make a rounded rect of any radius and any size, which is what
    the menu needs: its panel is far too big to bake whole, and a quarter tile is the same file at 1080p
    and at 4K. The tile covers the panel's corner plus the light outside it, so the arc's centre lands on
    the tile's corner diagonally opposite the one the panel's corner occupies - and the circle, drawn
    whole there, comes out clipped to the quarter the tile can show.

    `left` is which side of the panel this is: a top-left corner has its centre at the tile's bottom right."""
    side = SHAPE_R + BLEED
    img = canvas((side, side))
    cx = img.width if left else 0
    cy = img.height if top else 0
    r = scaled(SHAPE_R)
    ring = Image.new("RGBA", img.size, (0, 0, 0, 0))
    ImageDraw.Draw(ring).ellipse([cx - r, cy - r, cx + r, cy + r], outline=rgb + (255,),
                                 width=scaled(RING))
    throw(img, ring, (6.0, 2.0), (140, 240))
    img.alpha_composite(ring, (0, 0))
    return finish(img, (side, side))


def strip(rgb, horizontal):
    """A straight run of the same edge, glowing like the corners do, stretched along its length.

    The light only varies across the line, never along it, so one short tile pulls to any length without
    bending anything. Without these, a panel built from four corners has neon at its corners and a bare
    hairline between them. The panel's own edge runs down the tile's middle, which is where the corner's
    arc meets it."""
    thick = 2 * BLEED
    size = (4 * thick, thick) if horizontal else (thick, 4 * thick)
    img = canvas(size)
    line = Image.new("RGBA", img.size, (0, 0, 0, 0))
    w = scaled(RING)
    mid = img.height // 2
    if horizontal:
        ImageDraw.Draw(line).rectangle([0, mid - w // 2, img.width, mid - w // 2 + w],
                                       fill=rgb + (255,))
    else:
        cx = img.width // 2
        ImageDraw.Draw(line).rectangle([cx - w // 2, 0, cx - w // 2 + w, img.height],
                                       fill=rgb + (255,))
    throw(img, line, (6.0, 2.0), (140, 240))
    img.alpha_composite(line, (0, 0))
    return finish(img, size)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    out = os.path.join(os.path.dirname(here), "assets", "chrome")
    os.makedirs(out, exist_ok=True)
    made = 0
    for rgb in COLOURS:
        name = hexs(rgb)
        for kind, img in (("plate", plate(rgb)), ("ringL", ringEnd(rgb, "l")),
                          ("ringR", ringEnd(rgb, "r")), ("ringT", ringEnd(rgb, "t")),
                          ("ringB", ringEnd(rgb, "b")), ("fillL", fillEnd(rgb, "l")),
                          ("fillR", fillEnd(rgb, "r")), ("fillT", fillEnd(rgb, "t")),
                          ("fillB", fillEnd(rgb, "b")), ("disc", disc(rgb)),
                          ("corTL", corner(rgb, True, True)), ("corTR", corner(rgb, False, True)),
                          ("corBL", corner(rgb, True, False)), ("corBR", corner(rgb, False, False)),
                          ("solTL", solidCorner(rgb, True, True)),
                          ("solTR", solidCorner(rgb, False, True)),
                          ("solBL", solidCorner(rgb, True, False)),
                          ("solBR", solidCorner(rgb, False, False)),
                          ("edgeH", strip(rgb, True)), ("edgeV", strip(rgb, False)),
                          ("ball", ball(rgb)), ("capL", capEnd(rgb, "l")),
                          ("capR", capEnd(rgb, "r")), ("capT", capEnd(rgb, "t")),
                          ("capB", capEnd(rgb, "b"))):
            img.save(os.path.join(out, "lsw-%s-%s.png" % (kind, name)), optimize=True)
            made += 1
    print("[ok] %d chrome png files in assets/chrome (%d shapes x %d colours)" % (
        made, 25, len(COLOURS)))
    print("     plate %dx%d at 1080p, corner %d, ring %d, bleed %d, ends %d radius" % (
        PLATE_W + 2 * BLEED, PLATE_H + 2 * BLEED, PLATE_R, RING, BLEED, SHAPE_R))


if __name__ == "__main__":
    main()
