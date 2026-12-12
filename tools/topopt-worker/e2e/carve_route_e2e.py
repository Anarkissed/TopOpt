#!/usr/bin/env python3
"""carve_route_e2e.py — stage 7 step 9 (docs/design/to-rebuild/stages/stage-7-app-plan.md, step 9 and B2): the worker
runs the carve's job modes on the REAL topopt-cli, on the TO Settings sample bracket (tools/to-settings-sample:
bracket.stl and its job.json, made a carve_path at grid 32) with a 2-step ladder, and streams one `frame` event per
FRAME line as the CLI writes it.

  A  "Picked step only": a Topology Optimization preview (exact "pick"). Frames arrive LIVE (the first one while
     GET /jobs/{id} still says running), tagged with the run and role, steps 0 and 1, each step's end checked; the
     run's record (files/run.json) and frames.bin are fetched like any artifact. Then the picked step is redone
     (carve_redo of step 1, named by run, start and step): its own frames, one `redo` event, one `carve` event with
     passes, and its record names the preview.
  B  "Whole path alongside", the memory gate green: one `alongside` event (started, the final's job id); the final
     streams its own frames (role "final") while the preview is still running; its record names the preview, the
     careful step rule and the same setup_hash.
  C  "Whole path alongside", the memory gate red: one `alongside` event (not started, exact "pick", with the reason),
     no final; the preview's record says "pick". Cancelled after its first frame (the cancel reaches it).
  D  refusals through the worker, each before any solve: carve.soft_floor true ("not in this build" in the log; on
     screen "The carve stopped early"); a redo whose loads changed ("the setup changed since this preview" in the log;
     on screen "The setup changed: run again"); a carve job with no carve.run (400); a carve whose frames file cannot
     be written (on screen "Free space, then run again"). Release 30 (his words 12-12): a failed carve's message is
     ONE plain sentence (the failure block's title, the field the app reads, and the message), the log (worker.log)
     keeps the rest; the redo's reason is made of his words only.

The CLI: --cli PATH, else $TOPOPT_REAL_CLI / $TOPOPT_CLI. With none it SKIPS (exit 0) and says so: a skip is not
evidence. Exit 1 on any failed check.

Run: python3 carve_route_e2e.py --cli path/to/topopt-cli [--keep]
"""

import argparse
import copy
import http.client
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
WORKER = os.path.join(HERE, "..", "topopt_worker.py")
SAMPLE = os.path.abspath(os.path.join(HERE, "..", "..", "to-settings-sample"))

failures = 0
checks = 0


def check(ok, msg):
    global failures, checks
    checks += 1
    print("  [%s] %s" % ("PASS" if ok else "FAIL", msg), flush=True)
    if not ok:
        failures += 1


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


class Worker:
    def __init__(self, cli, workdir, env_extra):
        self.port = free_port()
        env = dict(os.environ)
        env.update({"TOPOPT_HEARTBEAT_SECONDS": "2"})
        env.update(env_extra)
        self.log = open(os.path.join(workdir, "worker-%d.log" % self.port), "w")
        self.proc = subprocess.Popen([sys.executable, WORKER, "--host", "127.0.0.1", "--port", str(self.port),
                                      "--cli", cli, "--workdir", workdir], stdout=self.log, stderr=subprocess.STDOUT,
                                     env=env)
        end = time.time() + 30
        while time.time() < end:
            try:
                if self.get("/health")[0] == 200:
                    return
            except OSError:
                time.sleep(0.2)
        raise RuntimeError("the worker did not come up")

    def get(self, path):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
        c.request("GET", path)
        r = c.getresponse()
        return r.status, r.read()

    def post_job(self, job, runs="sample", model_bytes=None):
        boundary = "----carve-route-e2e"
        model = model_bytes if model_bytes is not None else open(os.path.join(SAMPLE, "bracket.stl"), "rb").read()
        body = b"".join([
            ("--%s\r\nContent-Disposition: form-data; name=\"step\"; filename=\"bracket.stl\"\r\n"
             "Content-Type: application/octet-stream\r\n\r\n" % boundary).encode(), model, b"\r\n",
            ("--%s\r\nContent-Disposition: form-data; name=\"job\"; filename=\"job.json\"\r\n"
             "Content-Type: application/json\r\n\r\n%s\r\n" % (boundary, json.dumps(job))).encode(),
            ("--%s\r\nContent-Disposition: form-data; name=\"runs\"\r\n\r\n%s\r\n" % (boundary, runs)).encode(),
            ("--%s--\r\n" % boundary).encode()])
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
        c.request("POST", "/jobs", body, {"Content-Type": "multipart/form-data; boundary=%s" % boundary})
        r = c.getresponse()
        return r.status, json.loads(r.read() or b"{}")

    def delete(self, job_id):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
        c.request("DELETE", "/jobs/" + job_id)
        return c.getresponse().read()

    def stop(self):
        self.proc.terminate()
        try:
            self.proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.proc.kill()
        self.log.close()


