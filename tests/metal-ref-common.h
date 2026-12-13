/* Shared helpers of the Apple A17 Pro fixture comparison tests beyond sampling (tests/metal-ref-*-lavapipe.c): fixture / manifest access, element-wise comparison with the manifest's
 * stated tolerance, SHA-256 (to prove that a CPU model written here reproduces the manifest's own expectation), and the per-category report.
 *
 * THREE columns are kept apart for every case, never merged:
 *   A = Apple raw data      the unmodified .bin of the fixture (one iPad16,1 / iPadOS 27.3 run; the ONLY Apple measurement)
 *   M = CPU-model expectation  computed HERE from the public definition (premultiplied blend equations, IEEE half, sRGB transfer, top-left fill rule, ...). Where the manifest carries an
 *                           expected_sha256 the model's bytes must hash to it ("model==manifest"): that proves this model is the same claim the Apple harness tested; a model that does not
 *                           reproduce it is a test bug and fails the run. The manifest's expected bytes are not stored in the fixture, only their hash.
 *   L = lagfx result        what lagfx's own code produced on the host Vulkan device (lavapipe) - see each test header for exactly which lagfx functions were on the path.
 * Verdict per case = L versus A under the MANIFEST's stated tolerance (exact / lsb:N / ulp:N / abs:X) and nothing looser. Classes: documented (a difference FAILS), observed-hardware
 * (a difference is REPORTED; fails only with LAGFX_METALREF_STRICT=1), undefined (never read, never compared).
 * Not an Android / Adreno result. SPDX-License-Identifier: MIT */
#ifndef LAGFX_METALREF_COMMON_H
#define LAGFX_METALREF_COMMON_H
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *g_man;                 /* manifest.json text */
static const char *g_root;          /* .../a17pro-ipados27.3 */
static bool g_strict;
static int g_fail;
#define MR_FAIL(...) do { g_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } while (0)

static char *mr_slurp(const char *path, size_t *n) {
    FILE *fp = fopen(path, "rb"); if (!fp) return NULL;
    fseek(fp, 0, SEEK_END); long l = ftell(fp); fseek(fp, 0, SEEK_SET);
    char *b = malloc((size_t)l + 1); if (fread(b, 1, (size_t)l, fp) != (size_t)l) { fclose(fp); free(b); return NULL; }
    fclose(fp); b[l] = 0; if (n) *n = (size_t)l; return b;
}

/* ---- SHA-256 (own, compact) ---- */
static void mr_sha256_hex(const void *data, size_t n, char hex[65]) {
    static const uint32_t K[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
    uint32_t h[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    const uint8_t *in = data; size_t total = ((n + 9 + 63) / 64) * 64;
    uint8_t *m = calloc(1, total); if (n) memcpy(m, in, n); m[n] = 0x80; uint64_t bits = (uint64_t)n * 8; for (int i = 0; i < 8; i++) m[total - 1 - i] = (uint8_t)(bits >> (8 * i));
#define ROR(x, k) (((x) >> (k)) | ((x) << (32 - (k))))
    for (size_t off = 0; off < total; off += 64) {
        uint32_t w[64], a, b, c, d, e, f, g, hh;
        for (int i = 0; i < 16; i++) w[i] = (uint32_t)m[off + i * 4] << 24 | (uint32_t)m[off + i * 4 + 1] << 16 | (uint32_t)m[off + i * 4 + 2] << 8 | m[off + i * 4 + 3];
        for (int i = 16; i < 64; i++) { uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3), s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10); w[i] = w[i - 16] + s0 + w[i - 7] + s1; }
        a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4]; f = h[5]; g = h[6]; hh = h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t t1 = hh + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i], t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
#undef ROR
    free(m); for (int i = 0; i < 8; i++) sprintf(hex + i * 8, "%08x", h[i]); hex[64] = 0;
}

