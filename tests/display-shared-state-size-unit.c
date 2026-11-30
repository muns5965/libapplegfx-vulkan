/* The shared-state page the x86 guest reads from CmdDisplaySetupSharedState must announce the display's own mode (4K included), not a fixed 1920x1080.
 * CPU only (the mock shell records the one write_memory the handler makes). Also pins lagfx_display_scanout_size: modes[0] when 1..4096 per side, else the default.
 * SPDX-License-Identifier: MIT */
#include "libapplegfx-vulkan.h"
#include "device.h"
#include "display.h"
#include "protocol/state.h"
#include "handlers/handlers.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t g_blob[0x400]; static uint64_t g_gpa, g_len; static int g_writes;
static bool rd(void *o, uint64_t g, uint64_t l, void *d) { (void)o; (void)g; memset(d, 0, (size_t)l); return true; }
static bool wr(void *o, uint64_t g, uint64_t l, const void *s) { (void)o; g_writes++; g_gpa = g; g_len = l; if (l <= sizeof g_blob) memcpy(g_blob, s, (size_t)l); return true; }
static uint32_t le32(const uint8_t *b) { return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24; }
static uint32_t le16(const uint8_t *b) { return b[0] | b[1] << 8; }

static void setup(lagfx_device_t *dev, lagfx_display_t *disp, const lagfx_display_mode_t *modes, uint32_t n) {
    memset(dev, 0, sizeof *dev); memset(disp, 0, sizeof *disp);
    dev->desc.shell.read_memory = rd; dev->desc.shell.write_memory = wr;
    disp->desc.modes = modes; disp->desc.mode_count = n;
    dev->displays[0] = n == 0xffffffffu ? NULL : disp;
}

static void run(lagfx_device_t *dev, uint32_t want_w, uint32_t want_h, const char *name) {
    struct lagfx_protocol *p = calloc(1, sizeof *p);
    assert(p); p->dev = dev;
    uint8_t payload[8] = { 0 };   /* display_index 0, ss_pfn 0x20000 */
    payload[5] = 0x02;
    lagfx_cmd_header_t hdr = { .opcode = 0x01, .length = 20u, .stamp = 1u, .payload_size = 8u, .payload = payload };
    g_writes = 0; memset(g_blob, 0, sizeof g_blob);
    assert(lagfx_display_vchan_setup_shared_state(p, &hdr) == LAGFX_HANDLER_OK);
    assert(g_writes == 1 && g_len == 0x220u);
    char mn[16]; snprintf(mn, sizeof mn, "%ux%u", want_w, want_h);
    assert(!strcmp((const char *)g_blob + 4, mn));
    assert(le16(g_blob + 0x14) == want_w && le16(g_blob + 0x16) == want_h);
    assert(le32(g_blob + 0x20) == want_w * want_h * 4u);
    assert(le32(g_blob + 0x210) == want_w && le32(g_blob + 0x214) == want_h && !memcmp(g_blob + 0x218, "BGRA", 4));
    printf("ok: %s -> %s fb_len %u\n", name, mn, le32(g_blob + 0x20));
    free(p);
}

int main(void) {
    lagfx_device_t *dev = calloc(1, sizeof *dev); lagfx_display_t *disp = calloc(1, sizeof *disp);
    assert(dev && disp);
    const lagfx_display_mode_t m4k = { 3840, 2160, 60 }, m1440 = { 2560, 1440, 60 }, m5k = { 5120, 2880, 60 }, m0 = { 0, 1080, 60 }, mmax = { 4096, 4096, 60 };
    uint32_t w, h;
    setup(dev, disp, &m4k, 1);   run(dev, 3840, 2160, "3840x2160 mode");
    setup(dev, disp, &m1440, 1); run(dev, 2560, 1440, "2560x1440 mode");
    setup(dev, disp, &mmax, 1);  run(dev, 4096, 4096, "4096x4096 mode (the largest accepted)");
    setup(dev, disp, &m5k, 1);   run(dev, 1920, 1080, "5120x2880 mode (over the 4096 cap: default, as the render target)");
    setup(dev, disp, &m0, 1);    run(dev, 1920, 1080, "zero-width mode");
    setup(dev, disp, NULL, 0);   run(dev, 1920, 1080, "no modes");
    dev->displays[0] = NULL;     run(dev, 1920, 1080, "no display object");
    lagfx_display_scanout_size(NULL, &w, &h); assert(w == 1920u && h == 1080u);
    lagfx_display_scanout_size(&disp->desc, NULL, NULL);   /* tolerated */
    free(dev); free(disp);
    puts("display shared-state size: all ok");
    return 0;
}