class Stream(threading.Thread):
    """Reads a job's SSE stream; each event with the time it arrived. At its first `frame` it asks GET /jobs/{id}
    for the job's state (a frame that arrives while the job runs is live). `on_event` (optional) is called with
    each event, in the reader's thread."""

    def __init__(self, worker, job_id, on_event=None):
        super().__init__(daemon=True)
        self.w, self.id, self.on_event = worker, job_id, on_event
        self.events = []
        self.state_at_first_frame = None
        self.t0 = time.time()

    def run(self):
        c = http.client.HTTPConnection("127.0.0.1", self.w.port, timeout=3600)
        c.request("GET", "/jobs/%s/events" % self.id)
        r = c.getresponse()
        while True:
            line = r.fp.readline()
            if not line:
                return
            line = line.decode().strip()
            if not line.startswith("data: "):
                continue
            ev = json.loads(line[len("data: "):])
            self.events.append((time.time() - self.t0, ev))
            if ev.get("type") == "frame" and self.state_at_first_frame is None:
                self.state_at_first_frame = json.loads(self.w.get("/jobs/" + self.id)[1]).get("state")
            if self.on_event:
                self.on_event(ev)
            if ev.get("type") in ("done", "error", "cancelled"):
                return

    def of(self, t):
        return [e for _, e in self.events if e.get("type") == t]

    def end(self):
        ends = [e for _, e in self.events if e.get("type") in ("done", "error", "cancelled")]
        return ends[-1] if ends else None

    def first_time(self, t):
        for at, e in self.events:
            if e.get("type") == t:
                return at
        return None


def sample_job(run, **carve):
    with open(os.path.join(SAMPLE, "job.json")) as f:
        job = json.load(f)
    job["mode"] = "carve_path"
    job["resolution"] = 32
    c = {"run": run, "role": "preview", "exact": "pick", "rungs": [1, 0.9],
         "settle": {"cubes": 0.1, "rounds": 3, "cap": 25}, "snap_every": 3}
    c.update(carve)
    job["carve"] = c
    return job


# Release 30 (his words 12-12, core carve_words.hpp): the pick's reasons, joined as sentences.
REASON_WORDS = ("Its strength check stopped early", "Loses a part", "Print file has open edges")
HOLDS = re.compile(r"^Holds \d+\.\dx; it needs \d+\.\d\d?x$")


def plain_reason(reason):
    """True when the reason is made of his words only (or empty)."""
    return reason == "" or all(p in REASON_WORDS or HOLDS.match(p) for p in reason.split(". "))


def on_screen(ev):
    """The failed carve's sentence where the app reads it (FailureNotice.parse(ev["failure"])): the block's title, with
    code "carve_stopped", no cause, no fix, no detail; None when the block is not that."""
    f = ev.get("failure") or {}
    ok = (f.get("code") == "carve_stopped" == ev.get("code") and not f.get("cause") and not f.get("fix") and
          not f.get("detail"))
    return f.get("title") if ok else None


def worker_log(wd, job_id):
    try:
        with open(os.path.join(wd, job_id, "worker.log")) as f:
            return f.read()
    except OSError:
        return ""


def record(worker, job_id):
    status, body = worker.get("/jobs/%s/files/run.json" % job_id)
    return json.loads(body) if status == 200 else None


