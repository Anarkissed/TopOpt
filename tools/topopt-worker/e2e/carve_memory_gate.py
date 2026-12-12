#!/usr/bin/env python3
"""carve_memory_gate.py — headless proof of the carve memory gate (12-12, the review of 2eff3d8f).

"Final carve alongside" checks memory for BOTH runs before the preview starts: the preview's grid plus the final's,
each as `topopt-cli carve-memory job.json --resolution N` says. The worker keeps no copy of the rule. This drives the
real topopt_worker functions against a stub CLI (written here, in a temporary folder; nothing is solved):

  1. the figure is read from the CLI's `MEMORY gb=` line among other lines; a failing CLI gives no figure and its
     last stderr line as the reason;
  2. the gate counts preview + final; a sum that does not fit is refused even when each grid alone would fit;
  3. a CLI that gives no figure: the final is not started (exact "pick", need unknown);
  4. a Cancel while the check runs stops the preview before it is launched.

Run:  python3 carve_memory_gate.py         (unittest; exit 0 = pass)
"""

import json
import os
import shutil
import stat
import sys
import tempfile
import threading
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import topopt_worker as w  # noqa: E402

# The stub: carve-memory says resolution / 10 GiB (preview 64 + final 96 = 16.0); `run` marks that it was launched.
STUB = r'''#!/usr/bin/env python3
import os, sys, time
a = sys.argv[1:]
if a and a[0] == "carve-memory":
    time.sleep(float(os.environ.get("STUB_SLEEP", "0")))
    if not os.path.isfile(a[1]):
        print("topopt-cli: carve-memory: cannot open job file: " + a[1], file=sys.stderr); sys.exit(1)
    r = int(a[3]) if len(a) == 4 else 64
    if os.environ.get("STUB_FAIL_AT") == str(r):
        print("an earlier line", file=sys.stderr)
        print("topopt-cli: carve-memory: cannot import model \"x.step\": bad", file=sys.stderr); sys.exit(1)
    print("[loadcase] a setup line on stdout")
    print("MEMORY gb=%.2f cubes=%d grid=%dx%dx%d" % (r / 10.0, r ** 3, r, r, r))
    sys.exit(0)
if a and a[0] == "run":
    open(os.environ["STUB_MARK"], "w").write("launched\n")
    sys.exit(0)
sys.exit(2)
'''

ENV_KEYS = ("STUB_SLEEP", "STUB_FAIL_AT", "STUB_MARK", "TOPOPT_WORKER_FREE_BYTES", "TOPOPT_WORKER_TOTAL_BYTES")


class Log:
    def __init__(self):
        self.lines = []

    def write(self, kind, line):
        self.lines.append((kind, line))

    def close(self):
        pass


class CarveMemoryGate(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="carve-memory-gate-")
        self.stub = os.path.join(self.root, "stub_cli.py")
        with open(self.stub, "w") as f:
            f.write(STUB)
        os.chmod(self.stub, os.stat(self.stub).st_mode | stat.S_IXUSR)
        self.saved = {k: os.environ.get(k) for k in ENV_KEYS}
        self.cfg, self.sched = w.CFG, w.SCHED
        w.CFG = w.Config(self.stub, self.root, None, None, "127.0.0.1", 0)
        self.free(64)

    def tearDown(self):
        for k, v in self.saved.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v
        w.CFG, w.SCHED = self.cfg, self.sched
        shutil.rmtree(self.root, ignore_errors=True)

    def free(self, free_gb, total_gb=64):
        os.environ["TOPOPT_WORKER_FREE_BYTES"] = str(int(free_gb * w.GB))
        os.environ["TOPOPT_WORKER_TOTAL_BYTES"] = str(int(total_gb * w.GB))

    def job(self, preview=64, final=96):
        d = tempfile.mkdtemp(dir=self.root)
        with open(os.path.join(d, "job.json"), "w") as f:
            json.dump({"model": "x.step", "resolution": preview, "carve": {"exact": "alongside", "run": "p"}}, f)
        j = w.Job("j-%d-%d" % (preview, final), d, os.path.join(d, "out"), [self.stub, "run", "job.json"])
        j.carve = {"exact": "alongside"}
        j.alongside_plan = {"runs_dir": d, "run": "p", "preview_resolution": preview, "final_resolution": final}
        return j

    def test_the_figure_comes_from_the_cli(self):
        j = self.job()
        b, why = w.carve_run_memory_bytes(os.path.join(j.tmpdir, "job.json"), 96)
        self.assertEqual((b, why), (int(9.6 * w.GB), None), "the MEMORY line, among other stdout lines")
        os.environ["STUB_FAIL_AT"] = "96"
        b, why = w.carve_run_memory_bytes(os.path.join(j.tmpdir, "job.json"), 96)
        self.assertIsNone(b)
        self.assertIn("cannot import model", why, "the reason is stderr's last line")

    def test_the_gate_counts_both_grids(self):
        j = self.job()
        plan = w._alongside_gate(j, Log())
        self.assertIsNotNone(plan, "64 GB free: both runs fit")
        self.assertEqual(plan["need_bytes"], int(6.4 * w.GB) + int(9.6 * w.GB), "preview (64) + final (96)")
        # 28.7 free - 16.0 need < 12.8 (20 % of 64): refused by the sum, though either grid alone would fit
        self.free(28.7)
        j = self.job()
        self.assertIsNone(w._alongside_gate(j, Log()))
        self.assertEqual(j.carve["exact"], "pick")
        ev = [e for e in j.events if e.get("type") == "alongside"]
        self.assertTrue(ev and ev[0]["started"] is False and ev[0]["need_bytes"] == int(6.4 * w.GB) + int(9.6 * w.GB))

    def test_no_figure_means_the_final_is_not_started(self):
        os.environ["STUB_FAIL_AT"] = "96"
        j = self.job()
        self.assertIsNone(w._alongside_gate(j, Log()))
        ev = [e for e in j.events if e.get("type") == "alongside"]
        self.assertTrue(ev and ev[0]["started"] is False and ev[0]["exact"] == "pick")
        self.assertIsNone(ev[0]["need_bytes"], "the need is not known")
        with open(os.path.join(j.tmpdir, "job.json")) as f:
            self.assertEqual(json.load(f)["carve"]["exact"], "pick", "the record says Picked step only")

    def test_a_cancel_during_the_check_stops_the_preview(self):
        os.environ["STUB_SLEEP"] = "1.5"
        os.environ["STUB_MARK"] = os.path.join(self.root, "launched.mark")
        finished = threading.Event()

        class Sched:
            def on_finished(self, job):
                finished.set()

        w.SCHED = Sched()
        j = self.job()
        j.state = "running"
        t = threading.Thread(target=w.run_job_thread, args=(j,))
        t.start()
        time.sleep(0.5)
        j.emit({"type": "cancelled"})   # what Scheduler._cancel_one does while job.proc is None
        t.join(30)
        self.assertFalse(t.is_alive())
        self.assertFalse(os.path.exists(os.environ["STUB_MARK"]), "the preview was not launched after the Cancel")
        self.assertTrue(finished.is_set(), "the slot is freed (on_finished)")
        self.assertEqual(j.state, "cancelled")


if __name__ == "__main__":
    unittest.main()
