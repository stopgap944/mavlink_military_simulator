# Nucleo MAVLink-over-usart2 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Move the Nucleo-F103RB's MAVLink transport from `usart1` to `usart2` (the ST-Link virtual COM port), so a single USB cable delivers MAVLink exactly like it already does on Teensy.

**Architecture:** Change one devicetree alias target and add one board-specific Kconfig fragment that silences Zephyr's console on the same UART. No application code changes — the `mavlink-uart` alias abstraction already makes `src/main.c` transport-agnostic.

**Tech Stack:** Zephyr RTOS devicetree overlays and Kconfig fragments (`west build -b <board>`).

## Global Constraints

- `mavlink-uart` alias must resolve to `usart2` on Nucleo-F103RB, at its board-default baud (115200) — no baud override needed or wanted.
- Zephyr's console must be fully silenced on Nucleo (`CONFIG_UART_CONSOLE=n`, `CONFIG_BOOT_BANNER=n`) so no non-MAVLink bytes reach that wire.
- `usart1` is no longer used for anything by this firmware — remove its now-dead override from the overlay rather than leaving it.
- Teensy must be completely unaffected: no changes to `boards/teensy40.overlay`, `boards/teensy40.conf`, or any file it depends on.
- No changes to `src/main.c`, `src/esad_state.c`, `src/esad_state.h`, or `CMakeLists.txt`.
- Both `west build -b teensy40 . --pristine` and `west build -b nucleo_f103rb . --pristine` must succeed after this change.

---

## Task 1: Move Nucleo's MAVLink link to usart2

**Files:**
- Modify: `boards/nucleo_f103rb.overlay`
- Create: `boards/nucleo_f103rb.conf`

**Interfaces:**
- Produces: `DT_ALIAS(mavlink_uart)` on Nucleo now resolves to `usart2` instead of `usart1`. `src/main.c`'s existing `DEVICE_DT_GET(DT_ALIAS(mavlink_uart))` call (unchanged) picks this up automatically — no other task or file depends on anything new here.

- [ ] **Step 1: Repoint the `mavlink-uart` alias and drop the dead usart1 override**

Replace the full contents of `boards/nucleo_f103rb.overlay` (currently):

```dts
&usart1 {
    current-speed = <57600>;
};

/ {
    aliases {
        mavlink-uart = &usart1;
    };
};
```

with:

```dts
/ {
    aliases {
        mavlink-uart = &usart2;
    };
};
```

(No `&usart2 { ... };` node override is needed — the board's stock
`nucleo_f103rb.dts` already sets `usart2` to `status = "okay"` at 115200
baud with its pinctrl configured; this file only needs to add the alias.)

- [ ] **Step 2: Silence Zephyr's console on usart2**

Create `boards/nucleo_f103rb.conf`:

```conf
CONFIG_UART_CONSOLE=n
CONFIG_BOOT_BANNER=n
```

- [ ] **Step 3: Build both boards**

```bash
source /Users/user/zephyrproject/.venv/bin/activate
export ZEPHYR_BASE=/Users/user/zephyrproject/zephyr
cd /Users/user/Documents/evan_projects/teensy_mavlink
west build -b nucleo_f103rb . --pristine
west build -b teensy40 . --pristine
```

Expected: both succeed. Nucleo's build no longer references `usart1` at
all (the old override is gone); Teensy's build is untouched by this task
(no files it depends on were modified) and should produce identical output
to before.

- [ ] **Step 4: Commit**

```bash
git add boards/nucleo_f103rb.overlay boards/nucleo_f103rb.conf
git commit -m "fix: route Nucleo MAVLink over usart2 for one-cable USB parity with Teensy"
```

---

## Final acceptance

- `west build -b nucleo_f103rb . --pristine` and
  `west build -b teensy40 . --pristine` both succeed.
- `tests/test_esad_state.c` still passes unmodified (untouched by this
  plan):
  ```bash
  cc -I lib/generated/include -I src -o /tmp/test_esad_state tests/test_esad_state.c src/esad_state.c && /tmp/test_esad_state
  ```
  Expected: `ALL TESTS PASSED`.
- `git diff <base> -- src/ boards/teensy40.overlay boards/teensy40.conf CMakeLists.txt` is empty except for the two Nucleo files touched in Task 1.
