"""Recording: one output directory per run, stamped at start.

Two files. events.jsonl holds raw observations only - host microsecond
stamp, direction, message kind, decoded fields, the key press that caused it
where one did, and the raw frame hex. metrics.jsonl holds the computed
numbers, so re-interpreting a metric never invalidates the raw capture.
"""
import datetime
import json
import os

def _repo_root(start=None):
    """The repository this Client was checked out into, found from the package.

    An installed package has no tree above it to walk, and then a run lands
    beside the working directory as it always has.
    """
    current = os.path.abspath(start or os.path.dirname(__file__))
    while True:
        # exists, not isdir: a linked worktree's .git is a file.
        if os.path.exists(os.path.join(current, ".git")):
            return current
        parent = os.path.dirname(current)
        if parent == current:
            return os.getcwd()
        current = parent


def evidence_root():
    """Where a run with no `--run-dir` is stamped, wherever it was started."""
    return os.path.join(_repo_root(), "docs", "evidence", "client-sim")


def stamp_usec(usec):
    return datetime.datetime.fromtimestamp(
        usec / 1e6, datetime.timezone.utc
    ).strftime("%Y-%m-%dT%H-%M-%SZ")


class Recorder:
    """Writes the event and metrics rows for one run.

    run_dir None puts the run under the repository's evidence convention,
    found from the package rather than the working directory, so a run worth
    keeping becomes evidence by being committed; pass a directory to override.
    """

    def __init__(self, run_dir=None, clock=None):
        clock = clock or (lambda: 0)
        if run_dir is None:
            run_dir = os.path.join(evidence_root(), stamp_usec(clock()))
        self.path = str(run_dir)
        os.makedirs(self.path, exist_ok=True)
        self._clock = clock
        self._seq = 0
        self._events = open(os.path.join(self.path, "events.jsonl"), "w")
        self._metrics = open(os.path.join(self.path, "metrics.jsonl"), "w")

    def event(self, direction, msg=None, frame=b"", key=None, kind=None):
        self._seq += 1
        fields = None
        if msg is not None:
            fields = msg.to_dict()
            fields.pop("mavpackettype", None)
        if kind is None and msg is not None:
            kind = msg.get_type()
        row = {
            "seq": self._seq,
            "t_usec": self._clock(),
            "dir": direction,
            "msg": kind,
            "key": key,
            "fields": fields,
            "hex": bytes(frame).hex(),
        }
        self._events.write(json.dumps(row, default=str) + "\n")

    def metric(self, row):
        self._metrics.write(json.dumps(row, default=str) + "\n")

    def close(self):
        self._events.close()
        self._metrics.close()
