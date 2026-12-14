#!/usr/bin/env python3
"""The TO Settings page's sample part: a shelf bracket, and its job template.

Track "TO Settings page" (plan: docs/design/to-settings-page/plan.md, his rulings of 2026-11-30 ~03:10):
  * the UPRIGHT plate carries the screw holes; the holes are FIXED (the anchors, as if screwed to a wall);
  * the ARM sticks out from the upright's top and carries the load, SPREAD over the arm's top face (never a tip load);
  * both plates are PROTECTED (kept as drawn);
  * Grow here = the space under the arm, between the two plates, where the tendrils grow; 50 mm wide against the
    part's 30 (his ruling of 2026-12-10).

Writes, beside this script:
  bracket.stl   the part (binary STL, millimetres, Z up, the wall at y = 0, the arm along +y);
  job.json      the default run (the app's defaults: Fast, Minimize plastic, 150 %, Calm surface Off, as placed).

The STL is written face by face, each face one edge-connected patch meeting its neighbours at 90 degrees, so core's
pseudo-face segmenter (core/include/topopt/segment.hpp: seeds in ascending triangle order, FIFO growth, 35 degree
dihedral) numbers the faces in the order written. `segment()` below repeats that first stage and the script refuses
to write a job whose face ids it cannot confirm.

Each screw path has a Keep clear (his ask, 2026-12-10: "the screw holes do not have a 'Keep clear' in front of them"):
a bolt clearance on each bore, the app's default 2.5 mm margin (a 5 mm radius tunnel), running 70 mm out past the box.
Still not in the job, on purpose: a bearing face against the wall. Nothing here is tuned to any of his parts: it is a
sample only.

Run: python3 -I tools/to-settings-sample/make_bracket.py   (no engine, no heavy work; writes two small files)
     ... --placeholder   also writes the app's PLACEHOLDER pool (the plain bracket) until make_pool.py has run.
"""
import json
import math
import os
import struct
import sys
from collections import deque

HERE = os.path.dirname(os.path.abspath(__file__))

# ── the part (mm) ────────────────────────────────────────────────────────────────────────────────────────────────
WIDTH = 30.0          # along x, the bracket's width
T = 5.0               # both plates' thickness
H = 70.0              # the upright's height (z)
L = 70.0              # the arm's length (y), out from the wall
HOLE_R = 2.5          # screw hole radius (an M4-M5 wood screw)
HOLE_Z = (20.0, 45.0) # the two holes' heights, both under the arm
HOLE_CELL = 6.0       # half-size of the square cell drawn round each hole
SEGMENTS = 24         # facets round a hole: 15 degrees each, so the bore is one pseudo-face (< 35)
LOAD_N = 100.0        # the shelf's load, newtons, straight down, over the arm's whole top face

BOX_WIDTH = 50.0      # Grow here's width (x): wider than the part, so no plastic lies flat on the box's sides
                      # (his ruling 2026-12-10: "Yes, 50 mm"; at grid 32 and 25 N it held 5.30x against 5.08x at 30 mm)

X0, X1 = -WIDTH / 2, WIDTH / 2
BX0, BX1 = -BOX_WIDTH / 2, BOX_WIDTH / 2


class Mesh:
    """A welded triangle mesh: one index per point, so shared edges share their vertices exactly."""

    def __init__(self):
        self.points, self.index, self.tris, self.face_of = [], {}, [], []

    def v(self, p):
        key = tuple(round(c, 9) for c in p)
        if key not in self.index:
            self.index[key] = len(self.points)
            self.points.append(key)
        return self.index[key]

    def tri(self, a, b, c, outward, face):
        pa, pb, pc = (self.points[i] for i in (a, b, c))
        n = cross(sub(pb, pa), sub(pc, pa))
        if dot(n, outward) < 0:
            b, c = c, b
        self.tris.append((a, b, c))
        self.face_of.append(face)


def sub(a, b): return tuple(x - y for x, y in zip(a, b))
def dot(a, b): return sum(x * y for x, y in zip(a, b))
def cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])
def norm(a):
    m = math.sqrt(dot(a, a))
    return tuple(x / m for x in a) if m > 0 else a


