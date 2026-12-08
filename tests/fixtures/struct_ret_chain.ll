; HAND-WRITTEN AIR (not Apple output): chained helpers: @outer calls @mk (struct return) and passes the struct BY VALUE to @scale (struct param, struct return, the [8 x i8] member passes through extractvalue / insertvalue); the result is k * the @mk members.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
%struct.VO = type { <4 x float>, <2 x float>, <2 x float>, float, float, [8 x i8] }
define void @K(ptr addrspace(1) %o, i32 %tid) {
entry:
  %r = call fastcc %struct.VO @outer(i32 %tid)
  %base = mul i32 %tid, 12
  %b64 = zext i32 %base to i64
  %v4 = extractvalue %struct.VO %r, 0
  %va = extractvalue %struct.VO %r, 1
  %vb = extractvalue %struct.VO %r, 2
  %s3 = extractvalue %struct.VO %r, 3
  %s4 = extractvalue %struct.VO %r, 4
  %x0 = extractelement <4 x float> %v4, i64 0
  %x1 = extractelement <4 x float> %v4, i64 1
  %x2 = extractelement <4 x float> %v4, i64 2
  %x3 = extractelement <4 x float> %v4, i64 3
  %y0 = extractelement <2 x float> %va, i64 0
  %y1 = extractelement <2 x float> %va, i64 1
  %z0 = extractelement <2 x float> %vb, i64 0
  %z1 = extractelement <2 x float> %vb, i64 1
  %q0 = getelementptr float, ptr addrspace(1) %o, i64 %b64
  store float %x0, ptr addrspace(1) %q0
  %i1 = add i64 %b64, 1
  %q1 = getelementptr float, ptr addrspace(1) %o, i64 %i1
  store float %x1, ptr addrspace(1) %q1
  %i2 = add i64 %b64, 2
  %q2 = getelementptr float, ptr addrspace(1) %o, i64 %i2
  store float %x2, ptr addrspace(1) %q2
  %i3 = add i64 %b64, 3
  %q3 = getelementptr float, ptr addrspace(1) %o, i64 %i3
  store float %x3, ptr addrspace(1) %q3
  %i4 = add i64 %b64, 4
  %q4 = getelementptr float, ptr addrspace(1) %o, i64 %i4
  store float %y0, ptr addrspace(1) %q4
  %i5 = add i64 %b64, 5
  %q5 = getelementptr float, ptr addrspace(1) %o, i64 %i5
  store float %y1, ptr addrspace(1) %q5
  %i6 = add i64 %b64, 6
  %q6 = getelementptr float, ptr addrspace(1) %o, i64 %i6
  store float %z0, ptr addrspace(1) %q6
  %i7 = add i64 %b64, 7
  %q7 = getelementptr float, ptr addrspace(1) %o, i64 %i7
  store float %z1, ptr addrspace(1) %q7
  %i8 = add i64 %b64, 8
  %q8 = getelementptr float, ptr addrspace(1) %o, i64 %i8
  store float %s3, ptr addrspace(1) %q8
  %i9 = add i64 %b64, 9
  %q9 = getelementptr float, ptr addrspace(1) %o, i64 %i9
  store float %s4, ptr addrspace(1) %q9
  ret void
}
define internal fastcc %struct.VO @outer(i32 %t) {
entry:
  %m = call fastcc %struct.VO @mk(i32 %t)
  %s = call fastcc %struct.VO @scale(%struct.VO %m, float 2.0)
  ret %struct.VO %s
}
define internal fastcc %struct.VO @scale(%struct.VO %in, float %k) {
entry:
  %i0 = extractvalue %struct.VO %in, 0
  %i1 = extractvalue %struct.VO %in, 1
  %i2 = extractvalue %struct.VO %in, 2
  %i3 = extractvalue %struct.VO %in, 3
  %i4 = extractvalue %struct.VO %in, 4
  %i5 = extractvalue %struct.VO %in, 5
  %kv4 = insertelement <4 x float> undef, float %k, i64 0
  %kv4b = shufflevector <4 x float> %kv4, <4 x float> undef, <4 x i32> zeroinitializer
  %kv2 = shufflevector <4 x float> %kv4, <4 x float> undef, <2 x i32> zeroinitializer
  %o0 = fmul <4 x float> %i0, %kv4b
  %o1 = fmul <2 x float> %i1, %kv2
  %o2 = fmul <2 x float> %i2, %kv2
  %o3 = fmul float %i3, %k
  %o4 = fmul float %i4, %k
  %r0 = insertvalue %struct.VO undef, <4 x float> %o0, 0
  %r1 = insertvalue %struct.VO %r0, <2 x float> %o1, 1
  %r2 = insertvalue %struct.VO %r1, <2 x float> %o2, 2
  %r3 = insertvalue %struct.VO %r2, float %o3, 3
  %r4 = insertvalue %struct.VO %r3, float %o4, 4
  %r5 = insertvalue %struct.VO %r4, [8 x i8] %i5, 5
  ret %struct.VO %r5
}
define internal fastcc %struct.VO @mk(i32 %t) {
entry:
  %f = uitofp i32 %t to float
  %f1 = fadd float %f, 1.0
  %f2 = fmul float %f, 2.0
  %a0 = insertelement <4 x float> undef, float %f, i64 0
  %a1 = insertelement <4 x float> %a0, float %f1, i64 1
  %a2 = insertelement <4 x float> %a1, float %f2, i64 2
  %a3 = insertelement <4 x float> %a2, float 7.0, i64 3
  %h0 = fmul float %f, 0.5
  %h1 = fadd float %f, 3.0
  %b0 = insertelement <2 x float> undef, float %h0, i64 0
  %b1 = insertelement <2 x float> %b0, float %h1, i64 1
  %m0 = fsub float %f, 1.0
  %c0 = insertelement <2 x float> undef, float %m0, i64 0
  %c1 = insertelement <2 x float> %c0, float 4.0, i64 1
  %sq = fmul float %f, %f
  %fq = fadd float %f, 0.25
  %r0 = insertvalue %struct.VO undef, <4 x float> %a3, 0
  %r1 = insertvalue %struct.VO %r0, <2 x float> %b1, 1
  %r2 = insertvalue %struct.VO %r1, <2 x float> %c1, 2
  %r3 = insertvalue %struct.VO %r2, float %sq, 3
  %r4 = insertvalue %struct.VO %r3, float %fq, 4
  %r5 = insertvalue %struct.VO %r4, [8 x i8] zeroinitializer, 5
  ret %struct.VO %r5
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
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"o"}
!12 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !12}
