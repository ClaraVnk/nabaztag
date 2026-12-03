#!/usr/bin/env python3
"""Make QEMU mini2440 boot a kernel itself, as a Karotz's locked bootloader
does: ATAGs, a machine number, no U-Boot (2026-11-22).

The machine only ever copied -kernel to RAM and jumped to a U-Boot it
expected in its NAND (an empty one: "Trying to execute code outside RAM or
ROM at 0x34000000"). With -kernel and no u-boot.bin beside it, this hands the
kernel to QEMU's own ARM loader instead, with the machine number from
MINI2440_MACH (default 1999, the mini2440; the Karotz's board is 1912).
"""
import sys
from pathlib import Path

p = Path(sys.argv[1] if len(sys.argv) > 1 else "hw/mini2440.c")
s = p.read_text()
if "MINI2440_MACH" in s:
    sys.exit(0)
if '#include "arm-misc.h"' not in s:
    s = s.replace('#include "', '#include "arm-misc.h"\n#include "', 1)
old = "    mini2440_reset(mini);\n}\n"
assert s.count(old) == 1, "mini2440_init's end not found"
new = """    mini2440_reset(mini);

    if (kernel_filename && access("mini2440/u-boot.bin", R_OK) && access("u-boot.bin", R_OK)) {
        static struct arm_boot_info binfo;
        const char *mach = getenv("MINI2440_MACH");
        binfo.ram_size = mini->ram;
        binfo.kernel_filename = kernel_filename;
        binfo.kernel_cmdline = kernel_cmdline;
        binfo.initrd_filename = initrd_filename;
        binfo.loader_start = S3C_RAM_BASE;
        binfo.board_id = mach ? atoi(mach) : 1999;
        mini->kernel = NULL;
        mini2440_printf("direct boot, machine %d\\n", binfo.board_id);
        /* boot_info set first: arm_load_kernel then registers no reset of
           its own, whose cpu_reset would send the CPU to 0 (this QEMU's
           loader never sets the PC for Linux; the board does, below) */
        mini->cpu->env->boot_info = &binfo;
        arm_load_kernel(mini->cpu->env, &binfo);
        mini->cpu->env->regs[15] = binfo.loader_start;
        /* and at power-up too: the board reset above ran before
           mini2440_direct was set */
        stl_phys(0x53000000, 0);
    }
}
"""
s = s.replace(old, new, 1)
# The machine's own reset ran after QEMU's loader and sent the CPU back to
# the (empty) U-Boot: in direct boot, it leaves the CPU alone.
r_old = "static void mini2440_reset(void *opaque)\n{\n"
assert s.count(r_old) == 1, "mini2440_reset not found"
s = s.replace(r_old, "static int mini2440_direct;\n\n" + r_old
              + "    if (mini2440_direct) {\n        ((struct mini2440_board_s *) opaque)->cpu->env->regs[15] = S3C_RAM_BASE;\n        /* the watchdog is on at power-up (WTCON 0x8021) and a bootloader\n           turns it off before Linux: without one, it reset the board\n           in the middle of the decompression (2026-11-22) */\n        stl_phys(0x53000000, 0);\n        return;\n    }\n", 1)
s = s.replace("        mini->kernel = NULL;\n",
              "        mini->kernel = NULL;\n        mini2440_direct = 1;\n", 1)
p.write_text(s)

# The initrd went to RAM + 8 MiB, where a 6.1 zImage's decompressor copies
# itself (it ran at 0x3070xxxx): the cramfs was overwritten before the kernel
# read it ("RAMDISK: Couldn't find valid RAM disk image", 2026-11-22).
# 16 MiB is clear of it on the 64 MiB board.
b = p.parent / "arm_boot.c"
t = b.read_text()
if "0x00800000" in t:
    b.write_text(t.replace("#define INITRD_LOAD_ADDR 0x00800000", "#define INITRD_LOAD_ADDR 0x01000000"))

