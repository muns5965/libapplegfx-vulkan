#!/usr/bin/env python3
"""Mutation test for the draw-descriptor slot selection (src/handlers/compute/draw_descriptors.c).
Each mutant breaks one decision; the test 'draw-descriptors-slot-lavapipe' must FAIL (mutant killed).
A surviving mutant = the test cannot see that defect. Usage: mutate-slot-selection.py <build-dir>"""
import subprocess, sys, shutil, os
src = os.path.join(os.path.dirname(__file__), '..', 'src/handlers/compute/draw_descriptors.c')
build = sys.argv[1]
exe = os.path.join(build, 'tests/draw-descriptors-slot-lavapipe')
M = [
 ("M1 vertex Metal index off by one",            "&task->bindings.vertex_buffers[midx];", "&task->bindings.vertex_buffers[midx + 1 < (int)LAGFX_MAX_BINDING_SLOTS ? midx + 1 : midx];"),
 ("M2 vertex/fragment tables swapped",           "? &task->bindings.fragment_buffers[midx]\n                        : &task->bindings.vertex_buffers[midx];", "? &task->bindings.vertex_buffers[midx]\n                        : &task->bindings.fragment_buffers[midx];"),
 ("M3 authoritative hit ignores ref != 0",       "if (auth->valid && auth->ref != 0u) {", "if (auth->valid) {"),
 ("M4 authoritative hit requires nothing",       "if (auth->valid && auth->ref != 0u) {", "if (0) {"),
 ("M5 heuristics override the authoritative hit","if (bs || strict_empty) {", "if (strict_empty) {"),
 ("M6 strict mode never strict",                 'strict_empty = getenv("LAGFX_STRICT_BUFFER_SLOT") != NULL;', "strict_empty = false;"),
 ("M7 strict mode always strict",                'strict_empty = getenv("LAGFX_STRICT_BUFFER_SLOT") != NULL;', "strict_empty = true;"),
 ("M8 conflict window midx<2 -> midx<1",         "midx < 2 && lagfx_vtx_multi_stream(task)", "midx < 1 && lagfx_vtx_multi_stream(task)"),
 ("M9 conflict ignores multi-stream",            "midx < 2 && lagfx_vtx_multi_stream(task)", "midx < 2"),
 ("M10 conflict counter not incremented",        "uint64_t k = atomic_fetch_add_explicit(&g_authbind_conflict, 1, memory_order_relaxed);", "uint64_t k = 0;"),
 ("M11 miss counter not incremented",            "uint64_t k = atomic_fetch_add_explicit(&g_authbind_miss, 1, memory_order_relaxed);", "uint64_t k = 0;"),
 ("M12 stage-in skip vslot=slot+1 -> slot",      "vslot = slot + 1u;", "vslot = slot;"),
 ("M13 MTXSCAN signature always true",           "lagfx_looks_like_mvp_matrix(probe)", "1"),
]
orig = open(src).read()
def run():
    b = subprocess.run(['ninja', '-C', build, 'tests/draw-descriptors-slot-lavapipe'], capture_output=True, text=True)
    if b.returncode: return 'BUILD-ERROR'
    r = subprocess.run([exe], capture_output=True, text=True, env={**os.environ, 'LAGFX_VK_VALIDATION': '1'})
    return 'SURVIVED' if r.returncode == 0 else 'killed'
try:
    base = run(); print('baseline (unmutated):', 'pass' if base == 'SURVIVED' else base)
    assert base == 'SURVIVED'
    for name, a, b in M:
        if orig.count(a) < 1: print(f'{name}: PATTERN-NOT-FOUND'); continue
        open(src, 'w').write(orig.replace(a, b, 1)); print(f'{name}: {run()}', flush=True)
finally:
    open(src, 'w').write(orig); subprocess.run(['ninja', '-C', build, 'tests/draw-descriptors-slot-lavapipe'], capture_output=True)
