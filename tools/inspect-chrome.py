#!/usr/bin/env python3
"""Contacts sheet for the baked chrome, so the curves can be looked at before they are deployed.

Writes build/_chrome.png. The pieces are assembled the way the layer assembles them - a baked end, a
straight middle drawn by drawRect, a baked end - because that is the only way a pill of any length can
come out of an overlay that has no curves in it. The zoom tile is the same pixels at six times with no
interpolation, which is where a staircase shows and a curve does not.

    python tools/inspect-chrome.py
"""

import os
from PIL import Image

here = os.path.dirname(os.path.abspath(__file__))
root = os.path.dirname(here)
assets = os.path.join(root, "assets", "chrome")
BG = (10, 12, 16, 255)
COLOUR = os.environ.get("LSW_CHROME_PROBE", "FF2E88")
OUT2 = 2      # the files carry two pixels per 1080p pixel
BLEED = 14    # and the sprite's own margin, so the shape inside it is off the tile's edge by this
R = 40        # the radius the ends and the disc are baked at
SHAPE_R = R   # the same radius, under the name the generator uses


def load(kind, colour=None):
    img = Image.open(os.path.join(assets, "lsw-%s-%s.png" % (kind, colour or COLOUR))).convert("RGBA")
    return img.resize((img.width // OUT2, img.height // OUT2), Image.LANCZOS)


def over(img):
    out = Image.new("RGBA", img.size, BG)
    out.alpha_composite(img, (0, 0))
    return out


def assemble(left, right, width, filled):
    """A capsule of `width`: the two baked ends with a plain rectangle of the same colour between them."""
    tile = left.width
    c = tile * 0.5
    out = Image.new("RGBA", (int(width + tile), tile), BG)
    rgb = tuple(int(COLOUR[i:i + 2], 16) for i in (0, 2, 4))
    out.alpha_composite(left, (0, 0))
    if filled:
        out.alpha_composite(Image.new("RGBA", (int(width), int(2 * R)), rgb + (255,)),
                            (int(c), int(c - R)))
    else:
        out.alpha_composite(Image.new("RGBA", (int(width), 4), rgb + (255,)), (int(c), int(BLEED)))
        out.alpha_composite(Image.new("RGBA", (int(width), 4), rgb + (255,)),
                            (int(c), int(tile - BLEED - 4)))
    out.alpha_composite(right, (int(width), 0))
    return out


def standing(bottom, top, thick, length, filled):
    """A standing capsule, built the way lsw_ui's capsuleFill and pillPanel build one.

    The column the driver runs is upright, and a picture cannot be rotated, so its caps are the files baked
    facing up and down. `thick` is the bar's width in 1080p pixels and the end's radius is half of it, which
    sets the scale the tile is drawn at: the file carries a disc of SHAPE_R plus BLEED of light, so the tile
    comes out 1.35 times the thickness and the curve lands where the body's straight run begins.
    """
    s = thick / (2.0 * SHAPE_R)
    side = int(round((2.0 * SHAPE_R + 2.0 * BLEED) * s))
    bleed = (side - thick) * 0.5
    out = Image.new("RGBA", (side, int(round(length + 2.0 * bleed))), BG)
    rgb = tuple(int(COLOUR[i:i + 2], 16) for i in (0, 2, 4))
    cx = side * 0.5
    half = thick * 0.5
    run = int(round(length - thick))
    # The tile's middle is the disc's centre, and the bar's straight part ends half a thickness from its tip,
    # so the tile hangs from there: the canvas starts one bleed above the bar for the maths to come out even.
    for img, cy in ((top, bleed + half), (bottom, bleed + length - half)):
        out.alpha_composite(img.resize((side, side), Image.LANCZOS), (0, int(round(cy - cx))))
    if filled:
        out.alpha_composite(Image.new("RGBA", (thick, run), rgb + (255,)),
                            (int(round(bleed)), int(round(bleed + half))))
    else:
        hair = max(1, int(round(thick * (4.0 / 40.0))))
        for x in (bleed, bleed + thick - hair):
            out.alpha_composite(Image.new("RGBA", (hair, run), rgb + (255,)),
                                (int(round(x)), int(round(bleed + half))))
    return out


plate = over(load("plate"))
zoom = plate.crop((0, 0, 110, 110)).resize((440, 440), Image.NEAREST)
pill = assemble(load("ringL"), load("ringR"), 180, False)
lit = assemble(load("fillL"), load("fillR"), 180, True)
track = standing(load("ringB"), load("ringT"), 60, 200, False)
stand = standing(load("fillB"), load("fillT"), 60, 200, True)
knob = over(load("disc"))


def rounded(w, h, back=BG):
    """A panel the way the menu will build one: four corner tiles, four strips, nothing else.

    The corner tile's side is the radius plus the bleed, so the panel's own corner sits inset by the
    bleed and the strips have to start where the arc ends. Pass a transparent `back` for the border on
    its own, to lay over a body."""
    out = Image.new("RGBA", (w, h), back)
    tl, tr, bl, br = load("corTL"), load("corTR"), load("corBL"), load("corBR")
    eh, ev = load("edgeH"), load("edgeV")
    s = tl.width
    # The arc's two tangent points are where its straight edges take over: the top edge starts at the
    # tile's far side, the left edge likewise. A strip that starts anywhere else leaves a gap or runs on
    # past the corner and pokes out of the panel.
    out.alpha_composite(tl, (0, 0))
    out.alpha_composite(tr, (w - s, 0))
    out.alpha_composite(bl, (0, h - s))
    out.alpha_composite(br, (w - s, h - s))
    out.alpha_composite(eh.resize((w - 2 * s, eh.height), Image.BILINEAR), (s, 0))
    out.alpha_composite(eh.resize((w - 2 * s, eh.height), Image.BILINEAR), (s, h - eh.height))
    out.alpha_composite(ev.resize((ev.width, h - 2 * s), Image.BILINEAR), (0, s))
    out.alpha_composite(ev.resize((ev.width, h - 2 * s), Image.BILINEAR), (w - ev.width, s))
    return out


panel = rounded(420, 170)
panel_zoom = panel.crop((0, 0, 130, 130)).resize((390, 390), Image.NEAREST)


def body(w, h, colour="121417"):
    """A panel's inside the way `solidPanel` builds one: four filled corner tiles and three rectangles.

    A border baked to remove a stair-step is worth nothing if the dark behind it puts the step back just inside
    the neon, so the body has its own quarter tiles. They are the same tile at the same radius as the ring's,
    placed the same way, with the arc's two tangent points as the seams: the top and bottom runs start where an
    edge stops being curved and the middle band spans the full width, because past a tangent the side is straight.
    """
    out = Image.new("RGBA", (w, h), BG)
    tl, tr, bl, br = load("solTL", colour), load("solTR", colour), load("solBL", colour), load("solBR", colour)
    s = tl.width          # radius + bleed
    rad = s - BLEED       # ... and the radius the tile was baked at
    rgb = tuple(int(colour[i:i + 2], 16) for i in (0, 2, 4)) + (255,)
    out.alpha_composite(Image.new("RGBA", (w - 2 * s, rad), rgb), (s, BLEED))
    out.alpha_composite(Image.new("RGBA", (w - 2 * s, rad), rgb), (s, h - s))
    out.alpha_composite(Image.new("RGBA", (w - 2 * BLEED, h - 2 * s), rgb), (BLEED, s))
    out.alpha_composite(tl, (0, 0))
    out.alpha_composite(tr, (w - s, 0))
    out.alpha_composite(bl, (0, h - s))
    out.alpha_composite(br, (w - s, h - s))
    return out


# The pair as the layer draws it: the body first, the border stretched over it, so what is being looked at is a
# panel's silhouette rather than two halves of one. The zoom is the corner where the two meet.
CLEAR = (0, 0, 0, 0)
filled = body(420, 170)
filled.alpha_composite(rounded(420, 170, CLEAR), (0, 0))
filled_zoom = filled.crop((0, 0, 130, 130)).resize((390, 390), Image.NEAREST)

pad = 12
rows = [[plate, zoom], [pill, knob], [lit], [track, stand], [panel, panel_zoom], [filled, filled_zoom]]
width = max(sum(t.width for t in row) + pad * (len(row) + 1) for row in rows)
sheet = Image.new("RGBA", (width, sum(max(t.height for t in row) for row in rows)
                           + pad * (2 + len(rows))), (6, 7, 9, 255))
y = pad
for row in rows:
    x = pad
    h = max(t.height for t in row)
    for tile in row:
        sheet.alpha_composite(tile, (x, y))
        x += tile.width + pad
    y += h + pad
out = os.path.join(root, "build", "_chrome.png")
os.makedirs(os.path.dirname(out), exist_ok=True)
sheet.convert("RGB").save(out)
print("[ok]", out, sheet.size)
print("     at 1080p: plate", plate.size, "end tile", lit.height, "corner tile", load("corTL").size,
      "colour", COLOUR)
