from nurb import *
from system import *


@part
def truffle_eye(eye_dome=2.0, flat_face=False, draft=False):
    """The eye: a press-fit peg with a domed head, printed in black. Stands on its shaft.

    eye_dome: how far the head stands proud of the face
    flat_face: a flat button eye instead of a dome, printed face down on its wider head
    """
    r = EYE_SHAFT / 2
    seat = 1.25  # 45 degree cone under the head, sits in the face's matching seat
    shaft_len = 5.0
    head_r = r + seat
    z_seat = FRONT_Z - BED_LAND - seat  # the face's seat has a one-layer land at the surface
    shaft = Pos(EYE_X, EYE_Y, z_seat - shaft_len / 2 + 0.005) * Cylinder(r, shaft_len + 0.01)
    cone = Pos(EYE_X, EYE_Y, z_seat) * Cone(r, head_r, seat, align=(Align.CENTER, Align.CENTER, Align.MIN))
    cone += Pos(EYE_X, EYE_Y, z_seat + seat) * Cylinder(head_r, BED_LAND, align=(Align.CENTER, Align.CENTER, Align.MIN))
    if flat_face:
        # a button: straight-sided head whose flat face lies on the bed while printing,
        # so the part stands on 8.5mm instead of the 6mm shaft
        top = FRONT_Z + eye_dome / 2
        head = Pos(EYE_X, EYE_Y, FRONT_Z) * Cylinder(head_r, top - FRONT_Z, align=(Align.CENTER, Align.CENTER, Align.MIN))
        eye = shaft + cone + head
        return Location((EYE_X, -EYE_Y, top)) * Location((0, 0, 0), (0, 180, 0)) * eye
    # spherical cap on the head
    big = (head_r**2 + eye_dome**2) / (2 * eye_dome)
    dome = Pos(EYE_X, EYE_Y, FRONT_Z + eye_dome - big) * Sphere(big)
    dome &= Pos(EYE_X, EYE_Y, FRONT_Z + 5.0) * Box(30, 30, 10.0)
    eye = shaft + cone + dome
    return eye_print() * eye
