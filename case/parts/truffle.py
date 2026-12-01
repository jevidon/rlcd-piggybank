from nurb import *
from system import *


@assembly
def truffle(
    wall_thickness=WALL,
    seam_position=SEAM_Z,
    body_depth=BODY_DEPTH,
    coin_pressed=0.0,
    show_base=True,
):
    """The whole Truffle pig in the device frame, with the board as context.

    wall_thickness: thickness of the pig's side walls, passed to every part that needs it
    seam_position: where the two halves meet, passed to every part that needs it
    body_depth: front face to back face of the pig (provisional: set by the battery estimate)
    coin_pressed: how far the KEY coin is pushed down, 0 at rest to 0.6 on its stop
    show_base: stand the pig in its display base
    """
    if not 0.0 <= coin_pressed <= COIN_TRAVEL:
        reject(f"coin_pressed runs 0 to {COIN_TRAVEL:g}", param="coin_pressed")
    w, s, d = wall_thickness, seam_position, body_depth

    def placed(name, loc, **kw):
        return loc.inverse() * use(name, **kw)

    parts = {
        "front half": placed("truffle_front", front_print(), wall_thickness=w, seam_position=s),
        "back half": placed("truffle_back", back_print(d), wall_thickness=w, seam_position=s, body_depth=d),
        "KEY coin": Pos(0, -coin_pressed, 0) * placed("truffle_coin", coin_print(), wall_thickness=w),
        "snout": placed("truffle_snout", snout_print(s), wall_thickness=w, seam_position=s),
        "tail": placed("truffle_tail", tail_print(s), wall_thickness=w, seam_position=s),
        "eye": placed("truffle_eye", eye_print()),
    }
    if show_base:
        parts["base"] = placed("truffle_base", base_print(d), body_depth=d)

    # Nothing here rotates. Each part is declared as a joint with no travel so that
    # `nurb check` tests it, in place, against the board and every other part.
    out = []
    for name, solid in parts.items():
        solid.label = name
        out.append(hinge(solid, Axis((0, 0, 0), (1, 0, 0)), through=(0.0, 0.0), name=name))
    out += [obstacle(solid, name) for solid, name in board_parts()]
    return tuple(out)
