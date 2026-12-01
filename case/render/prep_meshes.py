"""Read binary STLs (device frame, mm), compute crease-aware smooth normals, write meshes.js."""
import base64, json, pathlib, struct, sys
import numpy as np

mesh_dir = pathlib.Path(sys.argv[1])
out = pathlib.Path(sys.argv[2])
names = sys.argv[3].split(",")
CREASE = np.cos(np.radians(28))

def read_stl(p):
    b = p.read_bytes()
    n = struct.unpack("<I", b[80:84])[0]
    a = np.frombuffer(b[84:84 + n * 50], dtype=np.dtype([("n", "<f4", 3), ("v", "<f4", (3, 3)), ("a", "<u2")]))
    return a["v"].astype(np.float64)  # (n,3,3)

def creased_normals(tri):
    n = len(tri)
    fn = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0])  # area weighted
    unit = fn / np.maximum(np.linalg.norm(fn, axis=1, keepdims=True), 1e-12)
    corners = tri.reshape(-1, 3)
    key = np.round(corners / 1e-4).astype(np.int64)
    _, inv = np.unique(key, axis=0, return_inverse=True)
    inv = inv.ravel()
    face_of = np.repeat(np.arange(n), 3)
    order = np.argsort(inv, kind="stable")
    bounds = np.flatnonzero(np.diff(inv[order])) + 1
    groups = np.split(order, bounds)
    normals = np.zeros_like(corners)
    for g in groups:
        faces = face_of[g]
        u = unit[faces]
        dots = u @ u.T
        w = (dots > CREASE).astype(np.float64)
        acc = w @ fn[faces]
        normals[g] = acc
    normals /= np.maximum(np.linalg.norm(normals, axis=1, keepdims=True), 1e-12)
    return corners, normals

parts = {}
for name in names:
    tri = read_stl(mesh_dir / f"{name}.stl")
    pos, nor = creased_normals(tri)
    parts[name] = {
        "pos": base64.b64encode(pos.astype("<f4").tobytes()).decode(),
        "nor": base64.b64encode(nor.astype("<f4").tobytes()).decode(),
    }
    print(name, len(tri), "triangles")
out.write_text("window.PIG_MESHES = " + json.dumps(parts) + ";\n")
