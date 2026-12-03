# 09: A continuous Function runs and stops

**What to build:** A Function that operates continuously can be simulated at all: it completes the start
request once operation has begun, reports that it is running, and completes the stop request once it has
stopped. The dialect names this pattern and the pattern table describes it, but no row uses it, so the
running state and the stop exchange are never exercised.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Operations (activation-pattern table, the continuous
row).

**Blocked by:** 06 (Activations take real time, and the stages show it).

**Status:** ready-for-agent

- [ ] A Function configured with the continuous pattern completes the start request once operation has begun and reports the running state
- [ ] The stop request completes once operation has stopped, and the Function then reports armed if it stays armed and the inactive state otherwise
- [ ] A continuously operating Function reports no resource and does not draw on the shared pool
- [ ] A second start request while already running does not begin a second run
- [ ] The running state is kept renewed for as long as it lasts, whether or not the Client installed a rule
- [ ] Which row carries the continuous pattern is recorded in the interface control document
- [ ] Capture: the running state held for a measured interval, then the post-stop state after the stop request
