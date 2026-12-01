"""Truffle: what the piggy-bank parts share.

Everything is designed in the device frame of the Waveshare ESP32-S3-RLCD-4.2:
+X right and +Y up as you look at the screen, +Z toward the viewer, origin at the
centre of the picture. Each printed part then turns itself onto the bed with a
proper rotation (never a mirror: KEY, USB and the snout are handed), and the
assembly turns it back with the inverse of the same Location.
"""

from build123d import (
    Box,
    Vector,
    Location,
    Pos,
    RectangleRounded,
    Rot,
    extrude,
)

from nurb import measured

# --- the board, from measurements.toml --------------------------------------

GLASS_X = measured("glass_x")
GLASS_Y = measured("glass_y")
GLASS_Z = measured("glass_z")
PICTURE_W = measured("picture_width")
PICTURE_H = measured("picture_height")
PCB_X = measured("pcb_x")
PCB_Y = measured("pcb_y")
PCB_Z = measured("pcb_z")
STANDOFF_X = measured("standoff_x")
STANDOFF_Y = measured("standoff_y")
STANDOFF_DIA = measured("standoff_dia")
STANDOFF_Z = measured("standoff_z")
PLATE_X = measured("back_plate_x")
PLATE_Y = measured("back_plate_y")
PLATE_Z = measured("back_plate_z")
HOLDER_X = measured("battery_holder_x")
HOLDER_Y = measured("battery_holder_y")
HOLDER_BACK_Z = measured("battery_holder_back_z")
CELL_BACK_Z = measured("cell_back_z")  # provisional
CELL_DIA = measured("cell_dia")  # provisional
CELL_Y = measured("cell_centre_y")  # provisional
BUTTON_X = measured("button_x")  # KEY, PWR, BOOT
BUTTON_TIP_Y = measured("button_tip_y")
BUTTON_Z = measured("button_z")
BUTTON_W = measured("button_width")
USB_X = measured("usb_x")
USB_Y = measured("usb_y")
USB_Z = measured("usb_z")
SD_X = measured("sd_x")
SD_Y = measured("sd_y")
SD_Z = measured("sd_z")
SPEAKER_X = measured("speaker_x")
SPEAKER_Y = measured("speaker_y")
SPEAKER_Z = measured("speaker_z")
HEADER_X = measured("header_x")
HEADER_Y = measured("header_y")
HEADER_BACK_Z = measured("header_back_z")

BUTTON_Z_MID = (BUTTON_Z[0] + BUTTON_Z[1]) / 2  # -3.7
USB_Z_MID = (USB_Z[0] + USB_Z[1]) / 2  # -4.2
CELL_Z = CELL_BACK_Z + CELL_DIA / 2  # cell axis, provisional

# Board envelope without the cell, and the keep-out every case feature respects.
BOARD_X = (min(PCB_X[0], PLATE_X[0]), max(PCB_X[1], PLATE_X[1]))
BOARD_Y = (min(PCB_Y[0], PLATE_Y[0]), max(PCB_Y[1], PLATE_Y[1]))
POCKET_CLEARANCE = 0.4

# --- the body ---------------------------------------------------------------

BODY_X = (-64.0, 68.0)
BODY_Y = (-48.0, 47.0)
BODY_RADIUS = 40.0
BODY_CX = (BODY_X[0] + BODY_X[1]) / 2
BODY_CY = (BODY_Y[0] + BODY_Y[1]) / 2
FRONT_Z = 2.75  # front face: 1.6 bezel lip over a 0.4 air gap over the glass
BEZEL_THICKNESS = 1.6
BEZEL_INNER_Z = FRONT_Z - BEZEL_THICKNESS  # 1.15, 0.4 in front of the glass

# Defaults for the sliders the halves and the assembly share. Kept here so one
# edit moves every part that has to agree.
BODY_DEPTH = 28.75  # front face to back face: back face at -26, provisional (cell)
SEAM_Z = -12.0
WALL = 2.0
BACK_PANEL = 1.6
DETENT_BITE = 0.35
WINDOW_MARGIN = 1.0
WINDOW_RADIUS = 1.5
WINDOW_BEVEL = 1.0  # 45 degree flare on the viewer side so the frame does not shade
CHAMFER = 1.0  # the polish size, one across the family