/* ---- IEEE half ---- */
static double mr_f16_to_double(uint16_t h) {
    int s = h >> 15, e = (h >> 10) & 31, m = h & 1023; double v;
    if (e == 0) v = ldexp((double)m, -24); else if (e == 31) v = m ? NAN : INFINITY; else v = ldexp((double)(m + 1024), e - 25);
    return s ? -v : v;
}
static uint16_t mr_f16_from_double(double v) {   /* round to nearest even; >= 65520 -> inf */
    uint16_t s = signbit(v) ? 0x8000 : 0; if (isnan(v)) return 0x7e00; v = fabs(v);
    if (isinf(v) || v >= 65520.0) return (uint16_t)(s | 0x7c00);
    if (v < ldexp(1.0, -14)) { double q = nearbyint(ldexp(v, 24)); return (uint16_t)(s | (uint16_t)q); }
    int e = ilogb(v); double m = ldexp(v, -e); double q = nearbyint((m - 1.0) * 1024.0);
    if (q >= 1024.0) { q = 0; e++; }
    if (e > 15) return (uint16_t)(s | 0x7c00);
    return (uint16_t)(s | (uint16_t)((e + 15) << 10) | (uint16_t)q);
}

/* ---- manifest record lookup (the manifest is compact JSON: "id":"X" ... until the next {"id":") ---- */
typedef struct { char cls[24], tol[24], elem[8], esha[65], verdict[16]; bool have_esha; } mr_rec_t;
static bool mr_field(const char *rec, const char *rec_end, const char *key, char *out, size_t cap) {
    char k[48]; snprintf(k, sizeof k, "\"%s\":\"", key); const char *p = strstr(rec, k); if (!p || p >= rec_end) return false;
    p += strlen(k); size_t i = 0; while (*p && *p != '"' && i + 1 < cap) out[i++] = *p++; out[i] = 0; return true;
}
static bool mr_rec(const char *id, mr_rec_t *r) {
    char key[200]; snprintf(key, sizeof key, "{\"id\":\"%s\"", id); const char *p = strstr(g_man, key); if (!p) return false;
    const char *e = strstr(p + 5, "{\"id\":\""); if (!e) e = p + strlen(p);
    memset(r, 0, sizeof *r);
    if (!mr_field(p, e, "class", r->cls, sizeof r->cls) || !mr_field(p, e, "tolerance", r->tol, sizeof r->tol) || !mr_field(p, e, "element", r->elem, sizeof r->elem)) return false;
    mr_field(p, e, "verdict", r->verdict, sizeof r->verdict);
    r->have_esha = mr_field(p, e, "expected_sha256", r->esha, sizeof r->esha);
    return true;
}
static char *mr_load_bin(const char *dir, const char *id, size_t *n) { char path[700]; snprintf(path, sizeof path, "%s/stage3/%s/%s.bin", g_root, dir, id); return mr_slurp(path, n); }

/* ---- element-wise comparison with the manifest's tolerance ---- */
typedef struct { size_t n, ndiff, first; double maxd; } mr_cmp_t;
static uint32_t mr_f16key(uint16_t b) { return (b & 0x8000) ? (uint32_t)(0x8000 - (b & 0x7fff)) : (uint32_t)(0x8000 + b); }
static bool mr_compare(const uint8_t *a, const uint8_t *b, size_t nb, const char *elem, const char *tol, mr_cmp_t *o) {
    memset(o, 0, sizeof *o);
    size_t es = !strcmp(elem, "u8") || !strcmp(elem, "bytes") ? 1 : !strcmp(elem, "f16") ? 2 : (!strcmp(elem, "u32") || !strcmp(elem, "f32")) ? 4 : 0;
    if (!es || nb % es) return false;
    int kind = 0; double lim = 0;   /* 0 exact, 1 lsb, 2 ulp, 3 abs */
    if (strcmp(tol, "exact")) { if (!strncmp(tol, "lsb:", 4)) kind = 1; else if (!strncmp(tol, "ulp:", 4)) kind = 2; else if (!strncmp(tol, "abs:", 4)) kind = 3; else return false; lim = strtod(tol + 4, NULL); }
    o->n = nb / es; bool first = true;
    for (size_t i = 0; i < o->n; i++) {
        const uint8_t *pa = a + i * es, *pb = b + i * es; double d = 0; bool bad;
        if (kind == 0) { bad = memcmp(pa, pb, es) != 0; d = bad; }
        else if (kind == 1) { d = fabs((double)*pa - (double)*pb); bad = d > lim; }
        else if (kind == 2) { uint16_t x = (uint16_t)(pa[0] | pa[1] << 8), y = (uint16_t)(pb[0] | pb[1] << 8); bool nx = (x & 0x7fff) > 0x7c00, ny = (y & 0x7fff) > 0x7c00;
            if (nx || ny) { bad = !(nx && ny); d = bad ? 65536 : 0; } else { uint32_t kx = mr_f16key(x), ky = mr_f16key(y); d = kx > ky ? kx - ky : ky - kx; bad = d > lim; } }
        else { float x, y; memcpy(&x, pa, 4); memcpy(&y, pb, 4); if (x != x || y != y) { bad = !(x != x && y != y); d = bad ? INFINITY : 0; } else { d = fabs((double)x - (double)y); bad = d > lim; } }
        if (d > o->maxd) o->maxd = d;
        if (bad) { o->ndiff++; if (first) { o->first = i; first = false; } }
    }
    return true;
}

