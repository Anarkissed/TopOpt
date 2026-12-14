#!/usr/bin/env python3
"""topopt-worker — a small, dependency-light LAN compute server that wraps the
EXISTING `topopt-cli` so a desktop (e.g. the maintainer's Mac Mini) runs the
optimizer while the iPad drives it (handoff 093, LAN compute offload).

Why this exists: Fine + design box (~5.4M voxels) is set by the iteration-0 build
peak, which recurs every rung and does not fit in the iPad's memory budget. On a
desktop that cap simply does not exist. STEP 0 already made `topopt-cli` produce
the SAME PART the app produces (configure_production_options + build_production_
loadcase), so a worker that shells out to `topopt-cli` returns exactly what the
app would have computed locally.

Design choices (deliberately minimal — single user, LAN only):
  * STDLIB ONLY (http.server + subprocess + threading + urllib). No pip install,
    runs on Linux/macOS/Windows with just python3. The core is platform-agnostic
    C++17; nothing here adds an OS dependency.
  * NO AUTH beyond binding to the LAN. This is a single-user tool on a trusted
    home/office network; bind to a specific interface (see --host) and do not
    expose it to the internet. Documented in README.md.
  * The CLI streams PROGRESS/VARIANT checkpoint lines to stdout and writes each
    accepted variant's mesh as it completes (run_job emit_progress), so this
    server forwards LIVE progress + PROGRESSIVE artifacts over SSE rather than
    blocking until the whole ladder finishes.

── JOB QUEUE (handoff 121) ─────────────────────────────────────────────────
The worker became HUMAN-FACING: multiple jobs can be submitted (from the iPad, or
several projects). Solves on this hardware are MEMORY-BANDWIDTH-BOUND — handoff
113 measured 127 GB/s of shared bandwidth, and the matvec is gather-bound at ~35%
of STREAM. Two solves running at once do NOT finish in half the time each; they
contend for the same bus and BOTH run slower, so N parallel jobs are slower than N
sequential ones. Therefore the default `max_concurrency` is 1: a second submitted
job QUEUES behind the running one instead of spawning a competing solver. This is
faster, not merely tidier. `--max-concurrency` raises it for future bigger
hardware (more memory channels), where the trade-off may flip.

The single-job protocol is UNCHANGED for a client that never queues: a lone job
starts immediately and streams exactly as before (no `queued` event). Only a job
that actually has to wait emits a `queued` event (with its position) and then
streams normally once it is promoted to running.

Endpoints:
  POST   /jobs                 multipart: `step` (the STEP/STL file) + `job`
                               (job.json). Enqueues a topopt-cli run in a per-job
                               temp dir. -> {"job_id": "..."}
  GET    /jobs                 list EVERY known job (id, project, state, progress,
                               timestamps, queue position) — the menu app + iPad
                               read this instead of inferring from one stream.
  GET    /jobs/{id}/events     Server-Sent Events: queued/progress/variant/log/
                               done/error/cancelled. Replays from the start on
                               (re)connect, so a dropped connection never loses a
                               finished run.
  GET    /jobs/{id}/result     application/zip of the job's output directory (its round
                               folders too, at their own paths).
  GET    /jobs/{id}/files/{n}  a single output artifact (progressive mesh fetch).
  GET    /jobs/{id}/files/rN/{n}  a file of the strengthening's round N (Organic cut 2).
  POST multipart extras (Organic cut 2): `tensor` (tensor.bin, the job's `tensor`), `strengthened` +
                               `strengthened_additions` (the job's `strengthened`), `run` = organic-strengthen
                               (the same lattice_file job through `topopt-cli organic-strengthen`).
  POST   /jobs/{id}/front      move a QUEUED job to the front of the queue.
  POST   /jobs/{id}/pause      pause a RUNNING solve (SIGSTOP the child).
  POST   /jobs/{id}/resume     resume a paused solve (SIGCONT the child).
  DELETE /jobs/{id}            cancel: kill the subprocess.
  GET    /health               {ok, cli_version, fingerprint, worker_version, ...}
                               fingerprint = the core build id, so the app can
                               REFUSE a worker whose core differs from its own.
"""

import argparse
import datetime
import errno
import io
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import threading
import time
import urllib.request
import uuid
import zipfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

WORKER_VERSION = "1.1.0"

# Handoff 114 — worker.log rotation/retention. The child's stdout + stderr are
# tee'd, timestamped, to <workdir>/<job-id>/worker.log so a run's per-iteration
# history is durable on the desktop even if the iPad client dropped (handoff 106
# had to reconstruct a 10-hour run from three STL mtimes for lack of exactly this
# file). A size cap with a single rotation (worker.log -> worker.log.1) bounds the
# log to ~(1 + backups) * MAX bytes so a long run can't fill the disk. Both are
# env-overridable. The CLI stdout is ~1 short line/iteration (~60 B), so a full
# 4-rung production run is well under the default cap; the cap is the backstop.
WORKER_LOG_MAX_BYTES = int(
    os.environ.get("TOPOPT_WORKER_LOG_MAX_BYTES", str(8 * 1024 * 1024)))
WORKER_LOG_BACKUPS = int(os.environ.get("TOPOPT_WORKER_LOG_BACKUPS", "1"))

# SSE keepalive cadence (handoff 101). While a job runs, the events loop emits a
# ": ping" comment every this-many seconds if no real event was ready, so the
# client's inactivity watchdog stays fed through minutes-long optimizer iterations.
# Overridable via env for the E2E harness (which drives a fast heartbeat so the
# slow-sparse liveness path is provable in seconds, not minutes).
HEARTBEAT_SECONDS = float(os.environ.get("TOPOPT_HEARTBEAT_SECONDS", "20"))
# ★ Organic cut 2: the strengthening's round folders (r1, r2, ...), the only sub-folders a file may be fetched from.
# ★ Stage 7 step 9: a carve run's start folders (start0, start1, ...: its frames.bin, carve.json, step files) too.
_ROUND_DIR = re.compile(r"^(r[0-9]{1,3}|start[0-9]{1,7})$")

# ---------------------------------------------------------------------------
# Configuration, resolved once at startup.


class Config:
    def __init__(self, cli, workdir, materials, rules, host, port,
                 max_concurrency=1, webhook_url=None):
        self.cli = cli
        self.workdir = workdir
        self.materials = materials  # optional; None => the CLI's build-time default
        self.rules = rules          # optional; None => the CLI's build-time default
        self.host = host
        self.port = port
        # Default 1: solves are memory-bandwidth-bound (see the module header), so
        # queueing a second job is FASTER than running it in parallel. Raise only on
        # hardware with more memory channels.
        self.max_concurrency = max_concurrency
        # Optional completion webhook (handoff 121, requirement 4): a small JSON is
        # POSTed here when any job reaches a terminal state. `ntfy.sh` is the
        # documented zero-infrastructure phone-notification recipe (README).
        self.webhook_url = webhook_url


CFG = None   # set in main()
SCHED = None  # the Scheduler, set in main() (or by a test)


# ---------------------------------------------------------------------------
# Job model. Events are append-only and guarded by a Condition so any number of
# SSE subscribers (usually one) can replay from the start and then block for more.


class Job:
    def __init__(self, job_id, tmpdir, out_dir, cmd, project_name=None):
        self.id = job_id
        self.tmpdir = tmpdir
        self.out_dir = out_dir
        self.cmd = cmd                    # argv the launcher runs when promoted
        self.project_name = project_name  # from job.json (handoff 121), may be None
        self.proc = None
        self.events = []             # list[dict]
        self.done = False            # terminal event appended
        # queued | running | done | error | cancelled  (handoff 121). Replaces the
        # old two-state `status`; the wire still exposes `status` as an alias.
        self.state = "queued"
        # True while a RUNNING solve is SIGSTOPped (handoff 121, requirement 7).
        # The state stays "running" (the job is not finished, not failed); `paused`
        # is a separate axis the UI renders and the iPad's freshness dimming reads.
        self.paused = False
        # Latest progress, tracked so GET /jobs answers rung/iter without replaying
        # the whole event log.
        self.rung = None
        self.rungs = None
        self.iter = None
        # Count of ACCEPTED variant meshes so far (handoff 124): the History pane on the
        # Mac shows a real outcome summary ("3 variants · 12m") rather than a placeholder.
        self.variants = 0
        # ★ 362 11-23 (his notes: the window sat on "starting..." for a whole lattice-file job): the job's
        # command (`mode`: run / lattice-file / organic-strengthen / ...) and its latest stage line from the
        # CLI ("lattice-file: making the file" -> stage "making the file") with its time, so GET /jobs can
        # say what a non-optimizer job is doing. And on a failure the engine's plain reason (`message`) and
        # its `code` from the job's own report, so the iPad can show WHY in a pop-up.
        self.mode = cmd[1] if isinstance(cmd, (list, tuple)) and len(cmd) > 1 else None
        self.stage = None
        self.stage_at = None
        self.message = None
        self.code = None
        # ★ 362 11-23 (his Organic run: the iPad switched apps between the strengthening and the file, so the Mac sat idle
        # for 10 minutes): a strengthening asked with `then` = file makes its print file ITSELF, on the Mac, from its last
        # round, as its own job; `next` is that job's id (on this job's record before its `done`), so the iPad follows it.
        self.then_file = False
        self.next = None
        # ★ TO stage 5, section 7: set by a cancel BEFORE it kills the child, so the run thread never reads the kill as a
        # failure (a run the user cancelled carries no failure block), whichever thread gets there first.
        self.cancelling = False
        # ★ STAGE 7 STEP 9 (the carve's job modes, B2): for a carve_path / carve_redo / carve_finish job, what the
        # stream needs to tag its `frame` events ({"run", "mode", "role", "process"}); None for every other job, whose
        # stream and GET /jobs row stay as they were. `alongside`: the final this preview launched beside it ("Exact
        # shape: Whole path alongside"); `alongside_of`: the preview a final runs beside. `alongside_plan`: set at
        # submit for a Topology Optimization preview with exact "alongside" (the gate is checked at launch).
        self.carve = None
        self.alongside = None
        self.alongside_of = None
        self.alongside_plan = None
        # ★ RELEASE 30 (the live TO Setup sample): for a job sent with the multipart field `sample` = "1", the sample's
        # runs folder (<workdir>/sample-runs/<runs id>); None for every other job. A sample job posts no webhook notice,
        # and a sample carve_path that ends done leaves only its own run there (_prune_sample_runs).
        self.sample = None
        # Timestamps (epoch seconds). created = submit; started = promoted to
        # running; finished = terminal.
        self.created_at = time.time()
        self.started_at = None
        self.finished_at = None
        self.cond = threading.Condition()

    def emit(self, event):
        with self.cond:
            self.events.append(event)
            t = event.get("type")
            if t == "progress":
                self.rung = event.get("rung")
                self.rungs = event.get("rungs")
                self.iter = event.get("iter")
            elif t == "frame":
                # A carve's progress is its frames: the step and the round of the latest one.
                self.rung = event.get("step")
                self.iter = event.get("round")
            elif t == "variant" and event.get("accepted"):
                self.variants += 1
            elif t == "log" and self.mode and (event.get("line") or "").startswith(self.mode + ": "):
                self.stage = event["line"][len(self.mode) + 2:].strip()
                self.stage_at = time.time()
            elif t in ("done", "error", "cancelled"):
                if t == "error":
                    self.message = event.get("message")
                    self.code = event.get("code")
                self.done = True
                self.state = t
                if self.finished_at is None:
                    self.finished_at = time.time()
            self.cond.notify_all()
        # Echo a compact, line-oriented status to the server's OWN stdout so a log
        # reader (or a supervisor) can follow the active job — WITHOUT a second HTTP
        # client. This does not touch the SSE/HTTP protocol; it is additive logging.
        t = event.get("type")
        if t == "queued":
            print("STATUS job=%s state=queued position=%s"
                  % (self.id, event.get("position")), flush=True)
        elif t == "progress":
            print("STATUS job=%s state=running rung=%s rungs=%s iter=%s"
                  % (self.id, event.get("rung"), event.get("rungs"), event.get("iter")),
                  flush=True)
        elif t == "variant":
            print("STATUS job=%s state=running variant=%s"
                  % (self.id, event.get("mesh")), flush=True)
        elif t == "frame":
            print("STATUS job=%s state=running run=%s start=%s step=%s round=%s"
                  % (self.id, event.get("run"), event.get("start"), event.get("step"), event.get("round")),
                  flush=True)
        elif t in ("done", "error", "cancelled"):
            print("STATUS job=%s state=%s" % (self.id, t), flush=True)
        # A completion webhook fires on ANY terminal state (handoff 121). Best-effort
        # and off the run thread — see post_webhook.
        if t in ("done", "error", "cancelled"):
            post_webhook(self, t, event)

    # -- lifecycle transitions (called by the Scheduler) --------------------

    def mark_started(self):
        """queued -> running (promoted). Records the start time; the `queued` event,
        if any, has already been emitted."""
        with self.cond:
            self.state = "running"
            if self.started_at is None:
                self.started_at = time.time()

    def snapshot(self, position=None):
        """The GET /jobs row for this job (handoff 121). Timestamps are epoch
        seconds; `position` is 1-based within the queue (only for a queued job)."""
        row = self._row(position)
        if self.carve is not None:  # ★ stage 7 step 9: only a carve job's row carries these
            row["carve"] = dict(self.carve)
            row["alongside"] = self.alongside
            row["alongside_of"] = self.alongside_of
        return row

    def _row(self, position):
        return {
            "id": self.id,
            "project": self.project_name,
            "state": self.state,
            "paused": self.paused,
            "rung": self.rung,
            "rungs": self.rungs,
            "iter": self.iter,
            "variants": self.variants,
            "mode": self.mode,
            "stage": self.stage,
            "stage_at": self.stage_at,
            "message": self.message,
            "code": self.code,
            "next": self.next,
            "position": position,
            "created_at": self.created_at,
            "started_at": self.started_at,
            "finished_at": self.finished_at,
        }


