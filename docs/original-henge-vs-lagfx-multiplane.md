# Original Henge (Metal host) vs lagfx: multi-plane surfaces, round 1

Source read: the project's own Henge repository history (commits 332f548, ce2b938, 64727ea; d3e3659 is not in the repository). Status words: 정상 구현 / 임시 안전조치 / 진단 완료 / 미구현. Nothing here is device-verified.

| Original commit | What it does | lagfx today | Class |
|---|---|---|---|
| 332f548 | A mapped texture over a multi-plane IOSurface is made over the plane the guest's record names (u16 after the description: v1 +0x20, v2 +0x28); out-of-range -> plane 0 with a complaint. Video is drawn one plane at a time (R8 luma, RG8 chroma, R8 alpha). | Plane chosen from the Metal format only (`ms_plane_for`: 10/1 -> 1, 30 -> 2, else none); the record's plane index is read for the log only (`ms_541_note`). | 미구현 (candidate; do not change before a device log shows the real plane numbers) |
| ce2b938 | macOS 14 compact descriptor: plane record +0x08 = first visible pixel; offset/size moved to it (decoders add extended pixels: green band at top/left). Surfaces of the same guest memory under another mapping share one host IOSurface and its per-plane hashes. | Offsets come from the 0x400 descriptor plane fields (offset +8) since db1cc31; which macOS 15 field corresponds to "first visible pixel" is unknown. Sharing across mappings not compared yet. | 진단 완료 (field unknown) / 미구현 (sharing, unverified) |
| 64727ea | Only planes whose sampled guest bytes changed are copied (per-plane hash), so a CPU write to luma does not wipe what the GPU drew into chroma/alpha. | Surface-level host_valid / guest_stale rules, no per-plane tracking. | 미구현 (candidate) |
| d3e3659 | not in the repository (ledger label may be wrong) | - | 진단 완료 |

Hold reason: choosing a plane from the record or correcting an offset on a guess would put arbitrary values into the sampled image. Release condition: `g7-422f-planes` and the mapped-texture record's plane index logged on the device (next S26 run), then one change per finding with a host test.

## C1 from the existing S26 log (91dc5a0a)
All 8 VTMTSComputeFunction builds have identical structure (blocks=10 edges=15 sccs=3, dce 10204 -> 7904 B) and the first 30 skipped dispatches form chains (tex_ref 12 -> 10 -> 7 -> 6 -> 13 ...). Consistent with one converting kernel used in a chain; no sign of a separate non-converting first stage. AIR hashes and specialisation constants are not in the log, so identity is structural only.