def plane_face(mesh, face, to3d, cells, holes, outward, extra2d):
    """One planar face: convex cells (2-D rectangles) fanned from their middles, and square cells with a round hole
    zipped ring to ring. `extra2d`: every point of the whole mesh already on this plane (2-D), so a cell's edge carries
    every vertex its neighbours put there (no T-junction, so the face stays one connected patch)."""
    def on_edge(p, a, b):
        ab, ap = sub(b, a), sub(p, a)
        if abs(ab[0] * ap[1] - ab[1] * ap[0]) > 1e-7:
            return False
        t = dot(ap, ab) / dot(ab, ab)
        return -1e-9 <= t <= 1 + 1e-9

    def boundary(corners):
        pts = []
        for p in extra2d:
            if any(on_edge(p, corners[i], corners[(i + 1) % len(corners)]) for i in range(len(corners))):
                if p not in pts:
                    pts.append(p)
        return pts

    for (u0, w0, u1, w1) in cells:
        corners = [(u0, w0), (u1, w0), (u1, w1), (u0, w1)]
        c = ((u0 + u1) / 2, (w0 + w1) / 2)
        ring = sorted(boundary(corners), key=lambda p: math.atan2(p[1] - c[1], p[0] - c[0]))
        mid = mesh.v(to3d(c))
        for i in range(len(ring)):
            mesh.tri(mid, mesh.v(to3d(ring[i])), mesh.v(to3d(ring[(i + 1) % len(ring)])), outward, face)
    for (cu, cw) in holes:
        a = HOLE_CELL
        corners = [(cu - a, cw - a), (cu + a, cw - a), (cu + a, cw + a), (cu - a, cw + a)]
        outer = sorted(boundary(corners), key=lambda p: math.atan2(p[1] - cw, p[0] - cu) % (2 * math.pi))
        inner = [(cu + HOLE_R * math.cos(2 * math.pi * k / SEGMENTS), cw + HOLE_R * math.sin(2 * math.pi * k / SEGMENTS))
                 for k in range(SEGMENTS)]
        ang = lambda p: math.atan2(p[1] - cw, p[0] - cu) % (2 * math.pi)
        # zip the two loops by angle (a standard merge): every step advances the loop whose next point comes first
        i = j = 0
        no, ni = len(outer), len(inner)
        while i < no or j < ni:
            o0, o1 = outer[i % no], outer[(i + 1) % no]
            n0, n1 = inner[j % ni], inner[(j + 1) % ni]
            ao = ang(o1) + (2 * math.pi if i + 1 >= no else 0)
            ai = ang(n1) + (2 * math.pi if j + 1 >= ni else 0)
            if j >= ni or (i < no and ao <= ai):
                mesh.tri(mesh.v(to3d(o0)), mesh.v(to3d(o1)), mesh.v(to3d(n0)), outward, face)
                i += 1
            else:
                mesh.tri(mesh.v(to3d(n0)), mesh.v(to3d(n1)), mesh.v(to3d(o0)), outward, face)
                j += 1


def hole_points(cz):
    return [(HOLE_R * math.cos(2 * math.pi * k / SEGMENTS), cz + HOLE_R * math.sin(2 * math.pi * k / SEGMENTS))
            for k in range(SEGMENTS)]


def square_points(cz):
    """The hole cell's outer loop: the same angles as the hole (15 degree steps include the corners at 45 + 90k)."""
    a, out = HOLE_CELL, []
    for k in range(SEGMENTS):
        t = 2 * math.pi * k / SEGMENTS
        c, s = math.cos(t), math.sin(t)
        m = a / max(abs(c), abs(s))
        out.append((round(m * c, 9), round(cz + m * s, 9)))
    return out