def parse_cli_line(line, carve=None):
    """Map one topopt-cli stdout line to an SSE event dict, or None to skip.

    The CLI emits (run_job emit_progress, job.hpp):
      PROGRESS rung=<i> rungs=<n> iter=<k>
      VARIANT vf=<req> achieved=<vf> printed=<pf> margin=<m> accepted=<0|1> mesh=<path>
    plus a human summary at the end (model:/variants:/report:/mesh:). We forward
    the structured lines as typed events and everything else as a log line. We do
    NOT fabricate progress the CLI did not emit.

    ★ Stage 7 step 9: a CARVE job (`carve` = Job.carve, its run / mode / role / process) also gets, one per line
    as the CLI writes them (carve.hpp, to_carve.inc / to_carve_finish.inc / to_carve_job.inc):
      FRAME start=<seed> step= round= end= share= grams= grams_is= margin= margin_is= pieces= split= fails= breaks=
            path_end= t= offset= bytes=                      -> {"type": "frame", "run", "role", ...}
      REDO run= start= step= round= matched_round= matched_end= grams= margin= passes=   -> {"type": "redo", ...}
      FINISH run <id> input <run>/<start>/<step>/<round> passes <bool> margin <m> grams <g> (target <t>) parts <n>
             joined <all|not_all> seconds <s>[ reason <words>]   -> {"type": "finish", ...}
      CARVE run= mode= process= role= state= starts= failed= passes= setup_hash=   -> {"type": "carve", ...}
    Every other job's lines are read exactly as before (a FINISH vf=... line of `run` stays a log line).
    """
    line = line.rstrip("\n")
    if carve is not None:
        ev = _parse_carve_line(line, carve)
        if ev is not None:
            return ev
    if line.startswith("PROGRESS "):
        kv = _kv(line[len("PROGRESS "):])
        return {"type": "progress",
                "rung": _int(kv.get("rung")),
                "rungs": _int(kv.get("rungs")),
                "iter": _int(kv.get("iter"))}
    if line.startswith("VARIANT "):
        kv = _kv(line[len("VARIANT "):])
        mesh = kv.get("mesh")
        # `achieved` = optimizer-achieved (continuous) fraction, the join key;
        # `printed` = printed/count basis the app's savings uses (handoff 104, a new
        # field — falls back to `achieved` for a pre-104 CLI that omits it).
        printed = kv.get("printed")
        return {"type": "variant",
                "vf": _float(kv.get("vf")),
                "achieved": _float(kv.get("achieved")),
                "printed": _float(printed) if printed is not None
                           else _float(kv.get("achieved")),
                "margin": _float(kv.get("margin")),
                "accepted": kv.get("accepted") == "1",
                "mesh": os.path.basename(mesh) if mesh else None}
    if line.strip():
        return {"type": "log", "line": line}
    return None


def _parse_carve_line(line, carve):
    """A carve job's structured lines (see parse_cli_line), or None for any other line."""
    tag = {"run": carve.get("run"), "role": carve.get("role")}
    if line.startswith("FRAME "):
        kv = _kv(line[len("FRAME "):])
        start = kv.get("start")
        ev = {"type": "frame"}
        ev.update(tag)
        ev.update({"start": _int(start) if _int(start) is not None else start,
                   "step": _int(kv.get("step")), "round": _int(kv.get("round")),
                   "end": kv.get("end") == "1", "share": _float(kv.get("share")),
                   "grams": _float(kv.get("grams")), "grams_is": kv.get("grams_is"),
                   "margin": _float(kv.get("margin")), "margin_is": kv.get("margin_is"),
                   "pieces": _int(kv.get("pieces")), "split": kv.get("split") == "1",
                   "fails": kv.get("fails") == "1", "breaks": kv.get("breaks") == "1",
                   "path_end": kv.get("path_end") == "1", "t": _float(kv.get("t")),
                   "offset": _int(kv.get("offset")), "bytes": _int(kv.get("bytes"))})
        return ev
    if line.startswith("REDO "):
        kv = _kv(line[len("REDO "):])
        rnd = kv.get("round")
        ev = {"type": "redo"}
        ev.update(tag)
        ev.update({"input_run": kv.get("run"), "start": _int(kv.get("start")), "step": _int(kv.get("step")),
                   "round": rnd if rnd == "end" else _int(rnd), "matched_round": _int(kv.get("matched_round")),
                   "matched_end": kv.get("matched_end") == "1", "grams": _float(kv.get("grams")),
                   "margin": _float(kv.get("margin")), "passes": kv.get("passes") == "1"})
        return ev
    if line.startswith("FINISH run "):
        toks = line.split()
        words = dict(zip(toks[1::2], toks[2::2]))  # FINISH run X input R/s/k/r passes B margin M grams G ...
        m = re.search(r"\(target ([-0-9.eE+]+)\)", line)
        why = line.split(" reason ", 1)[1].strip() if " reason " in line else ""
        ev = {"type": "finish"}
        ev.update(tag)
        ev.update({"input": words.get("input"), "passes": words.get("passes") == "true",
                   "margin": _float(words.get("margin")), "grams": _float(words.get("grams")),
                   "target": _float(m.group(1)) if m else None,
                   "parts": _int(re.search(r" parts (\d+)", line).group(1)) if re.search(r" parts (\d+)", line) else None,
                   "joined": "joined all" in line, "reason": why})
        return ev
    if line.startswith("CARVE "):
        kv = _kv(line[len("CARVE "):])
        ev = {"type": "carve"}
        ev.update({"run": kv.get("run"), "mode": kv.get("mode"), "process": kv.get("process"),
                   "role": kv.get("role"), "state": kv.get("state"), "starts": _int(kv.get("starts")),
                   "failed": _int(kv.get("failed")),
                   "passes": None if kv.get("passes") in (None, "-") else kv.get("passes") == "1",
                   "setup_hash": kv.get("setup_hash")})
        return ev
    return None


def _kv(s):
    out = {}
    for tok in s.split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            out[k] = v
    return out


def _int(v):
    try:
        return int(v)
    except (TypeError, ValueError):
        return None


def _float(v):
    try:
        return float(v)
    except (TypeError, ValueError):
        return None


# ---------------------------------------------------------------------------
# Completion webhook (handoff 121, requirement 4). Fire-and-forget: a small JSON
# POST to a user-configured URL on any terminal state. Best-effort — a webhook that
# is slow or down NEVER affects the run — so it runs on a daemon thread with a
# short timeout and swallows every error. Documented recipe: point it at an
# ntfy.sh topic for a free, zero-infra phone push (README). We deliberately do NOT
# run our own push/email service: that means credentials + delivery infrastructure
# we don't want to own, and the iPad already gets in-app notice via re-attach.


def _webhook_summary(job, state, event):
    name = job.project_name or "job"
    if state == "done":
        artifacts = event.get("artifacts") or []
        meshes = [a for a in artifacts if a.endswith((".stl", ".3mf", ".obj"))]
        n = len(meshes)
        return "%s: %d variant%s ready" % (name, n, "" if n == 1 else "s")
    if state == "error":
        msg = (event.get("message") or "optimization failed").strip()
        return "%s: %s" % (name, msg.splitlines()[0][:200])
    return "%s: cancelled" % name


def post_webhook(job, state, event):
    url = CFG.webhook_url if CFG else None
    if not url or job.sample:  # ★ release 30: the TO Setup sample's own jobs send no notice
        return
    payload = {
        "job": job.id,
        "project": job.project_name,
        "state": state,
        "summary": _webhook_summary(job, state, event),
        "worker_version": WORKER_VERSION,
    }

    def _send():
        try:
            body = json.dumps(payload).encode("utf-8")
            req = urllib.request.Request(
                url, data=body, method="POST",
                headers={"Content-Type": "application/json",
                         # ntfy.sh reads these to title/prioritise the push; a plain
                         # webhook receiver simply ignores them.
                         "Title": "TopOpt",
                         "X-Title": "TopOpt"})
            urllib.request.urlopen(req, timeout=10).read()
        except Exception:
            pass  # best-effort; a down webhook must never break or log-spam a run

    threading.Thread(target=_send, daemon=True).start()