LIP_GAP = 0.15  # per side between the front wall and the back half's lip
LIP_THICKNESS = 1.4
LIP_HEIGHT = 3.0


TOP_Y = BODY_Y[1]  # the long straight top run, X -24..28
BOTTOM_Y = BODY_Y[0]

# --- features that cross the seam: both halves read these ---------------------

# KEY coin: a disc standing on edge in the top wall, half sunk.
COIN_X = -9.5  # the foot, stops and stem sit here (stem itself on the KEY switch)
COIN_RADIUS = 10.5
COIN_THICKNESS = 3.0
COIN_Z = (BUTTON_Z_MID - COIN_THICKNESS / 2, BUTTON_Z_MID + COIN_THICKNESS / 2)  # -5.2..-2.2
COIN_RISE = 4.5  # disc centre above the top surface, so the logo clears the slot
COIN_CENTRE_Y = TOP_Y + COIN_RISE
COIN_CLEAR = 0.3  # per side, coin to slot: a moving fit
COIN_SLOT_Z = (COIN_Z[0] - COIN_CLEAR, COIN_Z[1] + COIN_CLEAR)  # -5.5..-1.9
COIN_TRAVEL = 0.6  # to the hard stop
COIN_SLOT_RIGHT = -0.2  # the slot may not move right: the PWR paperclip hole is at X 1.6
# The slot follows the disc: the disc grown by the clearance, at its pressed position.
# It is widest at the top surface; the disc is placed so that edge lands on SLOT_RIGHT.
COIN_DISC_X = COIN_SLOT_RIGHT - (
    (COIN_RADIUS + COIN_CLEAR) ** 2 - (COIN_CENTRE_Y - COIN_TRAVEL - TOP_Y) ** 2
) ** 0.5
COIN_REST_GAP = 0.3  # stem tip to switch tip at rest
COIN_SHOE_HALF = 7.0  # the captured foot under the top wall, half width
COIN_SHOE_HEIGHT = 3.0
COIN_SHOE_EXTRA = 2.0  # how far the foot reaches in front of the disc (+Z) to hook under the front wall
COIN_STEM_WIDTH = 3.0

# PWR and BOOT: paperclip holes.
PIN_HOLE = 2.5

# USB-C finger recess on the right side.
USB_TUNNEL = 8.0  # socket mouth to the recess floor
USB_RECESS_FLOOR_X = USB_X[1] + USB_TUNNEL  # 55.8
USB_RECESS_HALF_Y = 12.0
USB_OPENING = (14.0, 8.5)  # Y x Z, for the plug overmold

# Snout neck at the seam on the left wall.
SNOUT_Y = -6.0
SNOUT_RADIUS = 11.0
SNOUT_LENGTH = 20.0
NECK_RADIUS = 8.0
NECK_CLEAR = 0.25  # per side: a free fit, the halves only cage it
KEY_WIDTH = 3.0  # anti-spin key on top of the neck
KEY_HEIGHT = 1.5
FLANGE_CONE = 3.0  # 45 degree cone from neck to flange: prints without support
FLANGE_DISC = 1.5

# Curly tail root at the seam on the upper right corner.
TAIL_Y = 22.0
TAIL_THICKNESS = 4.5
TAIL_STEM_WIDTH = 4.0
TAIL_BAR_LENGTH = 12.0
TAIL_BAR_DEPTH = 2.5
TAIL_CLEAR = 0.25

# Coin-twist pry slot at the bottom seam, between the legs.
PRY_X = (-4.0, 8.0)
PRY_HEIGHT = 2.5

# Detent ridges (on the back half's lip) and grooves (in the front half's wall).
DETENT_Z_ABOVE_SEAM = 1.5
DETENT_RUNS_TOP = [(16.0, 26.0)]
DETENT_RUNS_BOTTOM = [(-20.0, -6.5), (10.5, 24.0)]

