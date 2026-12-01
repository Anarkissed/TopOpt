#!/usr/bin/env python3
"""The TO Settings page's POOL: the sample bracket, run by the real engine once per setting value.

Track "TO Settings page" (plan: docs/design/to-settings-page/plan.md; his 11-30 "Definitely real engine runs"). ONE setting
changed at a time from a new project's defaults; each run's lightest accepted result becomes one picture on the page. The
page swaps pictures with no animation (his "Live preview = no animation, just swap").

THIS IS A HEAVY JOB. It runs only under /Users/nadim/dev/TopOpt/HEAVY.lock, one engine run at a time:
  * the lock: taken with noclobber after 4 empty checks of 15 s, never stolen, released only while the line is still ours
    (`--lock take`, the default); or `--lock held` when the caller (362) already holds it: then the lock is never touched;
  * before each run the memory gate (free >= 30 % and swapouts flat over 30 s, re-checked every 2 min);
  * during each run the guard (stop at free < 20 %, or swapouts rising on two checks while free < 30 %) and a time limit;
    a stop kills the run's whole process group;
  * TERM / INT: the run's group is killed, the lock released if ours, and the SCRIPT ENDS (never goes on to the next run).
Redirect its output to a file; never pipe it.

What it writes:
  <work>/<run>/            each run's job, its engine output, run.stdout / run.stderr;
  <work>/pictures/*.png    a picture of each result (a plain software render), for him to look at first;
  <work>/pool_report.txt   per run: rc, seconds, the result taken (its volume fraction, mass, margin);
  app/TopOptKit/Sources/TopOptFlows/TOSettingsSample/   the app's pool: manifest.json and one .tosm per picture
                           (welded, thinned mesh; TOSettingsSample.readMesh). Only with every run done, unless --partial.

Run (362, under the lock):
  python3 -I tools/to-settings-sample/make_pool.py --cli <topopt-cli built from the release's core> \\
      --work /Users/nadim/dev/TopOpt/agent-scratch/to-settings-page/pool --lock held > <log> 2>&1
  --dry-run     write the jobs only (no lock, no engine): a check of the jobs and the folder.
  --only a,b    only these runs (names below); --partial writes the manifest with whatever finished.
  --limit-min N each run's time limit (default 90); --threads N passed to the engine.
  --any-engine  run an engine whose fingerprint differs from the app's CoreFingerprint (the pictures would not be the
                shipped engine's: only for a look, never to ship).
"""
import argparse
import datetime
import importlib.util
import json
import os
import re
import shutil
import signal
import struct
import subprocess
import sys
import time
import zlib

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", ".."))
LOCK = "/Users/nadim/dev/TopOpt/HEAVY.lock"
TAG = "TOSettingsPage"
FINGERPRINT_SWIFT = os.path.join(REPO, "app", "TopOptKit", "Sources", "TopOptFlows", "CoreFingerprint.generated.swift")

# make_bracket.py, loaded by its path (python3 -I leaves this folder off sys.path); no __pycache__ in the repo
sys.dont_write_bytecode = True
_spec = importlib.util.spec_from_file_location("make_bracket", os.path.join(HERE, "make_bracket.py"))
bracket = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(bracket)

# Plate's "Chosen face" picture: the bed under this side of the bracket. ★ OPEN POINT for his pick (the plan does not say
# which side): "x-" is the bracket lying on its side.
CHOSEN_FACE_SIDE = "x-"


def strengthen(j):
    j["loads"]["minimize_plastic"] = False
    j["loads"]["redesign"] = "strengthen"


# (run name, setting, value, number, the job change) — ONE setting changed from the defaults (make_bracket.DEFAULTS).
RUNS = [
    ("default", "default", "", None, lambda j: None),
    ("quality-balanced", "quality", "balanced", None, lambda j: j.__setitem__("resolution", 96)),
    ("quality-fine", "quality", "fine", None, lambda j: j.__setitem__("resolution", 128)),
    ("plastic-strengthen", "plastic", "strengthen", None, strengthen),
    # Generative rides only with Strengthen (release 26); its Off is the Strengthen run (an alias in the manifest)
    ("generative-on", "generative", "on", None, lambda j: (strengthen(j), j["loads"].__setitem__("generative", True))),
    ("margin-200", "safety_margin", "", 2.0, lambda j: j["loads"].__setitem__("safety_margin", 2.0)),
    ("margin-300", "safety_margin", "", 3.0, lambda j: j["loads"].__setitem__("safety_margin", 3.0)),
    ("margin-400", "safety_margin", "", 4.0, lambda j: j["loads"].__setitem__("safety_margin", 4.0)),
    ("calm-100", "calm_surface", "manual", 100.0,
     lambda j: j["plsm"].__setitem__("calm", {"mode": "manual", "strength_pct": 100.0})),
    ("calm-200", "calm_surface", "manual", 200.0,
     lambda j: j["plsm"].__setitem__("calm", {"mode": "manual", "strength_pct": 200.0})),
]