# ---------------------------------------------------------------------------
# Scheduler (handoff 121). Owns the job table + the FIFO queue and enforces
# `max_concurrency`. A submitted job is enqueued; the scheduler promotes queued
# jobs to running as running slots free up. All queue mutations happen under one
# reentrant lock; the actual process launch (the `launcher`) is non-blocking (it
# spawns a thread), and a running job's completion calls back into `on_finished`,
# which promotes the next queued job.
#
# The launcher is injected so the queue STATE MACHINE is testable headlessly
# without spawning real solves: a test substitutes a launcher it controls and
# drives promotion deterministically (see e2e/queue_state_machine.py).


class Scheduler:
    def __init__(self, max_concurrency=1, launcher=None):
        self.max_concurrency = max(1, int(max_concurrency))
        self.launcher = launcher or default_launch
        self.jobs = {}        # id -> Job, insertion-ordered (submission order)
        self.queue = []       # list[str] of QUEUED job ids; index 0 = next to run
        self.running = set()  # ids currently running
        self.lock = threading.RLock()

    def submit(self, job):
        """Enqueue a job. If a slot is free it starts immediately (and gets NO
        `queued` event — the single-job protocol is byte-identical). Otherwise it
        is marked queued and emits one `queued` event with its position."""
        with self.lock:
            self.jobs[job.id] = job
            self.queue.append(job.id)
            self._pump_locked()
            queued_now = job.state == "queued"
            position = self._position_locked(job.id) if queued_now else None
        if queued_now:
            job.emit({"type": "queued", "position": position})

    def _pump_locked(self):
        """Promote queued jobs to running while slots are free. Caller holds lock."""
        while len(self.running) < self.max_concurrency and self.queue:
            jid = self.queue.pop(0)
            job = self.jobs.get(jid)
            if job is None or job.state != "queued":
                continue  # cancelled while queued — skip
            self.running.add(jid)
            job.mark_started()
            # Non-blocking: the launcher spawns the run thread and returns.
            self.launcher(job)

    def start_alongside(self, job):
        """★ Stage 7 step 9 ("Exact shape: Whole path alongside"): start a preview's final NOW, beside the preview,
        whatever `max_concurrency` says (the two are one ask; the memory gate for both was checked before). It holds
        a running slot until it ends, so nothing queued is promoted past the two."""
        with self.lock:
            self.jobs[job.id] = job
            self.running.add(job.id)
            job.mark_started()
            self.launcher(job)

    def on_finished(self, job):
        """A running job reached a terminal state — free its slot and promote the
        next queued job. Called by the run thread after the terminal event."""
        with self.lock:
            self.running.discard(job.id)
            self._pump_locked()

    def cancel(self, job):
        """Cancel a job. A QUEUED job is dequeued (no process to kill) and marked
        cancelled; a RUNNING job's child is killed (its run thread posts the
        terminal event). Returns 'dequeued' | 'killed' | 'noop'.
        ★ Stage 7 step 9: cancelling a preview also cancels the final running alongside it (one ask)."""
        result = self._cancel_one(job)
        companion = self.get(job.alongside) if job.alongside else None
        if companion is not None and not companion.done:
            self._cancel_one(companion)
        return result

    def _cancel_one(self, job):
        with self.lock:
            if job.id in self.queue and job.state == "queued":
                self.queue.remove(job.id)
                job.emit({"type": "cancelled"})
                return "dequeued"
            running = job.id in self.running
        if running:
            # Kill outside the lock (subprocess IO). Emit the `cancelled` terminal
            # event HERE (as the pre-121 _cancel did) so the run thread's exit sees
            # state == "cancelled" and does NOT post a spurious `error` for the
            # killed child; the run thread's on_finished then promotes the next job.
            if job.proc is not None and job.proc.poll() is None:
                # If paused, resume first so the SIGKILL is delivered promptly.
                if job.paused:
                    _signal_child(job, signal.SIGCONT)
                    job.paused = False
                job.cancelling = True
                job.proc.kill()
            job.emit({"type": "cancelled"})
            return "killed"
        return "noop"

    def move_to_front(self, job):
        """Move a QUEUED job to the front so a quick check jumps an 8-hour run
        (handoff 121, requirement 6). Running jobs are never preempted. Returns
        True if the job was queued and moved."""
        with self.lock:
            if job.id in self.queue and job.state == "queued":
                self.queue.remove(job.id)
                self.queue.insert(0, job.id)
                return True
            return False

    def _position_locked(self, job_id):
        try:
            return self.queue.index(job_id) + 1  # 1-based
        except ValueError:
            return None

    def position(self, job_id):
        with self.lock:
            return self._position_locked(job_id)

    def get(self, job_id):
        with self.lock:
            return self.jobs.get(job_id)

    def list_snapshots(self):
        """All jobs as GET /jobs rows, in submission order, with live queue
        positions (handoff 121)."""
        with self.lock:
            rows = [j.snapshot(position=self._position_locked(j.id))
                    for j in self.jobs.values()]
            summary = {
                "max_concurrency": self.max_concurrency,
                "running": len(self.running),
                "queued": len(self.queue),
            }
        return rows, summary


def default_launch(job):
    """Production launcher: spawn the run thread for a promoted job."""
    threading.Thread(target=run_job_thread, args=(job,), daemon=True).start()


class RotatingLog:
    """Timestamped, size-capped tee of the CLI child's stdout/stderr to
    <workdir>/<job-id>/worker.log (handoff 114). Each line is prefixed with an ISO
    wall-clock timestamp and a `stdout`/`stderr`/`meta` stream tag, so a run's
    per-iteration history is durable and directly readable on the desktop even
    after the SSE client drops. When the file reaches `max_bytes` it is rotated to
    `worker.log.1` (older backup dropped) and a fresh file started, bounding disk
    to ~(1 + backups) * max_bytes. Thread-safe: the stdout loop and the stderr
    pump thread both write. A failure to open/write the log NEVER breaks the run —
    the log is best-effort observability, not part of the compute path.
    """

    def __init__(self, path, max_bytes=WORKER_LOG_MAX_BYTES,
                 backups=WORKER_LOG_BACKUPS):
        self.path = path
        self.max_bytes = max_bytes
        self.backups = backups
        self._lock = threading.Lock()
        self._size = 0
        try:
            self._f = open(path, "w", buffering=1)  # line-buffered
        except OSError:
            self._f = None

    def write(self, stream, text):
        if self._f is None:
            return
        ts = datetime.datetime.now().isoformat(timespec="milliseconds")
        line = "%s %-6s %s\n" % (ts, stream, text.rstrip("\n"))
        data = line.encode("utf-8", "replace")
        with self._lock:
            if self._f is None:
                return
            try:
                self._rotate_if_needed(len(data))
                self._f.write(line)
                self._f.flush()
                self._size += len(data)
            except OSError:
                pass

    def _rotate_if_needed(self, incoming):
        # Called under _lock. Rotate BEFORE writing a line that would exceed the cap.
        if self.max_bytes <= 0 or self._size + incoming <= self.max_bytes:
            return
        try:
            self._f.close()
        except OSError:
            pass
        self._f = None
        try:
            if self.backups > 0:
                bak = self.path + ".1"
                if os.path.exists(bak):
                    os.remove(bak)
                os.replace(self.path, bak)
        except OSError:
            pass
        # If reopen fails, self._f stays None and logging quietly stops.
        try:
            self._f = open(self.path, "w", buffering=1)
        except OSError:
            self._f = None
        self._size = 0

    def close(self):
        with self._lock:
            if self._f is not None:
                try:
                    self._f.close()
                except OSError:
                    pass
                self._f = None


