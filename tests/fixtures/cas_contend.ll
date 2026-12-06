target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define void @cas_contend(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
entry:
  ; all 1024 invocations (16 workgroups) hit the SAME three cells of %o: o[0] nand with all-ones (a toggle), o[1] uinc_wrap limit 100, o[2] udec_wrap limit 100.
  ; the returned old values are stored at o[16 + tid*4 + k] so the test can check that they form the sequential chain of a serialisation.
  %c0 = getelementptr i32, ptr addrspace(1) %o, i64 0
  %c1 = getelementptr i32, ptr addrspace(1) %o, i64 1
  %c2 = getelementptr i32, ptr addrspace(1) %o, i64 2
  %r0 = atomicrmw nand ptr addrspace(1) %c0, i32 -1 monotonic
  %r1 = atomicrmw uinc_wrap ptr addrspace(1) %c1, i32 100 monotonic
  %r2 = atomicrmw udec_wrap ptr addrspace(1) %c2, i32 100 monotonic
  %b = shl i32 %tid, 2
  %b1 = add i32 %b, 16
  %z = zext i32 %b1 to i64
  %q0 = getelementptr i32, ptr addrspace(1) %o, i64 %z
  store i32 %r0, ptr addrspace(1) %q0, align 4
  %b2 = add i32 %b, 17
  %z2 = zext i32 %b2 to i64
  %q1 = getelementptr i32, ptr addrspace(1) %o, i64 %z2
  store i32 %r1, ptr addrspace(1) %q1, align 4
  %b3 = add i32 %b, 18
  %z3 = zext i32 %b3 to i64
  %q2 = getelementptr i32, ptr addrspace(1) %o, i64 %z3
  store i32 %r2, ptr addrspace(1) %q2, align 4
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
!20 = !{ptr @cas_contend, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