def build():
    m = Mesh()
    a = HOLE_CELL
    zs = sorted(HOLE_Z)
    # the grid lines of the two upright faces (x by z): strips left and right of the holes, the middle column cut by them
    def upright_cells(top):
        cells = [(X0, 0.0, -a, top), (a, 0.0, X1, top)]
        w = 0.0
        for z in zs:
            cells.append((-a, w, a, z - a))
            w = z + a
        cells.append((-a, w, a, top))
        return cells
    holes = [(0.0, z) for z in zs]
    # every point any face puts on a shared line, in 3-D (the planes below read the ones that lie on them)
    corners3d = set()
    for top, y in ((H, 0.0), (H - T, T)):
        for (u0, w0, u1, w1) in upright_cells(top):
            for p in ((u0, y, w0), (u1, y, w0), (u1, y, w1), (u0, y, w1)):
                corners3d.add(p)
        for z in zs:
            for (u, w) in square_points(z):
                corners3d.add((u, y, w))
    for x in (X0, X1):
        # (x, T, H): the side's two rectangles meet on the top edge there, so the top face carries it too
        for p in ((x, 0, 0), (x, T, 0), (x, T, H - T), (x, L, H - T), (x, L, H), (x, 0, H), (x, T, H)):
            corners3d.add(p)

    def on_plane(axis, value, keep):
        return [tuple(p[i] for i in keep) for p in corners3d if abs(p[axis] - value) < 1e-9]

    faces = []   # (name, outward)
    # 0 back face, against the wall (y = 0): x by z, the two holes
    faces.append(("back (wall side, y = 0)", (0, -1, 0)))
    plane_face(m, 0, lambda q: (q[0], 0.0, q[1]), upright_cells(H), holes, (0, -1, 0), on_plane(1, 0.0, (0, 2)))
    # 1 the upright's front (y = T), under the arm: x by z, the two holes
    faces.append(("upright front (y = 5)", (0, 1, 0)))
    plane_face(m, 1, lambda q: (q[0], T, q[1]), upright_cells(H - T), holes, (0, 1, 0), on_plane(1, T, (0, 2)))
    # 2, 3 the two sides (x = -15, x = +15): the L, as two rectangles (y by z)
    for f, x, out in ((2, X0, (-1, 0, 0)), (3, X1, (1, 0, 0))):
        faces.append((f"side (x = {x:+.0f})", out))
        plane_face(m, f, lambda q, x=x: (x, q[0], q[1]), [(0.0, 0.0, T, H), (T, H - T, L, H)], [], out,
                   on_plane(0, x, (1, 2)))
    # 4 the upright's foot (z = 0): x by y
    faces.append(("upright foot (z = 0)", (0, 0, -1)))
    plane_face(m, 4, lambda q: (q[0], q[1], 0.0), [(X0, 0.0, X1, T)], [], (0, 0, -1), on_plane(2, 0.0, (0, 1)))
    # 5 under the arm (z = H - T): x by y
    faces.append(("under the arm (z = 65)", (0, 0, -1)))
    plane_face(m, 5, lambda q: (q[0], q[1], H - T), [(X0, T, X1, L)], [], (0, 0, -1), on_plane(2, H - T, (0, 1)))
    # 6 the arm's end (y = L): x by z
    faces.append(("arm end (y = 70)", (0, 1, 0)))
    plane_face(m, 6, lambda q: (q[0], L, q[1]), [(X0, H - T, X1, H)], [], (0, 1, 0), on_plane(1, L, (0, 2)))
    # 7 the arm's top (z = H): the load face, x by y
    faces.append(("arm top (z = 70): the load", (0, 0, 1)))
    plane_face(m, 7, lambda q: (q[0], q[1], H), [(X0, 0.0, X1, L)], [], (0, 0, 1), on_plane(2, H, (0, 1)))
    # 8, 9 the two bores, through the upright along y: their outward normal points at the axis (out of the solid)
    for k, z in enumerate(zs):
        f = 8 + k
        faces.append((f"screw hole {k + 1} bore (z = {z:.0f})", None))
        ring = hole_points(z)
        for i in range(SEGMENTS):
            (u0, w0), (u1, w1) = ring[i], ring[(i + 1) % SEGMENTS]
            mid = ((u0 + u1) / 2, (w0 + w1) / 2)
            inward = norm((0.0 - mid[0], 0.0, z - mid[1]))
            a0, a1 = m.v((u0, 0.0, w0)), m.v((u1, 0.0, w1))
            b0, b1 = m.v((u0, T, w0)), m.v((u1, T, w1))
            m.tri(a0, a1, b1, inward, f)
            m.tri(a0, b1, b0, inward, f)
    return m, faces