def run_job_thread(job):
    """Launch topopt-cli, stream its stdout as events, and post a terminal event.

    stderr is captured separately so a failure (bad job, disk full, solver error)
    surfaces its diagnostic in the `error` event instead of being lost. Both
    stdout and stderr are ALSO tee'd, timestamped, to <workdir>/<job-id>/worker.log
    (handoff 114) with rotation/retention so a long run can't fill the disk.

    Handoff 121: on any exit this calls SCHED.on_finished(job) so the scheduler
    frees the slot and promotes the next queued job.
    """
    cmd = job.cmd
    log = RotatingLog(os.path.join(job.tmpdir, "worker.log"))
    # ★ Stage 7 step 9: a Topology Optimization preview with "Whole path alongside" checks the memory gate for both
    # runs here, at launch; when they do not both fit it runs as "Picked step only" and says so.
    plan = _alongside_gate(job, log) if job.alongside_plan is not None else None
    # A Cancel while the memory check ran found no process to kill (job.proc was None) and only posted `cancelled`:
    # stop here, before the launch (the review of 2eff3d8f, B1).
    if job.state == "cancelled" or job.cancelling:
        log.write("meta", "cancelled before launch")
        log.close()
        if SCHED is not None:
            SCHED.on_finished(job)
        return
    log.write("meta", "launch " + " ".join(cmd))
    try:
        job.proc = subprocess.Popen(
            cmd, cwd=job.tmpdir,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True, bufsize=1)
        # A Cancel between that check and Popen: the child is up now, so stop it (its exit reads as cancelled).
        if job.state == "cancelled" and job.proc.poll() is None:
            job.cancelling = True
            job.proc.kill()
    except OSError as e:
        log.write("meta", f"failed to launch topopt-cli: {e}")
        log.close()
        if job.carve is not None:  # ★ release 30: a carve job's screen gets its one plain sentence; the log keeps why
            job.emit({"type": "error", "message": CARVE_STOPPED_EARLY, "code": CARVE_FAILURE_CODE,
                      "failure": carve_failure_block(CARVE_STOPPED_EARLY)})
        else:
            job.emit({"type": "error", "message": f"failed to launch topopt-cli: {e}"})
        if SCHED is not None:
            SCHED.on_finished(job)
        return
    if plan is not None:
        threading.Thread(target=_launch_alongside, args=(job, plan, log), daemon=True).start()

    stderr_buf = []

    def _pump_stderr():
        for line in job.proc.stderr:
            stderr_buf.append(line)
            log.write("stderr", line)

    stderr_t = threading.Thread(target=_pump_stderr, daemon=True)
    stderr_t.start()

    for line in job.proc.stdout:
        log.write("stdout", line)
        ev = parse_cli_line(line, job.carve)
        if ev is not None:
            job.emit(ev)

    rc = job.proc.wait()
    stderr_t.join(timeout=5)
    log.write("meta", f"exit rc={rc}")
    log.close()

    try:
        if job.state == "cancelled" or job.cancelling:
            return  # a DELETE already posted (or is posting) the terminal event
        if rc == 0:
            nxt = None
            if job.then_file:
                try:
                    nxt = _chained_file_job(job)
                except (OSError, ValueError) as e:
                    print("CHAIN job=%s could not make its file job: %s" % (job.id, e), flush=True)
                if nxt is not None:
                    with job.cond:
                        job.next = nxt.id
                    SCHED.submit(nxt)
                    print("CHAIN job=%s next=%s" % (job.id, nxt.id), flush=True)
            if job.sample and job.carve is not None and job.carve.get("mode") == "carve_path":
                _prune_sample_runs(job)
            meshes = sorted(os.listdir(job.out_dir)) if os.path.isdir(job.out_dir) else []
            done = {"type": "done", "returncode": 0, "artifacts": meshes}
            if job.next:
                done["next"] = job.next
            job.emit(done)
        else:
            stderr_text = "".join(stderr_buf)
            msg = stderr_text.strip() or f"topopt-cli exited with code {rc}"
            ev = {"type": "error", "returncode": rc, "message": msg}
            # ★ TO stage 5, section 7 (the failure notice; his yes 2026-11-29 "Yes, opens by itself"): a run or analyze
            # that ends on an error writes ONE reason in its report (`failure`: code, title, cause, fix, show_me, place,
            # detail). That block goes on the error event, and its code with it, instead of the whole stderr; the message
            # becomes its plain sentence. stderr stays the log (worker.log, above).
            failure = _report_failure(job)
            if failure is not None:
                ev["failure"] = failure
                if failure.get("code"):
                    ev["code"] = failure["code"]
                plain = failure.get("cause") or failure.get("title")
                if plain:
                    ev["message"] = plain
            else:
                # ★ 362 11-23: a refused lattice file says WHY in its own report (ok:false, code, why); carry that
                # plain reason on the error (and so on the job record) instead of the raw stderr tail.
                why, code = _report_reason(job.out_dir)
                if why:
                    ev["message"] = why
                if code:
                    ev["code"] = code
                if why is None and code is None:
                    # No report at all: the CLI died before it could write one. The worker names it from the exit
                    # status (stage 5's layer 3); the message stays as it was.
                    failure = worker_failure(rc, stderr_text)
                    ev["failure"] = failure
                    ev["code"] = failure["code"]
            if job.carve is not None:
                # ★ RELEASE 30 (his words 12-12): a failed carve run (it writes no report.json) sends ONE plain
                # sentence, the CLI's last "MESSAGE: " line, never the raw log; none (a crash): "The carve stopped
                # early". It goes where the app reads a failed job's reason: the failure block's `title` (the centred
                # pop-up, FailureNotice), its `code`, and the `message`. The whole stderr stays the log (worker.log).
                said = carve_message_line(stderr_text)
                if said is None and rc == -signal.SIGKILL:
                    # Killed by macOS for memory, with no sentence: release 29's out_of_memory block exactly as before
                    # (his approved pop-up: "Lower the detail level", its fix, "Run it again"); the message is its plain
                    # cause, never the raw log.
                    failure = worker_failure(rc, stderr_text)
                    ev["failure"] = failure
                    ev["code"] = failure["code"]
                    ev["message"] = failure["cause"]
                else:
                    sentence = said or CARVE_STOPPED_EARLY
                    ev["failure"] = carve_failure_block(sentence)
                    ev["code"] = ev["failure"]["code"]
                    ev["message"] = sentence
            job.emit(ev)
    finally:
        if SCHED is not None:
            SCHED.on_finished(job)


# ---------------------------------------------------------------------------
# ★ STAGE 7 STEP 9: THE CARVE'S JOB MODES (docs/design/to-rebuild/stages/stage-7-app-plan.md, B2 and step 9).
# A carve_path / carve_redo / carve_finish job runs `topopt-cli run <job.json> --runs <dir>`: <dir> is the
# PROJECT's runs folder, <workdir>/runs/<runs id> (the multipart field `runs`, else "default"), kept between jobs,
# because a redo or a finish names its input by run, start, step and round in that folder, never by a file path.
# The job's `out` is a link to its own run's folder (<runs>/<carve.run>/), so its files are fetched as any job's:
# /files/run.json, /files/start0/frames.bin, the result zip. Every FRAME line becomes one `frame` event, live.

CARVE_MODES = ("carve_path", "carve_redo", "carve_finish")

# ★ RELEASE 30 (his words 12-12): a failed carve job's message on screen. The CLI prints its one plain sentence last on
# stderr as "MESSAGE: <sentence>" (core/include/topopt/carve_words.hpp, kCarveMessagePrefix; change the words there
# first); with no such line (a crash) the worker sends CARVE_STOPPED_EARLY, core's kCarveStoppedEarly word for word.
CARVE_MESSAGE_PREFIX = "MESSAGE: "
CARVE_STOPPED_EARLY = "The carve stopped early"
# The failure block's code for a failed carve (the app's CarveRunCenter.plainCarveStop names it the same).
CARVE_FAILURE_CODE = "carve_stopped"


def carve_message_line(stderr_text):
    """The sentence on the CLI's LAST "MESSAGE: <sentence>" line on stderr; None when no such line came."""
    for line in reversed((stderr_text or "").splitlines()):
        if line.startswith(CARVE_MESSAGE_PREFIX):
            sentence = line[len(CARVE_MESSAGE_PREFIX):].strip()
            if sentence:
                return sentence
    return None


def carve_failure_message(stderr_text):
    """A failed carve job's one plain sentence for the screen: the CLI's last MESSAGE line, or "The carve stopped early"
    when none came (the CLI crashed or was killed; a kill by macOS for memory keeps release 29's out_of_memory block)."""
    return carve_message_line(stderr_text) or CARVE_STOPPED_EARLY


def carve_failure_block(sentence):
    """A failed carve job's `failure` block, the field the app reads for a failed job (FailureNotice.parse; release 29's
    centred pop-up): the sentence is its `title`; no cause, no fix, no place, and no `detail` (his 12-12 yes: the sentence
    as it is, with no raw log and no details; the log keeps everything)."""
    return {"code": CARVE_FAILURE_CODE, "title": sentence, "cause": "", "fix": "", "show_me": False, "detail": ""}


_RUN_ID = re.compile(r"^[A-Za-z0-9_-]{1,64}$")
GB = 1024 ** 3


def carve_run_memory_bytes(job_path, resolution):
    """How much memory one carve run of this job takes at grid `resolution`, in bytes: `topopt-cli carve-memory`
    (carve.hpp carve_memory_estimate_gb; the measured rule on the job's own grid, padded to its design box, 12-12).
    The rule lives in the CLI only. Returns (bytes, None), or (None, why) when the CLI does not say."""
    try:
        p = subprocess.run([CFG.cli, "carve-memory", job_path, "--resolution", str(int(resolution))],
                           capture_output=True, text=True, timeout=120)
    except (OSError, ValueError, subprocess.SubprocessError) as e:
        return None, "topopt-cli carve-memory: %s" % e
    m = re.search(r"^MEMORY gb=([0-9.]+) ", p.stdout, re.M)
    if p.returncode != 0 or not m:
        lines = p.stderr.strip().splitlines()
        return None, lines[-1] if lines else "topopt-cli carve-memory exited with code %s" % p.returncode
    return int(float(m.group(1)) * GB), None


def available_memory():
    """(free bytes, total bytes, how it was read), or (None, None, why) when it cannot be read. macOS: free = the
    system-wide free percentage `memory_pressure` reports (the agents' own memory gate reads the same) times hw.memsize;
    Linux: MemAvailable. TOPOPT_WORKER_FREE_BYTES + TOPOPT_WORKER_TOTAL_BYTES override both (tests)."""
    fe, te = os.environ.get("TOPOPT_WORKER_FREE_BYTES"), os.environ.get("TOPOPT_WORKER_TOTAL_BYTES")
    if fe and te:
        return int(fe), int(te), "environment"
    try:
        if sys.platform == "darwin":
            total = int(subprocess.run(["sysctl", "-n", "hw.memsize"], capture_output=True, text=True,
                                       timeout=10).stdout.strip())
            out = subprocess.run(["memory_pressure"], capture_output=True, text=True, timeout=60).stdout
            m = re.search(r"free percentage:\s*(\d+)%", out)
            if m:
                return total * int(m.group(1)) // 100, total, "memory_pressure"
        else:
            info = {}
            with open("/proc/meminfo") as f:
                for row in f:
                    k, _, v = row.partition(":")
                    info[k.strip()] = int(v.split()[0]) * 1024
            if "MemAvailable" in info and "MemTotal" in info:
                return info["MemAvailable"], info["MemTotal"], "/proc/meminfo"
    except (OSError, ValueError, subprocess.SubprocessError):
        pass
    return None, None, "free memory could not be read"


# The share of the machine's memory that must stay free with both runs going (the agents' memory gate stops a run
# under 20 %); TOPOPT_WORKER_MEM_FLOOR overrides it.
MEM_FLOOR = float(os.environ.get("TOPOPT_WORKER_MEM_FLOOR", "0.20"))


def _alongside_gate(job, log):
    """"Whole path alongside": the preview and the final run together only when both fit (each run's memory by its
    own grid at its resolution, as `topopt-cli carve-memory` says, and MEM_FLOOR of the machine still free). Returns the plan with its numbers, or None after turning
    this preview into "Picked step only": its job.json says exact "pick" (so its record is true) and an
    `alongside` event says why, for the app to show."""
    plan = dict(job.alongside_plan)
    # Both grids: the preview's and the final's, each the job's own at its resolution (the CLI's rule).
    need, why = 0, None
    for key in ("preview_resolution", "final_resolution"):
        b, why = carve_run_memory_bytes(os.path.join(job.tmpdir, "job.json"), plan[key])
        if b is None:
            need = None
            break
        need += b
    free, total, how = available_memory()
    if why is not None:  # the need is not known: not started, as when free memory cannot be read
        free, how = None, why
    plan.update({"need_bytes": need, "free_bytes": free, "total_bytes": total})
    if need is not None and free is not None and total and free - need >= MEM_FLOOR * total:
        log.write("meta", "alongside: both runs fit (%.1f GB of %.1f GB free, %s; need %.1f GB)"
                  % (free / GB, total / GB, how, need / GB))
        return plan
    if free is None:
        message = ("Whole path alongside: %s, so the final is not started beside the preview; running Picked step "
                   "only." % how)
    else:
        message = ("Whole path alongside needs about %.1f GB for the preview and the final together and %.1f GB is "
                   "free; running Picked step only." % (need / GB, free / GB))
    try:
        path = os.path.join(job.tmpdir, "job.json")
        with open(path) as f:
            doc = json.load(f)
        doc["carve"]["exact"] = "pick"
        with open(path, "w") as f:
            json.dump(doc, f)
        job.carve["exact"] = "pick"
    except (OSError, ValueError, KeyError, TypeError) as e:
        log.write("meta", "alongside: could not mark the job Picked step only: %s" % e)
    log.write("meta", "alongside: " + message)
    job.emit({"type": "alongside", "started": False, "exact": "pick", "need_bytes": need, "free_bytes": free,
              "total_bytes": total, "message": message})
    return None


