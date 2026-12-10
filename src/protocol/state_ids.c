#include "protocol/state_ids.h"
#include "protocol/arm64_objects.h"
#include "handlers/compute/info_replies.h"

#include <stdlib.h>
#include <string.h>

#define SID_MAX 4096u   /* handles held at once: a guest has a few hundred pipeline states; more is refused (answered, not tracked), never grown without bound */

typedef struct { uint64_t id; uint32_t task, ref, snap[3]; } sid_ent_t;
typedef struct { sid_ent_t *e; uint32_t n, cap; lagfx_sid_stats_t st; } sid_tab_t;

static sid_tab_t *tab_get(lagfx_protocol_t *p, bool create) {
    sid_tab_t *t = (sid_tab_t *)p->a64_state_ids;
    if (!t && create) { t = (sid_tab_t *)calloc(1, sizeof *t); p->a64_state_ids = t; }
    return t;
}

bool lagfx_state_ids_issue(lagfx_protocol_t *p, const lagfx_task_entry_t *task, uint32_t kind, uint32_t ref, uint64_t id) {
    if (!p || !task) return false;
    sid_tab_t *t = tab_get(p, true);
    if (!t) return false;
    uint32_t k = 0, tk = 0, rf = 0, e[3];
    if (!lagfx_info_state_id_decode(id, &k, &tk, &rf) || k != kind || tk != (task->id & 0xffffffu) || rf != ref) { t->st.issue_unregistered++; return false; }
    if (!ref || !lagfx_a64_objects_read_entry(p, task, ref, e) || (e[0] & 0xffu) != LAGFX_A64_OBJ_SERIALIZED) { t->st.issue_unregistered++; return false; }
    for (uint32_t i = 0; i < t->n; i++) if (t->e[i].id == id) { memcpy(t->e[i].snap, e, sizeof e); t->st.issued++; return true; }
    if (t->n >= SID_MAX) { t->st.issue_unregistered++; return false; }
    if (t->n == t->cap) {
        uint32_t nc = t->cap ? t->cap * 2u : 64u;
        sid_ent_t *ne = (sid_ent_t *)realloc(t->e, nc * sizeof *ne);
        if (!ne) { t->st.issue_unregistered++; return false; }
        t->e = ne; t->cap = nc;
    }
    sid_ent_t *s = &t->e[t->n++];
    s->id = id; s->task = tk; s->ref = ref; memcpy(s->snap, e, sizeof e);
    t->st.issued++;
    return true;
}

lagfx_sid_status_t lagfx_state_ids_resolve(lagfx_protocol_t *p, uint64_t id, uint32_t expected_kind, uint32_t *kind, uint32_t *task_id, uint32_t *ref) {
    sid_tab_t *t = p ? tab_get(p, false) : NULL;
    uint32_t k = 0, tk = 0, rf = 0, e[3];
    if (!lagfx_info_state_id_decode(id, &k, &tk, &rf)) { if (t) t->st.rej_not_handle++; return LAGFX_SID_NOT_HANDLE; }
    if (!t) return LAGFX_SID_UNKNOWN;
    if (expected_kind && k != expected_kind) { t->st.rej_kind++; return LAGFX_SID_KIND_MISMATCH; }
    sid_ent_t *s = NULL;
    for (uint32_t i = 0; i < t->n; i++) if (t->e[i].id == id) { s = &t->e[i]; break; }
    if (!s) { t->st.rej_unknown++; return LAGFX_SID_UNKNOWN; }
    const lagfx_task_entry_t *task = lagfx_protocol_find_task(p, tk);
    if (!task) { t->st.rej_task_gone++; return LAGFX_SID_TASK_GONE; }
    if (!lagfx_a64_objects_read_entry(p, task, rf, e)) { t->st.rej_unreadable++; return LAGFX_SID_UNREADABLE; }
    if ((e[0] & 0xffu) != LAGFX_A64_OBJ_SERIALIZED || memcmp(e, s->snap, sizeof e) != 0) { t->st.rej_stale++; return LAGFX_SID_STALE; }
    t->st.resolved++;
    if (kind) *kind = k;
    if (task_id) *task_id = tk;
    if (ref) *ref = rf;
    return LAGFX_SID_OK;
}

uint32_t lagfx_state_ids_drop_task(lagfx_protocol_t *p, uint32_t task_id) {
    sid_tab_t *t = p ? tab_get(p, false) : NULL;
    if (!t) return 0;
    uint32_t w = 0, dropped = 0;
    for (uint32_t i = 0; i < t->n; i++) { if (t->e[i].task == (task_id & 0xffffffu)) { dropped++; continue; } t->e[w++] = t->e[i]; }
    t->n = w; t->st.dropped += dropped;
    return dropped;
}

void lagfx_state_ids_free(lagfx_protocol_t *p) {
    if (!p) return;
    sid_tab_t *t = (sid_tab_t *)p->a64_state_ids;
    if (t) { free(t->e); free(t); }
    p->a64_state_ids = NULL;
}

void lagfx_state_ids_stats(const lagfx_protocol_t *p, lagfx_sid_stats_t *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    const sid_tab_t *t = p ? (const sid_tab_t *)p->a64_state_ids : NULL;
    if (t) { *out = t->st; out->live = t->n; }
}
