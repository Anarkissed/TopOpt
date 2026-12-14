#!/usr/bin/env python3
"""sample_runs_e2e.py — release 30, the live TO Setup sample's jobs on the worker. The app marks the sample's own carve
jobs with the multipart field `sample` = "1" (a worker field, never a job.json key: the CLI's job schema is strict).
Through the real worker over HTTP, with a tiny stand-in CLI (it makes each job's run folder and exits; no engine):

  1. a project's carve job runs in <workdir>/runs/<runs> and posts its webhook notice, as before;
  2. a sample carve job runs in <workdir>/sample-runs/<runs> (apart from every project's runs) and posts NO notice;
  3. a sample redo keeps the carve it reads; a sample carve_path that ends done leaves only its own run in the sample's
     runs folder (older carves, their redos and finishes deleted), and never touches a project's runs;
  4. while another job of the same sample is not done (a redo queued behind the carve), the clean-up waits for the
     next done carve;
  5. `sample` other than "1", or on a job that is not a carve job: refused (400).
  6. (in process, the real Scheduler) the clean-up holds the scheduler's lock through its check, its listing and every
     delete: a sample job sent while it runs waits until it is over, and keeps the run folder it makes.

Run:  python3 -B sample_runs_e2e.py         (unittest; exit 0 = pass)
"""

import http.client
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
WORKER = os.path.join(os.path.dirname(HERE), "topopt_worker.py")
sys.path.insert(0, os.path.dirname(HERE))
import topopt_worker as w  # noqa: E402  (test 6 drives the clean-up in process)

# The stand-in CLI: `--version` names a fingerprint; `run <job.json> --runs DIR` makes DIR/<carve.run>/start0 and a
# run.json, and exits 0. A run named hold* waits for its gate file (<gate dir>/<run>) first.
FAKE_CLI = r'''#!%s -B
import json, os, sys, time
if "--version" in sys.argv:
    print("fingerprint=samplestub"); sys.exit(0)
job = json.load(open(sys.argv[2]))
runs = sys.argv[sys.argv.index("--runs") + 1]
run = job["carve"]["run"]
if run.startswith("hold"):
    end = time.time() + 30
    while not os.path.exists(os.path.join(os.environ["SAMPLE_E2E_GATES"], run)) and time.time() < end:
        time.sleep(0.05)
os.makedirs(os.path.join(runs, run, "start0"), exist_ok=True)
json.dump({"run": run, "state": "done"}, open(os.path.join(runs, run, "run.json"), "w"))
'''


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


class Hook(BaseHTTPRequestHandler):
    got = []

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        Hook.got.append(json.loads(self.rfile.read(n) or b"{}"))
        self.send_response(200)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def log_message(self, *a):
        pass


def carve(mode, run):
    job = {"mode": mode, "carve": {"run": run}}
    if mode != "carve_path":
        job["input"] = {"run": "s1", "start": 0, "step": 1, "round": "end"}
    return job


