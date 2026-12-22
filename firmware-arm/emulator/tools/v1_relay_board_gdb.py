"""The relay's light and button, watched from outside the image that will
be flashed (v1-relay-board-proof.sh): run by Espressif's gdb on its QEMU
for the ESP32-C3, one board's image at a time.

    BOARD=xiao riscv32-esp-elf-gdb -batch -x v1_relay_board_gdb.py v1-relay-xiao.elf

That QEMU has no radio and no SAR ADC (the Wi-Fi's calibration, run before
app_main, waits for it for ever: seen under this gdb, 2026-12-22), and
no USB-Serial-JTAG, which is the relay's console. So, and it is all this
script changes in the image's run:
  - adc2_init_code_calibration returns at once;
  - app_main is not run (it starts the Wi-Fi); the panel task -- the light
    and the BOOT button, the only code a board changes -- is created from
    here, as app_main creates it but for its priority;
  - the pin BOOT is read on answers what this script says (QEMU's reads 0,
    a button held for ever), and what a press asks for (setup_cell,
    rabbit_start, forget) is noted and returned from, not run: it is radio;
  - the state the light shows (house joined, rabbit here, set-up cell,
    set-up running) is written into the relay's own variables;
  - `status` is called as the USB task calls it, and its line read in
    stdout's buffer, where it stays after it is sent. That buffer is 128
    bytes and the line is longer: for these calls stdout is given the
    relay's (empty) set-up log as its buffer, then its own back.
Read, never changed: every argument of every GPIO call.

Prints "ok <case>: ..." lines, or "FAIL ..." and leaves with 1.
"""
import os

import gdb

BOARD = os.environ["BOARD"]
LED = {"supermini": 8, "xiao": 10}[BOARD]
BOOT = 9
# (the relay's variables, the light at tick t of ten, the words)
STATES = [
    ("no house network",        dict(s_sta_up=0, stations=0, s_setup=0, s_rabbit_run=0), lambda t: t % 2 == 0),
    ("house joined, no rabbit", dict(s_sta_up=1, stations=0, s_setup=0, s_rabbit_run=0), lambda t: t == 0),
    ("rabbit here",             dict(s_sta_up=1, stations=1, s_setup=0, s_rabbit_run=0), lambda t: True),
    ("set-up cell up",          dict(s_sta_up=1, stations=0, s_setup=1, s_rabbit_run=0), lambda t: t in (0, 2)),
    ("setting the rabbit up",   dict(s_sta_up=1, stations=0, s_setup=1, s_rabbit_run=1), lambda t: t < 8),
]


def x(cmd):
    return gdb.execute(cmd, to_string=True)


def reg(name):
    return int(gdb.parse_and_eval("$" + name))


def fail(what):
    print("FAIL", what, flush=True)
    gdb.execute("kill")
    gdb.execute("quit 1")


def state(v):
    x("set var s_sta_up = %d" % v["s_sta_up"])
    x("set var s_guard.stations = %d" % v["stations"])
    x("set var s_setup = %d" % v["s_setup"])
    # far away: the set-up cell's ten minutes must not end under the proof
    x("set var s_setup_until = 0x7fffffff")
    x("set var s_rabbit_run = %d" % v["s_rabbit_run"])


class Panel:
    """Runs the image from one stop to the next and notes what it did."""

    def __init__(self):
        self.boot = 1                   # BOOT not pressed
        self.levels, self.pins, self.asked = [], [], []

    def run(self, ticks):
        """Until the light has been set `ticks` more times."""
        want = len(self.levels) + ticks
        while len(self.levels) < want:
            x("continue")
            f = gdb.selected_frame().name()
            if f == "gpio_set_level":
                self.pins.append(("set", reg("a0")))
                self.levels.append(reg("a1"))
            elif f == "gpio_get_level":
                self.pins.append(("get", reg("a0")))
                x("return (int)%d" % self.boot)
            elif f in ("gpio_reset_pin", "gpio_set_direction", "gpio_pullup_en"):
                self.pins.append((f[5:], reg("a0"), reg("a1")))
            elif f == "setup_cell":
                self.asked.append("setup_cell(%d, %d)" % (reg("a0"), reg("a1")))
                x("return")
            elif f == "rabbit_start":
                self.asked.append("rabbit_start")
                x("return (bool)1")
            elif f == "forget":
                self.asked.append("forget")
                x("return")
            else:
                fail("stopped in %s" % f)


x("set pagination off")
x("set confirm off")
x("maint set target-async off")
x("target remote 127.0.0.1:%s" % os.environ.get("GDB_PORT", "3333"))
x("break adc2_init_code_calibration")
x("break app_main")
x("continue")
if gdb.selected_frame().name() != "adc2_init_code_calibration":
    fail("the Wi-Fi's ADC calibration was not met before app_main: this script's premise is gone")
x("return")
x("continue")
if gdb.selected_frame().name() != "app_main":
    fail("app_main not reached")
print("ok boot: the %s image starts on QEMU's ESP32-C3 and reaches app_main" % BOARD, flush=True)
x("delete")

# --- status, in each state, as the USB task's "status" calls it -------------
buf = "s_rabbit_log"
size = int(gdb.parse_and_eval("sizeof(s_rabbit_log)"))
out = "__getreent()->_stdout"
own = (int(gdb.parse_and_eval("(unsigned)%s->_bf._base" % out)), int(gdb.parse_and_eval("%s->_bf._size" % out)))


