#!/usr/bin/env python3
"""v1-bridge-update-proof.sh with V1_PROBE=1: the same cases, QEMU's gdb
stub open, and when the bridge stops answering its line, where it is
before the proof ends: the CPU, who holds conn.c's lock and upd.c's, that
task's name and its stack.

Why: after the merge of 2026-12-23 (the serial number adopted under first,
into the remote update) the proof failed four times in seven, "the bridge
does not answer 'R'" (or 'O', or a network gone silent) at a start, not
the same one twice. Three samples. Two with the CPU idle (once conn.c's
lock held with the connection open, once both locks free and the PIC's
connection ended as it should). The third reads the registers: 51 bytes
wait in UART1's receive FIFO, its interrupt is raised and enabled
(INT_ST 0x101), the Ethernet's receive interrupt too, both locks free,
and the CPU sees none (mip 0) while a task sits in vPortYield, having
asked for the yield interrupt. The firmware waits for interrupts that
QEMU (esp_develop_9.0.0_20240606) no longer delivers, and is not
deadlocked. In that release's hw/riscv/esp32c3_intmatrix.c an interrupt
raised while another is on its way to the CPU is marked pending and looked
at again only when the guest writes mstatus or the threshold; the return
from an interrupt writes neither, so a bridge that then idles never sees
the tick, the UART or the Ethernet again. 9.2.2 looks again each time the
CPU takes an interrupt (target/riscv/esp_cpu.c), and the Containerfile
takes it since 2026-12-23. V1_QEMU=<the old release's binary> shows the
silence again.

    python3 v1_bridge_probe.py OUT HTTP_PORT VERSION_A VERSION_B

OUT also holds v1-bridge.elf, of the build that made the flash (build.sh
keeps it beside the image: another build's addresses are fiction).
"""
import runpy
import subprocess
import sys

OUT, PORT = sys.argv[1], int(sys.argv[2]) + 9
GDB = """target remote 127.0.0.1:%d
info registers pc ra sp
bt 6
echo \\n== conn.c: state, local, wrote, gen\\n
p 'conn.c'::state
p 'conn.c'::local
p 'conn.c'::wrote
p 'conn.c'::gen
echo \\n== upd.c's lock: free (1), holder, waiting\\n
set $p = (Queue_t*)'upd.c'::pic_lock
p $p->uxMessagesWaiting
p $p->u.xSemaphore.xMutexHolder
p $p->xTasksWaitingToReceive.uxNumberOfItems
echo \\n== conn.c's lock: free (1), holder, waiting\\n
set $q = (Queue_t*)'conn.c'::lock
p $q->uxMessagesWaiting
p $q->u.xSemaphore.xMutexHolder
p $q->xTasksWaitingToReceive.uxNumberOfItems
echo \\n== the line (UART1): INT_RAW, INT_ST, INT_ENA; STATUS (bytes waiting: the low 10 bits)\\n
x/3wx 0x60010004
x/wx 0x6001001c
echo \\n== the Ethernet (OpenCores): MODER, INT_SOURCE, INT_MASK\\n
x/3wx 0x600cd000
echo \\n== interrupts: mstatus, mie, mip, the core's threshold, FreeRTOS's nestings\\n
info registers mstatus mie mip
x/wx 0x600c2194
p port_uxCriticalNesting
p port_uxInterruptNesting
echo \\n== conn.c's lock's holder, if any, and where it waits\\n
set $h = (TCB_t*)$q->u.xSemaphore.xMutexHolder
if $h != 0
  p $h->pcTaskName
  set $f = (RvExcFrame*)$h->pxTopOfStack
  info symbol $f->mepc
  info symbol $f->ra
  set $pc = $f->mepc
  set $ra = $f->ra
  set $s0 = $f->s0
  set $sp = (long)$f + sizeof(RvExcFrame)
  bt 24
end
""" % PORT

popen = subprocess.Popen


def with_stub(args, *a, **k):
    if args and "qemu-system" in str(args[0]) and "--version" not in args:
        args = list(args) + ["-gdb", f"tcp:127.0.0.1:{PORT}"]
    return popen(args, *a, **k)


subprocess.Popen = with_stub
sys.path.insert(0, __file__.rsplit("/", 1)[0])
import v1_reborn_pic as P  # noqa: E402

stop = P.Bridge.stop


def probed(self):
    if sys._getframe(1).f_code.co_name == "cmd":       # the line went silent
        with open(f"{OUT}/probe.gdb", "w") as f:
            f.write(GDB)
        r = subprocess.run(["riscv32-esp-elf-gdb", "-batch", "-x", f"{OUT}/probe.gdb", f"{OUT}/v1-bridge.elf"],
                           capture_output=True, text=True, timeout=120)
        print(f"--- probe\n{r.stdout[-8000:]}\n{r.stderr[-1500:]}")
    stop(self)


P.Bridge.stop = probed
tool = __file__.rsplit("/", 1)[0] + "/v1_bridge_update_proof.py"
sys.argv = [tool] + sys.argv[1:]
runpy.run_path(tool, run_name="__main__")