LOG = sys.stdout


def say(*a):
    print(datetime.datetime.now().strftime("%H:%M:%S"), *a, file=LOG, flush=True)


# ── the lock, the gate, the guard ─────────────────────────────────────────────────────────────────────────────────────

class Stop(Exception):
    pass


STATE = {"proc": None, "lock_mine": False}


def lock_line():
    try:
        with open(LOCK) as f:
            return f.readline().strip()
    except FileNotFoundError:
        return ""


def take_lock(what):
    waited = 0
    while True:
        if not lock_line():
            empty = 0
            while empty < 4 and not lock_line():
                time.sleep(15)
                empty += 1
            if empty == 4:
                try:
                    fd = os.open(LOCK, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o644)
                except FileExistsError:
                    fd = None
                if fd is not None:
                    with os.fdopen(fd, "w") as f:
                        f.write(f"{TAG} {datetime.datetime.now():%m-%d %H:%M} {what}\n")
                    STATE["lock_mine"] = True
                    say("lock taken")
                    return
        time.sleep(20)
        waited += 20
        if waited > 24 * 3600:
            raise Stop("gave up waiting for the lock after 24 h")


def release_lock():
    if STATE["lock_mine"] and lock_line().startswith(TAG + " "):
        os.remove(LOCK)
        say("lock released")
    STATE["lock_mine"] = False


def still_ours(mode):
    if mode == "take":
        return lock_line().startswith(TAG + " ")
    return bool(lock_line())   # held by the caller: it must still be held


def free_pct():
    out = subprocess.run(["memory_pressure"], capture_output=True, text=True).stdout
    m = re.search(r"free percentage:\s*(\d+)", out)
    return int(m.group(1)) if m else 0


def swapouts():
    out = subprocess.run(["vm_stat"], capture_output=True, text=True).stdout
    m = re.search(r"Swapouts:\s*(\d+)", out)
    return int(m.group(1)) if m else 0


def gate():
    for _ in range(90):
        f, s0 = free_pct(), swapouts()
        time.sleep(30)
        s1 = swapouts()
        say(f"gate: free {f}%, swapouts +{s1 - s0}")
        if f >= 30 and s1 <= s0:
            return
        time.sleep(90)
    raise Stop("the memory gate stayed closed for 3 h")


def kill_run():
    p = STATE["proc"]
    if p is not None and p.poll() is None:
        try:
            os.killpg(p.pid, signal.SIGTERM)
            p.wait(timeout=10)
        except Exception:
            try:
                os.killpg(p.pid, signal.SIGKILL)
            except Exception:
                pass
    STATE["proc"] = None


def on_signal(signum, _frame):
    say(f"signal {signum}: stopping the run, releasing the lock if ours, ending")
    kill_run()
    release_lock()
    sys.exit(143)


def run_engine(cli, d, threads, limit_s, floor):
    cmd = [cli, "run", "job.json", "--out", "out"] + (["--threads", str(threads)] if threads else [])
    with open(os.path.join(d, "run.stdout"), "w") as so, open(os.path.join(d, "run.stderr"), "w") as se:
        p = subprocess.Popen(cmd, cwd=d, stdout=so, stderr=se, start_new_session=True)
        STATE["proc"] = p
        start, prev, rises = time.time(), swapouts(), 0
        while True:
            try:
                return p.wait(timeout=30), time.time() - start
            except subprocess.TimeoutExpired:
                pass
            f, s = free_pct(), swapouts()
            rises = rises + 1 if (s > prev and f < 30) else 0
            prev = s
            if f < floor or rises >= 2:
                kill_run()
                raise Stop(f"GUARD STOP: free {f}%, swapout rises {rises}")
            if time.time() - start > limit_s:
                kill_run()
                say(f"TIME LIMIT after {limit_s / 60:.0f} min")
                return 124, time.time() - start


# ── the result: read, thin, picture ────────────────────────────────────────────────────────────────────────────────────

def read_stl(path):
    data = open(path, "rb").read()
    if len(data) >= 84:
        n = struct.unpack_from("<I", data, 80)[0]
        if 84 + 50 * n == len(data):
            rec = np.frombuffer(data, dtype=np.dtype([("n", "<f4", 3), ("v", "<f4", (3, 3)), ("a", "<u2")]), count=n, offset=84)
            return rec["v"].reshape(-1, 3).astype(np.float64)
    verts = [tuple(map(float, l.split()[1:4])) for l in data.decode("ascii", "replace").splitlines() if l.strip().startswith("vertex")]
    return np.asarray(verts, dtype=np.float64)