# The Karotz's own NAND: 256 MiB of 512-byte pages, Samsung id 71, which
# QEMU's nand.c knows but the board never picks. MINI2440_NAND_CID=0x71 and
# a -mtdblock file of 524288 pages of 528 bytes (data and OOB, as nanddump
# -o writes them) give the kernel Gengar's flash as it is (2026-11-22, the
# measure key's mtd5-oob.bin and mtd6-oob.bin: step 3 on a real /usr).
n_old = "    mini->nand = nand_init(NAND_MFR_SAMSUNG, nand_cid);\n"
s = p.read_text()
if "MINI2440_NAND_CID" not in s:
    assert s.count(n_old) == 1, "nand_init not found"
    s = s.replace(n_old, '    if (getenv("MINI2440_NAND_CID"))\n'
                         '        nand_cid = strtol(getenv("MINI2440_NAND_CID"), NULL, 0);\n' + n_old, 1)
    p.write_text(s)

# The clocks a Karotz's bootloader leaves: core 405 MHz, memory (HCLK)
# 135 MHz, peripherals 67.5 MHz (Gengar's 2.6.32 boot log, 2026-11-22):
# MPLLCON 0x7f021 from the 12 MHz crystal, CLKDIVN 7. QEMU's reset values
# gave HCLK 240 MHz, at which 6.1's NAND driver found no timing for the
# board's 20 ns ("cannot get suitable timings").
s = p.read_text()
w_old = "stl_phys(0x53000000, 0);"
if "0x4c000014" not in s:
    assert s.count(w_old) == 2, "the watchdog writes"
    s = s.replace(w_old, w_old + " stl_phys(0x4c000004, 0x7f021); stl_phys(0x4c000014, 7);")
    p.write_text(s)

# A 2 KiB-page chip above 128 MiB (Gengar's Hynix 0xDA, 131072 pages) takes a
# third row address byte, five in all. nand.c ran the read at the fourth and
# kept the address in 32 bits: every page past 65535 read as the page 65536
# below it, and Gengar's /usr mounted with half its directories (2026-11-23,
# nand-compare.sh: mtd7, at page 130688, read back wrong). Wait for the fifth
# byte when the chip is that big, and hold the address in 64 bits.
nd = p.parent / "nand.c"
t = nd.read_text()
if "row3" not in t:
    pairs = [
        ("    uint32_t cmd, addr;\n", "    uint32_t cmd;\n    uint64_t addr;  /* row3: five address bytes */\n"),
        ("void (*blk_load)(NANDFlashState *s, uint32_t addr, int offset);",
         "void (*blk_load)(NANDFlashState *s, uint64_t addr, int offset);"),
        ("        s->addr |= value << (s->addrlen * 8);\n",
         "        s->addr |= (uint64_t) value << (s->addrlen * 8);\n"),
        ("               s->addrlen == 4 && (\n",
         "               s->addrlen == (s->pages > 65536 ? 5 : 4) && (\n"),
        ("                uint32_t addr, int offset)", "                uint64_t addr, int offset)"),
    ]
    for old, new in pairs:
        assert t.count(old) == 1, old
        t = t.replace(old, new)
    nd.write_text(t)

# The status register never said ready: bit 6 (NAND_STATUS_READY to Linux,
# named BUSY here) stayed 0, and 6.1's nand_wait warned at every operation,
# a stack trace on the console each time; Gengar's /usr took longer to mount
# than the five minutes given (2026-11-23, real-boot.sh). Nothing here is
# ever busy, so the status always says ready.
nd = p.parent / "nand.c"
t = nd.read_text()
st_old = "        s->io[0] = s->status;\n"
if "always ready" not in t:
    assert t.count(st_old) == 1, "READSTATUS"
    t = t.replace(st_old, "        s->io[0] = s->status | NAND_IOSTATUS_BUSY;  /* bit 6 = ready: always ready */\n")
    nd.write_text(t)

