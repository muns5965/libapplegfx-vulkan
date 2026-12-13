; HAND-WRITTEN AIR (not Apple output): kernel K reads ext[1].a through a `device E*` struct buffer argument, with the FIRST GEP index `i32 1`. That constant is a MODULE-level constant, because the
; llvm.module.flags metadata below also uses `i32 1`, so it is not in the function-local constant block. The body prescan (prescan_const_int) must see it as a non-zero first index and make the
; argument a struct array ({ E[] } Block); the previous lookup indexed the module constants with value_id - module_val_count (the argument range) and found nothing, so ext[1].a was read as ext[0].a.
; Assembled with llvm-as (tests/fixtures/gen-prescan-modconst-fixtures.sh).
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
%struct.E = type { float, float }
define void @K(ptr addrspace(1) %ext, ptr addrspace(1) %o, i32 %tid) {
entry:
  %pa = getelementptr inbounds %struct.E, ptr addrspace(1) %ext, i32 1, i32 0
  %a = load float, ptr addrspace(1) %pa
  %t64 = zext i32 %tid to i64
  %q = getelementptr inbounds float, ptr addrspace(1) %o, i64 %t64
  store float %a, ptr addrspace(1) %q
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
!20 = !{ptr @K, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.struct_type_info", !28, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"E", !"air.arg_name", !"ext"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"o"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
!28 = !{i32 0, i32 4, i32 0, !"float", !"a", i32 4, i32 4, i32 0, !"float", !"b"}
