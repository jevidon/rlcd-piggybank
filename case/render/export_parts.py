"""Export every solid of the truffle assembly, in the device frame, as STL (mm)."""
import json, pathlib, sys
root = pathlib.Path(sys.argv[1]).resolve()
out = pathlib.Path(sys.argv[2]).resolve()
sys.path.insert(0, str(root))
from build123d import export_stl
from nurb import builder
shape, _, _ = builder.build(root / "parts" / "truffle.py")
info = []
for i, ch in enumerate(shape.children):
    lbl = getattr(ch, "label", "") or f"part{i}"
    fn = lbl.replace(" ", "_").replace("/", "_") + ".stl"
    export_stl(ch, str(out / fn), tolerance=0.02, angular_tolerance=0.1)
    bb = ch.bounding_box()
    info.append({"label": lbl, "file": fn, "min": [bb.min.X, bb.min.Y, bb.min.Z], "max": [bb.max.X, bb.max.Y, bb.max.Z]})
    print(f"{lbl:24s} {bb.min.X:8.2f} {bb.max.X:8.2f} {bb.min.Y:8.2f} {bb.max.Y:8.2f} {bb.min.Z:8.2f} {bb.max.Z:8.2f}")
(out / "parts.json").write_text(json.dumps(info, indent=1))
