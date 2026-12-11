# Black screen after the 8 -> 1 mapping swap, and channel-4 op 0x0009 (source review, Dec 2026)

Status: source and design only. The raw logs of the Y700 run (runner ~1072 s, black ~214 s) were not available; every run number below comes from an external summary and is UNVERIFIED.

## Established from source
- Unknown opcode, channel 4 (`src/dispatchers/channel_compute_dispatcher.c` default branch): warn, `unknown_opcode_count++`, nothing else. The payload is not read, no state changes, and the command's stamp is completed by the same path as every command (`lagfx_arm64_submit_end` / `lagfx_protocol_complete_stamp_slot`, then `rp += length`). A guest cannot wait for a stamp that 0x09 never gets.
- Opcode 0x09 is not implemented on channel 4. On channel 0 the same number is `CmdReplacePhysical` (a different channel and wire path). In `arm64-opcode-comparison.md` 0x09 is the inner indexed-draw-with-instances opcode, again a different space. Neither says anything about the outer channel-4 0x09.
- Original Henge (`devices/pvg_metal.m` `hv_pvg_metal_submit`, `devices/pvg_lite.c` `channel_command`/`hv_pvg_lite_command`) handles outer ops 1, 2, 8 (display), 4, 5 (cursor), 0x20, 0x25, 0x28, 0x34, 0x35, 0x38, 0x3e, 0x3f, 0x43, 0x44, 0x45; everything else is ignored and the stamp is finished (`finishChannel`). So our handling of 0x09 is the same as upstream's. The meaning of 0x09 cannot be determined from the sources available here (no kext notes mention it); it is not implemented speculatively.
- 0x0a and 0x0c are already treated as known ignored ops on ARM64 (`ignored_known`).
- The existing gap diagnostics (`src/protocol/gap_diag.c`: `g7-op09`, `g7-gap-swap`, `g7-gap-final`) log each 0x09 with the counts of 0x22/0x25/0x20/0x38/0x44 since the previous 0x09, i.e. they were built for exactly this pattern.

## What the silence could be (ranked)
The log's "last command" is the last command that was DISPATCHED (`lagfx_diag_cmd` runs after the hold checks). Three cases look identical in the current log:
1. Host hold (needs: pending bytes on a channel ring, `held_chan_mask != 0`). A 0x43/0x45/0x37/0x34/0x35/0x3e is held, with its read pointer unmoved and no log line, while a pipeline build is pending (bounded: `LAGFX_PIPE_DEFER_MS`, 120 s, released after) or an exec resource poll stays PENDING (`lagfx_a64_res_is_pending` + `lagfx_a64_res_poll == PENDING`: no time bound; ends only when the GPU fence signals or the GPU faults). 214 s exceeds the 120 s pipeline bound, so a pipeline-wait alone would not explain it; a never-signalling exec resource would. The hold counters (`diag2.exec.run.held`) are incremented but were never printed, so an earlier log cannot exclude this. The ~31 s gap before 0x43 at +856617 could be the same mechanism.
2. Guest-side stall (needs: all four rings empty, `held_chan_mask == 0`): the guest stopped submitting, e.g. waiting for an event the host never raises, or blocked on something else (network frames also stopped at ~812 s per the summary, CPU blocks still increased). 0x09 payload 0,1 then 0,0 looks like an enable/clear pair around the task drop/redefine; if it is a mode toggle whose acknowledgement is an interrupt or a surface state we do not provide, the guest could wait for it. Source gives no evidence for or against.
3. Black by design: swap to mapping 1 whose surface was cleared (0,0,0,0 clear observed) and not drawn afterwards; the host presents what the guest renders, so a black frame followed by no further commands is a guest-side result, not a presentation failure (the summary reports surface read failures 0, device lost none).

Not supported by source: that 0x09 itself drops a mandatory reply (stamps are completed), that unknown opcodes corrupt ring state (the command length is honoured), or that the surface write-back is the cause.

## Change made (logging only)
`g7-ring-state` (src/protocol/diag.c): once at the end of the run and at most 6 times while no command has been dispatched for 20 s (one per 10 s stats interval). Per channel 1..4: `rp`, `wp`, `pending`; `held_chan_mask`, `pipe_wait_mask`, `pipe_inflight`, `res_pending`, `gpu_faulted`, `irq_raised`, `unknown_opcodes`, `holds_total`, `pipe_wait_timeouts`. Read-only; no new switch.

## What the next run's log must show
- `g7-ring-state: silent` lines during the black period and `final`: pending=0 on all channels and `held_chan_mask=0` -> guest silent (case 2/3); pending>0 with `held_chan_mask != 0` or `res_pending=1` -> host hold (case 1; then the exec resource / fence is the target).
- The existing `g7-op09` lines (payload words, counts of the neighbouring ops) and `g7-gap-swap` lines for the first swaps after the 31 s gap.
- Unverified: whether the guest's 0x09 has a reply in the real driver; the real log has not been read.
