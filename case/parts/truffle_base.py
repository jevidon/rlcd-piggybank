from nurb import *
from system import *


@part
def truffle_base(
    body_depth=BODY_DEPTH,
    base_width=125.0,
    base_depth=70.0,
    floor_thickness=1.2,
    rim_height=2.4,
    socket_depth=5.0,
    draft=False,
):
    """Display base: a low puddle the four legs plug into, leaning the pig back so the
    screen tips up toward you. Prints flat.

    body_depth: front face to back face of the pig, which sets where the back legs land
    base_width: left to right size of the puddle
    base_depth: front to back size of the puddle
    floor_thickness: thickness of the puddle's floor
    rim_height: height of the raised rim round the edge
    socket_depth: how deep each leg plugs in
    """
    fit = 0.25  # per side: a free fit, the legs drop in on any printer
    wall = 1.6
    to_bed = base_print(body_depth)

    # centre the puddle between the legs' footprint and the loaded pig's centre of mass
    # (board and battery included), which sits behind the legs because the pig leans back
    cg = (to_bed * Pos(BODY_CX, -6.0, -11.0)).position
    backs = back_z(body_depth)
    feet = [
        (to_bed * Pos(x, LEG_BOTTOM_Y, z)).position.Y
        for x in (LEG_XS[0][0],)
        for z in (FRONT_Z, backs)
    ]
    centre_y = ((min(feet) + max(feet)) / 2 + cg.Y) / 2
    puddle = Pos(BODY_CX, centre_y) * RectangleRounded(base_width, base_depth, base_depth * 0.4)
    base = slab(puddle, 0.0, floor_thickness)
    rim = puddle - offset(puddle, -3.0)
    base += slab(rim, 0.0, rim_height)

    above_bed = Pos(0, 0, 100) * Box(400, 400, 200)
    cavities = None
    backs = back_z(body_depth)
    for xs in LEG_XS:
        for zs in ((FRONT_Z - LEG_THICKNESS, FRONT_Z), (backs, backs + LEG_THICKNESS)):
            boss = block(
                (xs[0] - fit - wall, xs[1] + fit + wall),
                (LEG_BOTTOM_Y - 30.0, LEG_BOTTOM_Y + socket_depth),
                (zs[0] - fit - wall, zs[1] + fit + wall),
            )
            hole = block(
                (xs[0] - fit, xs[1] + fit),
                (LEG_BOTTOM_Y, LEG_BOTTOM_Y + socket_depth + 10.0),
                (zs[0] - fit, zs[1] + fit),
            )
            base += (to_bed * boss) & above_bed
            cavities = hole if cavities is None else cavities + hole
    base -= to_bed * cavities
    if not draft:
        bed_edges = [
            e
            for e in base.edges()
            if e.bounding_box().min.Z > 1e-3 and abs(e.bounding_box().max.Z - rim_height) < 1e-3
        ]
        base = polish(base, bed_edges, CHAMFER)
    return base
