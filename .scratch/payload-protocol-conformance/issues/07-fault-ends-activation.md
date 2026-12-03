# 07: A fault can end an Activation

**What to build:** An Activation that is running when the payload's own checks find a fault ends as a
failure rather than finishing successfully, which is the only way a failed Activation can be told apart
from a successful one. Before this ticket a fault could only refuse operations that had not started.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Operations ("One that a fault ends reports FAILED
with FAULT").

**Blocked by:** 06 (Activations take real time, and the stages show it).

**Status:** ready-for-agent

- [ ] A fault raised while an Activation is running ends that Activation with stage FAILED and result FAULT
- [ ] The state report that follows the failure carries the fault's health reading
- [ ] The Unit spent at the start of the interval is not returned by the failure
- [ ] Operations requested afterwards are refused while the Fail-safe holds, exactly as they are today
- [ ] A fault raised between Activations does not fabricate a failure for a request that already completed
- [ ] Capture: an Activation ended FAILED with FAULT on the wire