def thin(soup, divisions=72):
    """Weld a triangle soup and cluster its vertices on a grid (longest side / `divisions`): a picture's mesh, small."""
    pts, inv = np.unique(soup.astype(np.float32), axis=0, return_inverse=True)
    tris = inv.reshape(-1, 3)
    lo, hi = pts.min(0), pts.max(0)
    cell = float((hi - lo).max()) / divisions
    keys = np.floor((pts - lo) / cell).astype(np.int64)
    ukeys, cl = np.unique(keys, axis=0, return_inverse=True)
    cl = cl.reshape(-1)
    sums = np.zeros((len(ukeys), 3))
    np.add.at(sums, cl, pts)
    counts = np.bincount(cl, minlength=len(ukeys))[:, None]
    rep = sums / counts
    t = cl[tris]
    keep = (t[:, 0] != t[:, 1]) & (t[:, 1] != t[:, 2]) & (t[:, 0] != t[:, 2])
    t = t[keep]
    _, first = np.unique(np.sort(t, axis=1), axis=0, return_index=True)
    t = t[np.sort(first)]
    used, remap = np.unique(t, return_inverse=True)
    return rep[used], remap.reshape(-1, 3)


def write_tosm(points, tris, path):
    with open(path, "wb") as f:
        f.write(b"TOSM" + struct.pack("<III", 1, len(points), len(tris)))
        f.write(np.asarray(points, dtype="<f4").tobytes())
        f.write(np.asarray(tris, dtype="<u4").tobytes())


def turn_for_bed(points, side):
    """The app's quarter turn (TOSettingsSample.withBed): the side's outward normal to -z."""
    x, y, z = points[:, 0], points[:, 1], points[:, 2]
    table = {"x-": (-z, y, x), "x+": (z, y, -x), "y-": (x, -z, y), "y+": (x, z, -y), "z+": (x, -y, -z), "z-": (x, y, z)}
    return np.stack(table[side], axis=1)