# ★ RELEASE 30 (the live TO Setup sample): the sample's jobs (multipart `sample` = "1") run in their own folder,
# <workdir>/sample-runs/<runs id>, apart from every project's runs folder, so the clean-up below can never reach a
# project's runs.
SAMPLE_RUNS_DIR = "sample-runs"


def _prune_sample_runs(job):
    """A sample carve_path that ended done keeps only its own run in the sample's runs folder: every other run folder
    there (older carves, their redos and finishes) is deleted. Skipped while another job of the same sample is queued
    or running (it may need one of them); the next done carve cleans up then. Best effort, never fails the job.
    The check, the listing and every delete happen under SCHED.lock, the lock submit takes: a sample job sent meanwhile
    waits until the clean-up is over, so it can never lose the run folder it makes or the older run it reads (the
    sample's folders are grid 32 and small, so the wait is short)."""
    if SCHED is None:
        _prune_sample_runs_locked(job)
        return
    with SCHED.lock:
        _prune_sample_runs_locked(job)


def _prune_sample_runs_locked(job):
    """_prune_sample_runs' work; the caller holds SCHED.lock (when there is a scheduler)."""
    keep = job.carve["run"]
    if SCHED is not None and any(o is not job and o.sample == job.sample and not o.done for o in SCHED.jobs.values()):
        print("SAMPLE job=%s kept the older runs: another sample job is not done" % job.id, flush=True)
        return
    removed = 0
    try:
        names = os.listdir(job.sample)
    except OSError:
        return
    for name in names:
        path = os.path.join(job.sample, name)
        if name != keep and os.path.isdir(path) and not os.path.islink(path):
            shutil.rmtree(path, ignore_errors=True)
            removed += 1
    print("SAMPLE job=%s kept run %s, removed %d older" % (job.id, keep, removed), flush=True)


def _final_run_id(runs_dir, preview_run):
    """The final's own carve.run: <preview>_final (then _final2, ...), new in the runs folder, 64 characters at most."""
    for n in range(1, 100):
        tail = "_final" + ("" if n == 1 else str(n))
        rid = preview_run[:64 - len(tail)] + tail
        if not os.path.exists(os.path.join(runs_dir, rid, "run.json")):
            return rid
    raise ValueError("no free run id for the final of " + preview_run)


def _launch_alongside(job, plan, log):
    """Start the final beside its preview, once the preview's record (run.json) is written (the final checks it: the
    same process, seeds, steps and setup). The final is "the same job with role final, its own carve.run, preview_run =
    the preview's run and the chosen Quality's resolution" (B2, carve.exact), its step rule the careful one."""
    record = os.path.join(plan["runs_dir"], plan["run"], "run.json")
    deadline = time.time() + 300
    while not os.path.isfile(record):
        if job.proc.poll() is not None or job.state == "cancelled" or time.time() > deadline:
            message = "The preview stopped before it began, so its final was not started."
            log.write("meta", "alongside: " + message)
            job.emit({"type": "alongside", "started": False, "message": message})
            return
        time.sleep(0.2)
    try:
        with open(os.path.join(job.tmpdir, "job.json")) as f:
            doc = json.load(f)
        final_run = _final_run_id(plan["runs_dir"], plan["run"])
        c = doc["carve"]
        c["role"] = "final"
        c["run"] = final_run
        c["preview_run"] = plan["run"]
        c.pop("step_end", None)             # a final's own default: settled10, the careful rule
        c.pop("resolution_fallback", None)  # a preview's key
        doc["resolution"] = plan["final_resolution"]
        new_id = uuid.uuid4().hex[:16]
        tmp2 = os.path.join(CFG.workdir, new_id)
        os.makedirs(tmp2)
        for name in os.listdir(job.tmpdir):
            src = os.path.join(job.tmpdir, name)
            if os.path.isfile(src) and name not in ("job.json", "worker.log"):
                shutil.copy2(src, os.path.join(tmp2, name))
        job_path = os.path.join(tmp2, "job.json")
        with open(job_path, "w") as f:
            json.dump(doc, f)
        out2 = os.path.join(tmp2, "out")
        os.symlink(os.path.join(plan["runs_dir"], final_run), out2)
    except (OSError, ValueError, KeyError, TypeError) as e:
        message = "The final could not be made beside the preview (%s); running Picked step only." % e
        log.write("meta", "alongside: " + message)
        job.emit({"type": "alongside", "started": False, "exact": "pick", "message": message})
        return
    cmd = [CFG.cli, "run", job_path, "--runs", plan["runs_dir"]]
    if CFG.materials:
        cmd += ["--materials", CFG.materials]
    if CFG.rules:
        cmd += ["--rules", CFG.rules]
    final = Job(new_id, tmp2, out2, cmd, project_name=job.project_name)
    final.carve = {"run": final_run, "mode": "carve_path", "role": "final", "process": "topology_optimization",
                   "exact": "alongside", "runs": job.carve.get("runs")}
    final.alongside_of = job.id
    with job.cond:
        job.alongside = final.id
    SCHED.start_alongside(final)
    if job.state == "cancelled":  # the preview was cancelled while its final was being made: one ask, both stop
        SCHED.cancel(final)
    log.write("meta", "alongside: the final %s started as job %s" % (final_run, final.id))
    job.emit({"type": "alongside", "started": True, "job_id": final.id, "run": final_run,
              "resolution": plan["final_resolution"], "need_bytes": plan["need_bytes"],
              "free_bytes": plan["free_bytes"], "total_bytes": plan["total_bytes"]})


BREAK_CACHE_NAME = "break_cache"


def _link_break_cache(tmpdir):
    """★ A1 (the Organic break check's cache): core keeps the check's answers only in a folder the job NAMES (job.json
    `break_cache`, a bare folder name beside the job file). The worker makes a new folder per job, so the answers would die with
    it; this keeps ONE folder under the worker's own data root (`<workdir>/break-cache`) and puts a symlink named
    `break_cache` beside the job that points at it (core opens, lists and renames files through the link). Best-effort:
    returns False (no key is written, every check is made afresh) when the folder or the link cannot be made."""
    try:
        root = os.path.join(CFG.workdir, "break-cache")
        os.makedirs(root, exist_ok=True)
        link = os.path.join(tmpdir, BREAK_CACHE_NAME)
        if not os.path.lexists(link):
            os.symlink(root, link)
        return True
    except OSError:
        return False


def _chained_file_job(job):
    """The print-file job a finished strengthening makes itself (its `then` = file): the SAME inputs (the model and every
    file beside its job), its job.json with `strengthened` naming the last round's strengthened.json, that round's
    strengthened.json and the additions it names copied beside it, run through `lattice-file`. Exactly what the iPad
    would have sent. None when the strengthening's report is not ok (no file is made from a failed strengthening)."""
    with open(os.path.join(job.out_dir, "strengthen.json")) as f:
        rep_doc = json.load(f)
    if not (isinstance(rep_doc, dict) and rep_doc.get("ok")):
        return None
    with open(os.path.join(job.tmpdir, "job.json")) as f:
        doc = json.load(f)
    new_id = uuid.uuid4().hex[:16]
    tmp2 = os.path.join(CFG.workdir, new_id)
    out2 = os.path.join(tmp2, "out")
    os.makedirs(out2, exist_ok=True)
    try:
        for name in os.listdir(job.tmpdir):
            src = os.path.join(job.tmpdir, name)
            if os.path.isfile(src) and name not in ("job.json", "worker.log"):
                shutil.copy2(src, os.path.join(tmp2, name))
        last = rep_doc.get("strengthened")
        if isinstance(last, str) and last and ".." not in last and not last.startswith("/"):
            spath = os.path.join(job.out_dir, last)
            with open(spath) as f:
                sdoc = json.load(f)
            adds = sdoc.get("additions") if isinstance(sdoc, dict) else None
            if not isinstance(adds, str) or adds in ("", ".", "..", "strengthened.json") or os.path.basename(adds) != adds:
                raise ValueError("the last round's strengthened.json names no bare additions file")
            shutil.copy2(os.path.join(os.path.dirname(spath), adds), os.path.join(tmp2, adds))
            shutil.copy2(spath, os.path.join(tmp2, "strengthened.json"))
            doc["strengthened"] = "strengthened.json"
        if BREAK_CACHE_NAME in doc and not _link_break_cache(tmp2):
            doc.pop(BREAK_CACHE_NAME, None)
        job_path = os.path.join(tmp2, "job.json")
        with open(job_path, "w") as f:
            json.dump(doc, f)
    except (OSError, ValueError):
        shutil.rmtree(tmp2, ignore_errors=True)
        raise
    cmd = [CFG.cli, "lattice-file", job_path, "--out", out2]
    if CFG.materials:
        cmd += ["--materials", CFG.materials]
    if CFG.rules:
        cmd += ["--rules", CFG.rules]
    return Job(new_id, tmp2, out2, cmd, project_name=job.project_name)


# ★ TO stage 5, section 7: the words for the two failures the WORKER names (the CLI died with no report). A small copy of
# core's catalogue, word for word: core/include/topopt/failure_notice.hpp, kFailureCatalogue (his approved words; change
# them there first, then here). Neither points at a place, so neither offers "Show me".
WORKER_FAILURE_WORDS = {
    "out_of_memory": {
        "title": "Lower the detail level",
        "cause": "At this detail level the part needs more memory than this Mac has free.",
        "fix": "Lower the detail level, or close other apps and run it again.",
    },
    "stopped_unexpectedly": {
        "title": "Run it once more",
        "cause": "The run stopped before it could report why.",
        "fix": "Run it again; if it stops again, send us the report.",
    },
}

# How much of the engine's stderr the worker's `detail` keeps (its tail: the last words before it stopped).
WORKER_FAILURE_DETAIL_CHARS = 4000


def worker_failure(rc, stderr_text=""):
    """The failure block for a CLI that exited non-zero and wrote no report: killed by SIGKILL (macOS ends a process that
    runs out of memory this way) -> out_of_memory; any other exit -> stopped_unexpectedly. `detail` (behind "Show the
    details") holds the exit status and the tail of stderr, the engine's own words to send to us."""
    code = "out_of_memory" if rc == -signal.SIGKILL else "stopped_unexpectedly"
    if rc is not None and rc < 0:
        try:
            name = signal.Signals(-rc).name
        except ValueError:
            name = "signal %d" % -rc
        detail = "topopt-cli was stopped by %s (exit status %d) before it wrote a report." % (name, rc)
    else:
        detail = "topopt-cli exited with code %s before it wrote a report." % rc
    tail = (stderr_text or "").strip()
    if tail:
        detail += "\n\n" + tail[-WORKER_FAILURE_DETAIL_CHARS:]
    words = WORKER_FAILURE_WORDS[code]
    return {"code": code, "title": words["title"], "cause": words["cause"], "fix": words["fix"],
            "show_me": False, "detail": detail}


