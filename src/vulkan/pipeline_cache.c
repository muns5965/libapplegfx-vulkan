/* SPDX-License-Identifier: MIT */
#include "pipeline_cache.h"
#ifdef LAGFX_HAVE_VULKAN
#include "common/log.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PC_MAGIC "LAGFXPC1"
#define PC_MAX_BYTES (256u * 1024u * 1024u)

static struct { pthread_mutex_t mu; VkDevice dev; VkPipelineCache cache; bool tried; int last_load; uint32_t saves; } g = { .mu = PTHREAD_MUTEX_INITIALIZER };

static uint64_t fnv1a(const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
static const char *cache_path(void) {
    const char *e = getenv("LAGFX_PIPELINE_CACHE");
    return e && *e ? e : NULL;
}
static void put64(uint8_t *b, uint64_t v) { for (int i = 0; i < 8; i++) b[i] = (uint8_t)(v >> (8 * i)); }
static uint64_t get64(const uint8_t *b) { uint64_t v = 0; for (int i = 0; i < 8; i++) v |= (uint64_t)b[i] << (8 * i); return v; }

/* The payload of the file, or NULL (missing / truncated / wrong magic / wrong checksum). *rejected is set when a file existed but failed a check. */
static uint8_t *load_payload(const char *path, size_t *n, bool *rejected) {
    *rejected = false;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    struct stat st;
    uint8_t *file = NULL, *out = NULL;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 24 || (uint64_t)st.st_size > (uint64_t)PC_MAX_BYTES + 24u) { *rejected = st.st_size != 0; goto done; }
    file = malloc((size_t)st.st_size);
    if (!file) goto done;
    size_t off = 0;
    while (off < (size_t)st.st_size) { ssize_t r = read(fd, file + off, (size_t)st.st_size - off); if (r <= 0) break; off += (size_t)r; }
    if (off != (size_t)st.st_size || memcmp(file, PC_MAGIC, 8) != 0 || get64(file + 8) != (uint64_t)st.st_size - 24u || fnv1a(file + 24, (size_t)st.st_size - 24u) != get64(file + 16)) { *rejected = true; goto done; }
    out = malloc((size_t)st.st_size - 24u + 1u);
    if (out) memcpy(out, file + 24, (size_t)st.st_size - 24u), *n = (size_t)st.st_size - 24u;
done:
    free(file);
    close(fd);
    return out;
}

VkPipelineCache lagfx_pcache_for(VkDevice device) {
    const char *path = cache_path();
    if (!path || device == VK_NULL_HANDLE) return VK_NULL_HANDLE;
    pthread_mutex_lock(&g.mu);
    if (g.tried) { VkPipelineCache c = g.dev == device ? g.cache : VK_NULL_HANDLE; pthread_mutex_unlock(&g.mu); return c; }
    g.tried = true, g.dev = device;
    size_t n = 0; bool rejected = false;
    uint8_t *data = load_payload(path, &n, &rejected);
    VkPipelineCacheCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO, .initialDataSize = data ? n : 0, .pInitialData = data };
    VkResult vr = vkCreatePipelineCache(device, &ci, NULL, &g.cache);
    if (vr != VK_SUCCESS && data) {   /* the driver refused the blob (header mismatch is normally ignored, but do not depend on it): start empty */
        g.cache = VK_NULL_HANDLE; ci.initialDataSize = 0, ci.pInitialData = NULL; rejected = true; data = (free(data), NULL);
        vr = vkCreatePipelineCache(device, &ci, NULL, &g.cache);
    }
    free(data);
    if (vr != VK_SUCCESS) { g.cache = VK_NULL_HANDLE; LAGFX_WARN("g7-pcache: vkCreatePipelineCache failed (%d): pipeline builds run without a cache", (int)vr); }
    else {
        g.last_load = rejected ? 2 : (n ? 1 : 0);
        LAGFX_WARN("g7-pcache: cache %p for device %p, file %s: %s (%zu payload bytes)", (void *)g.cache, (void *)device, path, rejected ? "file rejected (bad magic / length / checksum / driver), starting empty" : n ? "loaded" : "no file yet", n);
    }
    VkPipelineCache c = g.cache;
    pthread_mutex_unlock(&g.mu);
    return c;
}

static void save_locked(VkDevice device) {
    const char *path = cache_path();
    if (!path || g.cache == VK_NULL_HANDLE || g.dev != device) return;
    size_t sz = 0;
    if (vkGetPipelineCacheData(device, g.cache, &sz, NULL) != VK_SUCCESS || sz == 0 || sz > PC_MAX_BYTES) return;
    uint8_t *buf = malloc(24 + sz);
    if (!buf) return;
    if (vkGetPipelineCacheData(device, g.cache, &sz, buf + 24) == VK_INCOMPLETE || sz == 0) { free(buf); return; }   /* data grew between the two calls: the next save gets it */
    memcpy(buf, PC_MAGIC, 8), put64(buf + 8, sz), put64(buf + 16, fnv1a(buf + 24, sz));
    char tmp[1100]; snprintf(tmp, sizeof tmp, "%s.tmp.%ld", path, (long)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    bool ok = false;
    if (fd >= 0) {
        size_t off = 0;
        while (off < 24 + sz) { ssize_t w = write(fd, buf + off, 24 + sz - off); if (w <= 0) break; off += (size_t)w; }
        ok = off == 24 + sz && fsync(fd) == 0;
        ok = close(fd) == 0 && ok;
        ok = ok && rename(tmp, path) == 0;
        if (!ok) unlink(tmp);
    }
    free(buf);
    if (ok) g.saves++; else LAGFX_WARN("g7-pcache: could not write %s (errno %d)", path, errno);
}

void lagfx_pcache_note_build(VkDevice device, uint64_t build_ms) {
    if (build_ms < 1000u || !cache_path()) return;
    pthread_mutex_lock(&g.mu);
    save_locked(device);
    pthread_mutex_unlock(&g.mu);
}

void lagfx_pcache_release(VkDevice device) {
    pthread_mutex_lock(&g.mu);
    if (g.tried && g.dev == device) {
        if (g.cache != VK_NULL_HANDLE) { save_locked(device); vkDestroyPipelineCache(device, g.cache, NULL); }
        g.cache = VK_NULL_HANDLE, g.dev = VK_NULL_HANDLE, g.tried = false;
    }
    pthread_mutex_unlock(&g.mu);
}

int lagfx_pcache_test_last_load(void) { return g.last_load; }
uint32_t lagfx_pcache_test_saves(void) { return g.saves; }
void lagfx_pcache_test_reset(void) { pthread_mutex_lock(&g.mu); g.cache = VK_NULL_HANDLE, g.dev = VK_NULL_HANDLE, g.tried = false, g.last_load = 0, g.saves = 0; pthread_mutex_unlock(&g.mu); }
#endif