def render_png(points, tris, path, size=480, bed=None):
    """A plain picture for him (no GPU): orthographic, z-buffered, lit from the front left."""
    P = np.asarray(points, dtype=np.float64)
    T = np.asarray(tris, dtype=np.int64)
    if bed:
        P = turn_for_bed(P, bed)
        lo3, hi3 = P.min(0), P.max(0)
        span = hi3 - lo3
        pad, t = max(span[0], span[1]) * 0.15, max(0.5, max(span[0], span[1]) * 0.03)
        b0 = np.array([lo3[0] - pad, lo3[1] - pad, lo3[2] - t]); b1 = np.array([hi3[0] + pad, hi3[1] + pad, lo3[2]])
        box = np.array([[b1[0] if k & 1 else b0[0], b1[1] if k & 2 else b0[1], b1[2] if k & 4 else b0[2]] for k in range(8)])
        faces = np.array([0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4, 2, 6, 7, 2, 7, 3, 0, 4, 6, 0, 6, 2,
                          1, 3, 7, 1, 7, 5]).reshape(-1, 3) + len(P)
        P, T = np.vstack([P, box]), np.vstack([T, faces])
    # looking at the arm's side (the space under the arm, where the engine grows), from the front left and above
    a, b = np.radians(145.0), np.radians(28.0)
    rz = np.array([[np.cos(a), -np.sin(a), 0], [np.sin(a), np.cos(a), 0], [0, 0, 1]])
    rx = np.array([[1, 0, 0], [0, np.cos(b), -np.sin(b)], [0, np.sin(b), np.cos(b)]])
    V = P @ rz.T @ rx.T                      # screen x = V.x, screen up = V.z, depth = V.y (larger is farther)
    sx, sy, depth = V[:, 0], V[:, 2], V[:, 1]
    lo, hi = np.array([sx.min(), sy.min()]), np.array([sx.max(), sy.max()])
    scale = (size * 0.86) / max(hi - lo)
    off = (size - (hi - lo) * scale) / 2
    X = (sx - lo[0]) * scale + off[0]
    Y = size - ((sy - lo[1]) * scale + off[1])
    img = np.full((size, size, 3), (24, 26, 31), dtype=np.uint8)
    zbuf = np.full((size, size), np.inf)
    light = np.array([-0.45, -0.75, 0.5]); light /= np.linalg.norm(light)
    n = np.cross(V[T[:, 1]] - V[T[:, 0]], V[T[:, 2]] - V[T[:, 0]])
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    shade = 0.25 + 0.75 * np.abs(n @ light)
    for i, (p0, p1, p2) in enumerate(T):
        xs, ys = np.array([X[p0], X[p1], X[p2]]), np.array([Y[p0], Y[p1], Y[p2]])
        x0, x1 = int(max(0, np.floor(xs.min()))), int(min(size - 1, np.ceil(xs.max())))
        y0, y1 = int(max(0, np.floor(ys.min()))), int(min(size - 1, np.ceil(ys.max())))
        if x1 < x0 or y1 < y0:
            continue
        gx, gy = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
        d = (ys[1] - ys[2]) * (xs[0] - xs[2]) + (xs[2] - xs[1]) * (ys[0] - ys[2])
        if abs(d) < 1e-12:
            continue
        w0 = ((ys[1] - ys[2]) * (gx - xs[2]) + (xs[2] - xs[1]) * (gy - ys[2])) / d
        w1 = ((ys[2] - ys[0]) * (gx - xs[2]) + (xs[0] - xs[2]) * (gy - ys[2])) / d
        w2 = 1 - w0 - w1
        inside = (w0 >= 0) & (w1 >= 0) & (w2 >= 0)
        if not inside.any():
            continue
        z = w0 * depth[p0] + w1 * depth[p1] + w2 * depth[p2]
        sub = zbuf[y0:y1 + 1, x0:x1 + 1]
        hit = inside & (z < sub)
        sub[hit] = z[hit]
        c = (np.array([214, 220, 230]) * shade[i]).astype(np.uint8)
        img[y0:y1 + 1, x0:x1 + 1][hit] = c
    raw = b"".join(b"\x00" + img[r].tobytes() for r in range(size))
    def chunk(k, data):
        return struct.pack(">I", len(data)) + k + data + struct.pack(">I", zlib.crc32(k + data) & 0xffffffff)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def lightest_accepted(out):
    """The run's first result as the app lists it: the lightest accepted one, and its STL."""
    with open(os.path.join(out, "report.json")) as f:
        rep = json.load(f)
    ok = [v for v in rep.get("variants", []) if v.get("accepted")]
    if not ok:
        return None
    v = min(ok, key=lambda v: v["volume_fraction"])
    stls = [s for s in os.listdir(out) if re.fullmatch(r"variant_\d+\.stl", s)]
    want = round(v["volume_fraction"] * 100)
    stl = min(stls, key=lambda s: abs(int(s[8:-4]) - want)) if stls else None
    mass = ((v.get("finish") or {}).get("recheck") or {}).get("mass_grams")
    margin = (v.get("margin") or {}).get("worst_case")
    return {"stl": stl, "volume_fraction": v["volume_fraction"], "mass_g": mass, "margin": margin}


# ── main ───────────────────────────────────────────────────────────────────────────────────────────────────────────────

def engine_fingerprint(cli):
    out = subprocess.run([cli, "--version"], capture_output=True, text=True, timeout=60).stdout
    m = re.search(r"fingerprint=(\S+)", out)
    return m.group(1) if m else None