def _report_failure(job):
    """The `failure` block of a failed run's own report (report.json, or the name the job gives in `output.report`) or
    of an analyze job's analysis_report.json; None when there is none. Best-effort: a missing or unreadable report
    changes nothing."""
    names = []
    try:
        with open(os.path.join(job.tmpdir, "job.json")) as f:
            doc = json.load(f)
        out = doc.get("output") if isinstance(doc, dict) else None
        name = out.get("report") if isinstance(out, dict) else None
        if isinstance(name, str) and name and os.path.basename(name) == name:
            names.append(name)
    except (OSError, ValueError):
        pass
    for name in ("report.json", "analysis_report.json"):
        if name not in names:
            names.append(name)
    for name in names:
        try:
            with open(os.path.join(job.out_dir, name)) as f:
                rep = json.load(f)
        except (OSError, ValueError):
            continue
        failure = rep.get("failure") if isinstance(rep, dict) else None
        if isinstance(failure, dict) and failure.get("code"):
            return failure
    return None


def _report_reason(out_dir):
    """(why, code) from a failed job's own report, e.g. lattice_file.json {"ok": false, "code": ..., "why": ...};
    (None, None) when there is none. Best-effort: a missing or unreadable report changes nothing."""
    for name in ("lattice_file.json",):
        try:
            with open(os.path.join(out_dir, name)) as f:
                doc = json.load(f)
        except (OSError, ValueError):
            continue
        if isinstance(doc, dict) and doc.get("ok") is False:
            return doc.get("why"), doc.get("code")
    return None, None


def _signal_child(job, sig):
    """Send a signal to the job's child, best-effort. Used for pause/resume/kill."""
    try:
        if job.proc is not None and job.proc.poll() is None:
            job.proc.send_signal(sig)
            return True
    except (OSError, ValueError):
        pass
    return False


# ---------------------------------------------------------------------------
# Minimal multipart/form-data parser (stdlib `cgi` was removed in 3.13). Handles
# the fields this API needs: `step` (a file), `job` (the job.json text), the
# optional `project` label, the optional `design` blob (a previous run's
# design.bin, for a lattice_variant job), and the optional `demand` blob (a stress
# result, saved as demand.bin).


def parse_multipart(body, content_type):
    idx = content_type.find("boundary=")
    if idx < 0:
        raise ValueError("multipart request without a boundary")
    boundary = content_type[idx + len("boundary="):].strip().strip('"')
    delim = b"--" + boundary.encode()
    fields = {}
    for part in body.split(delim):
        # Drop exactly the one framing CRLF at each end (after the boundary line,
        # before the next boundary) and nothing more: a file whose own bytes begin
        # or end with CR or LF must reach disk whole.
        if part.startswith(b"\r\n"):
            part = part[2:]
        if part.endswith(b"\r\n"):
            part = part[:-2]
        if not part or part == b"--":
            continue
        head, _, data = part.partition(b"\r\n\r\n")
        if not _:
            continue
        headers = head.decode("utf-8", "replace")
        name = _header_param(headers, "name")
        filename = _header_param(headers, "filename")
        if name:
            fields[name] = {"filename": filename, "data": data}
    return fields


def _header_param(headers, param):
    key = param + '="'
    i = headers.find(key)
    if i < 0:
        return None
    i += len(key)
    j = headers.find('"', i)
    return headers[i:j] if j > i else None


