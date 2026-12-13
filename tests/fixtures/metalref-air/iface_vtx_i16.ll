; HAND-WRITTEN (not Apple output): vertex whose second output member is a 16-bit integer (`ushort tag`). Not representable as an interface variable here: the translator must REFUSE it
; (no float4 retyping, no undefined value). Used by tests/air2spv-intfb-unit.c.
target triple = "air64-apple-macosx15.6.0"
define <{ <4 x float>, i16 }> @iface_vtx_i16(i32 %0) {
  %t = trunc i32 %0 to i16
  %r0 = insertvalue <{ <4 x float>, i16 }> undef, <4 x float> <float 0.0, float 0.0, float 0.0, float 1.0>, 0
  %r1 = insertvalue <{ <4 x float>, i16 }> %r0, i16 %t, 1
  ret <{ <4 x float>, i16 }> %r1
}
!llvm.module.flags = !{!0}
!air.version = !{!9}
!air.language_version = !{!11}
!air.vertex = !{!15}
!0 = !{i32 1, !"wchar_size", i32 4}
!9 = !{i32 2, i32 7, i32 0}
!11 = !{!"Metal", i32 3, i32 0, i32 0}
!15 = !{ptr @iface_vtx_i16, !16, !19}
!16 = !{!17, !18}
!17 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos"}
!18 = !{!"air.vertex_output", !"generated(3tagt)", !"air.arg_type_name", !"ushort", !"air.arg_name", !"tag"}
!19 = !{!20}
!20 = !{i32 0, !"air.vertex_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"vid"}
