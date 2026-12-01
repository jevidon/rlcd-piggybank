from nurb import *
from system import *


@part
def truffle_snout(wall_thickness=WALL, seam_position=SEAM_Z, nostril_size=4.4, draft=False):
    """The snout: a short cylinder with two nostrils, its flanged neck caged at the seam.
    Prints standing on its nostril end.

    wall_thickness: the pig's wall thickness, which sets the neck length
    seam_position: where the two halves meet; the neck is centred on it
    nostril_size: diameter of each nostril dimple
    """
    wall = wall_thickness
    seam = seam_position
    x_out = BODY_X[0]
    tip = x_out - SNOUT_LENGTH

    def along_x(x0, x1, r):
        return Pos((x0 + x1) / 2, SNOUT_Y, seam) * Rot(0, 90, 0) * Cylinder(r, x1 - x0)

    nose = along_x(tip, x_out, SNOUT_RADIUS)
    neck_end = x_out + wall + 0.6
    neck = along_x(x_out - 0.01, neck_end + 0.01, NECK_RADIUS)
    key = block(
        (x_out - 0.01, neck_end + 0.01),
        (SNOUT_Y + NECK_RADIUS - 0.5, SNOUT_Y + NECK_RADIUS + KEY_HEIGHT),
        (seam - KEY_WIDTH / 2, seam + KEY_WIDTH / 2),
    )
    # 45 degree cone out to the flange so it prints standing up without support
    flange_r = NECK_RADIUS + FLANGE_CONE
    cone = Pos(neck_end, SNOUT_Y, seam) * Rot(0, 90, 0) * Cone(
        NECK_RADIUS, flange_r, FLANGE_CONE, align=(Align.CENTER, Align.CENTER, Align.MIN)
    )
    disc = along_x(neck_end + FLANGE_CONE, neck_end + FLANGE_CONE + FLANGE_DISC, flange_r)
    snout = nose + neck + key + cone + disc

    # nostrils: 45 degree cones into the end face, so their roofs need no bridge
    r = nostril_size / 2
    for dz in (-4.0, 4.0):
        # one straight layer at the mouth, so the cone's slope starts above the bed
        snout -= Pos(tip - 0.01, SNOUT_Y, seam + dz) * Rot(0, 90, 0) * Cylinder(
            r, BED_LAND + 0.01, align=(Align.CENTER, Align.CENTER, Align.MIN)
        )
        snout -= Pos(tip + BED_LAND, SNOUT_Y, seam + dz) * Rot(0, 90, 0) * Cone(
            r, 0, r * 1.15, align=(Align.CENTER, Align.CENTER, Align.MIN)
        )

    if not draft:
        # the nose's back rim (top while printing); the nostril face is on the bed
        rim = [
            e
            for e in snout.edges()
            if abs(e.bounding_box().min.X - x_out) < 1e-3
            and abs(e.bounding_box().max.X - x_out) < 1e-3
            and e.bounding_box().max.Y - SNOUT_Y > SNOUT_RADIUS - 0.1
        ]
        snout = polish(snout, rim, CHAMFER)
    return snout_print(seam) * snout