# The ARM920T's pipeline, for kexec only (QEMU_ARM920_PIPELINE=1): Linux
# 2.6.32's cpu_arm920_reset turns the MMU off and its next instruction,
# `mov pc, r0`, is already fetched on the real CPU; QEMU fetches it again at
# its virtual address, 0xc0..., with no MMU, and stops ("Trying to execute
# code outside RAM", karotz/kexec/kexec-proof.sh, 2026-11-23). With the
# variable set, a kernel address read with the MMU off is the RAM it maps
# (0xc0000000 -> 0x30000000), as that prefetch makes it on the board.
hp = p.parent.parent / "target-arm" / "helper.c"
h = hp.read_text()
h_old = """    if ((env->cp15.c1_sys & 1) == 0) {
        /* MMU/MPU disabled.  */
        *phys_ptr = address;
"""
if "QEMU_ARM920_PIPELINE" not in h:
    assert h.count(h_old) == 1, "get_phys_addr's MMU-off branch"
    h = h.replace(h_old, h_old + """        {
            static int pipeline = -1;
            if (pipeline < 0)
                pipeline = getenv("QEMU_ARM920_PIPELINE") != NULL;
            if (pipeline && address >= 0xc0000000 && address < 0xc4000000)
                *phys_ptr = address - 0xc0000000 + 0x30000000;
        }
""")
    if "#include <stdlib.h>" not in h:
        h = "#include <stdlib.h>\n" + h
    hp.write_text(h)


# The bootloader's own boot (FLASH-PLAN step 0, 2026-11-24): with no -kernel,
# the machine copies the NAND's first 256 KiB to 0x33f80000 and jumps there,
# which is what the Karotz does with its BIOS. Its loader read 512-byte
# pages with 16 bytes of spare; Gengar's chip (MINI2440_NAND_CID=0xDA) has
# 2 KiB pages and 64 bytes, so the copy was every fourth page's quarter.
s = p.read_text()
l_old = "\tfor (page = 0; page < (size / 512); page++, src += 512 + 16, dst += 512) {\n\t\tif (nand_readraw(nand, nand_offset + src, buffer, 512)) {\n\t\t\tcpu_physical_memory_write(s3c_base_offset + dst, buffer, 512);\n"
if "bios page size" not in s:
    assert s.count(l_old) == 1, "mini2440_load_from_nand's loop"
    s = s.replace("\tuint8_t buffer[512];\n\tuint32_t src = 0;\n",
                  "\tuint8_t buffer[2048];\n\tuint32_t src = 0;\n"
                  "\t/* bios page size: the chip's, 2 KiB + 64 for MINI2440_NAND_CID=0xDA */\n"
                  "\tint ps = (getenv(\"MINI2440_NAND_CID\") && strtol(getenv(\"MINI2440_NAND_CID\"), NULL, 0) == 0xDA) ? 2048 : 512;\n", 1)
    s = s.replace(l_old,
                  "\tfor (page = 0; page < (size / ps); page++, src += ps + ps / 32, dst += ps) {\n"
                  "\t\tif (nand_readraw(nand, nand_offset + src, buffer, ps)) {\n"
                  "\t\t\tcpu_physical_memory_write(s3c_base_offset + dst, buffer, ps);\n", 1)
    p.write_text(s)

# The head button, GPF0, low when pressed. The GPIO model's inputs read 0
# until something drives them, so the BIOS saw the head held at every boot
# and would have restored the factory partitions each time. Released at
# power-up; MINI2440_HEAD_HELD=<ms> holds it that long, for the BIOS's
# "restore default partitions" (FLASH-PLAN §1: 300 counts with the head
# held, then released).
s = p.read_text()
h_old = "    mini2440_reset(mini);\n\n    if (kernel_filename"
if "MINI2440_HEAD_HELD" not in s:
    assert s.count(h_old) == 1, "the init's reset call"
    s = s.replace(h_old, """    mini2440_reset(mini);

    {
        const char *held = getenv("MINI2440_HEAD_HELD");
        qemu_set_irq(s3c_gpio_in_get(mini->cpu->io)[S3C_GPF(0)], held ? 0 : 1);
        if (held) {
            QEMUTimer *t = qemu_new_timer(rt_clock, mini2440_head_release, mini);
            mini2440_printf("head button held for %s ms\\n", held);
            qemu_mod_timer(t, qemu_get_clock(rt_clock) + atoi(held));
        }
    }

    if (kernel_filename""", 1)
    s = s.replace("static int mini2440_direct;\n",
                  "static int mini2440_direct;\n\n"
                  "static void mini2440_head_release(void *opaque)\n{\n"
                  "    struct mini2440_board_s *mini = opaque;\n"
                  "    qemu_set_irq(s3c_gpio_in_get(mini->cpu->io)[S3C_GPF(0)], 1);\n"
                  "    mini2440_printf(\"head button released\\n\");\n}\n", 1)
    p.write_text(s)