class SampleRunsTests(unittest.TestCase):

    @classmethod
    def setUpClass(cls):
        cls.root = tempfile.mkdtemp(prefix="sample-runs-")
        cls.work = os.path.join(cls.root, "work")
        cls.gates = os.path.join(cls.root, "gates")
        os.makedirs(cls.gates)
        cli = os.path.join(cls.root, "fake-cli")
        with open(cli, "w") as f:
            f.write(FAKE_CLI % sys.executable)
        os.chmod(cli, 0o755)
        cls.hook = ThreadingHTTPServer(("127.0.0.1", free_port()), Hook)
        threading.Thread(target=cls.hook.serve_forever, daemon=True).start()
        cls.port = free_port()
        env = dict(os.environ, SAMPLE_E2E_GATES=cls.gates)
        cls.log = open(os.path.join(cls.root, "worker.log"), "w")
        cls.proc = subprocess.Popen(
            [sys.executable, "-B", WORKER, "--host", "127.0.0.1", "--port", str(cls.port), "--cli", cli,
             "--workdir", cls.work, "--webhook-url", "http://127.0.0.1:%d/hook" % cls.hook.server_address[1]],
            stdout=cls.log, stderr=subprocess.STDOUT, env=env)
        end = time.time() + 30
        while time.time() < end:
            try:
                if cls.get("/health")[0] == 200:
                    return
            except OSError:
                time.sleep(0.2)
        raise RuntimeError("the worker did not come up")

    @classmethod
    def tearDownClass(cls):
        cls.proc.terminate()
        try:
            cls.proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            cls.proc.kill()
        cls.log.close()
        cls.hook.shutdown()
        cls.hook.server_close()
        shutil.rmtree(cls.root, True)

    @classmethod
    def get(cls, path):
        c = http.client.HTTPConnection("127.0.0.1", cls.port, timeout=30)
        try:
            c.request("GET", path)
            r = c.getresponse()
            return r.status, r.read()
        finally:
            c.close()

    def post(self, job, runs, sample=None, project="Bracket"):
        b = "----sample-runs-e2e"
        fields = [("runs", runs), ("project", project)] + ([("sample", sample)] if sample is not None else [])
        body = b"".join(
            [("--%s\r\nContent-Disposition: form-data; name=\"step\"; filename=\"bracket.stl\"\r\n"
              "Content-Type: application/octet-stream\r\n\r\nsolid x\r\n" % b).encode(),
             ("--%s\r\nContent-Disposition: form-data; name=\"job\"; filename=\"job.json\"\r\n"
              "Content-Type: application/json\r\n\r\n%s\r\n" % (b, json.dumps(job))).encode()]
            + [("--%s\r\nContent-Disposition: form-data; name=\"%s\"\r\n\r\n%s\r\n" % (b, k, v)).encode()
               for k, v in fields]
            + [("--%s--\r\n" % b).encode()])
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
        try:
            c.request("POST", "/jobs", body, {"Content-Type": "multipart/form-data; boundary=%s" % b})
            r = c.getresponse()
            return r.status, json.loads(r.read() or b"{}")
        finally:
            c.close()

    def state(self, job_id):
        return json.loads(self.get("/jobs/" + job_id)[1]).get("state")

    def wait_done(self, job_id):
        end = time.time() + 30
        while time.time() < end:
            s = self.state(job_id)
            if s in ("done", "error", "cancelled"):
                self.assertEqual(s, "done", job_id)
                return
            time.sleep(0.05)
        self.fail("job %s did not end" % job_id)

    def run_job(self, job, runs, sample=None, project="Bracket"):
        status, doc = self.post(job, runs, sample, project)
        self.assertEqual(status, 202, doc)
        self.wait_done(doc["job_id"])
        return doc["job_id"]

    def folders(self, *parts):
        d = os.path.join(self.work, *parts)
        return sorted(os.listdir(d)) if os.path.isdir(d) else []

    def test_sample_jobs(self):
        # 1. a project's carve: its runs folder, and its notice
        project_job = self.run_job(carve("carve_path", "p1"), "PROJ")
        self.assertEqual(self.folders("runs", "PROJ"), ["p1"])
        # 2. the sample's carve: its own folder, apart from every project's runs
        self.run_job(carve("carve_path", "s1"), "SAMPLE", "1", "Sample bracket")
        self.assertEqual(self.folders("sample-runs", "SAMPLE"), ["s1"])
        self.assertEqual(self.folders("runs", "SAMPLE"), [])
        # 3. a redo keeps the carve it reads; the next done carve leaves only itself
        self.run_job(carve("carve_redo", "r1"), "SAMPLE", "1", "Sample bracket")
        self.assertEqual(self.folders("sample-runs", "SAMPLE"), ["r1", "s1"])
        self.run_job(carve("carve_path", "s2"), "SAMPLE", "1", "Sample bracket")
        self.assertEqual(self.folders("sample-runs", "SAMPLE"), ["s2"])
        self.assertEqual(self.folders("runs", "PROJ"), ["p1"])
        # 4. a carve that ends while a redo of the same sample waits behind it: nothing deleted until the next carve
        status, held = self.post(carve("carve_path", "hold3"), "SAMPLE", "1", "Sample bracket")
        self.assertEqual(status, 202, held)
        status, queued = self.post(carve("carve_finish", "f3"), "SAMPLE", "1", "Sample bracket")
        self.assertEqual(status, 202, queued)
        self.assertEqual(self.state(queued["job_id"]), "queued")
        open(os.path.join(self.gates, "hold3"), "w").close()
        self.wait_done(held["job_id"])
        self.wait_done(queued["job_id"])
        self.assertEqual(self.folders("sample-runs", "SAMPLE"), ["f3", "hold3", "s2"])
        self.run_job(carve("carve_path", "s4"), "SAMPLE", "1", "Sample bracket")
        self.assertEqual(self.folders("sample-runs", "SAMPLE"), ["s4"])
        # 5. refusals, before anything runs
        self.assertEqual(self.post({"mode": "minimize_plastic"}, "SAMPLE", "1")[0], 400)
        self.assertEqual(self.post(carve("carve_path", "s5"), "SAMPLE", "yes")[0], 400)
        self.assertEqual(self.post(carve("carve_path", "s6"), "SAMPLE", "")[0], 400)
        self.assertEqual(self.folders("sample-runs", "SAMPLE"), ["s4"])
        # the notices: the project's job only (each is posted off the run thread: give them a moment)
        end = time.time() + 5
        while time.time() < end and not Hook.got:
            time.sleep(0.05)
        time.sleep(1.0)
        self.assertEqual([(h.get("job"), h.get("state")) for h in Hook.got], [(project_job, "done")])


