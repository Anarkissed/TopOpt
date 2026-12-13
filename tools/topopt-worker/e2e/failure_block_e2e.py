#!/usr/bin/env python3
"""failure_block_e2e.py — the failure notice on the worker's error event (TO stage 5, section 7; his yes 2026-11-29:
"Yes, opens by itself"). Pure-Python, headless: it drives the real `run_job_thread` with a tiny stand-in child process
(no CLI, no HTTP, no Xcode) and proves, one family each:

  1. a failed run whose report.json carries `failure`: the block (and its code) rides the error event and the message
     is its plain sentence, never the whole stderr; stderr is still the log (worker.log);
  2. the same through an analyze job's analysis_report.json, and through a job.json `output.report` name;
  3. a child killed by SIGKILL with no report: out_of_memory, in core's words, with the exit status and stderr tail
     in `detail`;
  4. any other exit with no report: stopped_unexpectedly;
  5. a refused lattice file (lattice_file.json ok:false) keeps its own reason and gets no worker block;
  6. a run the user cancelled: no error event, no failure block;
  7. a run that exits 0: a done event, no failure block;
  8. a failed CARVE job (release 30, his words 12-12): ONE plain sentence, the CLI's last "MESSAGE: " line on stderr,
     never the raw log (worker.log keeps it all), in the field the app reads for a failed job: the failure block
     (FailureNotice.parse) {code "carve_stopped", title <the sentence>, no cause, no fix, no detail}, the event's code,
     and the message; with no such line (a crash, a launch that failed) "The carve stopped early", except a kill by
     macOS for memory (SIGKILL, no line), which keeps release 29's out_of_memory block exactly as before (its message
     is the block's plain cause); any other job's message and block are as before.

Run:  python3 failure_block_e2e.py         (unittest; exit 0 = pass)
"""

import json
import os
import shutil
import sys
import tempfile
import threading
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import topopt_worker as w  # noqa: E402

# A report.json as core's report_failure writes it (core/src/cli/main.cpp), its block from failure_notice.hpp.
REPORT_FAILURE = {
    "code": "face_too_small", "title": "Pick a larger load face",
    "cause": "This load face is finer than the detail level sees.",
    "fix": "Pick a larger face, or raise the detail level.", "show_me": True,
    "place": {"faces": [17]},
    "detail": "topopt-cli: load group 'Top': no external load (its faces tag no voxels)",
}


