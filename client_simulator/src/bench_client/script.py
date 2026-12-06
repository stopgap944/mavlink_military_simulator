"""A key script with inline expectations.

One step per line: a key press, or the word `wait` - or nothing at all - for a
step that presses nothing and only lets the link deliver the next batch, then
`expect` and the assertions that step has to satisfy. A `#` starts a comment,
so a script can say what it is driving:

    # arm the release, then run it and watch it complete
    1
    T expect sent=ACTIVATE ack=ACCEPTED
    wait expect stage=EXECUTING
    expect stage=COMPLETED result=SUCCESS
    X expect cancelled

Assertions, all of which must hold for the step:

    sent=<OPERATION>     the step put that operation request on the wire
    cancelled            the step put a PAYLOAD_OPERATION_CANCEL on the wire
    nothing              the step put nothing on the wire
    quiet                no status came back for the step
    ack=<STAGE>          the acknowledgement carries that stage. The
                         acknowledgement is the first status under the
                         correlation key, which is why it is spelled out
                         separately from a stage report: the device answers
                         an inbound frame inline while a stage change waits
                         for its tick.
    stage=<STAGE>        a status for the run reached that stage
    result=<RESULT>      the last status for the run carries that result
    refusal=client       the run was refused and reads as caused by this Client
    refusal=device       the run was refused and reads as owed by the device

The first step with an unmet assertion stops the run, and the exit status is
non-zero so a regression cannot hide in a log. A link that delivered nothing
is a failure of the same kind: a replay over a silent Bench link proves
nothing.
"""
from collections import namedtuple

from bench_client import mavlink_military as mav
from bench_client import session
from bench_client.operations import operation_name, refusal_owner

Step = namedtuple("Step", ("key", "expectations"))

_STATUS_KIND = "PAYLOAD_OPERATION_STATUS"


def parse(line):
    """One script line into a step, or None for a blank or comment line."""
    text = line.split("#", 1)[0].strip()
    if not text:
        return None
    words = text.split()
    key = session.WAIT
    if words[0] == "expect":
        pass
    elif words[0] == "wait":
        words = words[1:]
    else:
        key = words[0]
        words = words[1:]
    if words and words[0] == "expect":
        words = words[1:]
    return Step(key, tuple(words))


def load(text):
    return [step for step in (parse(line) for line in text.splitlines())
            if step is not None]


def _kinds(frames):
    parser = mav.MAVLink(None, srcSystem=0, srcComponent=0)
    decoded = []
    for frame in frames:
        decoded.extend(parser.parse_buffer(bytes(frame)) or [])
    return decoded


def _status_count(exchanges):
    return sum(len(exchange.statuses) for exchange in exchanges.entries)


class Checker:
    """Checks one step's assertions once that step has had its turn on the
    link, and stops the run at the first step that fails."""

    def __init__(self, steps, out):
        self.steps = steps
        self.out = out
        self.index = -1
        self.frames_sent = 0
        self.statuses_seen = 0

    def __call__(self, key, sent, exchanges):
        self.index += 1
        step = self.steps[self.index]
        new_frames = sent[self.frames_sent:]
        self.frames_sent = len(sent)
        statuses = exchanges.entries[-1].statuses if exchanges.entries else []
        quiet = _status_count(exchanges) == self.statuses_seen
        self.statuses_seen = _status_count(exchanges)
        unmet = [problem for problem in (
            self._check(assertion, new_frames, statuses, quiet)
            for assertion in step.expectations) if problem]
        if unmet:
            self.out.write("script step %d unmet: %s\n"
                           % (self.index + 1, "; ".join(unmet)))
            return False
        return True

    def _check(self, assertion, new_frames, statuses, quiet):
        name, _, wanted = assertion.partition("=")
        if name == "sent":
            return None if any(
                m.get_type() == "PAYLOAD_OPERATION_REQUEST"
                and operation_name(m.operation) == wanted
                for m in _kinds(new_frames)) else (
                    "expected sent=%s, it did not go out" % wanted)
        if name == "cancelled":
            return None if any(m.get_type() == "PAYLOAD_OPERATION_CANCEL"
                               for m in _kinds(new_frames)) else (
                                   "expected cancelled, it did not go out")
        if name == "nothing":
            return None if not new_frames else (
                "expected nothing sent, %d frame(s) went out"
                % len(new_frames))
        if name == "quiet":
            return None if quiet else "expected quiet, a status came back"
        if not statuses:
            return "expected %s, the run has no status yet" % assertion
        if name == "ack":
            return None if statuses[0].stage == wanted else (
                "expected ack=%s, saw %s" % (wanted, statuses[0].stage))
        if name == "stage":
            return None if any(s.stage == wanted for s in statuses) else (
                "expected stage=%s, saw %s"
                % (wanted, ", ".join(s.stage for s in statuses)))
        if name == "result":
            return None if statuses[-1].result == wanted else (
                "expected result=%s, saw %s" % (wanted, statuses[-1].result))
        if name == "refusal":
            owners = {refusal_owner(s.result_code) for s in statuses}
            return None if wanted in owners else (
                "expected refusal=%s, saw %s"
                % (wanted, ", ".join(sorted(s.result for s in statuses))))
        return "unknown expectation '%s'" % assertion


def run(link, lines, clock=None, out=None, run_dir=None,
        sys_id=session.DEFAULT_SYS_ID, comp_id=session.DEFAULT_COMP_ID,
        interface=None, commentary=None,
        session_id=session.DEFAULT_SESSION_ID):
    """Run one key script through the session seam and hand back its result.

    A replay proves something only if the Bench link answered: a run whose
    every expectation held over a link that delivered nothing is a failure,
    not a pass.
    """
    script_text = lines if isinstance(lines, str) else "\n".join(lines)
    steps = load(script_text)
    checker = Checker(steps, out)
    result = session.run(link=link, keys=[step.key for step in steps],
                         clock=clock, out=out, run_dir=run_dir,
                         sys_id=sys_id, comp_id=comp_id, interface=interface,
                         observe=checker, commentary=commentary,
                         session_id=session_id)
    if result.silent:
        out.write("script run not proved: nothing arrived on the Bench "
                  "link\n")
        if result.exit_status == 0:
            return result._replace(exit_status=1)
    return result