def check_closed(m):
    edges = {}
    for t in m.tris:
        for i in range(3):
            a, b = t[i], t[(i + 1) % 3]
            edges[(a, b)] = edges.get((a, b), 0) + 1
    bad = [e for e, n in edges.items() if n != 1 or edges.get((e[1], e[0]), 0) != 1]
    if bad:
        sys.exit(f"the mesh is not closed and consistently wound ({len(bad)} bad edges, e.g. {bad[:3]})")


def segment(m, threshold_deg=35.0, cone_deg=40.0, plane_tol_deg=1.0):
    """Core's pseudo-face growth (segment.hpp), first stage plus the planar cone: ascending seeds, FIFO frontier,
    edges walked (v0,v1), (v1,v2), (v2,v0), incident triangles in ascending order."""
    normals = []
    for (a, b, c) in m.tris:
        pa, pb, pc = (m.points[i] for i in (a, b, c))
        normals.append(norm(cross(sub(pb, pa), sub(pc, pa))))
    inc = {}
    for ti, (a, b, c) in enumerate(m.tris):
        for e in ((a, b), (b, c), (c, a)):
            inc.setdefault(tuple(sorted(e)), []).append(ti)
    cos_t, cos_cone, cos_plane = (math.cos(math.radians(d)) for d in (threshold_deg, cone_deg, plane_tol_deg))
    region = [-1] * len(m.tris)
    nxt = 0
    for seed in range(len(m.tris)):
        if region[seed] >= 0:
            continue
        a, b, c = m.tris[seed]
        neigh = [t for e in ((a, b), (b, c), (c, a)) for t in inc[tuple(sorted(e))] if t != seed]
        flat_seed = all(dot(normals[seed], normals[t]) >= cos_plane for t in neigh)
        region[seed] = nxt
        q = deque([seed])
        while q:
            t = q.popleft()
            a, b, c = m.tris[t]
            for e in ((a, b), (b, c), (c, a)):
                for u in sorted(inc[tuple(sorted(e))]):
                    if region[u] >= 0 or dot(normals[t], normals[u]) < cos_t:
                        continue
                    if flat_seed and dot(normals[seed], normals[u]) < cos_cone:
                        continue
                    region[u] = nxt
                    q.append(u)
        nxt += 1
    return region


def write_stl(m, path):
    with open(path, "wb") as f:
        f.write(b"TopOpt TO Settings sample: shelf bracket".ljust(80, b" "))
        f.write(struct.pack("<I", len(m.tris)))
        for (a, b, c) in m.tris:
            pa, pb, pc = (m.points[i] for i in (a, b, c))
            n = norm(cross(sub(pb, pa), sub(pc, pa)))
            f.write(struct.pack("<12fH", *n, *pa, *pb, *pc, 0))


def write_tosm(points, tris, path):
    """The app's pool mesh (TOSettingsSample.readMesh): "TOSM", u32 1, u32 vertices, u32 triangles, f32 xyz, u32 x3."""
    with open(path, "wb") as f:
        f.write(b"TOSM" + struct.pack("<III", 1, len(points), len(tris)))
        f.write(b"".join(struct.pack("<3f", *p) for p in points))
        f.write(b"".join(struct.pack("<3I", *t) for t in tris))


# The app's pool folder (shipped as a resource of TopOptFlows).
APP_POOL = os.path.normpath(os.path.join(HERE, "..", "..", "app", "TopOptKit", "Sources", "TopOptFlows", "TOSettingsSample"))

