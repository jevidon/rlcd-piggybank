from nurb import *
from system import *


@part
def bezel_coupon(
    window_margin=WINDOW_MARGIN,
    window_bevel=WINDOW_BEVEL,
    coupon_width=96.0,
    coupon_height=74.0,
    coupon_thickness=2.0,
    draft=False,
):
    """Fit coupon: the pig's exact screen window in a thin ring that lies on the glass,
    with lips that butt against the glass's top and left edges. Print this first.

    window_margin: how much bigger the window is than the picture, on every side
    window_bevel: size of the 45 degree flare round the window, same as the pig's
    coupon_width: outside width of the ring
    coupon_height: outside height of the ring
    coupon_thickness: thickness of the ring
    """
    z_back = GLASS_Z[1]
    z_front = z_back + coupon_thickness
    ring = slab(RectangleRounded(coupon_width, coupon_height, 4.0), z_back, z_front)
    ring -= window_cutter(window_margin, window_bevel, z_back, z_front)

    # locating lips: hang over the glass's top and left edges, short of the PCB behind it
    lip = 1.6
    lip_z = (GLASS_Z[1] - 1.3, z_back + 0.01)
    ring += block((-30.0, 30.0), (GLASS_Y[1], GLASS_Y[1] + lip), lip_z)
    ring += block((GLASS_X[0] - lip, GLASS_X[0]), (-22.0, 22.0), lip_z)
    if coupon_width / 2 < -GLASS_X[0] + lip or coupon_height / 2 < GLASS_Y[1] + lip:
        reject("the ring must reach past the lips", param="coupon_width")

    if not draft:
        rim = [
            e
            for e in ring.edges()
            if abs(e.bounding_box().min.Z - z_back) < 1e-3
            and abs(e.bounding_box().max.Z - z_back) < 1e-3
            and (abs(e.position_at(0.5).X) > coupon_width / 2 - 4.5 or abs(e.position_at(0.5).Y) > coupon_height / 2 - 4.5)
            and not (GLASS_Y[1] - 0.1 < e.position_at(0.5).Y < GLASS_Y[1] + lip + 0.1)
            and not (GLASS_X[0] - lip - 0.1 < e.position_at(0.5).X < GLASS_X[0] + 0.1)
        ]
        ring = polish(ring, rim, CHAMFER)
    # printed face down like the pig's front half, so its window prints the same way
    return Location((0, 0, z_front)) * Location((0, 0, 0), (0, 180, 0)) * ring