# ---------------------------------------------------------------------------
# HTTP handler.


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass  # quiet; the launcher prints a startup banner

    # -- helpers ------------------------------------------------------------
    def _json(self, code, obj):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _not_found(self, msg="not found"):
        self._json(404, {"error": msg})

    def _job_from_path(self, parts):
        return SCHED.get(parts[1]) if len(parts) > 1 else None

    # -- routing ------------------------------------------------------------
    def do_GET(self):
        parts = self.path.strip("/").split("/")
        if self.path == "/health":
            return self._health()
        if parts and parts[0] == "jobs":
            if len(parts) == 1:
                return self._jobs_list()          # GET /jobs (handoff 121)
            job = self._job_from_path(parts)
            if job is None:
                # A JOB THIS PROCESS NEVER RAN (task
                # 2026-08-03-variant-postprocessing-fix, defect 7). The scheduler
                # is in-memory, so a worker RESTART forgets every job it has ever
                # run — while `<workdir>/<id>/out/` sits on disk, intact, with the
                # meshes and design.bin of the variants the client is looking at.
                #
                # That is not hypothetical: the maintainer's M2_verticalStand run
                # (job 95f4130119414636) was killed when this process exited, and
                # every later request for its artifacts 404'd against a directory
                # that was right there. So ARTIFACT reads fall back to disk.
                #
                # Deliberately artifacts ONLY. `/events` replays an in-memory event
                # list this process never built, and a job's live STATE is a fact
                # about a running child — inventing either from a directory listing
                # would be a guess. Those still 404, honestly.
                if len(parts) == 4 and parts[2] == "files":
                    return self._file_from_disk(parts[1], parts[3])
                if len(parts) == 5 and parts[2] == "files" and _ROUND_DIR.match(parts[3]):   # ★ cut 2: a round's file
                    return self._file_from_disk(parts[1], parts[4], sub=parts[3])
                return self._not_found("no such job")
            if len(parts) == 3 and parts[2] == "events":
                return self._events(job)
            if len(parts) == 3 and parts[2] == "result":
                return self._result_zip(job)
            if len(parts) == 4 and parts[2] == "files":
                return self._file(job, parts[3])
            if len(parts) == 5 and parts[2] == "files" and _ROUND_DIR.match(parts[3]):   # ★ cut 2: a round's file (r3/x)
                return self._file(job, parts[4], sub=parts[3])
            if len(parts) > 2 and parts[2] == "files":   # any other files path: nothing to serve
                return self._not_found("no such artifact")
            return self._json(200, self._single_job(job))
        return self._not_found()

    def do_POST(self):
        parts = self.path.strip("/").split("/")
        if self.path.rstrip("/") == "/jobs":
            return self._create_job()
        # /jobs/{id}/{action}  — queue reorder + pause/resume (handoff 121).
        if len(parts) == 3 and parts[0] == "jobs":
            job = self._job_from_path(parts)
            if job is None:
                return self._not_found("no such job")
            if parts[2] == "front":
                return self._move_front(job)
            if parts[2] == "pause":
                return self._pause(job)
            if parts[2] == "resume":
                return self._resume(job)
        return self._not_found()

    def do_DELETE(self):
        parts = self.path.strip("/").split("/")
        if parts and parts[0] == "jobs":
            job = self._job_from_path(parts)
            if job is None:
                return self._not_found("no such job")
            return self._cancel(job)
        return self._not_found()

    # -- endpoints ----------------------------------------------------------
    def _health(self):
        version, fingerprint = "unknown", "unknown"
        ok = True
        try:
            out = subprocess.run([CFG.cli, "--version"], capture_output=True,
                                 text=True, timeout=15).stdout
            kv = _kv(out.strip())
            version = kv.get("version", "unknown")
            fingerprint = kv.get("fingerprint", "unknown")
        except (OSError, subprocess.SubprocessError):
            ok = False
        _, summary = SCHED.list_snapshots()
        self._json(200, {
            "ok": ok,
            "worker_version": WORKER_VERSION,
            "cli": CFG.cli,
            "cli_version": version,
            # The core build id. The app must compare this to its OWN core
            # fingerprint and REFUSE a mismatch (STEP 3d): a worker whose core
            # differs silently produces a different part.
            "fingerprint": fingerprint,
            "active_jobs": summary["running"],
            "queued_jobs": summary["queued"],
            "max_concurrency": summary["max_concurrency"],
        })

    def _single_job(self, job):
        # Back-compat: the client's status probe (handoff 101) reads `status`; keep
        # it as an alias for the canonical `state`, and add the richer fields.
        snap = job.snapshot(position=SCHED.position(job.id))
        snap["status"] = job.state
        snap["job_id"] = job.id
        return snap

    def _jobs_list(self):
        rows, summary = SCHED.list_snapshots()
        out = {"jobs": rows}
        out.update(summary)
        self._json(200, out)

    def _create_job(self):
        length = int(self.headers.get("Content-Length", 0))
        if length <= 0:
            return self._json(400, {"error": "empty request body"})
        body = self.rfile.read(length)
        ctype = self.headers.get("Content-Type", "")
        try:
            fields = parse_multipart(body, ctype)
        except ValueError as e:
            return self._json(400, {"error": str(e)})
        if "step" not in fields or "job" not in fields:
            return self._json(400, {"error": "multipart must include 'step' and 'job'"})

        job_id = uuid.uuid4().hex[:16]
        tmpdir = os.path.join(CFG.workdir, job_id)
        out_dir = os.path.join(tmpdir, "out")
        os.makedirs(out_dir, exist_ok=True)

        # Save the geometry under its uploaded name (default model.step) and point
        # the job.json's `model` at it, so the CLI's relative-path resolution
        # (against the job-file dir) finds it regardless of what the client set.
        step_name = fields["step"]["filename"] or "model.step"
        step_name = os.path.basename(step_name)
        with open(os.path.join(tmpdir, step_name), "wb") as f:
            f.write(fields["step"]["data"])
        # The face-overrides sidecar (B5): the painted faces the job's groups reference. Core's import reads
        # `<model>.faces` beside the model, so it is saved under the model's own name whatever the client called it.
        if "faces" in fields:
            with open(os.path.join(tmpdir, step_name + ".faces"), "wb") as f:
                f.write(fields["faces"]["data"])
        try:
            job_doc = json.loads(fields["job"]["data"].decode("utf-8"))
        except (ValueError, UnicodeDecodeError) as e:
            shutil.rmtree(tmpdir, ignore_errors=True)
            return self._json(400, {"error": f"job.json is not valid JSON: {e}"})
        job_doc["model"] = step_name
        # The STORED DESIGN for a "lattice_variant" job (task
        # 2026-08-02-lattice-a-variant): the originating run's design.bin,
        # uploaded as its own multipart field. Saved beside the model and
        # pointed at the same way `model` is, so the CLI's relative-path
        # resolution finds it whatever the client called it. A job that names a
        # design but ships none is REFUSED here rather than left to fail deep in
        # the CLI with a path the client never chose.
        if "design" in fields:
            with open(os.path.join(tmpdir, "design.bin"), "wb") as f:
                f.write(fields["design"]["data"])
            if isinstance(job_doc.get("variant"), dict):
                job_doc["variant"]["design"] = "design.bin"
        elif job_doc.get("mode") == "lattice_variant":
            shutil.rmtree(tmpdir, ignore_errors=True)
            return self._json(400, {
                "error": "a lattice_variant job must upload the originating "
                         "run's design.bin as the multipart 'design' field"})
        # The STRESS RESULT for density by stress (Install 2): uploaded as its own
        # multipart field "demand", saved beside the model as demand.bin and named in
        # the job the same way the design is. The worker does not judge it: a job that
        # asks for stress grading without one is refused by core (no_stress_result),
        # and that refusal comes back like any other core refusal. No field, no key.
        if "demand" in fields:
            with open(os.path.join(tmpdir, "demand.bin"), "wb") as f:
                f.write(fields["demand"]["data"])
            job_doc["demand"] = "demand.bin"
        # The STRENGTH CHECK for a print file (Install 3, LatticeReview's shape of 2026-11-17): the run job a Lattice run
        # writes (loads, supports, material, safety margin, build direction, voxel size), uploaded as the multipart field
        # "strength_job", saved beside the model as strength_job.json with its own `model` pointed at the same saved model
        # (the job.json's rule above), and named by the lattice-file job's `strength_job`. No field, no key: no check.
        if "strength_job" in fields:
            try:
                strength_doc = json.loads(fields["strength_job"]["data"].decode("utf-8"))
            except (ValueError, UnicodeDecodeError) as e:
                shutil.rmtree(tmpdir, ignore_errors=True)
                return self._json(400, {"error": f"strength_job is not valid JSON: {e}"})
            if not isinstance(strength_doc, dict):
                shutil.rmtree(tmpdir, ignore_errors=True)
                return self._json(400, {"error": "strength_job must be a JSON object"})
            strength_doc["model"] = step_name
            strength_doc.pop("project", None)
            strength_doc.pop("project_name", None)
            with open(os.path.join(tmpdir, "strength_job.json"), "w") as f:
                json.dump(strength_doc, f)
            job_doc["strength_job"] = "strength_job.json"
        # ★ ORGANIC CUT 2 (organic-cut2-handover.md): the STRESS TENSOR an Organic weave follows (core's TOTENSOR file),
        # uploaded as the multipart field "tensor", saved beside the model as tensor.bin and named by the job's `tensor`.
        # No field, no key (core refuses a weave with no stress: no_stress_result).
        if "tensor" in fields:
            with open(os.path.join(tmpdir, "tensor.bin"), "wb") as f:
                f.write(fields["tensor"]["data"])
            job_doc["tensor"] = "tensor.bin"
        # ★ ORGANIC CUT 2 (handover f4): a STRENGTHENED lattice to make: the strengthening's last round's strengthened.json
        # (multipart "strengthened", the additive mode: version 2) and the file it names (multipart "strengthened_additions",
        # saved under the bare name the json gives), beside the model; named by the job's `strengthened`.
        if "strengthened" in fields:
            try:
                sdoc = json.loads(fields["strengthened"]["data"].decode("utf-8"))
            except (ValueError, UnicodeDecodeError) as e:
                shutil.rmtree(tmpdir, ignore_errors=True)
                return self._json(400, {"error": f"strengthened is not valid JSON: {e}"})
            adds = sdoc.get("additions") if isinstance(sdoc, dict) else None
            if not isinstance(adds, str) or adds in ("", ".", "..", "strengthened.json") or os.path.basename(adds) != adds:
                shutil.rmtree(tmpdir, ignore_errors=True)
                return self._json(400, {"error": "strengthened must be the additive strengthening's file, naming its "
                                                 "additions by a bare name"})
            if "strengthened_additions" not in fields:
                shutil.rmtree(tmpdir, ignore_errors=True)
                return self._json(400, {"error": f"strengthened names {adds} but no 'strengthened_additions' was sent"})
            with open(os.path.join(tmpdir, adds), "wb") as f:
                f.write(fields["strengthened_additions"]["data"])
            with open(os.path.join(tmpdir, "strengthened.json"), "wb") as f:
                f.write(fields["strengthened"]["data"])
            job_doc["strengthened"] = "strengthened.json"
        # ★ notes27 (his print orientation, "Check strength" for a topology result): the mesh core's orientation re-check
        # reads (an analyze job's `orientation_recheck`: {"mesh", "build_dir"}), uploaded as the multipart "recheck_mesh",
        # saved beside the job under its bare name (.stl or .3mf) and named by the job. Only with that block, only on an
        # analyze job; anything else is refused here. (Every other job key, e.g. a lattice file's "print_frame", passes
        # through to the CLI untouched, and a chained print file keeps it: _chained_file_job copies job.json's keys.)
        if "recheck_mesh" in fields:
            orc = job_doc.get("orientation_recheck")
            rname = os.path.basename(fields["recheck_mesh"]["filename"] or "recheck.stl")
            if (not isinstance(orc, dict) or job_doc.get("mode") != "analyze"
                    or not rname.lower().endswith((".stl", ".3mf")) or rname == step_name):
                shutil.rmtree(tmpdir, ignore_errors=True)
                return self._json(400, {"error": "recheck_mesh goes with an analyze job's orientation_recheck "
                                                 "(an .stl or .3mf, not the model)"})
            with open(os.path.join(tmpdir, rname), "wb") as f:
                f.write(fields["recheck_mesh"]["data"])
            orc["mesh"] = rname
        # ★ A1: only an Organic print-file job with a strength job (it carries the stress `tensor`) names the break check's
        # cache; every other job's job.json stays byte for byte as it was (core refuses a key it does not know).
        if job_doc.get("mode") == "lattice_file" and "strength_job" in job_doc and "tensor" in job_doc \
                and _link_break_cache(tmpdir):
            job_doc[BREAK_CACHE_NAME] = BREAK_CACHE_NAME
        job_path = os.path.join(tmpdir, "job.json")
        with open(job_path, "w") as f:
            json.dump(job_doc, f)

        # Project name for the human-facing job list (handoff 121). PREFER the explicit
        # multipart `project` field (the app sends it there — handoff 129); fall back to
        # a `project`/`project_name` key in job.json only for an OLDER client. None is
        # fine (the UI shows "job").
        project_name = None
        if "project" in fields:
            try:
                project_name = fields["project"]["data"].decode("utf-8").strip() or None
            except UnicodeDecodeError:
                project_name = None
        if project_name is None:
            project_name = job_doc.get("project") or job_doc.get("project_name")
        # BELT-AND-SUSPENDERS strip: whatever the source, the CLI never sees a project
        # key. Its job schema is deliberately strict (unknown keys are rejected — a
        # stray key would fail the run on a device), and the name is worker-level
        # metadata, not a physics input. A current app already omits it from job.json,
        # so this only rewrites the file for an older client.
        if "project" in job_doc or "project_name" in job_doc:
            job_doc.pop("project", None)
            job_doc.pop("project_name", None)
            with open(job_path, "w") as f:
                json.dump(job_doc, f)

        # ★ STAGE 7 STEP 9: a carve job (carve_path / carve_redo / carve_finish) runs in the project's runs folder
        # (multipart `runs`: the project's id, 1-64 of A-Z a-z 0-9 _ -; else "default"); its `out` is a link to its
        # own run's folder. The CLI checks every key (B2); the worker reads only carve.run, role, process and exact.
        carve_info = None
        runs_dir = None
        # ★ RELEASE 30: the multipart field `sample` = "1" marks the TO Setup sample's own carve jobs (a worker field,
        # never a job.json key: the CLI's job schema is strict). Only on a carve job.
        sample = False
        if "sample" in fields:
            try:
                sample = fields["sample"]["data"].decode("utf-8").strip() == "1"
            except UnicodeDecodeError:
                sample = False
            if not sample or job_doc.get("mode") not in CARVE_MODES:
                shutil.rmtree(tmpdir, ignore_errors=True)
                return self._json(400, {"error": "sample must be 1, on a carve job"})
        if job_doc.get("mode") in CARVE_MODES:
            c = job_doc.get("carve")
            run = c.get("run") if isinstance(c, dict) else None
            runs_id = "default"
            if "runs" in fields:
                try:
                    runs_id = fields["runs"]["data"].decode("utf-8").strip()
                except UnicodeDecodeError:
                    runs_id = None
            if not isinstance(run, str) or not _RUN_ID.match(run) or not isinstance(runs_id, str) \
                    or not _RUN_ID.match(runs_id):
                shutil.rmtree(tmpdir, ignore_errors=True)
                return self._json(400, {"error": "a carve job names its run (carve.run) and its project's runs "
                                                 "folder (the field runs), each 1-64 of A-Z a-z 0-9 _ -"})
            runs_dir = os.path.join(CFG.workdir, SAMPLE_RUNS_DIR if sample else "runs", runs_id)
            os.makedirs(runs_dir, exist_ok=True)
            os.rmdir(out_dir)
            os.symlink(os.path.join(runs_dir, run), out_dir)
            mode = job_doc["mode"]
            role = c.get("role", "final") if mode == "carve_path" else "final"
            process = c.get("process", "topology_optimization") if mode == "carve_path" else None
            exact = c.get("exact", "pick") if mode == "carve_path" else None
            carve_info = {"run": run, "mode": mode, "role": role, "process": process, "exact": exact,
                          "runs": runs_id}

        # Route on the job's own mode (task lattice-page-core-hookup stage 3):
        # an "analyze" job is ONE fixed-design analysis solve (`topopt-cli
        # analyze` — writes analysis_report.json / analysis.json / fields.bin,
        # NO variant meshes); a "lattice_variant" job LATTICES A FINISHED
        # VARIANT of an earlier run (`topopt-cli lattice-variant` — task
        # 2026-08-02-lattice-a-variant: no optimization ladder, certification
        # solves only); everything else is the optimize ladder (`run`).
        # The CLI stays the validator: `run` REFUSES anything but a
        # minimize_plastic job and the parser refuses any unknown mode, so this
        # routing can never widen what actually executes.
        # "lattice_file" (lattice rebuild, docs/design/lattice-rebuild/04-layout-file-job.md):
        # the printable lattice file from the new layout engine (`topopt-cli lattice-file`).
        # "lattice_part" (the Lattice button: lattice the imported part, no optimization) goes
        # through the SAME entry point as lattice_variant (core/src/cli/main.cpp: two modes, one
        # entry). It was missing here, so it fell to `run`, which refuses it: his 11-16 job
        # 7f99b667 "unsupported mode: lattice_part".
        _MODE_SUBCMD = {"analyze": "analyze", "lattice_variant": "lattice-variant",
                        "lattice_part": "lattice-variant", "lattice_file": "lattice-file"}
        subcmd = _MODE_SUBCMD.get(job_doc.get("mode"), "run")
        # ★ ORGANIC CUT 2 (handover f3): the STRENGTHENING runs on the SAME lattice_file job (`topopt-cli organic-strengthen
        # <job.json> --out DIR`), asked for by the worker-level multipart field "run" (never a job key: the CLI's job schema
        # is strict). Only that one command, only on a lattice_file job; anything else is refused here.
        if "run" in fields:
            try:
                run = fields["run"]["data"].decode("utf-8").strip()
            except UnicodeDecodeError:
                run = None
            if run != "organic-strengthen" or job_doc.get("mode") != "lattice_file":
                shutil.rmtree(tmpdir, ignore_errors=True)
                return self._json(400, {"error": "run must be organic-strengthen, on a lattice_file job"})
            subcmd = "organic-strengthen"
        # ★ 362 11-23: "then" = file (only with run = organic-strengthen): the Mac makes the print file from the last round
        # when the strengthening ends, without waiting for the iPad (see Job.then_file).
        then_file = False
        if "then" in fields:
            try:
                then = fields["then"]["data"].decode("utf-8").strip()
            except UnicodeDecodeError:
                then = None
            if then != "file" or subcmd != "organic-strengthen":
                shutil.rmtree(tmpdir, ignore_errors=True)
                return self._json(400, {"error": "then must be file, on an organic-strengthen run"})
            then_file = True
        cmd = [CFG.cli, subcmd, job_path, "--out", out_dir]
        if carve_info is not None:
            cmd = [CFG.cli, "run", job_path, "--runs", runs_dir]  # the carve's own folder, never --out
        if CFG.materials:
            cmd += ["--materials", CFG.materials]
        if CFG.rules:
            cmd += ["--rules", CFG.rules]

        job = Job(job_id, tmpdir, out_dir, cmd, project_name=project_name)
        job.then_file = then_file
        if carve_info is not None:
            job.carve = carve_info
            job.sample = runs_dir if sample else None
            rungs = job_doc["carve"].get("rungs")
            job.rungs = len(rungs) if isinstance(rungs, list) else None
            # "Whole path alongside" (Topology Optimization, on the preview): the final beside it, gated at launch.
            if carve_info["mode"] == "carve_path" and carve_info["process"] == "topology_optimization" \
                    and carve_info["role"] == "preview" and carve_info["exact"] == "alongside":
                fallback = job_doc["carve"].get("resolution_fallback")
                res = job_doc.get("resolution")
                job.alongside_plan = {
                    "runs_dir": runs_dir, "run": carve_info["run"],
                    "preview_resolution": res if isinstance(res, int) else 64,
                    # the chosen Quality's: the preview's fallback (step 12b), else the preview's own grid
                    "final_resolution": fallback if isinstance(fallback, int) else (res if isinstance(res, int) else 64)}
        SCHED.submit(job)
        self._json(202, {"job_id": job_id})

    def _events(self, job):
        # Server-Sent Events. Replay all events so far, then block for new ones;
        # end after the terminal event. Replaying from the start means a dropped
        # connection (iPad sleeps) loses nothing — reconnect re-reads the stream.
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Connection", "close")
        self.end_headers()
        idx = 0
        try:
            while True:
                with job.cond:
                    # Wait for new events OR the job to finish, but wake every
                    # HEARTBEAT_SECONDS so a long-but-live solve can send a
                    # keepalive instead of going silent.
                    if idx >= len(job.events) and not job.done:
                        job.cond.wait(timeout=HEARTBEAT_SECONDS)
                    if idx < len(job.events):
                        batch = job.events[idx:]
                        idx = len(job.events)
                    elif job.done:
                        return
                    else:
                        batch = None  # timed out with nothing new -> heartbeat
                if batch is None:
                    # No new event within the window: send a keepalive comment. The
                    # job is still running OR queued (we hold no terminal event), so
                    # this line tells the client "the worker is alive" without
                    # inventing progress the CLI did not emit. A PAUSED job also
                    # heartbeats — the iPad shows the stall via freshness dimming
                    # rather than a fake failure (handoff 121, requirement 7).
                    self.wfile.write(b": ping\n\n")
                    self.wfile.flush()
                    continue
                for ev in batch:
                    self.wfile.write(f"data: {json.dumps(ev)}\n\n".encode())
                self.wfile.flush()
                if batch[-1].get("type") in ("done", "error", "cancelled"):
                    return
        except (BrokenPipeError, ConnectionResetError):
            return  # client went away; the job keeps running, events persist

    def _result_zip(self, job):
        if not os.path.isdir(job.out_dir):
            return self._not_found("no output yet")
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as z:
            # ★ Organic cut 2: the strengthening writes a folder per round (r1/, r2/, ...): every file, at its own path
            for root, dirs, files in os.walk(job.out_dir):
                dirs.sort()
                for name in sorted(files):
                    full = os.path.join(root, name)
                    z.write(full, os.path.relpath(full, job.out_dir))
        data = buf.getvalue()
        self.send_response(200)
        self.send_header("Content-Type", "application/zip")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Content-Disposition",
                         f'attachment; filename="{job.id}.zip"')
        self.end_headers()
        self.wfile.write(data)

    def _file_from_disk(self, job_id, name, sub=None):
        """Serve an artifact of a job THIS process never ran, from its workdir.

        The id is used only as a directory name and is confined to the workdir:
        `basename` on both components, then a realpath containment check, so no
        request can reach outside `CFG.workdir` however it is spelled.
        """
        job_id = os.path.basename(job_id)
        name = os.path.basename(name)
        root = os.path.realpath(CFG.workdir)
        path = os.path.realpath(os.path.join(root, job_id, "out", name) if sub is None
                                else os.path.join(root, job_id, "out", os.path.basename(sub), name))
        if not (path == root or path.startswith(root + os.sep)):
            return self._not_found("no such job")
        if not os.path.isfile(path):
            return self._not_found("no such job")
        self._send_file(path)

    def _file(self, job, name, sub=None):
        name = os.path.basename(name)
        path = os.path.join(job.out_dir, name) if sub is None else os.path.join(job.out_dir, os.path.basename(sub), name)
        if not os.path.isfile(path):
            return self._not_found("no such artifact")
        self._send_file(path)

    def _send_file(self, path):
        with open(path, "rb") as f:
            data = f.read()
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def _cancel(self, job):
        result = SCHED.cancel(job)
        self._json(200, {"job_id": job.id, "status": job.state, "cancel": result})

    def _move_front(self, job):
        moved = SCHED.move_to_front(job)
        self._json(200, {"job_id": job.id, "moved": moved,
                         "position": SCHED.position(job.id)})

    def _pause(self, job):
        if job.state != "running":
            return self._json(409, {"error": "only a running job can be paused",
                                    "state": job.state})
        if job.paused:
            return self._json(200, {"job_id": job.id, "paused": True})
        ok = _signal_child(job, signal.SIGSTOP)
        if ok:
            job.paused = True
            # ★ Stage 7 step 9: a preview's final alongside pauses with it (one ask)
            final = SCHED.get(job.alongside) if job.alongside else None
            if final is not None and not final.paused and _signal_child(final, signal.SIGSTOP):
                final.paused = True
        self._json(200 if ok else 409, {"job_id": job.id, "paused": job.paused})

    def _resume(self, job):
        if not job.paused:
            return self._json(200, {"job_id": job.id, "paused": False})
        ok = _signal_child(job, signal.SIGCONT)
        if ok:
            job.paused = False
            final = SCHED.get(job.alongside) if job.alongside else None
            if final is not None and final.paused and _signal_child(final, signal.SIGCONT):
                final.paused = False
        self._json(200 if ok else 409, {"job_id": job.id, "paused": job.paused})