# Presses of the head after boot: MINI2440_HEAD_PRESSES="<at ms>:<held ms>,..."
# from power-up, each a fall then a rise on GPF0, for the head's tools that
# count presses (hotspot.sh press: three within 3 s, nabaztag #302,
# 2026-12-03). One timer walks the list.
s = p.read_text()
if "MINI2440_HEAD_PRESSES" not in s:
    s = s.replace("static int mini2440_direct;\n",
                  "static int mini2440_direct;\n\n"
                  "static int64_t head_ev_at[64];\n"
                  "static int head_ev_level[64];\n"
                  "static int head_ev_n, head_ev_i;\n"
                  "static QEMUTimer *head_ev_timer;\n"
                  "static int64_t head_ev_base;\n\n"
                  "static void mini2440_head_event(void *opaque)\n{\n"
                  "    struct mini2440_board_s *mini = opaque;\n"
                  "    qemu_set_irq(s3c_gpio_in_get(mini->cpu->io)[S3C_GPF(0)], head_ev_level[head_ev_i]);\n"
                  "    mini2440_printf(\"head %s\\n\", head_ev_level[head_ev_i] ? \"released\" : \"pressed\");\n"
                  "    if (++head_ev_i < head_ev_n)\n"
                  "        qemu_mod_timer(head_ev_timer, head_ev_base + head_ev_at[head_ev_i]);\n}\n", 1)
    old = "    if (kernel_filename"
    assert s.count(old) == 1, "the init's kernel load"
    s = s.replace(old, """    {
        const char *pr = getenv("MINI2440_HEAD_PRESSES");
        while (pr && *pr && head_ev_n < 63) {
            long at = strtol(pr, (char **) &pr, 10), held = 0;
            if (*pr == ':')
                held = strtol(pr + 1, (char **) &pr, 10);
            head_ev_at[head_ev_n] = at; head_ev_level[head_ev_n++] = 0;
            head_ev_at[head_ev_n] = at + held; head_ev_level[head_ev_n++] = 1;
            if (*pr == ',')
                pr++;
            else
                break;
        }
        if (head_ev_n) {
            head_ev_base = qemu_get_clock(rt_clock);
            head_ev_timer = qemu_new_timer(rt_clock, mini2440_head_event, mini);
            qemu_mod_timer(head_ev_timer, head_ev_base + head_ev_at[0]);
            mini2440_printf("%d head events\\n", head_ev_n);
        }
    }

""" + old, 1)
    p.write_text(s)

# The BIOS reads a page and then waits for NFSTAT bit 2, RnB_TransDetect
# (the chip's ready line has risen since the bit was cleared), not bit 0
# (ready now) as Linux does; the model only ever gave bit 0, and the BIOS
# sat at 0x33f82394 after its banner (2026-11-24, bios-boot.sh). Nothing is
# ever busy here, so a ready chip has always had its transition.
nf = p.parent / "s3c2440_nand.c"
t = nf.read_text()
nf_old = "    case S3C_NFSTAT:\n        nand_getpins(s->nand, &rb);\n        return rb;\n"
if "RnB_TransDetect" not in t:
    assert t.count(nf_old) == 1, "NFSTAT read"
    t = t.replace(nf_old, "    case S3C_NFSTAT:\n        nand_getpins(s->nand, &rb);\n        return rb | (rb ? 4 : 0);  /* RnB_TransDetect, the bit the BIOS polls */\n")
    nf.write_text(t)