/* ---- per-category report ---- */
typedef struct {
    const char *name;
    int compared, same, differs_doc, differs_obs;   /* compared = L versus A was evaluated */
    int not_compared;                               /* undefined cases (never read) and cases this path cannot run (reason printed) */
    int model_ok, model_bad, model_none;            /* M reproduces the manifest's expected_sha256 / does not / the manifest has none (undefined) */
    int model_vs_apple_differs;                     /* informational: M differs from A under the manifest tolerance (the Apple harness' own mismatch count) */
    int bitexact;                                   /* of `same`: L is bit-identical to A (the rest differ by less than the manifest tolerance) */
} mr_stats_t;
static void mr_note_not_compared(mr_stats_t *st, const char *id, const char *cls, const char *why) { st->not_compared++; printf("%-44s %-17s NOT-COMPARED  %s\n", id, cls, why); }

static void mr_hex8(const void *d, size_t n, char out[9]) { char h[65]; mr_sha256_hex(d, n, h); memcpy(out, h, 8); out[8] = 0; }

/* One case. apple = the .bin (NULL for undefined: never read), model = the CPU model bytes (may be NULL when the model is not applicable), got = lagfx's result. nb bytes each.
 * pixdesc: optional callback-less description of the first differing element is printed as raw hex of the three columns. */
static void mr_case(mr_stats_t *st, const char *dir, const char *id, const uint8_t *model, const uint8_t *got, size_t nb, const char *path_note) {
    mr_rec_t r; if (!mr_rec(id, &r)) { MR_FAIL("%s: not in the manifest", id); return; }
    if (!strcmp(r.cls, "undefined")) { mr_note_not_compared(st, id, r.cls, "undefined by the documentation: never read, never compared, never forced"); return; }
    size_t an = 0; char *ap = mr_load_bin(dir, id, &an);
    if (!ap || an != nb) { MR_FAIL("%s: fixture missing or wrong size (%zu vs %zu)", id, an, nb); free(ap); return; }
    char ma[9] = "-", mm[9] = "-", ml[9]; mr_hex8(ap, nb, ma); mr_hex8(got, nb, ml);
    const char *mflag = "no-model";
    if (model) {
        mr_hex8(model, nb, mm);
        char fh[65]; mr_sha256_hex(model, nb, fh);
        if (r.have_esha) { if (!strcmp(fh, r.esha)) { st->model_ok++; mflag = "M==manifest"; } else { st->model_bad++; mflag = "M!=MANIFEST"; MR_FAIL("%s: the CPU model written here does not reproduce the manifest's expectation hash (model bug)", id); } }
        else { st->model_none++; mflag = "M(no hash)"; }
    }
    mr_cmp_t cl, cm = { 0 };
    if (!mr_compare(ap, got, nb, r.elem, r.tol, &cl)) { MR_FAIL("%s: bad element/tolerance spec %s/%s", id, r.elem, r.tol); free(ap); return; }
    if (model) { mr_compare(ap, model, nb, r.elem, r.tol, &cm); if (cm.ndiff) st->model_vs_apple_differs++; }
    st->compared++; bool same = cl.ndiff == 0; bool doc = !strcmp(r.cls, "documented");
    if (same && cl.maxd == 0) st->bitexact++;
    if (same) st->same++; else if (doc) st->differs_doc++; else st->differs_obs++;
    printf("%-44s %-17s tol=%-7s A=%s M=%s(%s) L=%s  L~A: %zu/%zu max %.4g%s%s  %s\n", id, r.cls, r.tol, ma, mm, mflag, ml, cl.ndiff, cl.n, cl.maxd, model && cm.ndiff ? "  (M~A differs: " : "", model && cm.ndiff ? "yes)" : "", same ? "SAME" : "DIFFERS");
    if (!same) {
        size_t es = !strcmp(r.elem, "u8") ? 1 : !strcmp(r.elem, "f16") ? 2 : 4; size_t i = cl.first;
        printf("    first differing element #%zu (%s): Apple ", i, r.elem);
        for (int col = 0; col < 3; col++) {
            const uint8_t *src = col == 0 ? (const uint8_t *)ap : col == 1 ? (const uint8_t *)model : (const uint8_t *)got; if (col == 1) printf(" | model "); if (col == 2) printf(" | lagfx ");
            if (!src) { printf("-"); continue; }
            for (size_t b = 0; b < es; b++) printf("%02x", src[i * es + (es - 1 - b)]);
        }
        printf("   [%s]\n", path_note ? path_note : "");
        if (doc) MR_FAIL("documented-class case %s differs between lagfx (lavapipe) and the Apple data (%zu of %zu elements)", id, cl.ndiff, cl.n);
        else if (g_strict) MR_FAIL("STRICT: observed-hardware case %s differs (%zu of %zu elements)", id, cl.ndiff, cl.n);
    }
    free(ap);
}

