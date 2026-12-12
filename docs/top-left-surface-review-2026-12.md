# Upper-left 960-wide surface on the Y700 (09:08 run, old build) — review

Source: g7_lagfx_1797034136294.txt (7870 lines), g7_cboot_1797034136294.txt. draw_diag OFF.

## Established from the log
- Display announced once (1920x1080, 400x225 mm), acked once; no re-announce. Mappings 1/2 are both 1920x1080 (format 115).
- `g7-gpu-image` (host-rendered surface content, bounding box of non-black pixels): swap 1/2 (726,448)-(1193,953); swap 4 (19,15)-(1193,953); **swap 8 (mapping 2) 26.5 % non-black, bbox (0,0)-(959,621)**; swap 16 and 32 99.998 % full screen. So the upper-left placement is in the surface the host rendered, not in Android presentation.
- Render passes in this window use render_area=1920x1080. The guest never set a viewport/scissor in the logged encoders (`g7-gap-draw`: 0-sized = unset, which the host executes as "whole target").
- Mapped textures in the run include 832x640 and 846x646 (window bodies) and 1692x1292 (= 2x of 846x646). The window is therefore about 830 px wide in pixels, the same in the upper-left and in the centred state (photos): it was not scaled.
- The background rectangle in the 45 s photo is about 0.46 x 0.43 of the screen, i.e. about 960x540 of a 1920x1080 surface, and the window (640 px high) overflows its bottom edge, the licence text sits below it (bbox bottom 621). That is the picture of a scene laid out for a 960x540 canvas at 1:1 pixels, drawn at the origin of a 1920x1080 target.

## Host execution (source)
- Viewport/scissor are executed as recorded (`arm64_exec_run.c` tags 118/130/131, `lagfx_vk_region_to_vk`): unset = the whole render target, no scaling, no offset, no HiDPI logic anywhere. A viewport/scissor the guest sets is passed through unchanged (partly outside allowed; inexpressible ones are skipped and counted, `g7-gpu-vp`, none in this run).
- Vertex positions and any screen-size constants come from guest data (vertex buffers / constant buffers). The host does not derive a layout size from an attachment size.

## Which hypothesis the evidence supports
- (a) guest laid the scene out for a 960x540 canvas and re-laid it out at 1920x1080: **consistent with the picture** (1:1 pixel content in a 960-wide region, window overflow, same-size window afterwards), not proven.
- (b) host mis-execution (wrong viewport/scissor/size): not supported by anything logged: viewport/scissor were unset, targets 1920x1080; no skipped viewport. It is NOT excluded for stale constant data (a uniform/vertex buffer that still held the earlier values when the draw ran, e.g. write-back/ordering of guest memory the draw reads), which would look the same in the surface.
- (c) cannot be told apart with the current logs: the per-draw viewport/scissor of the swap-8 frame, and the guest constants it used, are not logged (draw_diag OFF; the gap log only records 4 draws).

## Added (logging only, always on, bounded)
`g7-draw-region`: one line per distinct (target size, guest viewport, guest scissor) combination at its first draw, max 32 lines per run, with the pass and swap counters. If the swap-8 frame drew with an explicit 960x540 viewport/scissor, this shows it. If no such line appears, the half-size layout comes from guest vertex/constant data, which is the next thing to capture (the existing change-triggered frame capture plus a vertex/constant dump of the first full-screen draw of that frame).

No corrective offset or scale, no HiDPI forcing, no 480/270 constants were added.

## Unverified
Pixel positions come from the bbox lines and two photos; the 960x540 canvas reading is an inference. Nothing ran on a device.