def main():
    global CFG, SCHED
    ap = argparse.ArgumentParser(description="topopt LAN compute worker")
    ap.add_argument("--cli", default=os.environ.get("TOPOPT_CLI", "topopt-cli"),
                    help="path to the topopt-cli binary (or TOPOPT_CLI env)")
    ap.add_argument("--workdir", default=os.environ.get("TOPOPT_WORKER_DIR",
                    os.path.join(os.path.expanduser("~"), ".topopt-worker")),
                    help="scratch directory for per-job temp dirs")
    ap.add_argument("--materials", default=os.environ.get("TOPOPT_MATERIALS"),
                    help="materials.json (optional; else the CLI build default)")
    ap.add_argument("--rules", default=os.environ.get("TOPOPT_RULES"),
                    help="settings rules.json (optional; else the CLI build default)")
    ap.add_argument("--host", default="0.0.0.0",
                    help="bind address (0.0.0.0 = all interfaces on the LAN)")
    ap.add_argument("--port", type=int, default=8757)
    # Handoff 121: solves are memory-bandwidth-bound (127 GB/s shared, handoff 113),
    # so a second concurrent job runs BOTH slower — queueing is faster. Default 1;
    # raise only on hardware with more memory channels.
    ap.add_argument("--max-concurrency", type=int,
                    default=int(os.environ.get("TOPOPT_MAX_CONCURRENCY", "1")),
                    help="how many solves run at once (default 1; solves are "
                         "memory-bandwidth-bound, so >1 is slower on most hardware)")
    ap.add_argument("--webhook-url", default=os.environ.get("TOPOPT_WEBHOOK_URL"),
                    help="POST a small JSON here on job completion (e.g. an ntfy.sh "
                         "topic URL for a free phone notification; see README)")
    args = ap.parse_args()

    os.makedirs(args.workdir, exist_ok=True)
    CFG = Config(args.cli, args.workdir, args.materials, args.rules,
                 args.host, args.port,
                 max_concurrency=args.max_concurrency, webhook_url=args.webhook_url)
    SCHED = Scheduler(max_concurrency=args.max_concurrency)

    # Fail fast if the CLI is not runnable — the whole point is to wrap it. The
    # fingerprint (the core build id) is parsed out here so the identity line below
    # can name it without a second probe.
    fingerprint = "unknown"
    try:
        v = subprocess.run([CFG.cli, "--version"], capture_output=True,
                           text=True, timeout=15)
        fingerprint = _kv(v.stdout.strip()).get("fingerprint") or "unknown"
    except (OSError, subprocess.SubprocessError) as e:
        print(f"WARNING: could not run '{CFG.cli} --version': {e}", file=sys.stderr)
        print("         set --cli or TOPOPT_CLI to the topopt-cli binary path.",
              file=sys.stderr)

    # Bind BEFORE announcing anything (handoff 124, requirement 3). A second worker
    # on the same port fails here with EADDRINUSE; turn the naked traceback into one
    # actionable line + a clean non-zero exit — the maintainer's tonight-bootloop
    # diagnosis, banked. Uses the real port so a non-default --port stays honest.
    try:
        server = ThreadingHTTPServer((args.host, args.port), Handler)
    except OSError as e:
        if e.errno == errno.EADDRINUSE:
            print(f"port {args.port} in use — is another worker already running? "
                  f"(lsof -i :{args.port})", file=sys.stderr)
            sys.exit(1)
        raise

    # ONE identity line (handoff 124, requirement 4): worker version + the core
    # fingerprint it will serve + the workdir its per-job folders live under. The
    # supervisor's log can grep this to answer "which worker is this?" with no
    # archaeology.
    print(f"topopt-worker {WORKER_VERSION}  ·  core {fingerprint}  ·  "
          f"workdir {args.workdir}", flush=True)
    print(f"listening on http://{args.host}:{args.port}  (LAN only; no auth)  ·  "
          f"max-concurrency: {args.max_concurrency}"
          + (f"  ·  webhook: on" if args.webhook_url else ""), flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nshutting down")


if __name__ == "__main__":
    main()