/* A case the lagfx path of this test cannot run (reason given): Apple raw data and the CPU model are still tabulated and the model is still checked against the manifest's expectation hash;
 * no lagfx column exists and nothing is claimed about lagfx. Counted as not-compared. */
static void mr_case_nc(mr_stats_t *st, const char *dir, const char *id, const uint8_t *model, size_t nb, const char *why) {
    mr_rec_t r; if (!mr_rec(id, &r)) { MR_FAIL("%s: not in the manifest", id); return; }
    if (!strcmp(r.cls, "undefined")) { mr_note_not_compared(st, id, r.cls, "undefined by the documentation: never read, never compared, never forced"); return; }
    size_t an = 0; char *ap = mr_load_bin(dir, id, &an);
    if (!ap || an != nb) { MR_FAIL("%s: fixture missing or wrong size (%zu vs %zu)", id, an, nb); free(ap); return; }
    char ma[9], mm[9] = "-"; mr_hex8(ap, nb, ma); const char *mflag = "no-model"; bool mdiff = false;
    if (model) {
        mr_hex8(model, nb, mm); char fh[65]; mr_sha256_hex(model, nb, fh);
        if (r.have_esha) { if (!strcmp(fh, r.esha)) { st->model_ok++; mflag = "M==manifest"; } else { st->model_bad++; mflag = "M!=MANIFEST"; MR_FAIL("%s: the CPU model written here does not reproduce the manifest's expectation hash (model bug)", id); } }
        else { st->model_none++; mflag = "M(no hash)"; }
        mr_cmp_t cm; mr_compare(ap, model, nb, r.elem, r.tol, &cm); mdiff = cm.ndiff != 0; if (mdiff) st->model_vs_apple_differs++;
    }
    st->not_compared++;
    printf("%-44s %-17s tol=%-7s A=%s M=%s(%s) L=-         NOT-COMPARED%s  %s\n", id, r.cls, r.tol, ma, mm, mflag, mdiff ? " (M~A differs)" : "", why);
    free(ap);
}
static void mr_summary(const mr_stats_t *st) {
    printf("CATEGORY %-34s compared %3d (same %3d [bit-identical %d], differs %3d [documented %d, observed-hardware %d]) not-compared %3d | model==manifest %d, model!=manifest %d, no manifest hash %d | model differs from Apple %d\n",
           st->name, st->compared, st->same, st->bitexact, st->differs_doc + st->differs_obs, st->differs_doc, st->differs_obs, st->not_compared, st->model_ok, st->model_bad, st->model_none, st->model_vs_apple_differs);
}
static int mr_init(int argc, char **argv) {
    const char *root = argc > 1 ? argv[1] : getenv("LAGFX_METALREF_DIR");
    if (!root) { printf("SKIP: no fixture directory (argument or LAGFX_METALREF_DIR)\n"); return 77; }
    g_root = root; char mp[700]; snprintf(mp, sizeof mp, "%s/stage3/manifest.json", root); g_man = mr_slurp(mp, NULL);
    if (!g_man) { printf("FAIL: cannot read %s\n", mp); return 1; }
    const char *s = getenv("LAGFX_METALREF_STRICT"); g_strict = s && *s == '1';
    return 0;
}
#endif
