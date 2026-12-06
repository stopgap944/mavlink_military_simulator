"""The offline self-check: `--check` with nothing attached. It proves encode
and decode, the discovery ladder, the key map, the clock math and the record
format without opening a Bench link, so it runs on a machine with no board and
in a fresh worktree.
"""
import io
import os
import tempfile
import unittest

from bench_client import selfcheck


def check_run(**kwargs):
    out = io.StringIO()
    problems = selfcheck.run(out, **kwargs)
    return problems, out.getvalue()


class AnOfflineSelfCheck(unittest.TestCase):
    def setUp(self):
        self.problems, self.out = check_run()

    def test_it_passes_with_no_board_attached(self):
        self.assertEqual(self.problems, [])
        self.assertIn("== self-check passed", self.out)

    def test_it_says_it_needed_no_link(self):
        self.assertIn("no Bench link", self.out)

    def test_every_area_it_covers_is_reported(self):
        for area in ("encode", "decode", "discovery ladder", "key map",
                     "clock", "record"):
            self.assertIn(area, self.out)

    def test_the_claims_are_counted_the_way_a_capture_counts_them(self):
        self.assertRegex(self.out,
                         r"== self-check passed: \d+ claims, 0 failures")

    def test_it_writes_no_run_directory_where_it_was_not_asked(self):
        previous = os.getcwd()
        with tempfile.TemporaryDirectory() as tmp:
            os.chdir(tmp)
            try:
                self.assertEqual(selfcheck.run(io.StringIO()), [])
                self.assertFalse(os.path.exists(os.path.join(tmp, "docs")))
            finally:
                os.chdir(previous)

    def test_it_uses_the_run_directory_it_was_given(self):
        with tempfile.TemporaryDirectory() as tmp:
            records = os.path.join(tmp, "records")
            problems, _out = check_run(run_dir=records)
            self.assertEqual(problems, [])
            for name in ("events.jsonl", "metrics.jsonl"):
                self.assertTrue(os.path.exists(os.path.join(records, name)))


class AFailedSelfCheck(unittest.TestCase):
    def setUp(self):
        def broken(claims, run_dir):
            raise selfcheck.SelfCheckFail(
                "clock", "the offset came out the other way round")

        self.problems, self.out = check_run(checks=[broken])

    def test_a_broken_claim_is_returned(self):
        self.assertEqual(len(self.problems), 1)
        self.assertIn("clock", self.problems[0])

    def test_a_broken_claim_is_named_where_it_was_made(self):
        self.assertIn("== self-check FAILED", self.out)
        self.assertIn("other way round", self.out)


if __name__ == "__main__":
    unittest.main()
