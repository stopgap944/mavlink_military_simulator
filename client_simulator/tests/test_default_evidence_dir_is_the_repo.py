"""A default run directory lands on the evidence convention, wherever the
Client was started from.

A relative default wrote the records beside the working directory, so a run
started from `client_simulator/` grew a second `docs/evidence/client-sim` inside
the client and none of it got committed as evidence.
"""
import os
import shutil
import tempfile
import unittest

from bench_client import recording
from bench_client.recording import Recorder


class EvidenceRoot(unittest.TestCase):
    def test_the_root_is_the_repository_evidence_convention(self):
        root = recording.evidence_root()
        self.assertTrue(os.path.isabs(root))
        self.assertTrue(root.endswith(os.path.join("docs", "evidence",
                                                   "client-sim")), root)

    def test_a_default_run_dir_does_not_follow_the_working_directory(self):
        previous = os.getcwd()
        with tempfile.TemporaryDirectory() as elsewhere:
            try:
                os.chdir(elsewhere)
                rec = Recorder(run_dir=None, clock=lambda: 0)
            finally:
                os.chdir(previous)
            try:
                self.assertTrue(os.path.abspath(rec.path).startswith(
                    recording.evidence_root()), rec.path)
                self.assertFalse(os.path.exists(
                    os.path.join(elsewhere, "docs")),
                    "the run wrote its records into the working directory")
            finally:
                close = getattr(rec, "close", None)
                if close is not None:
                    close()
                shutil.rmtree(rec.path, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()
