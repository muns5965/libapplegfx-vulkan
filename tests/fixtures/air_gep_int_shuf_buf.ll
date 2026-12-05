; HAND-WRITTEN IR (not Apple output). Two <4 x i32> vectors v (in[tid*8+0..3]) and w (in[tid*8+4..7]) built lane by lane with insertelement, then integer shufflevectors
; (reverse; two-source select <0,5,2,7>; splat-ish <1,1,3,3>; 3 lanes <2,0,1>; 2 lanes <3,1>); the lanes are extracted and stored as scalars: out[tid*16 + 0..3] = rev, 4..7 = select,
; 8..11 = <1,1,3,3>, 12..14 = <2,0,1>, 15 packs xor of the two lanes of <3,1>.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define void @k(ptr addrspace(1) %in, ptr addrspace(1) %out, i32 %tid) {
entry:
  %t = zext i32 %tid to i64
  %ib = mul i64 %t, 8
  %ob = mul i64 %t, 16
  %iv0.i = add i64 %ib, 0
  %iv0.p = getelementptr i32, ptr addrspace(1) %in, i64 %iv0.i
  %iv0 = load i32, ptr addrspace(1) %iv0.p
  %iw0.i = add i64 %ib, 4
  %iw0.p = getelementptr i32, ptr addrspace(1) %in, i64 %iw0.i
  %iw0 = load i32, ptr addrspace(1) %iw0.p
  %iv1.i = add i64 %ib, 1
  %iv1.p = getelementptr i32, ptr addrspace(1) %in, i64 %iv1.i
  %iv1 = load i32, ptr addrspace(1) %iv1.p
  %iw1.i = add i64 %ib, 5
  %iw1.p = getelementptr i32, ptr addrspace(1) %in, i64 %iw1.i
  %iw1 = load i32, ptr addrspace(1) %iw1.p
  %iv2.i = add i64 %ib, 2
  %iv2.p = getelementptr i32, ptr addrspace(1) %in, i64 %iv2.i
  %iv2 = load i32, ptr addrspace(1) %iv2.p
  %iw2.i = add i64 %ib, 6
  %iw2.p = getelementptr i32, ptr addrspace(1) %in, i64 %iw2.i
  %iw2 = load i32, ptr addrspace(1) %iw2.p
  %iv3.i = add i64 %ib, 3
  %iv3.p = getelementptr i32, ptr addrspace(1) %in, i64 %iv3.i
  %iv3 = load i32, ptr addrspace(1) %iv3.p
  %iw3.i = add i64 %ib, 7
  %iw3.p = getelementptr i32, ptr addrspace(1) %in, i64 %iw3.i
  %iw3 = load i32, ptr addrspace(1) %iw3.p
  %v0 = insertelement <4 x i32> undef, i32 %iv0, i32 0
  %v1 = insertelement <4 x i32> %v0, i32 %iv1, i32 1
  %v2 = insertelement <4 x i32> %v1, i32 %iv2, i32 2
  %v = insertelement <4 x i32> %v2, i32 %iv3, i32 3
  %w0 = insertelement <4 x i32> undef, i32 %iw0, i32 0
  %w1 = insertelement <4 x i32> %w0, i32 %iw1, i32 1
  %w2 = insertelement <4 x i32> %w1, i32 %iw2, i32 2
  %w = insertelement <4 x i32> %w2, i32 %iw3, i32 3
  %s1 = shufflevector <4 x i32> %v, <4 x i32> undef, <4 x i32> <i32 3, i32 2, i32 1, i32 0>
  %s2 = shufflevector <4 x i32> %v, <4 x i32> %w, <4 x i32> <i32 0, i32 5, i32 2, i32 7>
  %s3 = shufflevector <4 x i32> %w, <4 x i32> undef, <4 x i32> <i32 1, i32 1, i32 3, i32 3>
  %s4 = shufflevector <4 x i32> %v, <4 x i32> undef, <3 x i32> <i32 2, i32 0, i32 1>
  %s5 = shufflevector <4 x i32> %w, <4 x i32> undef, <2 x i32> <i32 3, i32 1>
  %e0 = extractelement <4 x i32> %s1, i32 0
  %eo0.i = add i64 %ob, 0
  %eo0.p = getelementptr i32, ptr addrspace(1) %out, i64 %eo0.i
  store i32 %e0, ptr addrspace(1) %eo0.p
  %e1 = extractelement <4 x i32> %s1, i32 1
  %eo1.i = add i64 %ob, 1
  %eo1.p = getelementptr i32, ptr addrspace(1) %out, i64 %eo1.i
  store i32 %e1, ptr addrspace(1) %eo1.p
  %e2 = extractelement <4 x i32> %s1, i32 2
  %eo2.i = add i64 %ob, 2
  %eo2.p = getelementptr i32, ptr addrspace(1) %out, i64 %eo2.i
  store i32 %e2, ptr addrspace(1) %eo2.p
  %e3 = extractelement <4 x i32> %s1, i32 3
  %eo3.i = add i64 %ob, 3
  %eo3.p = getelementptr i32, ptr addrspace(1) %out, i64 %eo3.i
  store i32 %e3, ptr addrspace(1) %eo3.p
  %e4 = extractelement <4 x i32> %s2, i32 0
  %eo4.i = add i64 %ob, 4
  %eo4.p = getelementptr i32, ptr addrspace(1) %out, i64 %eo4.i
  store i32 %e4, ptr addrspace(1) %eo4.p
  %e5 = extractelement <4 x i32> %s2, i32 1
  %eo5.i = add i64 %ob, 5
  %eo5.p = getelementptr i32, ptr addrspace(1) %out, i64 %eo5.i
  store i32 %e5, ptr addrspace(1) %eo5.p
  %e6 = extractelement <4 x i32> %s2, i32 2
  %eo6.i = add i64 %ob, 6
  %eo6.p = getelementptr i32, ptr addrspace(1) %out, i64 %eo6.i
  store i32 %e6, ptr addrspace(1) %eo6.p
  %e7 = extractelement <4 x i32> %s2, i32 3
  %eo7.i = add i64 %ob, 7
  %eo7.p = getelementptr i32, ptr addrspace(1) %out, i64 %eo7.i
  store i32 %e7, ptr addrspace(1) %eo7.p
  %e8 = extractelement <4 x i32> %s3, i32 0
  %eo8.i = add i64 %ob, 8
  %eo8.p = getelementptr i32, ptr addrspace(1) %out, i64 %eo8.i
  store i32 %e8, ptr addrspace(1) %eo8.p
  %e9 = extractelement <4 x i32> %s3, i32 1
  %eo9.i = add i64 %ob, 9
  %eo9.p = getelementptr i32, ptr addrspace(1) %out, i64 %eo9.i
  store i32 %e9, ptr addrspace(1) %eo9.p
  %e10 = extractelement <4 x i32> %s3, i32 2
  %eo10.i = add i64 %ob, 10
  %eo10.p = getelementptr i32, ptr addrspace(1) %out, i64 %eo10.i
  store i32 %e10, ptr addrspace(1) %eo10.p
  %e11 = extractelement <4 x i32> %s3, i32 3
  %eo11.i = add i64 %ob, 11
  %eo11.p = getelementptr i32, ptr addrspace(1) %out, i64 %eo11.i
  store i32 %e11, ptr addrspace(1) %eo11.p
  %e12 = extractelement <3 x i32> %s4, i32 0
  %eo12.i = add i64 %ob, 12
  %eo12.p = getelementptr i32, ptr addrspace(1) %out, i64 %eo12.i
  store i32 %e12, ptr addrspace(1) %eo12.p
  %e13 = extractelement <3 x i32> %s4, i32 1
  %eo13.i = add i64 %ob, 13
  %eo13.p = getelementptr i32, ptr addrspace(1) %out, i64 %eo13.i
  store i32 %e13, ptr addrspace(1) %eo13.p
  %e14 = extractelement <3 x i32> %s4, i32 2
  %eo14.i = add i64 %ob, 14
  %eo14.p = getelementptr i32, ptr addrspace(1) %out, i64 %eo14.i
  store i32 %e14, ptr addrspace(1) %eo14.p
  %q0 = extractelement <2 x i32> %s5, i32 0
  %q1 = extractelement <2 x i32> %s5, i32 1
  %qx = xor i32 %q0, %q1
  %qi = add i64 %ob, 15
  %qp = getelementptr i32, ptr addrspace(1) %out, i64 %qi
  store i32 %qx, ptr addrspace(1) %qp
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
!20 = !{ptr @k, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"in"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"out"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