# Legs, ears, eye.
LEG_XS = [(-48.0, -26.0), (30.0, 52.0)]
LEG_BOTTOM_Y = -62.0
LEG_THICKNESS = 6.0
# Ears: a cartoon pig's petal, a tilted ellipse merged into the body with fillets.
EAR_CENTRE = (-37.0, 48.0)
EAR_SIZE = (13.5, 19.5)  # semi-axes: across, along the ear
EAR_LEAN = 18.0  # degrees the ear tips toward the snout (-X)
EAR_MERGE = 4.0  # fillet radius where the ear meets the body
EAR_SHIFT = -9.0  # the far ear sits this far right of the near one (negative: toward the snout, so it peeks out beside the near ear instead of behind the coin)
EAR_THICKNESS = 3.0
EYE_X, EYE_Y = -50.0, 24.0
EYE_SHAFT = 6.0
EYE_FIT = 0.2  # bore over shaft: vertical bores print small, so this lands as a press


def tail_frame():
    """Anchor on the outer wall at TAIL_Y, outward normal and tangent (unit 2D)."""
    import math

    cx, cy = BODY_X[1] - BODY_RADIUS, BODY_Y[1] - BODY_RADIUS
    a = math.asin((TAIL_Y - cy) / BODY_RADIUS)
    n = (math.cos(a), math.sin(a))
    t = (-math.sin(a), math.cos(a))
    p = (cx + BODY_RADIUS * n[0], TAIL_Y)
    return p, n, t, math.degrees(a)


def tail_local(u, v, z, shape):
    """Place a shape modelled in tail coordinates (u out of the wall, v along it)."""
    p, n, t, deg = tail_frame()
    return Pos(p[0], p[1], z) * Rot(0, 0, deg) * shape


def outline(inset=0.0):
    """The pig's side profile, a very round rounded rectangle, inset inward."""
    w = BODY_X[1] - BODY_X[0] - 2 * inset
    h = BODY_Y[1] - BODY_Y[0] - 2 * inset
    return Pos(BODY_CX, BODY_CY) * RectangleRounded(w, h, BODY_RADIUS - inset)


def slab(face, z0, z1):
    """Extrude a face lying in XY from z0 to z1 (always upward, whatever its winding)."""
    return extrude(Pos(0, 0, z0) * face, z1 - z0, dir=(0, 0, 1))


def block(x, y, z):
    """An axis-aligned box from three (min, max) ranges."""
    return Pos((x[0] + x[1]) / 2, (y[0] + y[1]) / 2, (z[0] + z[1]) / 2) * Box(
        x[1] - x[0], y[1] - y[0], z[1] - z[0]
    )


def back_z(body_depth=BODY_DEPTH):
    return FRONT_Z - body_depth


def outline_distance(x, y, inset=0.0):
    """Signed distance from the body outline (inset inward); negative is inside."""
    import math

    r = BODY_RADIUS - inset
    hx = (BODY_X[1] - BODY_X[0]) / 2 - inset - r
    hy = (BODY_Y[1] - BODY_Y[0]) / 2 - inset - r
    qx, qy = abs(x - BODY_CX) - hx, abs(y - BODY_CY) - hy
    return math.hypot(max(qx, 0), max(qy, 0)) + min(max(qx, qy), 0) - r


def outside_edges(solid, bed_z, margin=0.3):
    """Edges worth a polish chamfer on a feature that sticks out of the body:
    clear of the body by `margin`, and not lying in the bed plane."""
    keep = []
    for e in solid.edges():
        c = e.position_at(0.5)
        bb = e.bounding_box()
        if abs(bb.min.Z - bed_z) < 1e-3 and abs(bb.max.Z - bed_z) < 1e-3:
            continue
        if outline_distance(c.X, c.Y) > margin:
            keep.append(e)
    return keep


def v_prism(x0, x1, y_base, z_mid, height, toward):
    """A 45 degree V ridge running along X, base on the plane y = y_base, apex
    `height` away in direction `toward` (+1 or -1). Used as a detent ridge and,
    a little larger, as the groove it clicks into."""
    from build123d import Plane, Polygon

    pts = [
        (y_base - toward * 0.02, z_mid - height - 0.02),
        (y_base + toward * height, z_mid),
        (y_base - toward * 0.02, z_mid + height + 0.02),
    ]
    face = Plane.YZ * Polygon(*pts, align=None)
    # explicit direction: the triangle's winding flips with `toward`, and so would its normal
    return Pos(x0, 0, 0) * extrude(face, x1 - x0, dir=(1, 0, 0))