def check_path_frames(s, run, role, label):
    frames = s.of("frame")
    check(len(frames) >= 4, "%s: frame events arrived (%d)" % (label, len(frames)))
    check(s.state_at_first_frame == "running", "%s: the first frame arrived while the job ran (live: state %s)"
          % (label, s.state_at_first_frame))
    check(all(f.get("run") == run and f.get("role") == role and f.get("start") == 0 for f in frames),
          "%s: every frame names run %s, role %s, start 0" % (label, run, role))
    ends = [f for f in frames if f.get("end")]
    check(sorted(f.get("step") for f in ends) == [0, 1], "%s: one end frame for each of the 2 steps" % label)
    check(all(f.get("margin_is") == "checked" and f.get("grams_is") == "checked" for f in ends),
          "%s: each step's end carries the full check's numbers" % label)
    first, done = s.first_time("frame"), s.first_time("done")
    check(first is not None and done is not None and first < done,
          "%s: the first frame came %.1f s before the end (%.1f s)" % (label, (done or 0) - (first or 0), done or 0))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cli", default=os.environ.get("TOPOPT_REAL_CLI") or os.environ.get("TOPOPT_CLI"))
    ap.add_argument("--keep", action="store_true", help="keep the worker's folder")
    args = ap.parse_args()
    if not args.cli or not os.access(args.cli, os.X_OK):
        print("SKIP: no topopt-cli (--cli, TOPOPT_REAL_CLI or TOPOPT_CLI); this run is NOT evidence")
        return 0
    print("carve_route_e2e: cli %s" % args.cli)
    print("  %s" % subprocess.run([args.cli, "--version"], capture_output=True, text=True).stdout.strip())
    root = tempfile.mkdtemp(prefix="carve_route_e2e_")
    t_all = time.time()
    try:
        # ── A, B and D on one worker whose memory gate is green ──
        wd = os.path.join(root, "green")
        os.makedirs(wd)
        w = Worker(args.cli, wd, {"TOPOPT_WORKER_FREE_BYTES": str(64 << 30), "TOPOPT_WORKER_TOTAL_BYTES": str(64 << 30)})
        try:
            print("D. refusals, before any solve")
            st, r = w.post_job(sample_job("pD1", soft_floor=True, role="final", exact="pick"))
            s = Stream(w, r["job_id"])
            s.run()
            e = s.end() or {}
            check(e.get("type") == "error" and e.get("message") == "The carve stopped early" and
                  on_screen(e) == "The carve stopped early" and "is not in this build" in worker_log(wd, r["job_id"]),
                  "carve.soft_floor true: refused, on screen \"%s\", \"not in this build\" in the log"
                  % (e.get("message") or "")[:120])
            bad = sample_job("x")
            del bad["carve"]["run"]
            st, r = w.post_job(bad)
            check(st == 400, "a carve job with no carve.run: 400 (%s)" % r.get("error"))
            # A carve whose frames file cannot be written (a folder in its place): one sentence, the log keeps why.
            os.makedirs(os.path.join(wd, "runs", "sample", "pD2", "start0", "frames.bin"))
            st, r = w.post_job(sample_job("pD2"))
            s = Stream(w, r["job_id"])
            s.run()
            e = s.end() or {}
            log = worker_log(wd, r["job_id"])
            check(e.get("type") == "error" and e.get("message") == "Free space, then run again" and
                  on_screen(e) == "Free space, then run again" and
                  "cannot write the frames file" in log and "MESSAGE: Free space, then run again" in log,
                  "a frames file that cannot be written: on screen \"%s\", the reason in the log"
                  % (e.get("message") or "")[:120])

            print("A. Picked step only: the preview, then the redo of step 1")
            t = time.time()
            st, r = w.post_job(sample_job("pA"))
            pa = r.get("job_id")
            s = Stream(w, pa)
            s.run()
            print("    preview: %.0f s, %d events" % (time.time() - t, len(s.events)))
            check((s.end() or {}).get("type") == "done", "the preview ran (%s)" % ((s.end() or {}).get("message") or "done")[:300])
            check_path_frames(s, "pA", "preview", "preview")
            carve = s.of("carve")
            check(len(carve) == 1 and carve[0].get("state") == "done" and carve[0].get("passes") is None,
                  "one carve event (state done)")
            rec = record(w, pa)
            check(rec is not None and rec.get("run") == "pA" and rec.get("mode") == "carve_path" and
                  rec.get("role") == "preview" and rec.get("process") == "topology_optimization" and
                  rec.get("exact") == "pick" and rec.get("step_end") == "preview10" and rec.get("state") == "done" and
                  rec.get("resolution_used") == 32 and len(rec.get("setup_hash") or "") == 16 and
                  rec.get("starts") == [{"seed": 0, "kind": "main_blob", "dir": "start0", "state": "done"}],
                  "the preview's record (files/run.json): %s" % json.dumps(rec)[:300])
            st, fb = w.get("/jobs/%s/files/start0/frames.bin" % pa)
            last = s.of("frame")[-1] if s.of("frame") else {}
            check(st == 200 and len(fb) >= (last.get("offset") or 0) + (last.get("bytes") or 0) > 0,
                  "start0/frames.bin is fetched (%d bytes) and holds every frame" % len(fb))
            row = json.loads(w.get("/jobs/" + pa)[1])
            check((row.get("carve") or {}).get("run") == "pA" and row.get("rung") == 1,
                  "GET /jobs/{id} names the carve and its last step")
            setup_a = rec.get("setup_hash") if rec else None

            redo = sample_job("rA")
            redo["mode"] = "carve_redo"
            redo["carve"] = {"run": "rA", "settle": {"cubes": 0.1, "rounds": 3, "cap": 25}, "snap_every": 3}
            redo["input"] = {"run": "pA", "start": 0, "step": 1, "round": "end"}
            changed = copy.deepcopy(redo)
            changed["carve"]["run"] = "rA2"
            changed["loads"]["safety_margin"] = 2.0
            st, r = w.post_job(changed)
            s = Stream(w, r["job_id"])
            s.run()
            e = s.end() or {}
            check(e.get("type") == "error" and e.get("message") == "The setup changed: run again" and
                  on_screen(e) == "The setup changed: run again" and
                  "the setup changed since this preview" in worker_log(wd, r["job_id"]),
                  "a redo whose loads changed: refused, on screen \"%s\", the hashes in the log"
                  % (e.get("message") or "")[:160])
            t = time.time()
            st, r = w.post_job(redo)
            ra = r.get("job_id")
            s = Stream(w, ra)
            s.run()
            print("    redo: %.0f s, %d events" % (time.time() - t, len(s.events)))
            check((s.end() or {}).get("type") == "done", "the redo ran (%s)" % ((s.end() or {}).get("message") or "done")[:300])
            frames = s.of("frame")
            check(len(frames) >= 2 and s.state_at_first_frame == "running" and
                  all(f.get("run") == "rA" and f.get("role") == "final" and f.get("step") == 1 for f in frames),
                  "the redo's frames arrived live, step 1, role final (%d)" % len(frames))
            rd = s.of("redo")
            check(len(rd) == 1 and rd[0].get("input_run") == "pA" and rd[0].get("step") == 1 and
                  rd[0].get("matched_end") is True, "one redo event: run pA step 1, matched at its end")
            cv = s.of("carve")
            check(len(cv) == 1 and isinstance(cv[0].get("passes"), bool) and cv[0].get("passes") == rd[0].get("passes"),
                  "the carve event carries passes (%s)" % (cv[0].get("passes") if cv else None))
            rec = record(w, ra)
            check(rec is not None and rec.get("mode") == "carve_redo" and rec.get("preview_run") == "pA" and
                  rec.get("input") == {"run": "pA", "start": 0, "step": 1, "round": "end"} and
                  rec.get("role") == "final" and rec.get("step_end") == "settled10" and
                  rec.get("setup_hash") == setup_a and isinstance(rec.get("passes"), bool),
                  "the redo's record names its preview and input, the same setup: %s" % json.dumps(rec)[:300])
            st, cj = w.get("/jobs/%s/files/start0/carve.json" % ra)
            why = (json.loads(cj).get("redo") or {}).get("reason") if st == 200 else None
            check(isinstance(why, str) and plain_reason(why) and (why == "") == bool(rd and rd[0].get("passes")),
                  "the redo's reason is his words only (\"%s\")" % why)

            print("B. Whole path alongside, the memory gate green")
            t = time.time()
            final = {}
            got = threading.Event()

            def on_preview(ev):
                if ev.get("type") == "alongside":
                    final.update(ev)
                    got.set()

            st, r = w.post_job(sample_job("pB", exact="alongside"))
            pb = r.get("job_id")
            sp = Stream(w, pb, on_preview)
            sp.start()
            got.wait(120)
            check(final.get("started") is True and final.get("job_id") and final.get("run") == "pB_final",
                  "an alongside event: the final started as its own job (%s)" % json.dumps(final)[:200])
            sf = Stream(w, final["job_id"]) if final.get("job_id") else None
            if sf:
                sf.start()
                sf.join(3600)
            sp.join(3600)
            print("    preview and final: %.0f s" % (time.time() - t))
            check((sp.end() or {}).get("type") == "done", "the preview ran")
            check_path_frames(sp, "pB", "preview", "preview (alongside)")
            if sf:
                check((sf.end() or {}).get("type") == "done", "the final ran (%s)" % ((sf.end() or {}).get("message") or "done")[:300])
                check_path_frames(sf, "pB_final", "final", "final")
                # Both at once: the final's first frame came while the preview was still running.
                p_done = sp.t0 + (sp.first_time("done") or 0)
                f_first = sf.t0 + (sf.first_time("frame") or 1e18)
                check(f_first < p_done, "the final's frames came while the preview ran (%.1f s before its end)"
                      % (p_done - f_first))
                rp, rf = record(w, pb), record(w, final["job_id"])
                check(rf is not None and rf.get("role") == "final" and rf.get("preview_run") == "pB" and
                      rf.get("step_end") == "settled10" and rf.get("exact") == "alongside" and
                      rp is not None and rf.get("setup_hash") == rp.get("setup_hash") == setup_a,
                      "the final's record names its preview, the careful rule, the same setup: %s" % json.dumps(rf)[:300])
                row = json.loads(w.get("/jobs/" + pb)[1])
                check(row.get("alongside") == final["job_id"] and
                      json.loads(w.get("/jobs/" + final["job_id"])[1]).get("alongside_of") == pb,
                      "GET /jobs links the preview and its final")
        finally:
            w.stop()

        # ── C on a worker whose memory gate is red ──
        print("C. Whole path alongside, the memory gate red")
        wd = os.path.join(root, "red")
        os.makedirs(wd)
        w = Worker(args.cli, wd, {"TOPOPT_WORKER_FREE_BYTES": str(1 << 30), "TOPOPT_WORKER_TOTAL_BYTES": str(16 << 30)})
        try:
            cut = {}

            def on_c(ev):
                if ev.get("type") == "frame" and not cut:
                    cut["at"] = time.time()
                    w.delete(pc)

            st, r = w.post_job(sample_job("pC", exact="alongside"))
            pc = r.get("job_id")
            s = Stream(w, pc, on_c)
            s.run()
            al = s.of("alongside")
            check(len(al) == 1 and al[0].get("started") is False and al[0].get("exact") == "pick" and
                  "Picked step only" in (al[0].get("message") or ""),
                  "one alongside event: not started, Picked step only (%s)" % (al[0].get("message") if al else None))
            rows = json.loads(w.get("/jobs")[1]).get("jobs") or []
            check(len(rows) == 1, "no final was started (%d job(s))" % len(rows))
            st, body = w.get("/jobs/%s/files/run.json" % pc)
            rec = json.loads(body) if st == 200 else {}
            check(rec.get("exact") == "pick", "the preview's record says exact pick")
            check((s.end() or {}).get("type") == "cancelled", "cancelled after its first frame")
        finally:
            w.stop()
    finally:
        if args.keep:
            print("kept: %s" % root)
        else:
            shutil.rmtree(root, ignore_errors=True)
    print("carve_route_e2e: %d of %d checks passed in %.0f s" % (checks - failures, checks, time.time() - t_all))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