def sample_job(job_id, run, sample):
    job = w.Job(job_id, tmpdir=sample, out_dir=os.path.join(sample, run), cmd=["true"])
    job.sample = sample
    job.carve = {"run": run, "mode": "carve_path"}
    return job


def lock_free_elsewhere():
    """True when another thread could take the scheduler's lock now (so this thread does not hold it)."""
    got = []

    def probe():
        ok = w.SCHED.lock.acquire(blocking=False)
        if ok:
            w.SCHED.lock.release()
        got.append(ok)

    t = threading.Thread(target=probe)
    t.start()
    t.join()
    return got[0]


class SamplePruneLockTests(unittest.TestCase):

    def test_a_sample_job_sent_during_the_clean_up_keeps_its_run(self):
        # 6. The carve s2 has just ended done; s1 and r1 are older. While the clean-up lists the folder, the app sends
        # the next carve, s3; launched, it makes its run folder at once (as the CLI does). The send must wait for the
        # clean-up, and s3 must survive it.
        root = tempfile.mkdtemp(prefix="sample-prune-")
        sample = os.path.join(root, "SAMPLE")
        for name in ("s1", "r1", "s2"):
            os.makedirs(os.path.join(sample, name, "start0"))

        def launch(job):
            os.makedirs(os.path.join(sample, job.carve["run"], "start0"), exist_ok=True)

        saved = w.SCHED
        w.SCHED = w.Scheduler(max_concurrency=2, launcher=launch)
        held, sent, racer_waited = [], [], []
        ending = sample_job("c2", "s2", sample)
        w.SCHED.submit(ending)  # running, not yet done: the job whose end runs the clean-up
        racer = threading.Thread(target=lambda: (w.SCHED.submit(sample_job("c3", "s3", sample)), sent.append(1)))
        real_listdir, real_rmtree = os.listdir, shutil.rmtree

        def listdir(path):
            if path == sample and not racer_waited:
                racer.start()
                racer.join(timeout=1.0)  # without the lock, the send goes through here and s3 is listed
                racer_waited.append(racer.is_alive())
                held.append(not lock_free_elsewhere())
            return real_listdir(path)

        def rmtree(path, *a, **k):
            held.append(not lock_free_elsewhere())
            return real_rmtree(path, *a, **k)

        try:
            with mock.patch.object(w.os, "listdir", listdir), mock.patch.object(w.shutil, "rmtree", rmtree):
                w._prune_sample_runs(ending)
            racer.join(timeout=10)
            self.assertEqual(sorted(os.listdir(sample)), ["s2", "s3"])  # s3 kept its run folder
            self.assertEqual(racer_waited, [True])          # the send waited for the clean-up
            self.assertEqual(held, [True, True, True])       # the listing and both deletes under the lock
            self.assertEqual(sent, [1])                      # then it went through
        finally:
            w.SCHED = saved
            shutil.rmtree(root, True)


if __name__ == "__main__":
    unittest.main()