class FailureBlockTests(unittest.TestCase):

    def setUp(self):
        w.SCHED = None   # run_job_thread frees no slot; the webhook is inert
        w.CFG = None
        self.root = tempfile.mkdtemp(prefix="failure-block-")
        self.addCleanup(shutil.rmtree, self.root, True)

    def job(self, script, mode="run", job_doc=None):
        """A Job whose child is `python3 -c script` (cwd = its tmpdir, `OUT` = its out dir)."""
        tmp = os.path.join(self.root, "j%d" % len(os.listdir(self.root)))
        out = os.path.join(tmp, "out")
        os.makedirs(out)
        with open(os.path.join(tmp, "job.json"), "w") as f:
            json.dump(job_doc or {"mode": "minimize_plastic"}, f)
        code = "import os, sys, json, signal, time\nOUT = %r\n" % out + script
        j = w.Job("job-%d" % len(os.listdir(self.root)), tmp, out, [sys.executable, "-c", code])
        j.mode = mode
        return j

    def run_it(self, job):
        w.run_job_thread(job)
        return job.events

    def terminal(self, events):
        ends = [e for e in events if e.get("type") in ("done", "error", "cancelled")]
        self.assertEqual(len(ends), 1, events)
        return ends[0]

    # 1 ---------------------------------------------------------------------------------------------------------------
    def test_report_failure_rides_the_error_event_instead_of_stderr(self):
        j = self.job("""
sys.stderr.write("topopt-cli: a long engine diagnostic\\n" * 50)
json.dump({"status": "failed", "error": "x", "failure": %r}, open(os.path.join(OUT, "report.json"), "w"))
sys.exit(1)
""" % REPORT_FAILURE)
        ev = self.terminal(self.run_it(j))
        self.assertEqual(ev["type"], "error")
        self.assertEqual(ev["failure"], REPORT_FAILURE)
        self.assertEqual(ev["code"], "face_too_small")
        self.assertEqual(ev["message"], REPORT_FAILURE["cause"])
        self.assertNotIn("engine diagnostic", ev["message"])
        self.assertEqual(ev["returncode"], 1)
        # the job record carries the plain sentence and the code; stderr is still the log
        self.assertEqual((j.state, j.code, j.message), ("error", "face_too_small", REPORT_FAILURE["cause"]))
        with open(os.path.join(j.tmpdir, "worker.log")) as f:
            self.assertIn("a long engine diagnostic", f.read())

    # 2 ---------------------------------------------------------------------------------------------------------------
    def test_analyze_report_and_a_named_report_carry_the_block_too(self):
        block = dict(REPORT_FAILURE, code="unknown", title="Send us the report", show_me=False, place=None)
        block.pop("place")
        j = self.job("""
json.dump({"status": "failed", "failure": %r}, open(os.path.join(OUT, "analysis_report.json"), "w"))
sys.exit(1)
""" % block, mode="analyze", job_doc={"mode": "analyze"})
        ev = self.terminal(self.run_it(j))
        self.assertEqual((ev["code"], ev["failure"]["title"]), ("unknown", "Send us the report"))
        j2 = self.job("""
json.dump({"status": "stopped", "failure": {"code": "solve_stalled", "title": "Thicken this area"}},
          open(os.path.join(OUT, "mine.json"), "w"))
sys.exit(4)
""", job_doc={"mode": "minimize_plastic", "output": {"report": "mine.json"}})
        ev2 = self.terminal(self.run_it(j2))
        self.assertEqual((ev2["code"], ev2["message"]), ("solve_stalled", "Thicken this area"))

    # 3 ---------------------------------------------------------------------------------------------------------------
    def test_sigkill_with_no_report_is_out_of_memory(self):
        j = self.job("""
sys.stderr.write("rung 3 of 5\\n"); sys.stderr.flush()
os.kill(os.getpid(), signal.SIGKILL)
""")
        ev = self.terminal(self.run_it(j))
        f = ev["failure"]
        self.assertEqual((ev["type"], ev["code"], f["code"]), ("error", "out_of_memory", "out_of_memory"))
        self.assertEqual(f["title"], "Lower the detail level")
        self.assertEqual(f["cause"], "At this detail level the part needs more memory than this Mac has free.")
        self.assertEqual(f["fix"], "Lower the detail level, or close other apps and run it again.")
        self.assertFalse(f["show_me"])
        self.assertIn("SIGKILL", f["detail"])
        self.assertIn("rung 3 of 5", f["detail"])
        # the message stays as it was (no report: the engine's own last words)
        self.assertEqual(ev["message"], "rung 3 of 5")

    # 4 ---------------------------------------------------------------------------------------------------------------
    def test_any_other_exit_with_no_report_is_stopped_unexpectedly(self):
        for script, rc in (("sys.exit(3)", 3), ("os.kill(os.getpid(), signal.SIGSEGV)", -11)):
            j = self.job(script)
            ev = self.terminal(self.run_it(j))
            f = ev["failure"]
            self.assertEqual((ev["code"], f["code"], ev["returncode"]), ("stopped_unexpectedly", "stopped_unexpectedly", rc))
            self.assertEqual(f["title"], "Run it once more")
            self.assertEqual(f["cause"], "The run stopped before it could report why.")
            self.assertEqual(f["fix"], "Run it again; if it stops again, send us the report.")
            self.assertFalse(f["show_me"])
            self.assertTrue(f["detail"])

    # 5 ---------------------------------------------------------------------------------------------------------------
    def test_a_refused_lattice_file_keeps_its_own_reason(self):
        j = self.job("""
json.dump({"ok": False, "code": "would_not_print", "why": "The lattice would not print."},
          open(os.path.join(OUT, "lattice_file.json"), "w"))
sys.exit(1)
""", mode="lattice-file", job_doc={"mode": "lattice_file"})
        ev = self.terminal(self.run_it(j))
        self.assertEqual((ev["code"], ev["message"]), ("would_not_print", "The lattice would not print."))
        self.assertNotIn("failure", ev)

    # 6 ---------------------------------------------------------------------------------------------------------------
    def test_a_cancelled_run_gets_no_failure_block(self):
        sched = w.Scheduler(max_concurrency=1, launcher=lambda job: None)
        w.SCHED = sched
        j = self.job("time.sleep(30)")
        sched.submit(j)
        t = threading.Thread(target=w.run_job_thread, args=(j,), daemon=True)
        t.start()
        end = time.time() + 10
        while j.proc is None and time.time() < end:
            time.sleep(0.02)
        self.assertEqual(sched.cancel(j), "killed")
        t.join(10)
        self.assertFalse(t.is_alive())
        ev = self.terminal(j.events)
        self.assertEqual(ev["type"], "cancelled")
        self.assertFalse(any("failure" in e for e in j.events), j.events)
        self.assertEqual(j.state, "cancelled")

    # 7 ---------------------------------------------------------------------------------------------------------------
    def test_a_run_that_passes_carries_no_block(self):
        j = self.job('json.dump({"status": "ok"}, open(os.path.join(OUT, "report.json"), "w"))')
        ev = self.terminal(self.run_it(j))
        self.assertEqual(ev["type"], "done")
        self.assertFalse(any("failure" in e for e in j.events))

    # 8 ---------------------------------------------------------------------------------------------------------------
    CARVE = {"run": "p1", "mode": "carve_path", "role": "preview", "process": "topology_optimization",
             "exact": "pick", "runs": "default"}
    CARVE_LOG = """
sys.stderr.write("[carve job] carve_path run p1: topology_optimization, preview; setup 3f00aa; record /x/run.json\\n")
sys.stderr.write("[carve job] run p1 start 0: carve: cannot write the frames file /x/p1/start0/frames.bin\\n")
sys.stderr.write("topopt-cli: carve_path: carve job: run p1 made no result: carve: cannot write the frames file\\n")
"""

    def carve_job(self, script):
        j = self.job(script, job_doc={"mode": "carve_path", "carve": {"run": "p1"}})
        j.carve = dict(self.CARVE)
        return j

    def test_a_failed_carve_sends_only_its_message_line(self):
        j = self.carve_job(self.CARVE_LOG + """
sys.stderr.write("MESSAGE: Free space, then run again\\n")
sys.exit(1)
""")
        ev = self.terminal(self.run_it(j))
        self.assertEqual((ev["type"], ev["returncode"]), ("error", 1))
        # the field the app reads (FailureNotice.parse(ev["failure"]): a block with a code and a title has words)
        self.assertEqual(ev["failure"], {"code": "carve_stopped", "title": "Free space, then run again", "cause": "",
                                         "fix": "", "show_me": False, "detail": ""})
        self.assertEqual(ev["code"], "carve_stopped")
        self.assertEqual(ev["message"], "Free space, then run again")
        self.assertEqual((j.message, j.code), ("Free space, then run again", "carve_stopped"))   # GET /jobs's row
        with open(os.path.join(j.tmpdir, "worker.log")) as f:
            log = f.read()
        self.assertIn("carve_path run p1: topology_optimization", log)   # the log keeps everything
        self.assertIn("cannot write the frames file /x/p1/start0/frames.bin", log)
        self.assertIn("MESSAGE: Free space, then run again", log)

    def test_the_last_message_line_is_the_sentence(self):
        j = self.carve_job(self.CARVE_LOG + """
sys.stderr.write("MESSAGE: The carve stopped early\\n")
sys.stderr.write("MESSAGE: The setup changed: run again\\n")
sys.exit(1)
""")
        ev = self.terminal(self.run_it(j))
        self.assertEqual((ev["message"], ev["failure"]["title"]), ("The setup changed: run again",) * 2)

    def test_a_carve_with_no_message_line_stopped_early(self):
        for script in (self.CARVE_LOG + "sys.exit(1)",                                    # no MESSAGE line
                       self.CARVE_LOG + "sys.stderr.flush()\nos.kill(os.getpid(), signal.SIGSEGV)",   # a crash
                       self.CARVE_LOG + "sys.stderr.write('MESSAGE: \\n')\nsys.exit(1)"):   # an empty one
            j = self.carve_job(script)
            ev = self.terminal(self.run_it(j))
            self.assertEqual(ev["message"], "The carve stopped early", script)
            self.assertEqual(ev["failure"], w.carve_failure_block("The carve stopped early"), script)
            self.assertEqual(ev["code"], "carve_stopped", script)
            self.assertNotIn("carve_path run p1", json.dumps(ev))   # no raw log anywhere on the event
            with open(os.path.join(j.tmpdir, "worker.log")) as f:
                self.assertIn("carve_path run p1", f.read())         # the log keeps it

    def test_a_carve_killed_for_memory_keeps_release_29s_out_of_memory_block(self):
        j = self.carve_job(self.CARVE_LOG + "sys.stderr.flush()\nos.kill(os.getpid(), signal.SIGKILL)")
        ev = self.terminal(self.run_it(j))
        f = ev["failure"]
        self.assertEqual((ev["type"], ev["returncode"], ev["code"]), ("error", -9, "out_of_memory"))
        # exactly release 29's block (worker_failure, core's catalogue words): "Run it again" is the app's for this code
        self.assertEqual(f, dict(w.worker_failure(-9, ""), detail=f["detail"]))   # every field but the stderr tail
        self.assertEqual((f["code"], f["title"], f["cause"], f["fix"], f["show_me"]),
                         ("out_of_memory", "Lower the detail level",
                          "At this detail level the part needs more memory than this Mac has free.",
                          "Lower the detail level, or close other apps and run it again.", False))
        self.assertIn("SIGKILL", f["detail"])
        self.assertIn("carve_path run p1", f["detail"])   # behind "Show the details", as before
        # the message is the block's plain cause: never the raw log, and never a carve sentence (the app then shows the block)
        self.assertEqual(ev["message"], "At this detail level the part needs more memory than this Mac has free.")
        self.assertEqual((j.code, j.message), ("out_of_memory", ev["message"]))
        # a kill that came after its MESSAGE line keeps the sentence
        j2 = self.carve_job(self.CARVE_LOG + """
sys.stderr.write("MESSAGE: Free space, then run again\\n"); sys.stderr.flush()
os.kill(os.getpid(), signal.SIGKILL)
""")
        ev2 = self.terminal(self.run_it(j2))
        self.assertEqual((ev2["code"], ev2["message"], ev2["failure"]["title"]),
                         ("carve_stopped", "Free space, then run again", "Free space, then run again"))

    def test_a_carve_that_cannot_launch_stopped_early(self):
        j = self.carve_job("")
        j.cmd = [os.path.join(self.root, "no-such-topopt-cli")]
        ev = self.terminal(self.run_it(j))
        self.assertEqual((ev["type"], ev["message"]), ("error", "The carve stopped early"))
        self.assertEqual((ev["code"], ev["failure"]["title"]), ("carve_stopped", "The carve stopped early"))
        with open(os.path.join(j.tmpdir, "worker.log")) as f:
            self.assertIn("failed to launch topopt-cli", f.read())

    def test_another_jobs_message_is_as_before(self):
        j = self.job("""
sys.stderr.write("topopt-cli: something technical\\n")
sys.stderr.write("MESSAGE: Free space, then run again\\n")
sys.exit(3)
""")
        ev = self.terminal(self.run_it(j))
        self.assertEqual(ev["message"], "topopt-cli: something technical\nMESSAGE: Free space, then run again")
        self.assertEqual(ev["code"], "stopped_unexpectedly")   # the worker's own block, as before

    def test_carve_words_match_cores_header(self):
        """The worker's carve words are core's (carve_words.hpp) word for word, read from the header itself."""
        hpp = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..",
                           "core", "include", "topopt", "carve_words.hpp")
        with open(hpp) as f:
            text = f.read()
        self.assertIn('kCarveStoppedEarly[] = "%s";' % w.CARVE_STOPPED_EARLY, text)
        self.assertIn('kCarveMessagePrefix[] = "%s";' % w.CARVE_MESSAGE_PREFIX, text)
        self.assertEqual(w.carve_failure_message(None), "The carve stopped early")
        # the app's FailureNotice.parse needs a non-empty code and title to take the block's own words
        for sentence in ("The carve stopped early", "Free space, then run again", "The setup changed: run again"):
            b = w.carve_failure_block(sentence)
            self.assertTrue(isinstance(b["code"], str) and b["code"] and b["title"] == sentence)
            self.assertEqual((b["cause"], b["fix"], b["show_me"], b["detail"]), ("", "", False, ""))
            self.assertNotIn("place", b)
        self.assertEqual(w.carve_failure_message("a\nMESSAGE: Free space, then run again  \nb\n"),
                         "Free space, then run again")

    def test_worker_words_match_cores_catalogue(self):
        """The worker's copy is word for word core's (failure_notice.hpp), read from the header itself."""
        hpp = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..",
                           "core", "include", "topopt", "failure_notice.hpp")
        with open(hpp) as f:
            text = " ".join(f.read().split())
        for code, words in w.WORKER_FAILURE_WORDS.items():
            row = '{"%s", "%s", "%s", "%s", false}' % (code, words["title"], words["cause"], words["fix"])
            self.assertIn(row, text, code)


if __name__ == "__main__":
    unittest.main()
