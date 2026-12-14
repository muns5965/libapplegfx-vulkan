target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
declare float @air.fast_rint.f32(float)
declare float @air.fast_log10.f32(float)
declare float @air.fast_exp10.f32(float)
declare float @air.fast_length_squared.f32(float)
declare <4 x float> @air.fast_rint.v4f32(<4 x float>)
declare half @air.fast_rint.f16(half)
declare float @air.precise_rint.f32(float)
declare float @air.precise_log10.f32(float)
declare float @air.precise_exp10.f32(float)
declare float @air.precise_length_squared.f32(float)
declare <4 x float> @air.precise_rint.v4f32(<4 x float>)
declare half @air.precise_rint.f16(half)
define void @oracle_16(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
entry:
  %t64 = zext i32 %tid to i64
  %v1 = add i32 %tid, 0
  %v2 = and i32 %v1, 1023
  %v3 = add i32 %v2, 0
  %v4 = zext i32 %v3 to i64
  %p5 = getelementptr i32, ptr addrspace(1) %c, i64 %v4
  %v6 = load i32, ptr addrspace(1) %p5, align 4
  %v7 = bitcast i32 %v6 to float
  %r8 = call float @air.fast_rint.f32(float %v7)
  %v9 = bitcast float %r8 to i32
  %v10 = add i32 %tid, 0
  %v11 = shl i32 %v10, 2
  %v12 = add i32 %v11, 0
  %v13 = zext i32 %v12 to i64
  %p14 = getelementptr i32, ptr addrspace(1) %o, i64 %v13
  store i32 %v9, ptr addrspace(1) %p14, align 4
  %v15 = add i32 %tid, 0
  %v16 = and i32 %v15, 1023
  %v17 = add i32 %v16, 0
  %v18 = zext i32 %v17 to i64
  %p19 = getelementptr i32, ptr addrspace(1) %c, i64 %v18
  %v20 = load i32, ptr addrspace(1) %p19, align 4
  %v21 = bitcast i32 %v20 to float
  %r22 = call float @air.fast_log10.f32(float %v21)
  %v23 = bitcast float %r22 to i32
  %v24 = add i32 %tid, 1024
  %v25 = shl i32 %v24, 2
  %v26 = add i32 %v25, 0
  %v27 = zext i32 %v26 to i64
  %p28 = getelementptr i32, ptr addrspace(1) %o, i64 %v27
  store i32 %v23, ptr addrspace(1) %p28, align 4
  %v29 = add i32 %tid, 0
  %v30 = and i32 %v29, 1023
  %v31 = add i32 %v30, 0
  %v32 = zext i32 %v31 to i64
  %p33 = getelementptr i32, ptr addrspace(1) %c, i64 %v32
  %v34 = load i32, ptr addrspace(1) %p33, align 4
  %v35 = bitcast i32 %v34 to float
  %r36 = call float @air.fast_exp10.f32(float %v35)
  %v37 = bitcast float %r36 to i32
  %v38 = add i32 %tid, 2048
  %v39 = shl i32 %v38, 2
  %v40 = add i32 %v39, 0
  %v41 = zext i32 %v40 to i64
  %p42 = getelementptr i32, ptr addrspace(1) %o, i64 %v41
  store i32 %v37, ptr addrspace(1) %p42, align 4
  %v43 = add i32 %tid, 0
  %v44 = and i32 %v43, 1023
  %v45 = add i32 %v44, 0
  %v46 = zext i32 %v45 to i64
  %p47 = getelementptr i32, ptr addrspace(1) %c, i64 %v46
  %v48 = load i32, ptr addrspace(1) %p47, align 4
  %v49 = bitcast i32 %v48 to float
  %r50 = call float @air.fast_length_squared.f32(float %v49)
  %v51 = bitcast float %r50 to i32
  %v52 = add i32 %tid, 3072
  %v53 = shl i32 %v52, 2
  %v54 = add i32 %v53, 0
  %v55 = zext i32 %v54 to i64
  %p56 = getelementptr i32, ptr addrspace(1) %o, i64 %v55
  store i32 %v51, ptr addrspace(1) %p56, align 4
  %v57 = add i32 %tid, 0
  %v58 = and i32 %v57, 1023
  %v59 = add i32 %v58, 0
  %v60 = zext i32 %v59 to i64
  %p61 = getelementptr i32, ptr addrspace(1) %c, i64 %v60
  %v62 = load i32, ptr addrspace(1) %p61, align 4
  %v63 = bitcast i32 %v62 to float
  %v64 = insertelement <4 x float> poison, float %v63, i32 0
  %v65 = add i32 %tid, 1
  %v66 = and i32 %v65, 1023
  %v67 = add i32 %v66, 0
  %v68 = zext i32 %v67 to i64
  %p69 = getelementptr i32, ptr addrspace(1) %c, i64 %v68
  %v70 = load i32, ptr addrspace(1) %p69, align 4
  %v71 = bitcast i32 %v70 to float
  %v72 = insertelement <4 x float> %v64, float %v71, i32 1
  %v73 = add i32 %tid, 2
  %v74 = and i32 %v73, 1023
  %v75 = add i32 %v74, 0
  %v76 = zext i32 %v75 to i64
  %p77 = getelementptr i32, ptr addrspace(1) %c, i64 %v76
  %v78 = load i32, ptr addrspace(1) %p77, align 4
  %v79 = bitcast i32 %v78 to float
  %v80 = insertelement <4 x float> %v72, float %v79, i32 2
  %v81 = add i32 %tid, 3
  %v82 = and i32 %v81, 1023
  %v83 = add i32 %v82, 0
  %v84 = zext i32 %v83 to i64
  %p85 = getelementptr i32, ptr addrspace(1) %c, i64 %v84
  %v86 = load i32, ptr addrspace(1) %p85, align 4
  %v87 = bitcast i32 %v86 to float
  %v88 = insertelement <4 x float> %v80, float %v87, i32 3
  %r89 = call <4 x float> @air.fast_rint.v4f32(<4 x float> %v88)
  %v90 = extractelement <4 x float> %r89, i32 0
  %v91 = bitcast float %v90 to i32
  %v92 = extractelement <4 x float> %r89, i32 1
  %v93 = bitcast float %v92 to i32
  %v94 = extractelement <4 x float> %r89, i32 2
  %v95 = bitcast float %v94 to i32
  %v96 = extractelement <4 x float> %r89, i32 3
  %v97 = bitcast float %v96 to i32
  %v98 = add i32 %tid, 4096
  %v99 = shl i32 %v98, 2
  %v100 = add i32 %v99, 0
  %v101 = zext i32 %v100 to i64
  %p102 = getelementptr i32, ptr addrspace(1) %o, i64 %v101
  store i32 %v91, ptr addrspace(1) %p102, align 4
  %v103 = add i32 %tid, 4096
  %v104 = shl i32 %v103, 2
  %v105 = add i32 %v104, 1
  %v106 = zext i32 %v105 to i64
  %p107 = getelementptr i32, ptr addrspace(1) %o, i64 %v106
  store i32 %v93, ptr addrspace(1) %p107, align 4
  %v108 = add i32 %tid, 4096
  %v109 = shl i32 %v108, 2
  %v110 = add i32 %v109, 2
  %v111 = zext i32 %v110 to i64
  %p112 = getelementptr i32, ptr addrspace(1) %o, i64 %v111
  store i32 %v95, ptr addrspace(1) %p112, align 4
  %v113 = add i32 %tid, 4096
  %v114 = shl i32 %v113, 2
  %v115 = add i32 %v114, 3
  %v116 = zext i32 %v115 to i64
  %p117 = getelementptr i32, ptr addrspace(1) %o, i64 %v116
  store i32 %v97, ptr addrspace(1) %p117, align 4
  %v118 = add i32 %tid, 0
  %v119 = and i32 %v118, 1023
  %v120 = add i32 %v119, 0
  %v121 = zext i32 %v120 to i64
  %p122 = getelementptr i32, ptr addrspace(1) %c, i64 %v121
  %v123 = load i32, ptr addrspace(1) %p122, align 4
  %v125 = bitcast i32 %v123 to float
  %v124 = fptrunc float %v125 to half
  %r126 = call half @air.fast_rint.f16(half %v124)
  %v127 = bitcast half %r126 to i16
  %v128 = zext i16 %v127 to i32
  %v129 = add i32 %tid, 5120
  %v130 = shl i32 %v129, 2
  %v131 = add i32 %v130, 0
  %v132 = zext i32 %v131 to i64
  %p133 = getelementptr i32, ptr addrspace(1) %o, i64 %v132
  store i32 %v128, ptr addrspace(1) %p133, align 4
  %v134 = add i32 %tid, 0
  %v135 = and i32 %v134, 1023
  %v136 = add i32 %v135, 0
  %v137 = zext i32 %v136 to i64
  %p138 = getelementptr i32, ptr addrspace(1) %c, i64 %v137
  %v139 = load i32, ptr addrspace(1) %p138, align 4
  %v140 = bitcast i32 %v139 to float
  %r141 = call float @air.precise_rint.f32(float %v140)
  %v142 = bitcast float %r141 to i32
  %v143 = add i32 %tid, 6144
  %v144 = shl i32 %v143, 2
  %v145 = add i32 %v144, 0
  %v146 = zext i32 %v145 to i64
  %p147 = getelementptr i32, ptr addrspace(1) %o, i64 %v146
  store i32 %v142, ptr addrspace(1) %p147, align 4
  %v148 = add i32 %tid, 0
  %v149 = and i32 %v148, 1023
  %v150 = add i32 %v149, 0
  %v151 = zext i32 %v150 to i64
  %p152 = getelementptr i32, ptr addrspace(1) %c, i64 %v151
  %v153 = load i32, ptr addrspace(1) %p152, align 4
  %v154 = bitcast i32 %v153 to float
  %r155 = call float @air.precise_log10.f32(float %v154)
  %v156 = bitcast float %r155 to i32
  %v157 = add i32 %tid, 7168
  %v158 = shl i32 %v157, 2
  %v159 = add i32 %v158, 0
  %v160 = zext i32 %v159 to i64
  %p161 = getelementptr i32, ptr addrspace(1) %o, i64 %v160
  store i32 %v156, ptr addrspace(1) %p161, align 4
  %v162 = add i32 %tid, 0
  %v163 = and i32 %v162, 1023
  %v164 = add i32 %v163, 0
  %v165 = zext i32 %v164 to i64
  %p166 = getelementptr i32, ptr addrspace(1) %c, i64 %v165
  %v167 = load i32, ptr addrspace(1) %p166, align 4
  %v168 = bitcast i32 %v167 to float
  %r169 = call float @air.precise_exp10.f32(float %v168)
  %v170 = bitcast float %r169 to i32
  %v171 = add i32 %tid, 8192
  %v172 = shl i32 %v171, 2
  %v173 = add i32 %v172, 0
  %v174 = zext i32 %v173 to i64
  %p175 = getelementptr i32, ptr addrspace(1) %o, i64 %v174
  store i32 %v170, ptr addrspace(1) %p175, align 4
  %v176 = add i32 %tid, 0
  %v177 = and i32 %v176, 1023
  %v178 = add i32 %v177, 0
  %v179 = zext i32 %v178 to i64
  %p180 = getelementptr i32, ptr addrspace(1) %c, i64 %v179
  %v181 = load i32, ptr addrspace(1) %p180, align 4
  %v182 = bitcast i32 %v181 to float
  %r183 = call float @air.precise_length_squared.f32(float %v182)
  %v184 = bitcast float %r183 to i32
  %v185 = add i32 %tid, 9216
  %v186 = shl i32 %v185, 2
  %v187 = add i32 %v186, 0
  %v188 = zext i32 %v187 to i64
  %p189 = getelementptr i32, ptr addrspace(1) %o, i64 %v188
  store i32 %v184, ptr addrspace(1) %p189, align 4
  %v190 = add i32 %tid, 0
  %v191 = and i32 %v190, 1023
  %v192 = add i32 %v191, 0
  %v193 = zext i32 %v192 to i64
  %p194 = getelementptr i32, ptr addrspace(1) %c, i64 %v193
  %v195 = load i32, ptr addrspace(1) %p194, align 4
  %v196 = bitcast i32 %v195 to float
  %v197 = insertelement <4 x float> poison, float %v196, i32 0
  %v198 = add i32 %tid, 1
  %v199 = and i32 %v198, 1023
  %v200 = add i32 %v199, 0
  %v201 = zext i32 %v200 to i64
  %p202 = getelementptr i32, ptr addrspace(1) %c, i64 %v201
  %v203 = load i32, ptr addrspace(1) %p202, align 4
  %v204 = bitcast i32 %v203 to float
  %v205 = insertelement <4 x float> %v197, float %v204, i32 1
  %v206 = add i32 %tid, 2
  %v207 = and i32 %v206, 1023
  %v208 = add i32 %v207, 0
  %v209 = zext i32 %v208 to i64
  %p210 = getelementptr i32, ptr addrspace(1) %c, i64 %v209
  %v211 = load i32, ptr addrspace(1) %p210, align 4
  %v212 = bitcast i32 %v211 to float
  %v213 = insertelement <4 x float> %v205, float %v212, i32 2
  %v214 = add i32 %tid, 3
  %v215 = and i32 %v214, 1023
  %v216 = add i32 %v215, 0
  %v217 = zext i32 %v216 to i64
  %p218 = getelementptr i32, ptr addrspace(1) %c, i64 %v217
  %v219 = load i32, ptr addrspace(1) %p218, align 4
  %v220 = bitcast i32 %v219 to float
  %v221 = insertelement <4 x float> %v213, float %v220, i32 3
  %r222 = call <4 x float> @air.precise_rint.v4f32(<4 x float> %v221)
  %v223 = extractelement <4 x float> %r222, i32 0
  %v224 = bitcast float %v223 to i32
  %v225 = extractelement <4 x float> %r222, i32 1
  %v226 = bitcast float %v225 to i32
  %v227 = extractelement <4 x float> %r222, i32 2
  %v228 = bitcast float %v227 to i32
  %v229 = extractelement <4 x float> %r222, i32 3
  %v230 = bitcast float %v229 to i32
  %v231 = add i32 %tid, 10240
  %v232 = shl i32 %v231, 2
  %v233 = add i32 %v232, 0
  %v234 = zext i32 %v233 to i64
  %p235 = getelementptr i32, ptr addrspace(1) %o, i64 %v234
  store i32 %v224, ptr addrspace(1) %p235, align 4
  %v236 = add i32 %tid, 10240
  %v237 = shl i32 %v236, 2
  %v238 = add i32 %v237, 1
  %v239 = zext i32 %v238 to i64
  %p240 = getelementptr i32, ptr addrspace(1) %o, i64 %v239
  store i32 %v226, ptr addrspace(1) %p240, align 4
  %v241 = add i32 %tid, 10240
  %v242 = shl i32 %v241, 2
  %v243 = add i32 %v242, 2
  %v244 = zext i32 %v243 to i64
  %p245 = getelementptr i32, ptr addrspace(1) %o, i64 %v244
  store i32 %v228, ptr addrspace(1) %p245, align 4
  %v246 = add i32 %tid, 10240
  %v247 = shl i32 %v246, 2
  %v248 = add i32 %v247, 3
  %v249 = zext i32 %v248 to i64
  %p250 = getelementptr i32, ptr addrspace(1) %o, i64 %v249
  store i32 %v230, ptr addrspace(1) %p250, align 4
  %v251 = add i32 %tid, 0
  %v252 = and i32 %v251, 1023
  %v253 = add i32 %v252, 0
  %v254 = zext i32 %v253 to i64
  %p255 = getelementptr i32, ptr addrspace(1) %c, i64 %v254
  %v256 = load i32, ptr addrspace(1) %p255, align 4
  %v258 = bitcast i32 %v256 to float
  %v257 = fptrunc float %v258 to half
  %r259 = call half @air.precise_rint.f16(half %v257)
  %v260 = bitcast half %r259 to i16
  %v261 = zext i16 %v260 to i32
  %v262 = add i32 %tid, 11264
  %v263 = shl i32 %v262, 2
  %v264 = add i32 %v263, 0
  %v265 = zext i32 %v264 to i64
  %p266 = getelementptr i32, ptr addrspace(1) %o, i64 %v265
  store i32 %v261, ptr addrspace(1) %p266, align 4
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
!20 = !{ptr @oracle_16, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