def stdout_buffer(base, n):
    """newlib's line-buffered FILE: its buffer, empty."""
    x("set var %s->_bf._base = (unsigned char *)%d" % (out, base))
    x("set var %s->_p = (unsigned char *)%d" % (out, base))
    x("set var %s->_bf._size = %d" % (out, n))
    x("set var %s->_lbfsize = -%d" % (out, n))
    x("set var %s->_w = 0" % out)


if int(gdb.parse_and_eval("%s->_lbfsize" % out)) != -own[1] or int(gdb.parse_and_eval("%s->_w" % out)) != 0:
    fail("stdout is not line-buffered as this script expects")
buf_at = int(gdb.parse_and_eval("(unsigned)&%s[0]" % buf))
stdout_buffer(buf_at, size)
said = []
for words, v, _ in STATES:
    state(v)
    gdb.selected_inferior().write_memory(buf_at, bytes(size))
    x("call status_line()")
    line = gdb.parse_and_eval("(char *)%s" % buf).string(errors="replace")
    if line.count("\n") != 1 or not line.endswith("\n"):
        fail("status did not say one whole line: %r" % line)
    line = line.strip()
    said.append(line)
    if not line.startswith("relay ") or " up " not in line:
        fail("status said %r" % line)
    if BOARD == "xiao":
        if not line.endswith(", no light on a xiao: " + words):
            fail("status in the state '%s' said %r" % (words, line))
    elif "light" in line or not line.rstrip("s ").split(" up ")[-1].isdigit():
        fail("the SuperMini's status is not what it was: %r" % line)
print("   status:", said[1], flush=True)
print("ok status: " + ("the five states said in words at the end of the status line" if BOARD == "xiao"
                       else "the status line ends as before (\"up N s\"), nothing about a light"), flush=True)
stdout_buffer(*own)
gdb.selected_inferior().write_memory(buf_at, bytes(size))

# --- the panel task, created as app_main creates it --------------------------
state(STATES[0][1])
x("set var s_setup_until = 0")
# Created below the main task (app_main gives it 3), so that it does not
# run before this script watches the pins: nothing else is running here
# for its priority to matter.
if "1" not in x("print (int)xTaskCreatePinnedToCore(panel_task, 0, 3072, 0, 0, 0, 0)").split("=")[-1]:
    fail("the panel task was not created")
x("return")                              # out of app_main: no Wi-Fi here
for f in ("gpio_reset_pin", "gpio_set_direction", "gpio_pullup_en", "gpio_set_level", "gpio_get_level",
          "setup_cell", "rabbit_start", "forget", "abort", "panic_abort"):
    x("break " + f)
p = Panel()

for words, v, lit in STATES:
    state(v)
    p.run(2)                             # the tick under way when the state changed
    n = len(p.levels)
    p.run(30)
    got = [lv == 0 for lv in p.levels[n:]]          # lit low
    if not any(all(got[i] == lit((i + ph) % 10) for i in range(30)) for ph in range(10)):
        fail("%s: lit %s" % (words, "".join("#" if g else "." for g in got)))
    print("   %-24s %s" % (words, "".join("#" if g else "." for g in got)), flush=True)
print("ok blinks: the five states light as the SuperMini's always did (3 s of each, a tick is 100 ms)", flush=True)

sets = {pin for kind, pin, *_ in p.pins if kind == "set"}
gets = {pin for kind, pin, *_ in p.pins if kind == "get"}
init = [e for e in p.pins if e[0] in ("reset_pin", "set_direction", "pullup_en")]
# In order: each pin reset, then its direction (gpio_mode_t: 1 input, 2
# output); BOOT pulled up last (gpio_reset_pin pulls its pin up by itself).
steps = [e[:3] if e[0] == "set_direction" else e[:2] for e in init if e[0] != "pullup_en"]
pulled = [e[1] for e in init if e[0] == "pullup_en"]
want = [("reset_pin", LED), ("set_direction", LED, 2), ("reset_pin", BOOT), ("set_direction", BOOT, 1)]
touched = {e[1] for e in p.pins}
if sets != {LED} or gets != {BOOT} or steps != want or pulled[-1:] != [BOOT] or touched != {LED, BOOT}:
    fail("pins: set %s, read %s, prepared %s" % (sorted(sets), sorted(gets), init))
print("ok pins: the light is GPIO%d, an output, and no other pin is touched (%d writes); BOOT is read on GPIO%d, "
      "an input pulled up" % (LED, len(p.levels), BOOT), flush=True)

# --- BOOT ---------------------------------------------------------------------
state(STATES[1][1])
p.run(3)
p.boot = 0; p.run(3); p.boot = 1; p.run(3)
if p.asked != ["setup_cell(1, 600000)"]:
    fail("a short press asked for %s" % p.asked)
state(STATES[3][1])
p.asked = []
p.boot = 0; p.run(3); p.boot = 1; p.run(3)
if p.asked != ["rabbit_start"]:
    fail("a short press with the set-up cell up asked for %s" % p.asked)
state(STATES[1][1])
p.asked = []
p.boot = 0; p.run(40); p.boot = 1; p.run(3)
if p.asked != ["forget"]:
    fail("BOOT held 4 s asked for %s" % p.asked)
print("ok boot-button: a short press asks for the set-up cell for ten minutes, another for the rabbit's "
      "set-up; held 3 s, the rabbit is forgotten, once", flush=True)
print("done %s" % BOARD, flush=True)
gdb.execute("kill")