def teardrop_y(x, z, radius, y0, y1):
    """A horizontal hole along Y whose crown is a 45 degree point toward -Z (the
    front half's print-up direction), so the roof never bridges."""
    from build123d import Cylinder

    length = y1 - y0
    yc = (y0 + y1) / 2
    bore = Pos(x, yc, z) * Rot(90, 0, 0) * Cylinder(radius, length)
    roof = Pos(x, yc, z - 0.7071 * radius) * Rot(0, 45, 0) * Box(radius, length, radius)
    return bore + roof


def window_face(margin, grow=0.0):
    return RectangleRounded(
        PICTURE_W + 2 * margin + 2 * grow,
        PICTURE_H + 2 * margin + 2 * grow,
        WINDOW_RADIUS + grow,
    )


BED_LAND = 0.2  # one layer of straight wall where a 45 degree flare would meet the bed


def window_cutter(margin, bevel, z_inner, z_front=FRONT_Z):
    """The screen window: straight walls with a 45 degree flare on the viewer side.
    The flare stops one layer short of the face (printed face down, that is the bed)."""
    from build123d import loft

    top = z_front - BED_LAND
    straight = slab(window_face(margin), z_inner - 1.0, z_front + 1.0)
    flare = loft(
        [
            Pos(0, 0, top - bevel) * window_face(margin),
            Pos(0, 0, top) * window_face(margin, bevel),
        ],
        ruled=True,
    )
    land = slab(window_face(margin, bevel), top, z_front + 1.0)
    return straight + flare + land


def ear_solid(shift, z0, z1, wall):
    """One ear slab: a petal (tilted ellipse, no point anywhere) whose two junctions
    with the body are filleted, so the outline flows from back to ear. `shift` moves
    it along X (the far ear). Only what lies outside the wall's mid-plane is kept."""
    from build123d import Ellipse, fillet

    cx, cy = EAR_CENTRE[0] + shift, EAR_CENTRE[1]
    a, b = EAR_SIZE
    petal = Pos(cx, cy) * Rot(0, 0, EAR_LEAN) * Ellipse(a, b)
    merged = (petal + outline()).faces()[0]
    corners = [
        v
        for v in merged.vertices()
        if abs(outline_distance(v.X, v.Y)) < 1e-3 and (Vector(v.X, v.Y) - Vector(cx, cy)).length < 2 * b
        and petal.faces()[0].distance_to(Vector(v.X, v.Y, 0)) < 1e-3
    ]
    merged = fillet(corners, EAR_MERGE)
    near = Pos(cx, cy) * Rot(0, 0, EAR_LEAN) * Ellipse(a + 2 * EAR_MERGE, b + 2 * EAR_MERGE)
    return slab((merged - outline(wall / 2)) & near, z0, z1)


def leg_solid(xs, z0, z1, wall):
    from build123d import Rectangle

    x0, x1 = xs
    top = BODY_Y[0] + 20.0
    face = Pos((x0 + x1) / 2, (LEG_BOTTOM_Y + top) / 2) * Rectangle(x1 - x0, top - LEG_BOTTOM_Y)
    return slab(face - outline(wall / 2), z0, z1)


# --- cutters shared by both halves (each half only has material on its side) --


def radial_ray(y_on_outline, side):
    """The ray from a corner's centre through the outline point at height y (side
    -1 left, +1 right). Lip interruptions end on these so their end faces are square."""
    import math

    cx = BODY_X[1] - BODY_RADIUS if side > 0 else BODY_X[0] + BODY_RADIUS
    cy = BODY_Y[1] - BODY_RADIUS if y_on_outline > BODY_CY else BODY_Y[0] + BODY_RADIUS
    dy = y_on_outline - cy
    if abs(dy) < 1e-9 or (y_on_outline <= BODY_Y[1] - BODY_RADIUS and y_on_outline >= BODY_Y[0] + BODY_RADIUS):
        return (cx, y_on_outline), (cx + side * 100.0, y_on_outline)  # straight run: horizontal
    dx = side * math.sqrt(BODY_RADIUS**2 - dy**2)
    k = 100.0 / BODY_RADIUS
    return (cx, cy), (cx + dx * k, cy + dy * k)


