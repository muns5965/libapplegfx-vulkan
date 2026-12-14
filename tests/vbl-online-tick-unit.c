/* lagfx_timer_tick_vblank (the only "VBL" the library implements, x86 / legacy display channel: ss[+0x104] == 0xC -> pending bit ss[+0x100] = 4 + interrupt vector 0).
 * Expected values written here from the documented contract (src/timer/timer.c header comment): raised exactly once per display after enable(), never without the enable word,
 * one interrupt per tick at most however many displays came online, displays independent. CPU only; no Vulkan needed.
 * The case "the pending-bit write fails once" is OBSERVED and printed, not asserted (see docs/field-audit-display-surface.md, section VBL).
 * SPDX-License-Identifier: MIT */
#include "device.h"
#include "libapplegfx-vulkan.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: "); printf(__VA_ARGS__); putchar('\n'); g_fail++; } } while (0)

static uint8_t g_ram[0x4000];
static int g_irq, g_wr_fail;
static bool rd(void *o, uint64_t g, uint64_t l, void *d) { (void)o; if (g + l > sizeof g_ram) return false; memcpy(d, g_ram + g, l); return true; }
static bool wr(void *o, uint64_t g, uint64_t l, const void *s) { (void)o; if (g_wr_fail) return false; if (g + l > sizeof g_ram) return false; memcpy(g_ram + g, s, l); return true; }
static void irq(void *o, uint32_t v) { (void)o; (void)v; g_irq++; }
static lagfx_task_t *ct(void *o, uint64_t s, void **p) { (void)o; (void)s; (void)p; return NULL; }
static void dt(void *o, lagfx_task_t *t) { (void)o; (void)t; }
static bool mp(void *o, lagfx_task_t *t, uint64_t v, const lagfx_physical_range_t *r, size_t n, bool ro) { (void)o; (void)t; (void)v; (void)r; (void)n; (void)ro; return true; }
static bool um(void *o, lagfx_task_t *t, uint64_t v, uint64_t l) { (void)o; (void)t; (void)v; (void)l; return true; }
static uint32_t r32(uint64_t g) { uint32_t v; memcpy(&v, g_ram + g, 4); return v; }
static void w32(uint64_t g, uint32_t v) { memcpy(g_ram + g, &v, 4); }

int main(void) {
    lagfx_device_descriptor_t d; memset(&d, 0, sizeof d);
    d.shell.create_task = ct; d.shell.destroy_task = dt; d.shell.map_memory = mp; d.shell.unmap_memory = um; d.shell.read_memory = rd; d.shell.write_memory = wr; d.shell.raise_interrupt = irq;
    d.thread_count = 1;
    char *err = NULL;
    lagfx_device_t *dev = lagfx_device_new(&d, &err);
    if (!dev) { puts("SKIP: no device"); return 77; }
    dev->display_ss_gpa[0] = 0x1000; dev->display_ss_installed |= 1u;
    dev->display_ss_gpa[1] = 0x2000; dev->display_ss_installed |= 2u;

    /* 1: no enable word -> nothing */
    CHECK(!lagfx_timer_tick_vblank(dev, NULL, wr, rd) && g_irq == 0 && r32(0x1100) == 0, "tick without the enable word raised or wrote");
    /* 2: display 0 enabled -> raised once, pending bit 4, second tick silent */
    w32(0x1104, 0xC);
    CHECK(lagfx_timer_tick_vblank(dev, NULL, wr, rd) && g_irq == 1 && r32(0x1100) == 4, "enable word 0xC: raised=%d irq=%d pending=%u", 0, g_irq, r32(0x1100));
    CHECK(!lagfx_timer_tick_vblank(dev, NULL, wr, rd) && g_irq == 1, "second tick raised again (irq %d)", g_irq);
    /* 3: a value other than 0xC on display 1 never raises */
    w32(0x2104, 0x4); CHECK(!lagfx_timer_tick_vblank(dev, NULL, wr, rd) && g_irq == 1 && r32(0x2100) == 0, "display 1 with 0x4 raised");
    /* 4: both displays come online in the same tick -> both pending bits, ONE interrupt */
    memset(g_ram, 0, sizeof g_ram); dev->display_ss_enabled = 0; g_irq = 0;
    w32(0x1104, 0xC); w32(0x2104, 0xC);
    CHECK(lagfx_timer_tick_vblank(dev, NULL, wr, rd) && g_irq == 1 && r32(0x1100) == 4 && r32(0x2100) == 4, "two displays in one tick: irq %d pending %u %u", g_irq, r32(0x1100), r32(0x2100));
    /* 5: read failure -> no state change */
    dev->display_ss_enabled = 0; g_irq = 0; memset(g_ram, 0, sizeof g_ram); w32(0x1104, 0xC);
    dev->display_ss_gpa[0] = 0x8000;   /* unreadable */
    CHECK(!lagfx_timer_tick_vblank(dev, NULL, wr, rd) && g_irq == 0 && !(dev->display_ss_enabled & 1u), "unreadable page changed state");
    dev->display_ss_gpa[0] = 0x1000;
    /* 6: OBSERVED: the pending-bit write fails on the first tick, works on the second */
    dev->display_ss_enabled = 0; g_irq = 0; memset(g_ram, 0, sizeof g_ram); w32(0x1104, 0xC); dev->display_ss_installed &= ~2u;
    g_wr_fail = 1; int a = lagfx_timer_tick_vblank(dev, NULL, wr, rd); g_wr_fail = 0;
    int b = lagfx_timer_tick_vblank(dev, NULL, wr, rd);
    printf("INFO: first tick (write fails): raised=%d irq=%d; second tick (write works): raised=%d irq=%d pending=%u enabled_bit=%u\n", a, 0, b, g_irq, r32(0x1100), dev->display_ss_enabled & 1u);
    lagfx_device_free(dev);
    printf("%s (%d failed checks)\n", g_fail ? "FAIL" : "PASS: vbl online tick contract", g_fail);
    return g_fail ? 1 : 0;
}