def app_fingerprint():
    try:
        m = re.search(r'static let value = "([^"]+)"', open(FINGERPRINT_SWIFT).read())
        return m.group(1) if m else None
    except FileNotFoundError:
        return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cli")
    ap.add_argument("--work", default="/Users/nadim/dev/TopOpt/agent-scratch/to-settings-page/pool")
    ap.add_argument("--lock", choices=["take", "held"], default="take")
    ap.add_argument("--only", default="")
    ap.add_argument("--limit-min", type=float, default=90)
    ap.add_argument("--threads", type=int, default=0)
    ap.add_argument("--floor", type=int, default=20)
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--partial", action="store_true")
    ap.add_argument("--any-engine", action="store_true")
    args = ap.parse_args()

    runs = [r for r in RUNS if not args.only or r[0] in args.only.split(",")]
    os.makedirs(args.work, exist_ok=True)

    # the part and its default job, made fresh (and checked: closed, its face ids confirmed)
    m, faces = bracket.build()
    bracket.check_closed(m)
    if bracket.segment(m) != m.face_of:
        sys.exit("the bracket's pseudo-faces do not come out in the order written")
    base_job = bracket.job(faces)
    stl_path = os.path.join(args.work, "bracket.stl")
    bracket.write_stl(m, stl_path)

    for name, _, _, _, change in runs:
        d = os.path.join(args.work, name)
        os.makedirs(d, exist_ok=True)
        j = json.loads(json.dumps(base_job))
        change(j)
        with open(os.path.join(d, "job.json"), "w") as f:
            json.dump(j, f, indent=2)
        shutil.copyfile(stl_path, os.path.join(d, "bracket.stl"))
    say(f"{len(runs)} jobs written to {args.work}")
    if args.dry_run:
        return

    if not args.cli or not os.access(args.cli, os.X_OK):
        sys.exit("--cli: the topopt-cli built from this release's core")
    fp, want = engine_fingerprint(args.cli), app_fingerprint()
    say(f"engine fingerprint {fp}; the app's {want}")
    if fp != want and not args.any_engine:
        sys.exit("the engine is not the one the app ships (fingerprints differ); --any-engine only for a look")

    signal.signal(signal.SIGTERM, on_signal)
    signal.signal(signal.SIGINT, on_signal)
    report, results = [], {}
    try:
        if args.lock == "take":
            take_lock(f"pool: the TO Settings sample bracket, {len(runs)} runs, limit {args.limit_min:.0f} min each")
        elif not lock_line():
            sys.exit("--lock held: but HEAVY.lock is empty")
        for name, setting, value, number, _ in runs:
            if not still_ours(args.lock):
                raise Stop("the lock is no longer held for this job")
            gate()
            d = os.path.join(args.work, name)
            shutil.rmtree(os.path.join(d, "out"), ignore_errors=True)
            say(f"{name}: run starts")
            rc, secs = run_engine(args.cli, d, args.threads, args.limit_min * 60, args.floor)
            r = lightest_accepted(os.path.join(d, "out")) if rc == 0 and os.path.exists(os.path.join(d, "out", "report.json")) else None
            say(f"{name}: rc={rc} {secs:.0f} s; " + (f"took vf {r['volume_fraction']:.3f}, {r['mass_g']} g, margin {r['margin']}"
                                                     if r else "no accepted result"))
            report.append(f"{name}\trc={rc}\t{secs:.0f} s\t" + (json.dumps(r) if r else "no accepted result"))
            if r and r["stl"]:
                results[name] = r
    except Stop as e:
        say(str(e))
        report.append(str(e))
    finally:
        kill_run()
        if args.lock == "take":
            release_lock()
        with open(os.path.join(args.work, "pool_report.txt"), "w") as f:
            f.write("\n".join(report) + "\n")

    # the pictures (no engine: thin each result, write the app's pool and a PNG for him)
    if len(results) < len(runs) and not args.partial:
        say(f"only {len(results)} of {len(runs)} runs gave a picture; the app's pool is unchanged (--partial to write it)")
        return
    if "default" not in results:
        say("no default run: the app's pool is unchanged")
        return
    pics = os.path.join(args.work, "pictures")
    os.makedirs(pics, exist_ok=True)
    tmp = bracket.APP_POOL + ".new"
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    pictures = []
    for name, setting, value, number, _ in runs:
        if name not in results:
            continue
        soup = read_stl(os.path.join(args.work, name, "out", results[name]["stl"]))
        pts, tris = thin(soup)
        write_tosm(pts, tris, os.path.join(tmp, name + ".tosm"))
        render_png(pts, tris, os.path.join(pics, name + ".png"))
        p = {"setting": setting, "value": value, "mesh": name + ".tosm"}
        if number is not None:
            p["number"] = number
        pictures.append(p)
        say(f"{name}: picture of {len(tris)} triangles")
    if "plastic-strengthen" in results:
        pictures.append({"setting": "generative", "value": "off", "mesh": "plastic-strengthen.tosm"})
    for value, side in (("as_placed", "z-"), ("chosen_face", CHOSEN_FACE_SIDE)):
        pictures.append({"setting": "plate", "value": value, "mesh": "default.tosm", "bed": side})
        dp, dt = thin(read_stl(os.path.join(args.work, "default", "out", results["default"]["stl"])))
        render_png(dp, dt, os.path.join(pics, f"plate-{value}.png"), bed=side)
    manifest = {"format": 1, "placeholder": False, "engine": fp, "made": f"{datetime.datetime.now():%Y-%m-%d %H:%M}",
                "defaults": bracket.DEFAULTS, "pictures": pictures}
    with open(os.path.join(tmp, "manifest.json"), "w") as f:
        json.dump(manifest, f, indent=2)
        f.write("\n")
    shutil.rmtree(bracket.APP_POOL, ignore_errors=True)
    os.rename(tmp, bracket.APP_POOL)
    say(f"the app's pool: {len(pictures)} pictures in {bracket.APP_POOL}; PNGs for him in {pics}")


if __name__ == "__main__":
    main()