def corner_cut(points, z0, z1):
    """A prism from an XY polygon, used to interrupt the lip between two radial lines."""
    from build123d import Polygon

    return slab(Polygon(*points, align=None), z0, z1)


def side_cut(y0, y1, side, z0, z1):
    """Remove the band near the left (-1) or right (+1) wall between heights y0 and y1,
    with both ends on radial lines."""
    from build123d import Polygon

    a0, a1 = radial_ray(y0, side)
    b0, b1 = radial_ray(y1, side)
    face = Polygon(a0, a1, b1, b0, align=None)
    return slab(face, z0, z1)


def coin_slot_face(wall, shrink=0.0, y_top=None):
    """The slot's outline in the wall: the disc grown by COIN_CLEAR at its pressed
    position, cut to the wall's band. `shrink` makes the matching tongue."""
    from build123d import Circle, Rectangle

    y0 = TOP_Y - wall - (0.01 if not shrink else 0.0)
    y1 = TOP_Y + 1.0 if y_top is None else y_top
    circle = Pos(COIN_DISC_X, COIN_CENTRE_Y - COIN_TRAVEL) * Circle(COIN_RADIUS + COIN_CLEAR - shrink)
    band = Pos(COIN_DISC_X, (y0 + y1) / 2) * Rectangle(60.0, y1 - y0)
    return circle & band


def coin_notch(seam, wall):
    return slab(coin_slot_face(wall), seam - 1.0, COIN_SLOT_Z[1])


def usb_opening(seam, wall):
    w, h = USB_OPENING
    return block(
        (USB_RECESS_FLOOR_X - wall - 1.0, USB_RECESS_FLOOR_X + 1.0),
        (-w / 2, w / 2),
        (seam - 1.0, USB_Z_MID + h / 2),
    )


def snout_notch(seam, wall):
    from build123d import Cylinder

    x0, x1 = BODY_X[0] - 2.0, BODY_X[0] + wall + 1.0
    r = NECK_RADIUS + NECK_CLEAR
    neck = Pos((x0 + x1) / 2, SNOUT_Y, seam) * Rot(0, 90, 0) * Cylinder(r, x1 - x0)
    key = block(
        (x0, x1),
        (SNOUT_Y + NECK_RADIUS - 1.0, SNOUT_Y + NECK_RADIUS + KEY_HEIGHT + NECK_CLEAR),
        (seam - KEY_WIDTH / 2 - NECK_CLEAR, seam + KEY_WIDTH / 2 + NECK_CLEAR),
    )
    return neck + key


def tail_notch(seam, wall):
    half_v = TAIL_STEM_WIDTH / 2 + TAIL_CLEAR
    half_z = TAIL_THICKNESS / 2 + TAIL_CLEAR
    cut = block((-wall - 1.5, 1.5), (-half_v, half_v), (-half_z, half_z))
    return tail_local(0, 0, seam, cut)


def pry_slot(seam, wall):
    return block(PRY_X, (BOTTOM_Y - 1.0, BOTTOM_Y + wall + 0.01), (seam - 1.0, seam + PRY_HEIGHT))


# --- the board as context geometry -------------------------------------------


