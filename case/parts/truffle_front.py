from nurb import *
from system import *


@part
def truffle_front(
    wall_thickness=WALL,
    seam_position=SEAM_Z,
    window_margin=WINDOW_MARGIN,
    window_bevel=WINDOW_BEVEL,
    detent_bite=DETENT_BITE,
    draft=False,
):
    """Front half of the Truffle pig: the face with the screen window. Prints face down.

    wall_thickness: thickness of the pig's side walls
    seam_position: where the two halves meet, in mm behind the screen (more negative is further back)
    window_margin: how much bigger the window is than the picture, on every side
    window_bevel: size of the 45 degree flare round the window so the frame does not shade the screen
    detent_bite: how far the snap ridges dig in as the halves click together
    """
    wall = wall_thickness
    seam = seam_position
    if seam > BUTTON_Z[0] - 3.0 or seam < PLATE_Z[0] + 0.5 - 6.0:
        reject(
            f"seam_position {seam:g} must stay between {PLATE_Z[0] - 5.5:g} and "
            f"{BUTTON_Z[0] - 3.0:g}: the coin and button features sit in the front half",
            param="seam_position",
        )

    # --- shell: wall from the seam to the face, bezel plate with the window ---
    shell = slab(outline(), seam, FRONT_Z) - slab(outline(wall), seam, BEZEL_INNER_Z)
    shell -= window_cutter(window_margin, window_bevel, BEZEL_INNER_Z)

    # --- USB-C finger recess: hollow out the right side, then wall the cup ---
    floor_x = USB_RECESS_FLOOR_X
    hy = USB_RECESS_HALF_Y
    shell -= block((floor_x, BODY_X[1] + 1.0), (-hy, hy), (seam - 1.0, BEZEL_INNER_Z))
    body_slab = slab(outline(), seam, BEZEL_INNER_Z + 0.01)
    cup = block((floor_x - wall, floor_x), (-hy - wall, hy + wall), (seam, BEZEL_INNER_Z + 0.01))
    cup += block((floor_x - wall, BODY_X[1]), (hy, hy + wall), (seam, BEZEL_INNER_Z + 0.01))
    cup += block((floor_x - wall, BODY_X[1]), (-hy - wall, -hy), (seam, BEZEL_INNER_Z + 0.01))
    shell += cup & body_slab

    # --- inside: paperclip guides, coin stops, eye boss, all standing on the bezel ---
    inner_top = TOP_Y - wall
    clear_board = BOARD_Y[1] + POCKET_CLEARANCE + 0.05
    guide_half = PIN_HOLE / 2 + 1.2
    guide_floor = BUTTON_Z_MID - 0.7071 * PIN_HOLE - 1.2
    for x in BUTTON_X[1:]:
        shell += block(
            (x - guide_half, x + guide_half),
            (clear_board, inner_top - COIN_TRAVEL - 0.4),
            (guide_floor, BEZEL_INNER_Z + 0.01),
        )
    shoe_bottom = inner_top - COIN_SHOE_HEIGHT
    stop_top = shoe_bottom - COIN_TRAVEL
    for xs in ((COIN_X - 6.5, COIN_X - 4.0), (COIN_X + 4.0, COIN_X + 6.5)):
        shell += block(xs, (clear_board, stop_top), (COIN_Z[1] - 1.8, BEZEL_INNER_Z + 0.01))
    boss_r = (EYE_SHAFT + EYE_FIT) / 2 + 1.4
    boss_z = (-4.0, BEZEL_INNER_Z + 0.01)
    shell += Pos(EYE_X, EYE_Y, (boss_z[0] + boss_z[1]) / 2) * Cylinder(boss_r, boss_z[1] - boss_z[0])

    # --- openings that cross the seam: open notches from the rim, closed by tongues ---
    shell -= coin_notch(seam, wall)
    shell -= usb_opening(seam, wall)
    shell -= snout_notch(seam, wall)
    shell -= tail_notch(seam, wall)
    shell -= pry_slot(seam, wall)

    # --- PWR and BOOT paperclip holes, teardrop-roofed for printing face down ---
    for x in BUTTON_X[1:]:
        shell -= teardrop_y(x, BUTTON_Z_MID, PIN_HOLE / 2, clear_board - 1.0, TOP_Y + 1.0)

    # --- eye: press-fit bore with a 45 degree seat for the peg's head ---
    eye_r = (EYE_SHAFT + EYE_FIT) / 2
    shell -= Pos(EYE_X, EYE_Y, 0) * Cylinder(eye_r, 20)
    seat_top = FRONT_Z - BED_LAND  # a one-layer straight land where the seat meets the bed
    shell -= Pos(EYE_X, EYE_Y, seat_top - 1.35) * Cone(eye_r, eye_r + 1.35, 1.35, align=(Align.CENTER, Align.CENTER, Align.MIN))
    shell -= Pos(EYE_X, EYE_Y, seat_top) * Cylinder(eye_r + 1.35, 2.0, align=(Align.CENTER, Align.CENTER, Align.MIN))

    # --- snap grooves inside the wall, where the back half's ridges click in ---
    groove_z = seam + DETENT_Z_ABOVE_SEAM
    depth = detent_bite + 0.1
    for x0, x1 in DETENT_RUNS_TOP:
        shell -= v_prism(x0 - 1.0, x1 + 1.0, TOP_Y - wall, groove_z, depth, +1)
    for x0, x1 in DETENT_RUNS_BOTTOM:
        shell -= v_prism(x0 - 1.0, x1 + 1.0, BOTTOM_Y + wall, groove_z, depth, -1)

    # --- near ear and front legs, flush with the face so they print flat ---
    features = [ear_solid(0.0, FRONT_Z - EAR_THICKNESS, FRONT_Z, wall)]
    features += [leg_solid(xs, FRONT_Z - LEG_THICKNESS, FRONT_Z, wall) for xs in LEG_XS]
    if not draft:
        features = [polish(f, outside_edges(f, FRONT_Z), CHAMFER) for f in features]
    for f in features:
        shell += f

    return front_print() * shell
