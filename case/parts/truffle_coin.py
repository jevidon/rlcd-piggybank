import math

from nurb import *
from system import *

GLYPH_BASE_HEIGHT = 9.6  # the glyph below is drawn this tall at scale 1, ticks included
GLYPH_STROKE = 1.2  # its stroke at scale 1
GLYPH_SMALLEST_GAP = 1.0  # its narrowest gap (between the two ticks) at scale 1
LOGO_RIM = 1.2  # plain face kept between the logo and the chamfered edge
LOGO_MARGIN = 0.4  # the logo's lowest point stays this far above the slot, coin pressed


def bitcoin_glyph(k):
    """The B with two ticks above and two below, upright, centred on its bounding box.
    Built from rectangles and circles so it is the same on every machine (no font)."""
    s = GLYPH_STROKE * k
    hb = 7.0 * k  # the letter, without ticks
    mid0, mid1 = 3.0 * k, 3.0 * k + s  # the middle bar
    ru, xu = (hb - mid0) / 2, 2.4 * k  # upper bowl: radius, where its arc starts
    rl, xl = mid1 / 2, 2.9 * k  # lower bowl, a little wider like the real mark

    def rect(x0, x1, y0, y1):
        return Pos((x0 + x1) / 2, (y0 + y1) / 2) * Rectangle(x1 - x0, y1 - y0)

    upper = rect(0, xu, mid0, hb) + Pos(xu, (mid0 + hb) / 2) * Circle(ru)
    upper -= rect(s, xu, mid1, hb - s) + Pos(xu, (mid0 + hb) / 2) * Circle(ru - s)
    lower = rect(0, xl, 0, mid1) + Pos(xl, mid1 / 2) * Circle(rl)
    lower -= rect(s, xl, s, mid0) + Pos(xl, mid1 / 2) * Circle(rl - s)
    glyph = upper + lower
    tick, tick_w, overlap = 1.3 * k, 1.0 * k, 0.2 * k
    for x0 in (0.0, (1.0 + GLYPH_SMALLEST_GAP) * k):  # the left pair flush with the stem
        glyph += rect(x0, x0 + tick_w, hb - overlap, hb + tick)
        glyph += rect(x0, x0 + tick_w, -tick, overlap)
    bb = glyph.bounding_box()
    return Pos(-(bb.min.X + bb.max.X) / 2, -(bb.min.Y + bb.max.Y) / 2) * glyph


@part
def truffle_coin(wall_thickness=WALL, logo_height=11.0, engraving_depth=0.6, draft=False):
    """The KEY button: a coin standing in a slot on the pig's back, with the Bitcoin
    mark engraved on its face. Prints lying on its back face.

    wall_thickness: the pig's wall thickness, which sets where the coin's foot catches
    logo_height: height of the Bitcoin mark, ticks included
    engraving_depth: how deep the mark is cut into the coin's face
    """
    k = logo_height / GLYPH_BASE_HEIGHT
    if GLYPH_STROKE * k < 1.0 or GLYPH_SMALLEST_GAP * k < 0.8:
        reject(
            f"logo_height {logo_height:g} makes strokes {GLYPH_STROKE * k:.2f} and gaps "
            f"{GLYPH_SMALLEST_GAP * k:.2f}mm: a 0.4 nozzle needs 1.0 and 0.8, so at least "
            f"{GLYPH_BASE_HEIGHT / GLYPH_STROKE:.1f}",
            param="logo_height",
        )
    if not 0.2 <= engraving_depth <= COIN_THICKNESS - 1.6:
        reject(f"engraving_depth runs 0.2 to {COIN_THICKNESS - 1.6:g}", param="engraving_depth")

    inner_top = TOP_Y - wall_thickness
    shoe_y = (inner_top - COIN_SHOE_HEIGHT, inner_top)
    shoe_x = (COIN_X - COIN_SHOE_HALF - 0.5, COIN_X + COIN_SHOE_HALF + 0.5)
    stem_x = (BUTTON_X[0] - COIN_STEM_WIDTH / 2, BUTTON_X[0] + COIN_STEM_WIDTH / 2)
    tip_y = BUTTON_TIP_Y + COIN_REST_GAP
    # below this the stem has to pass behind the PCB: the switch tips sit inside its edge
    step_y = BOARD_Y[1] + POCKET_CLEARANCE + COIN_TRAVEL + 0.05
    tip_front = PCB_Z[0] - POCKET_CLEARANCE

    def rect(xs, ys):
        return Pos((xs[0] + xs[1]) / 2, (ys[0] + ys[1]) / 2) * Rectangle(xs[1] - xs[0], ys[1] - ys[0])

    # the disc stops at the wall's inside face; below it the coin is a foot and a stem
    r = COIN_RADIUS
    disc = Pos(COIN_DISC_X, COIN_CENTRE_Y) * Circle(r) & rect(
        (COIN_DISC_X - r - 1, COIN_DISC_X + r + 1), (inner_top - 0.01, COIN_CENTRE_Y + r + 1)
    )
    profile = disc + rect(shoe_x, shoe_y) + rect(stem_x, (step_y, shoe_y[0] + 0.01))
    coin = slab(profile, COIN_Z[0], COIN_Z[1])
    coin += slab(rect(stem_x, (tip_y, step_y + 0.01)), COIN_Z[0], tip_front)
    # the foot reaches forward under the front half's wall: that is what keeps it in
    coin += slab(rect(shoe_x, shoe_y), COIN_Z[1] - 0.01, COIN_Z[1] + COIN_SHOE_EXTRA)

    if not draft:
        # the disc's front rim, which is the top while printing; the back lies on the bed
        rim = [
            e
            for e in coin.edges()
            if abs(e.bounding_box().min.Z - COIN_Z[1]) < 1e-3
            and abs(e.bounding_box().max.Z - COIN_Z[1]) < 1e-3
            and e.position_at(0.5).Y > TOP_Y + 0.5
        ]
        coin = polish(coin, rim, CHAMFER)

    # The Bitcoin mark, leaning 14 degrees clockwise, engraved into the face. It sits on
    # the disc's centreline, as low as it can while clearing the slot with the coin
    # pressed, and must stay inside the plain face (chamfer plus rim) all round.
    glyph = Rot(0, 0, -14) * bitcoin_glyph(k)
    pts = [(p.X, p.Y) for e in glyph.edges() for p in (e.position_at(i / 24) for i in range(25))]
    zone = r - CHAMFER - LOGO_RIM
    lowest = TOP_Y + COIN_TRAVEL + LOGO_MARGIN - min(p[1] for p in pts)
    fits = [
        lowest + i * 0.05
        for i in range(120)
        if all(px * px + (py + lowest + i * 0.05 - COIN_CENTRE_Y) ** 2 <= zone * zone for px, py in pts)
    ]
    if not fits:
        reject(
            f"a {logo_height:g}mm mark does not fit the face above the slot with "
            f"{LOGO_RIM:g}mm of rim: make it smaller",
            param="logo_height",
        )
    logo_y = (fits[0] + fits[-1]) / 2
    coin -= slab(Pos(COIN_DISC_X, logo_y) * glyph, COIN_Z[1] - engraving_depth, COIN_Z[1] + 1.0)
    return coin_print() * coin
