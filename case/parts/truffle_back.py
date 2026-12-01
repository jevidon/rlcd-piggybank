from nurb import *
from system import *


@part
def truffle_back(
    wall_thickness=WALL,
    seam_position=SEAM_Z,
    body_depth=BODY_DEPTH,
    back_panel_thickness=BACK_PANEL,
    detent_bite=DETENT_BITE,
    draft=False,
):
    """Back half of the Truffle pig: carries the board on four screw posts. Prints back down.

    wall_thickness: thickness of the pig's side walls
    seam_position: where the two halves meet, in mm behind the screen (more negative is further back)
    body_depth: front face to back face of the pig (provisional: set by the battery estimate)
    back_panel_thickness: thickness of the flat back of the pig
    detent_bite: how far the snap ridges dig in as the halves click together
    """
    wall = wall_thickness
    seam = seam_position
    z0 = back_z(body_depth)
    floor = z0 + back_panel_thickness
    if floor > CELL_BACK_Z - POCKET_CLEARANCE:
        reject(
            f"body_depth {body_depth:g} puts the back panel at {floor:g}, into the battery "
            f"(back of cell estimated at {CELL_BACK_Z:g}): raise it above "
            f"{FRONT_Z - CELL_BACK_Z + POCKET_CLEARANCE + back_panel_thickness:g}",
            param="body_depth",
        )

    shell = slab(outline(), z0, seam) - slab(outline(wall), floor, seam)

    # --- alignment lip: rises above the seam inside the front half's wall, on a
    # 45 degree corbel so it grows out of the wall without an overhang ---
    lip_out = wall + LIP_GAP
    lip_in = lip_out + LIP_THICKNESS
    corbel = lip_in - wall
    # the ring starts 0.1 lower and its 45 degree chamfer is 0.1 bigger, so what is left
    # of its flat underside ends inside the wall instead of as a floating strip
    ring_bottom = seam - corbel - 0.1
    ring = slab(outline(wall - 0.6) - outline(lip_in), ring_bottom, seam + LIP_HEIGHT)
    bottom_inner = [
        e
        for e in ring.edges()
        if abs(e.bounding_box().max.Z - ring_bottom) < 1e-6
        and abs(outline_distance(e.position_at(0.5).X, e.position_at(0.5).Y, lip_in)) < 0.05
    ]
    ring = chamfer(bottom_inner, corbel + 0.1)
    ring -= slab(outline() - outline(lip_out), seam, seam + LIP_HEIGHT + 1.0)
    # the lip steps aside wherever something passes through the wall at the seam
    zc = (seam - corbel - 2.0, seam + LIP_HEIGHT + 1.0)
    # interruptions end on radial lines with exact directions (0.96, 0.28) and (0.8, 0.6),
    # so the corbel's end corners land on round coordinates (see the card's Don't)
    lx, ly = BODY_X[0] + BODY_RADIUS, BODY_Y[0] + BODY_RADIUS
    ring -= corner_cut([(lx, ly), (lx - 96.0, ly - 28.0), (lx - 100.0, SNOUT_Y + SNOUT_RADIUS + 1.5), (lx, SNOUT_Y + SNOUT_RADIUS + 1.5)], *zc)
    rx, rb, rt = BODY_X[1] - BODY_RADIUS, BODY_Y[0] + BODY_RADIUS, BODY_Y[1] - BODY_RADIUS
    ring -= corner_cut([(rx, rb), (rx + 96.0, rb - 28.0), (rx + 80.0, rt + 60.0), (rx, rt)], *zc)
    ring -= block(PRY_X, (BOTTOM_Y - 1.0, BOTTOM_Y + 10.0), zc)
    shell += ring

    # --- detent ridges on the lip's long top and bottom runs ---
    ridge_z = seam + DETENT_Z_ABOVE_SEAM
    for x0, x1 in DETENT_RUNS_TOP:
        shell += v_prism(x0, x1, TOP_Y - lip_out, ridge_z, LIP_GAP + detent_bite, +1)
    for x0, x1 in DETENT_RUNS_BOTTOM:
        shell += v_prism(x0, x1, BOTTOM_Y + lip_out, ridge_z, LIP_GAP + detent_bite, -1)

    # --- tongues that close the front half's open notches ---
    c = 0.15
    # the coin tongue follows the slot's curved sides, 0.15 inside them
    tongue = coin_slot_face(wall, shrink=c, y_top=TOP_Y)
    shell += slab(tongue, seam - 0.01, COIN_SLOT_Z[0])
    tb = tongue.bounding_box()
    shell += block((tb.min.X, tb.max.X), (TOP_Y - lip_in, TOP_Y - wall + 0.01), (seam, seam + LIP_HEIGHT)) & slab(
        Pos(COIN_DISC_X, COIN_CENTRE_Y - COIN_TRAVEL) * Circle(COIN_RADIUS + COIN_CLEAR - c), seam - 1.0, seam + LIP_HEIGHT + 1.0
    )
    floor_x = USB_RECESS_FLOOR_X
    hy = USB_RECESS_HALF_Y
    shell += block((floor_x - wall, floor_x), (-hy - wall, hy + wall), (floor - 0.01, seam))
    shell += block((floor_x - wall, floor_x), (-USB_OPENING[0] / 2 + c, USB_OPENING[0] / 2 - c), (seam - 0.01, USB_Z_MID - USB_OPENING[1] / 2))
    shell += block((floor_x - wall, BODY_X[1] - wall / 2), (-hy - wall, hy + wall), (seam - wall, seam)) & slab(outline(), seam - wall, seam)

    # --- seam notches for the snout neck and the tail root ---
    shell -= snout_notch(seam, wall)
    shell -= tail_notch(seam, wall)

    # --- board posts: up to the acrylic plate, screwed from outside with M2.5 x 8 ---
    post_r = 4.5
    post_top = PLATE_Z[0]
    floor_t = 2.0
    keep_out_y = HOLDER_Y[0] - POCKET_CLEARANCE
    keep_out_z = HOLDER_BACK_Z - POCKET_CLEARANCE
    for x in STANDOFF_X:
        for y in STANDOFF_Y:
            post = Pos(x, y, (z0 + post_top) / 2) * Cylinder(post_r, post_top - z0)
            if y < 0:
                # the battery holder's box sits just above these two: shave the post flat
                post -= block((x - 10, x + 10), (keep_out_y, y + 10), (keep_out_z, post_top + 1))
            shell += post
    well = post_top - floor_t - z0  # head pocket from the outside, 2.0 floor under the plate
    for x in STANDOFF_X:
        for y in STANDOFF_Y:
            shell -= Pos(x, y, z0) * counterbore(2.9, 5.6, well, post_top - z0 + 2.0)

    # --- speaker vents behind the speaker ---
    vx = (SPEAKER_X[0] + 5.0, SPEAKER_X[1] - 5.0)
    for i in range(5):
        y = SPEAKER_Y[0] + 5.0 + i * 5.0
        shell -= Pos((vx[0] + vx[1]) / 2, y, z0) * extrude(SlotOverall(vx[1] - vx[0], 2.0), back_panel_thickness * 3, both=True)

    # --- far ear and back legs, flush with the back so they print flat ---
    features = [ear_solid(EAR_SHIFT, z0, z0 + EAR_THICKNESS, wall)]
    features += [leg_solid(xs, z0, z0 + LEG_THICKNESS, wall) for xs in LEG_XS]
    if not draft:
        features = [polish(f, outside_edges(f, z0), CHAMFER) for f in features]
    for f in features:
        shell += f

    return back_print(body_depth) * shell