# The defaults the pool's pictures are made from: a new project's (ProjectModel: Fast, Minimize plastic, Generative off,
# Calm surface Off, As placed; SafetyMargin.defaultValue 150 %).
DEFAULTS = {"quality": "fast", "plastic": "minimize", "generative": "off", "safety_margin": "1.5", "plate": "as_placed",
            "calm_surface": "off"}


def write_placeholder(m):
    """★ THE PLACEHOLDER POOL: the plain bracket, before any engine run (the page names it nowhere on screen)."""
    os.makedirs(APP_POOL, exist_ok=True)
    write_tosm(m.points, m.tris, os.path.join(APP_POOL, "bracket.tosm"))
    manifest = {"format": 1, "placeholder": True, "engine": None, "defaults": DEFAULTS,
                "pictures": [{"setting": "default", "value": "", "mesh": "bracket.tosm"}]}
    with open(os.path.join(APP_POOL, "manifest.json"), "w") as f:
        json.dump(manifest, f, indent=2)
        f.write("\n")


def job(faces):
    """The default run, as the app writes it for these settings (RemoteRunner.buildJobJSON's keys; PrintParams.fdmDefault;
    a new project's Fast quality; Minimize plastic; 150 %, which sends no key; Calm surface Off, which sends no block)."""
    ids = {name: i for i, (name, _) in enumerate(faces)}
    bores = [i for i, (name, _) in enumerate(faces) if name.startswith("screw hole")]
    top = ids["arm top (z = 70): the load"]
    return {
        "model": "bracket.stl",
        "material": "PLA",
        "mode": "minimize_plastic",
        "resolution": 64,
        "output": {"report": "report.json", "mesh_format": "stl", "mesh_prefix": "variant", "smooth_factor": 2,
                   "project_cad_faces": True},
        "plsm": {"enabled": True},
        "bake_build_orientation": "off",
        # Grow here: the bracket's height and reach, 50 mm wide (the part is 30), so the space under the arm may fill
        # without plastic lying flat on the box's sides
        "design_box": {"min": [BX0, 0.0, 0.0], "max": [BX1, L, H]},
        # both plates kept as drawn
        "keep_regions": [
            {"shape": "box", "min": [X0, 0.0, 0.0], "max": [X1, T, H]},
            {"shape": "box", "min": [X0, 0.0, H - T], "max": [X1, L, H]},
        ],
        "loads": {
            "minimize_plastic": True,
            "layer_height_mm": 0.2,
            "build_dir": [0.0, 0.0, 1.0],
            "anchor_face_ids": bores,
            "groups": [{"face_ids": [top], "force": [0.0, 0.0, -LOAD_N]}],
            "infill_percent": 20,
            "wall_loops": 3,
            "wall_line_width_mm": 0.45,
            "wall_line_width_outer_mm": 0.42,
            "top_solid_layers": 4,
            "top_solid_mm": 0.8,
            "bottom_solid_layers": 4,
            "bottom_solid_mm": 0.8,
            # Keep clear: each screw path stays open so the screw can go in (the app's default bolt margin)
            "clearances": [{"face_id": b, "kind": "bolt", "concentric_margin_mm": 2.5, "axial_clearance_mm": L}
                           for b in bores],
        },
    }


def main():
    m, faces = build()
    check_closed(m)
    region = segment(m)
    if region != m.face_of:
        sys.exit("the pseudo-faces do not come out in the order written; the job's face ids would be wrong")
    write_stl(m, os.path.join(HERE, "bracket.stl"))
    with open(os.path.join(HERE, "job.json"), "w") as f:
        json.dump(job(faces), f, indent=2)
        f.write("\n")
    print(f"bracket.stl: {len(m.tris)} triangles, {len(m.points)} points, {len(faces)} faces")
    for i, (name, _) in enumerate(faces):
        print(f"  face {i}: {name} ({m.face_of.count(i)} triangles)")
    if "--placeholder" in sys.argv[1:]:
        write_placeholder(m)
        print(f"placeholder pool written to {APP_POOL}")


if __name__ == "__main__":
    main()
