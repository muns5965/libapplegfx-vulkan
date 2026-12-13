; HAND-WRITTEN kernel analogue of the corner mapping of Apple's s3b_vertex (see metalref-air/s3b_vertex_apple.ll, copied from the macOS CI text AIR of Henge s3_blend.metal.txt s3_corner(vid % 6)).
; The control flow is the same, instruction for instruction: urem, `switch` with three cases sharing ONE successor (three identical incoming edges of the join phi), a default block with
; `icmp eq 4` + `select i1, i32 3, i32 2` (two integer constants that are ALSO module-level constants, because the air.version / air.language_version metadata below uses i32 2 and i32 3),
; a pass-through block that only branches, and the join phi with duplicate edges. out[tid] = the corner index of tid % 6; expected {0,1,2,1,3,2,...}.
; Assembled with llvm-as (tests/fixtures/gen-switch-phi-fixtures.sh); HAND-WRITTEN, NOT Apple output.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define void @switch_phi_select_const_kernel(ptr addrspace(1) %o, i32 %tid) {
entry:
  %k = urem i32 %tid, 6
  switch i32 %k, label %dflt [
    i32 0, label %join
    i32 1, label %join
    i32 2, label %join
    i32 3, label %pass
  ]

dflt:
  %e4 = icmp eq i32 %k, 4
  %sel = select i1 %e4, i32 3, i32 2
  br label %join

pass:
  br label %join

join:
  %res = phi i32 [ %k, %entry ], [ %sel, %dflt ], [ 1, %pass ], [ %k, %entry ], [ %k, %entry ]
  %p = zext i32 %tid to i64
  %q = getelementptr i32, ptr addrspace(1) %o, i64 %p
  store i32 %res, ptr addrspace(1) %q
  ret void
}
!llvm.module.flags = !{!0}
!air.version = !{!1}
!air.language_version = !{!2}
!0 = !{i32 1, !"wchar_size", i32 4}
!1 = !{i32 2, i32 7, i32 0}
!2 = !{!"Metal", i32 3, i32 2, i32 0}
!3 = !{}
!air.kernel = !{!20}
!20 = !{ptr @switch_phi_select_const_kernel, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!12 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !12}