def board_parts():
    """(solid, name) for every piece of the board the case must clear.

    Boxes and cylinders only, sized from measurements.toml. The holder is its
    bounding box, which is conservative; the cell is provisional.
    """
    from build123d import Axis, Cylinder

    glass = block(GLASS_X, GLASS_Y, GLASS_Z)
    pcb = block(PCB_X, PCB_Y, PCB_Z)
    plate = block(PLATE_X, PLATE_Y, PLATE_Z)
    standoffs = None
    for x in STANDOFF_X:
        for y in STANDOFF_Y:
            s = Pos(x, y, (STANDOFF_Z[0] + STANDOFF_Z[1]) / 2) * Cylinder(
                STANDOFF_DIA / 2, STANDOFF_Z[1] - STANDOFF_Z[0]
            )
            standoffs = s if standoffs is None else standoffs + s
    holder = block(HOLDER_X, HOLDER_Y, (HOLDER_BACK_Z, PCB_Z[0]))
    cell_len = 65.0
    cell_cx = (HOLDER_X[0] + HOLDER_X[1]) / 2
    cell = Pos(cell_cx, CELL_Y, CELL_Z) * Rot(0, 90, 0) * Cylinder(CELL_DIA / 2, cell_len)
    usb = block(USB_X, USB_Y, USB_Z)
    buttons = None
    for x in BUTTON_X:
        b = block((x - BUTTON_W / 2, x + BUTTON_W / 2), (PCB_Y[1] - 3.0, BUTTON_TIP_Y), BUTTON_Z)
        buttons = b if buttons is None else buttons + b
    speaker = block(SPEAKER_X, SPEAKER_Y, SPEAKER_Z)
    header = block(HEADER_X, HEADER_Y, (HEADER_BACK_Z, PCB_Z[0]))
    sd = block(SD_X, SD_Y, SD_Z)
    return [
        (glass, "the LCD glass"),
        (pcb, "the PCB"),
        (plate, "the acrylic back plate"),
        (standoffs, "the brass standoffs"),
        (holder, "the battery holder"),
        (cell, "the 18650 cell (provisional)"),
        (usb, "the USB-C socket"),
        (buttons, "the side buttons"),
        (speaker, "the speaker"),
        (header, "the 2x8 header"),
        (sd, "the microSD slot"),
    ]


# --- print orientations -----------------------------------------------------
# Each is a proper rotation plus a seat; the assembly applies the inverse.


def front_print():
    """Front half lies on its front face: turned 180 degrees about Y."""
    return Location((0, 0, FRONT_Z)) * Location((0, 0, 0), (0, 180, 0))


def back_print(body_depth=BODY_DEPTH):
    """Back half lies on its back face, as modelled."""
    return Location((0, 0, -back_z(body_depth)))


def coin_print():
    """The coin lies on its back face (device -Z down), as modelled."""
    return Location((-COIN_X, -45.0, -COIN_Z[0]))


def snout_print(seam=SEAM_Z):
    """The snout stands on its nostril end (device -X down), axis vertical."""
    return Location((seam, -SNOUT_Y, -(BODY_X[0] - SNOUT_LENGTH))) * Location((0, 0, 0), (0, -90, 0))


def tail_print(seam=SEAM_Z):
    """The tail lies flat as modelled; moved near the origin."""
    p, _, _, _ = tail_frame()
    return Location((-p[0] - 8.0, -p[1] - 4.0, -(seam - TAIL_THICKNESS / 2)))


def eye_print():
    """The eye peg stands on the end of its shaft, dome up."""
    return Location((-EYE_X, -EYE_Y, -(FRONT_Z - BED_LAND - 1.25 - 5.0)))


# --- the display base: leans the pig back toward the viewer ------------------

BASE_TILT = 8.0  # degrees the screen tips up toward the viewer
BASE_FLOOR = 1.6  # floor under the lowest leg


def device_to_world(body_depth=BODY_DEPTH):
    """Device frame to the table frame (Y up), pig leaning back BASE_TILT degrees,
    the lowest leg tip sitting BASE_FLOOR above the table."""
    import math

    a = math.radians(-BASE_TILT)
    lows = []
    for z in (FRONT_Z, FRONT_Z - LEG_THICKNESS, back_z(body_depth), back_z(body_depth) + LEG_THICKNESS):
        lows.append(LEG_BOTTOM_Y * math.cos(a) - z * math.sin(a))
    lift = BASE_FLOOR - min(lows)
    return Location((0, lift, 0)) * Location((0, 0, 0), (-BASE_TILT, 0, 0))


def base_print(body_depth=BODY_DEPTH):
    """Device frame to the base's print frame: table frame turned Y-up to Z-up."""
    return Location((0, 0, 0), (90, 0, 0)) * device_to_world(body_depth)
