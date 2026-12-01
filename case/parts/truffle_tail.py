import math

from nurb import *
from system import *


@part
def truffle_tail(
    wall_thickness=WALL,
    seam_position=SEAM_Z,
    curl_turns=1.5,
    curl_width=2.4,
    tail_across=16.0,
    draft=False,
):
    """The curly tail: a flat spiral with a T root caged at the seam. Prints lying flat.

    wall_thickness: the pig's wall thickness, which sets the root length
    seam_position: where the two halves meet; the tail is centred on it
    curl_turns: how many times the tail curls round
    curl_width: width of the curled strand
    tail_across: overall size of the curl
    """
    wall = wall_thickness
    seam = seam_position
    gap = TAIL_CLEAR + 0.35  # the wall curves away from a flat bar; this keeps the bar's ends clear
    bar_u = (-wall - gap - TAIL_BAR_DEPTH, -wall - gap)
    stem_u = (bar_u[1] - 0.5, 3.0)

    def rect(us, vs):
        return Pos((us[0] + us[1]) / 2, (vs[0] + vs[1]) / 2) * Rectangle(us[1] - us[0], vs[1] - vs[0])

    half_bar = TAIL_BAR_LENGTH / 2 - 1.0
    root = rect(bar_u, (-half_bar, half_bar)) + rect(stem_u, (-TAIL_STEM_WIDTH / 2, TAIL_STEM_WIDTH / 2))

    # Archimedean curl: centreline r = r0 + k*phi, strand offset either side.
    r_out = tail_across / 2 - curl_width / 2
    r0 = curl_width * 0.6
    sweep = curl_turns * 2 * math.pi
    k = (r_out - r0) / sweep
    if 2 * math.pi * k - curl_width < 0.8:
        reject(
            f"curl_turns {curl_turns:g} at curl_width {curl_width:g} leaves under 0.8mm between "
            f"the curls, which prints fused: fewer turns or a narrower strand",
            param="curl_turns",
        )
    centre_u = stem_u[1] + r_out - 0.2
    steps = max(24, int(curl_turns * 24))
    outer, inner = [], []
    for i in range(steps + 1):
        phi = sweep * i / steps
        r = r0 + k * phi
        a = math.pi - (sweep - phi)  # the outer end points back at the stem
        for side, lst in ((+1, outer), (-1, inner)):
            rr = r + side * curl_width / 2
            lst.append((centre_u + rr * math.cos(a), rr * math.sin(a)))
    # smooth splines rather than a polygon: a faceted strand is hundreds of tiny faces
    outer_edge = Edge.make_spline([Vector(x, y, 0) for x, y in outer])
    inner_edge = Edge.make_spline([Vector(x, y, 0) for x, y in inner[::-1]])
    ends = [
        Edge.make_line(Vector(*outer[-1], 0), Vector(*inner[-1], 0)),
        Edge.make_line(Vector(*inner[0], 0), Vector(*outer[0], 0)),
    ]
    strand = Face(Wire([outer_edge, ends[0], inner_edge, ends[1]]))
    start = Pos(centre_u + r0 * math.cos(math.pi - sweep), r0 * math.sin(math.pi - sweep)) * Circle(curl_width / 2)
    profile = root + strand + start
    tail = slab(profile, seam - TAIL_THICKNESS / 2, seam + TAIL_THICKNESS / 2)
    tail = tail_local(0, 0, 0, tail)
    return tail_print(seam) * tail
