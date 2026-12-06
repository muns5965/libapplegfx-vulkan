target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
declare float @air.convert.f.f32.u.i1(i1)
declare i32 @air.convert.u.i32.u.i1(i1)
declare half @air.convert.f.f16.u.i32(i32)
declare i64 @air.convert.s.i64.s.i32(i32)
declare i64 @air.convert.u.i64.u.i32(i32)
declare <2 x i32> @air.convert.s.v2i32.u.v2i16(<2 x i16>)
declare <2 x float> @air.convert.f.v2f32.u.v2i16(<2 x i16>)
declare <4 x float> @air.unpack.snorm4x8.v4f32(i32)
declare <4 x float> @air.unpack.unorm4x8.v4f32(i32)
declare <2 x float> @air.unpack.unorm2x16.v2f32(i32)
declare <2 x float> @air.unpack.snorm2x16.v2f32(i32)
declare <2 x float> @air.unpack.half2x16.v2f32(i32)
declare <4 x float> @air.unpack.unorm10a2.v4f32(i32)
declare <4 x float> @air.unpack.unorm4x8_srgb.v4f32(i32)
declare i32 @air.simd_sum.i32(i32)
declare i32 @air.simd_product.i32(i32)
declare i32 @air.simd_prefix_inclusive_sum.i32(i32)
declare i32 @air.simd_prefix_exclusive_sum.i32(i32)
declare i32 @air.simd_prefix_inclusive_product.i32(i32)
declare i32 @air.simd_prefix_exclusive_product.i32(i32)
declare i32 @air.quad_sum.i32(i32)
declare i32 @air.quad_prefix_inclusive_sum.i32(i32)
declare i32 @air.quad_prefix_exclusive_sum.i32(i32)
declare i32 @air.quad_prefix_exclusive_product.i32(i32)
declare i16 @air.simd_sum.i16(i16)
declare i16 @air.simd_product.i16(i16)
declare i16 @air.simd_prefix_inclusive_sum.i16(i16)
declare i16 @air.simd_prefix_exclusive_sum.i16(i16)
declare i16 @air.simd_prefix_inclusive_product.i16(i16)
declare i16 @air.simd_prefix_exclusive_product.i16(i16)
declare i16 @air.quad_sum.i16(i16)
declare i16 @air.quad_prefix_inclusive_sum.i16(i16)
declare i16 @air.quad_prefix_exclusive_sum.i16(i16)
declare i16 @air.quad_prefix_exclusive_product.i16(i16)
declare i32 @llvm.smul.fix.sat.i32(i32, i32, i32)
declare i16 @llvm.smul.fix.sat.i16(i16, i16, i32)
define void @oracle_13(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
entry:
  %t64 = zext i32 %tid to i64
  %v1 = add i32 %tid, 0
  %v2 = and i32 %v1, 1023
  %v3 = add i32 %v2, 0
  %v4 = zext i32 %v3 to i64
  %p5 = getelementptr i32, ptr addrspace(1) %c, i64 %v4
  %v6 = load i32, ptr addrspace(1) %p5, align 4
  %v8 = and i32 %v6, 1
  %v7 = icmp ne i32 %v8, 0
  %r9 = call float @air.convert.f.f32.u.i1(i1 %v7)
  %v10 = bitcast float %r9 to i32
  %v11 = add i32 %tid, 0
  %v12 = shl i32 %v11, 2
  %v13 = add i32 %v12, 0
  %v14 = zext i32 %v13 to i64
  %p15 = getelementptr i32, ptr addrspace(1) %o, i64 %v14
  store i32 %v10, ptr addrspace(1) %p15, align 4
  %v16 = add i32 %tid, 0
  %v17 = and i32 %v16, 1023
  %v18 = add i32 %v17, 0
  %v19 = zext i32 %v18 to i64
  %p20 = getelementptr i32, ptr addrspace(1) %c, i64 %v19
  %v21 = load i32, ptr addrspace(1) %p20, align 4
  %v23 = and i32 %v21, 1
  %v22 = icmp ne i32 %v23, 0
  %r24 = call i32 @air.convert.u.i32.u.i1(i1 %v22)
  %v25 = add i32 %tid, 1024
  %v26 = shl i32 %v25, 2
  %v27 = add i32 %v26, 0
  %v28 = zext i32 %v27 to i64
  %p29 = getelementptr i32, ptr addrspace(1) %o, i64 %v28
  store i32 %r24, ptr addrspace(1) %p29, align 4
  %v30 = add i32 %tid, 0
  %v31 = and i32 %v30, 1023
  %v32 = add i32 %v31, 0
  %v33 = zext i32 %v32 to i64
  %p34 = getelementptr i32, ptr addrspace(1) %c, i64 %v33
  %v35 = load i32, ptr addrspace(1) %p34, align 4
  %r37 = call half @air.convert.f.f16.u.i32(i32 %v35)
  %v38 = bitcast half %r37 to i16
  %v39 = zext i16 %v38 to i32
  %v40 = add i32 %tid, 2048
  %v41 = shl i32 %v40, 2
  %v42 = add i32 %v41, 0
  %v43 = zext i32 %v42 to i64
  %p44 = getelementptr i32, ptr addrspace(1) %o, i64 %v43
  store i32 %v39, ptr addrspace(1) %p44, align 4
  %v45 = add i32 %tid, 0
  %v46 = and i32 %v45, 1023
  %v47 = add i32 %v46, 0
  %v48 = zext i32 %v47 to i64
  %p49 = getelementptr i32, ptr addrspace(1) %c, i64 %v48
  %v50 = load i32, ptr addrspace(1) %p49, align 4
  %r52 = call i64 @air.convert.s.i64.s.i32(i32 %v50)
  %v53 = trunc i64 %r52 to i32
  %v54 = lshr i64 %r52, 32
  %v55 = trunc i64 %v54 to i32
  %v56 = add i32 %tid, 3072
  %v57 = shl i32 %v56, 2
  %v58 = add i32 %v57, 0
  %v59 = zext i32 %v58 to i64
  %p60 = getelementptr i32, ptr addrspace(1) %o, i64 %v59
  store i32 %v53, ptr addrspace(1) %p60, align 4
  %v61 = add i32 %tid, 3072
  %v62 = shl i32 %v61, 2
  %v63 = add i32 %v62, 1
  %v64 = zext i32 %v63 to i64
  %p65 = getelementptr i32, ptr addrspace(1) %o, i64 %v64
  store i32 %v55, ptr addrspace(1) %p65, align 4
  %v66 = add i32 %tid, 0
  %v67 = and i32 %v66, 1023
  %v68 = add i32 %v67, 0
  %v69 = zext i32 %v68 to i64
  %p70 = getelementptr i32, ptr addrspace(1) %c, i64 %v69
  %v71 = load i32, ptr addrspace(1) %p70, align 4
  %r73 = call i64 @air.convert.u.i64.u.i32(i32 %v71)
  %v74 = trunc i64 %r73 to i32
  %v75 = lshr i64 %r73, 32
  %v76 = trunc i64 %v75 to i32
  %v77 = add i32 %tid, 4096
  %v78 = shl i32 %v77, 2
  %v79 = add i32 %v78, 0
  %v80 = zext i32 %v79 to i64
  %p81 = getelementptr i32, ptr addrspace(1) %o, i64 %v80
  store i32 %v74, ptr addrspace(1) %p81, align 4
  %v82 = add i32 %tid, 4096
  %v83 = shl i32 %v82, 2
  %v84 = add i32 %v83, 1
  %v85 = zext i32 %v84 to i64
  %p86 = getelementptr i32, ptr addrspace(1) %o, i64 %v85
  store i32 %v76, ptr addrspace(1) %p86, align 4
  %v87 = add i32 %tid, 0
  %v88 = and i32 %v87, 1023
  %v89 = add i32 %v88, 0
  %v90 = zext i32 %v89 to i64
  %p91 = getelementptr i32, ptr addrspace(1) %c, i64 %v90
  %v92 = load i32, ptr addrspace(1) %p91, align 4
  %v93 = trunc i32 %v92 to i16
  %v94 = insertelement <2 x i16> poison, i16 %v93, i32 0
  %v95 = add i32 %tid, 1
  %v96 = and i32 %v95, 1023
  %v97 = add i32 %v96, 0
  %v98 = zext i32 %v97 to i64
  %p99 = getelementptr i32, ptr addrspace(1) %c, i64 %v98
  %v100 = load i32, ptr addrspace(1) %p99, align 4
  %v101 = trunc i32 %v100 to i16
  %v102 = insertelement <2 x i16> %v94, i16 %v101, i32 1
  %r103 = call <2 x i32> @air.convert.s.v2i32.u.v2i16(<2 x i16> %v102)
  %v104 = extractelement <2 x i32> %r103, i32 0
  %v105 = extractelement <2 x i32> %r103, i32 1
  %v106 = add i32 %tid, 5120
  %v107 = shl i32 %v106, 2
  %v108 = add i32 %v107, 0
  %v109 = zext i32 %v108 to i64
  %p110 = getelementptr i32, ptr addrspace(1) %o, i64 %v109
  store i32 %v104, ptr addrspace(1) %p110, align 4
  %v111 = add i32 %tid, 5120
  %v112 = shl i32 %v111, 2
  %v113 = add i32 %v112, 1
  %v114 = zext i32 %v113 to i64
  %p115 = getelementptr i32, ptr addrspace(1) %o, i64 %v114
  store i32 %v105, ptr addrspace(1) %p115, align 4
  %v116 = add i32 %tid, 0
  %v117 = and i32 %v116, 1023
  %v118 = add i32 %v117, 0
  %v119 = zext i32 %v118 to i64
  %p120 = getelementptr i32, ptr addrspace(1) %c, i64 %v119
  %v121 = load i32, ptr addrspace(1) %p120, align 4
  %v122 = trunc i32 %v121 to i16
  %v123 = insertelement <2 x i16> poison, i16 %v122, i32 0
  %v124 = add i32 %tid, 1
  %v125 = and i32 %v124, 1023
  %v126 = add i32 %v125, 0
  %v127 = zext i32 %v126 to i64
  %p128 = getelementptr i32, ptr addrspace(1) %c, i64 %v127
  %v129 = load i32, ptr addrspace(1) %p128, align 4
  %v130 = trunc i32 %v129 to i16
  %v131 = insertelement <2 x i16> %v123, i16 %v130, i32 1
  %r132 = call <2 x float> @air.convert.f.v2f32.u.v2i16(<2 x i16> %v131)
  %v133 = extractelement <2 x float> %r132, i32 0
  %v134 = bitcast float %v133 to i32
  %v135 = extractelement <2 x float> %r132, i32 1
  %v136 = bitcast float %v135 to i32
  %v137 = add i32 %tid, 6144
  %v138 = shl i32 %v137, 2
  %v139 = add i32 %v138, 0
  %v140 = zext i32 %v139 to i64
  %p141 = getelementptr i32, ptr addrspace(1) %o, i64 %v140
  store i32 %v134, ptr addrspace(1) %p141, align 4
  %v142 = add i32 %tid, 6144
  %v143 = shl i32 %v142, 2
  %v144 = add i32 %v143, 1
  %v145 = zext i32 %v144 to i64
  %p146 = getelementptr i32, ptr addrspace(1) %o, i64 %v145
  store i32 %v136, ptr addrspace(1) %p146, align 4
  %v147 = add i32 %tid, 0
  %v148 = and i32 %v147, 1023
  %v149 = add i32 %v148, 0
  %v150 = zext i32 %v149 to i64
  %p151 = getelementptr i32, ptr addrspace(1) %c, i64 %v150
  %v152 = load i32, ptr addrspace(1) %p151, align 4
  %r154 = call <4 x float> @air.unpack.snorm4x8.v4f32(i32 %v152)
  %v155 = extractelement <4 x float> %r154, i32 0
  %v156 = bitcast float %v155 to i32
  %v157 = extractelement <4 x float> %r154, i32 1
  %v158 = bitcast float %v157 to i32
  %v159 = extractelement <4 x float> %r154, i32 2
  %v160 = bitcast float %v159 to i32
  %v161 = extractelement <4 x float> %r154, i32 3
  %v162 = bitcast float %v161 to i32
  %v163 = add i32 %tid, 7168
  %v164 = shl i32 %v163, 2
  %v165 = add i32 %v164, 0
  %v166 = zext i32 %v165 to i64
  %p167 = getelementptr i32, ptr addrspace(1) %o, i64 %v166
  store i32 %v156, ptr addrspace(1) %p167, align 4
  %v168 = add i32 %tid, 7168
  %v169 = shl i32 %v168, 2
  %v170 = add i32 %v169, 1
  %v171 = zext i32 %v170 to i64
  %p172 = getelementptr i32, ptr addrspace(1) %o, i64 %v171
  store i32 %v158, ptr addrspace(1) %p172, align 4
  %v173 = add i32 %tid, 7168
  %v174 = shl i32 %v173, 2
  %v175 = add i32 %v174, 2
  %v176 = zext i32 %v175 to i64
  %p177 = getelementptr i32, ptr addrspace(1) %o, i64 %v176
  store i32 %v160, ptr addrspace(1) %p177, align 4
  %v178 = add i32 %tid, 7168
  %v179 = shl i32 %v178, 2
  %v180 = add i32 %v179, 3
  %v181 = zext i32 %v180 to i64
  %p182 = getelementptr i32, ptr addrspace(1) %o, i64 %v181
  store i32 %v162, ptr addrspace(1) %p182, align 4
  %v183 = add i32 %tid, 0
  %v184 = and i32 %v183, 1023
  %v185 = add i32 %v184, 0
  %v186 = zext i32 %v185 to i64
  %p187 = getelementptr i32, ptr addrspace(1) %c, i64 %v186
  %v188 = load i32, ptr addrspace(1) %p187, align 4
  %r190 = call <4 x float> @air.unpack.unorm4x8.v4f32(i32 %v188)
  %v191 = extractelement <4 x float> %r190, i32 0
  %v192 = bitcast float %v191 to i32
  %v193 = extractelement <4 x float> %r190, i32 1
  %v194 = bitcast float %v193 to i32
  %v195 = extractelement <4 x float> %r190, i32 2
  %v196 = bitcast float %v195 to i32
  %v197 = extractelement <4 x float> %r190, i32 3
  %v198 = bitcast float %v197 to i32
  %v199 = add i32 %tid, 8192
  %v200 = shl i32 %v199, 2
  %v201 = add i32 %v200, 0
  %v202 = zext i32 %v201 to i64
  %p203 = getelementptr i32, ptr addrspace(1) %o, i64 %v202
  store i32 %v192, ptr addrspace(1) %p203, align 4
  %v204 = add i32 %tid, 8192
  %v205 = shl i32 %v204, 2
  %v206 = add i32 %v205, 1
  %v207 = zext i32 %v206 to i64
  %p208 = getelementptr i32, ptr addrspace(1) %o, i64 %v207
  store i32 %v194, ptr addrspace(1) %p208, align 4
  %v209 = add i32 %tid, 8192
  %v210 = shl i32 %v209, 2
  %v211 = add i32 %v210, 2
  %v212 = zext i32 %v211 to i64
  %p213 = getelementptr i32, ptr addrspace(1) %o, i64 %v212
  store i32 %v196, ptr addrspace(1) %p213, align 4
  %v214 = add i32 %tid, 8192
  %v215 = shl i32 %v214, 2
  %v216 = add i32 %v215, 3
  %v217 = zext i32 %v216 to i64
  %p218 = getelementptr i32, ptr addrspace(1) %o, i64 %v217
  store i32 %v198, ptr addrspace(1) %p218, align 4
  %v219 = add i32 %tid, 0
  %v220 = and i32 %v219, 1023
  %v221 = add i32 %v220, 0
  %v222 = zext i32 %v221 to i64
  %p223 = getelementptr i32, ptr addrspace(1) %c, i64 %v222
  %v224 = load i32, ptr addrspace(1) %p223, align 4
  %r226 = call <2 x float> @air.unpack.unorm2x16.v2f32(i32 %v224)
  %v227 = extractelement <2 x float> %r226, i32 0
  %v228 = bitcast float %v227 to i32
  %v229 = extractelement <2 x float> %r226, i32 1
  %v230 = bitcast float %v229 to i32
  %v231 = add i32 %tid, 9216
  %v232 = shl i32 %v231, 2
  %v233 = add i32 %v232, 0
  %v234 = zext i32 %v233 to i64
  %p235 = getelementptr i32, ptr addrspace(1) %o, i64 %v234
  store i32 %v228, ptr addrspace(1) %p235, align 4
  %v236 = add i32 %tid, 9216
  %v237 = shl i32 %v236, 2
  %v238 = add i32 %v237, 1
  %v239 = zext i32 %v238 to i64
  %p240 = getelementptr i32, ptr addrspace(1) %o, i64 %v239
  store i32 %v230, ptr addrspace(1) %p240, align 4
  %v241 = add i32 %tid, 0
  %v242 = and i32 %v241, 1023
  %v243 = add i32 %v242, 0
  %v244 = zext i32 %v243 to i64
  %p245 = getelementptr i32, ptr addrspace(1) %c, i64 %v244
  %v246 = load i32, ptr addrspace(1) %p245, align 4
  %r248 = call <2 x float> @air.unpack.snorm2x16.v2f32(i32 %v246)
  %v249 = extractelement <2 x float> %r248, i32 0
  %v250 = bitcast float %v249 to i32
  %v251 = extractelement <2 x float> %r248, i32 1
  %v252 = bitcast float %v251 to i32
  %v253 = add i32 %tid, 10240
  %v254 = shl i32 %v253, 2
  %v255 = add i32 %v254, 0
  %v256 = zext i32 %v255 to i64
  %p257 = getelementptr i32, ptr addrspace(1) %o, i64 %v256
  store i32 %v250, ptr addrspace(1) %p257, align 4
  %v258 = add i32 %tid, 10240
  %v259 = shl i32 %v258, 2
  %v260 = add i32 %v259, 1
  %v261 = zext i32 %v260 to i64
  %p262 = getelementptr i32, ptr addrspace(1) %o, i64 %v261
  store i32 %v252, ptr addrspace(1) %p262, align 4
  %v263 = add i32 %tid, 0
  %v264 = and i32 %v263, 1023
  %v265 = add i32 %v264, 0
  %v266 = zext i32 %v265 to i64
  %p267 = getelementptr i32, ptr addrspace(1) %c, i64 %v266
  %v268 = load i32, ptr addrspace(1) %p267, align 4
  %r270 = call <2 x float> @air.unpack.half2x16.v2f32(i32 %v268)
  %v271 = extractelement <2 x float> %r270, i32 0
  %v272 = bitcast float %v271 to i32
  %v273 = extractelement <2 x float> %r270, i32 1
  %v274 = bitcast float %v273 to i32
  %v275 = add i32 %tid, 11264
  %v276 = shl i32 %v275, 2
  %v277 = add i32 %v276, 0
  %v278 = zext i32 %v277 to i64
  %p279 = getelementptr i32, ptr addrspace(1) %o, i64 %v278
  store i32 %v272, ptr addrspace(1) %p279, align 4
  %v280 = add i32 %tid, 11264
  %v281 = shl i32 %v280, 2
  %v282 = add i32 %v281, 1
  %v283 = zext i32 %v282 to i64
  %p284 = getelementptr i32, ptr addrspace(1) %o, i64 %v283
  store i32 %v274, ptr addrspace(1) %p284, align 4
  %v285 = add i32 %tid, 0
  %v286 = and i32 %v285, 1023
  %v287 = add i32 %v286, 0
  %v288 = zext i32 %v287 to i64
  %p289 = getelementptr i32, ptr addrspace(1) %c, i64 %v288
  %v290 = load i32, ptr addrspace(1) %p289, align 4
  %r292 = call <4 x float> @air.unpack.unorm10a2.v4f32(i32 %v290)
  %v293 = extractelement <4 x float> %r292, i32 0
  %v294 = bitcast float %v293 to i32
  %v295 = extractelement <4 x float> %r292, i32 1
  %v296 = bitcast float %v295 to i32
  %v297 = extractelement <4 x float> %r292, i32 2
  %v298 = bitcast float %v297 to i32
  %v299 = extractelement <4 x float> %r292, i32 3
  %v300 = bitcast float %v299 to i32
  %v301 = add i32 %tid, 12288
  %v302 = shl i32 %v301, 2
  %v303 = add i32 %v302, 0
  %v304 = zext i32 %v303 to i64
  %p305 = getelementptr i32, ptr addrspace(1) %o, i64 %v304
  store i32 %v294, ptr addrspace(1) %p305, align 4
  %v306 = add i32 %tid, 12288
  %v307 = shl i32 %v306, 2
  %v308 = add i32 %v307, 1
  %v309 = zext i32 %v308 to i64
  %p310 = getelementptr i32, ptr addrspace(1) %o, i64 %v309
  store i32 %v296, ptr addrspace(1) %p310, align 4
  %v311 = add i32 %tid, 12288
  %v312 = shl i32 %v311, 2
  %v313 = add i32 %v312, 2
  %v314 = zext i32 %v313 to i64
  %p315 = getelementptr i32, ptr addrspace(1) %o, i64 %v314
  store i32 %v298, ptr addrspace(1) %p315, align 4
  %v316 = add i32 %tid, 12288
  %v317 = shl i32 %v316, 2
  %v318 = add i32 %v317, 3
  %v319 = zext i32 %v318 to i64
  %p320 = getelementptr i32, ptr addrspace(1) %o, i64 %v319
  store i32 %v300, ptr addrspace(1) %p320, align 4
  %v321 = add i32 %tid, 0
  %v322 = and i32 %v321, 1023
  %v323 = add i32 %v322, 0
  %v324 = zext i32 %v323 to i64
  %p325 = getelementptr i32, ptr addrspace(1) %c, i64 %v324
  %v326 = load i32, ptr addrspace(1) %p325, align 4
  %r328 = call <4 x float> @air.unpack.unorm4x8_srgb.v4f32(i32 %v326)
  %v329 = extractelement <4 x float> %r328, i32 0
  %v330 = bitcast float %v329 to i32
  %v331 = extractelement <4 x float> %r328, i32 1
  %v332 = bitcast float %v331 to i32
  %v333 = extractelement <4 x float> %r328, i32 2
  %v334 = bitcast float %v333 to i32
  %v335 = extractelement <4 x float> %r328, i32 3
  %v336 = bitcast float %v335 to i32
  %v337 = add i32 %tid, 13312
  %v338 = shl i32 %v337, 2
  %v339 = add i32 %v338, 0
  %v340 = zext i32 %v339 to i64
  %p341 = getelementptr i32, ptr addrspace(1) %o, i64 %v340
  store i32 %v330, ptr addrspace(1) %p341, align 4
  %v342 = add i32 %tid, 13312
  %v343 = shl i32 %v342, 2
  %v344 = add i32 %v343, 1
  %v345 = zext i32 %v344 to i64
  %p346 = getelementptr i32, ptr addrspace(1) %o, i64 %v345
  store i32 %v332, ptr addrspace(1) %p346, align 4
  %v347 = add i32 %tid, 13312
  %v348 = shl i32 %v347, 2
  %v349 = add i32 %v348, 2
  %v350 = zext i32 %v349 to i64
  %p351 = getelementptr i32, ptr addrspace(1) %o, i64 %v350
  store i32 %v334, ptr addrspace(1) %p351, align 4
  %v352 = add i32 %tid, 13312
  %v353 = shl i32 %v352, 2
  %v354 = add i32 %v353, 3
  %v355 = zext i32 %v354 to i64
  %p356 = getelementptr i32, ptr addrspace(1) %o, i64 %v355
  store i32 %v336, ptr addrspace(1) %p356, align 4
  %v357 = add i32 %tid, 0
  %v358 = and i32 %v357, 1023
  %v359 = add i32 %v358, 0
  %v360 = zext i32 %v359 to i64
  %p361 = getelementptr i32, ptr addrspace(1) %c, i64 %v360
  %v362 = load i32, ptr addrspace(1) %p361, align 4
  %r364 = call i32 @air.simd_sum.i32(i32 %v362)
  %v365 = add i32 %tid, 14336
  %v366 = shl i32 %v365, 2
  %v367 = add i32 %v366, 0
  %v368 = zext i32 %v367 to i64
  %p369 = getelementptr i32, ptr addrspace(1) %o, i64 %v368
  store i32 %r364, ptr addrspace(1) %p369, align 4
  %v370 = add i32 %tid, 0
  %v371 = and i32 %v370, 1023
  %v372 = add i32 %v371, 0
  %v373 = zext i32 %v372 to i64
  %p374 = getelementptr i32, ptr addrspace(1) %c, i64 %v373
  %v375 = load i32, ptr addrspace(1) %p374, align 4
  %r377 = call i32 @air.simd_product.i32(i32 %v375)
  %v378 = add i32 %tid, 15360
  %v379 = shl i32 %v378, 2
  %v380 = add i32 %v379, 0
  %v381 = zext i32 %v380 to i64
  %p382 = getelementptr i32, ptr addrspace(1) %o, i64 %v381
  store i32 %r377, ptr addrspace(1) %p382, align 4
  %v383 = add i32 %tid, 0
  %v384 = and i32 %v383, 1023
  %v385 = add i32 %v384, 0
  %v386 = zext i32 %v385 to i64
  %p387 = getelementptr i32, ptr addrspace(1) %c, i64 %v386
  %v388 = load i32, ptr addrspace(1) %p387, align 4
  %r390 = call i32 @air.simd_prefix_inclusive_sum.i32(i32 %v388)
  %v391 = add i32 %tid, 16384
  %v392 = shl i32 %v391, 2
  %v393 = add i32 %v392, 0
  %v394 = zext i32 %v393 to i64
  %p395 = getelementptr i32, ptr addrspace(1) %o, i64 %v394
  store i32 %r390, ptr addrspace(1) %p395, align 4
  %v396 = add i32 %tid, 0
  %v397 = and i32 %v396, 1023
  %v398 = add i32 %v397, 0
  %v399 = zext i32 %v398 to i64
  %p400 = getelementptr i32, ptr addrspace(1) %c, i64 %v399
  %v401 = load i32, ptr addrspace(1) %p400, align 4
  %r403 = call i32 @air.simd_prefix_exclusive_sum.i32(i32 %v401)
  %v404 = add i32 %tid, 17408
  %v405 = shl i32 %v404, 2
  %v406 = add i32 %v405, 0
  %v407 = zext i32 %v406 to i64
  %p408 = getelementptr i32, ptr addrspace(1) %o, i64 %v407
  store i32 %r403, ptr addrspace(1) %p408, align 4
  %v409 = add i32 %tid, 0
  %v410 = and i32 %v409, 1023
  %v411 = add i32 %v410, 0
  %v412 = zext i32 %v411 to i64
  %p413 = getelementptr i32, ptr addrspace(1) %c, i64 %v412
  %v414 = load i32, ptr addrspace(1) %p413, align 4
  %r416 = call i32 @air.simd_prefix_inclusive_product.i32(i32 %v414)
  %v417 = add i32 %tid, 18432
  %v418 = shl i32 %v417, 2
  %v419 = add i32 %v418, 0
  %v420 = zext i32 %v419 to i64
  %p421 = getelementptr i32, ptr addrspace(1) %o, i64 %v420
  store i32 %r416, ptr addrspace(1) %p421, align 4
  %v422 = add i32 %tid, 0
  %v423 = and i32 %v422, 1023
  %v424 = add i32 %v423, 0
  %v425 = zext i32 %v424 to i64
  %p426 = getelementptr i32, ptr addrspace(1) %c, i64 %v425
  %v427 = load i32, ptr addrspace(1) %p426, align 4
  %r429 = call i32 @air.simd_prefix_exclusive_product.i32(i32 %v427)
  %v430 = add i32 %tid, 19456
  %v431 = shl i32 %v430, 2
  %v432 = add i32 %v431, 0
  %v433 = zext i32 %v432 to i64
  %p434 = getelementptr i32, ptr addrspace(1) %o, i64 %v433
  store i32 %r429, ptr addrspace(1) %p434, align 4
  %v435 = add i32 %tid, 0
  %v436 = and i32 %v435, 1023
  %v437 = add i32 %v436, 0
  %v438 = zext i32 %v437 to i64
  %p439 = getelementptr i32, ptr addrspace(1) %c, i64 %v438
  %v440 = load i32, ptr addrspace(1) %p439, align 4
  %r442 = call i32 @air.quad_sum.i32(i32 %v440)
  %v443 = add i32 %tid, 20480
  %v444 = shl i32 %v443, 2
  %v445 = add i32 %v444, 0
  %v446 = zext i32 %v445 to i64
  %p447 = getelementptr i32, ptr addrspace(1) %o, i64 %v446
  store i32 %r442, ptr addrspace(1) %p447, align 4
  %v448 = add i32 %tid, 0
  %v449 = and i32 %v448, 1023
  %v450 = add i32 %v449, 0
  %v451 = zext i32 %v450 to i64
  %p452 = getelementptr i32, ptr addrspace(1) %c, i64 %v451
  %v453 = load i32, ptr addrspace(1) %p452, align 4
  %r455 = call i32 @air.quad_prefix_inclusive_sum.i32(i32 %v453)
  %v456 = add i32 %tid, 21504
  %v457 = shl i32 %v456, 2
  %v458 = add i32 %v457, 0
  %v459 = zext i32 %v458 to i64
  %p460 = getelementptr i32, ptr addrspace(1) %o, i64 %v459
  store i32 %r455, ptr addrspace(1) %p460, align 4
  %v461 = add i32 %tid, 0
  %v462 = and i32 %v461, 1023
  %v463 = add i32 %v462, 0
  %v464 = zext i32 %v463 to i64
  %p465 = getelementptr i32, ptr addrspace(1) %c, i64 %v464
  %v466 = load i32, ptr addrspace(1) %p465, align 4
  %r468 = call i32 @air.quad_prefix_exclusive_sum.i32(i32 %v466)
  %v469 = add i32 %tid, 22528
  %v470 = shl i32 %v469, 2
  %v471 = add i32 %v470, 0
  %v472 = zext i32 %v471 to i64
  %p473 = getelementptr i32, ptr addrspace(1) %o, i64 %v472
  store i32 %r468, ptr addrspace(1) %p473, align 4
  %v474 = add i32 %tid, 0
  %v475 = and i32 %v474, 1023
  %v476 = add i32 %v475, 0
  %v477 = zext i32 %v476 to i64
  %p478 = getelementptr i32, ptr addrspace(1) %c, i64 %v477
  %v479 = load i32, ptr addrspace(1) %p478, align 4
  %r481 = call i32 @air.quad_prefix_exclusive_product.i32(i32 %v479)
  %v482 = add i32 %tid, 23552
  %v483 = shl i32 %v482, 2
  %v484 = add i32 %v483, 0
  %v485 = zext i32 %v484 to i64
  %p486 = getelementptr i32, ptr addrspace(1) %o, i64 %v485
  store i32 %r481, ptr addrspace(1) %p486, align 4
  %v487 = add i32 %tid, 0
  %v488 = and i32 %v487, 1023
  %v489 = add i32 %v488, 0
  %v490 = zext i32 %v489 to i64
  %p491 = getelementptr i32, ptr addrspace(1) %c, i64 %v490
  %v492 = load i32, ptr addrspace(1) %p491, align 4
  %v493 = trunc i32 %v492 to i16
  %r494 = call i16 @air.simd_sum.i16(i16 %v493)
  %v495 = zext i16 %r494 to i32
  %v496 = add i32 %tid, 24576
  %v497 = shl i32 %v496, 2
  %v498 = add i32 %v497, 0
  %v499 = zext i32 %v498 to i64
  %p500 = getelementptr i32, ptr addrspace(1) %o, i64 %v499
  store i32 %v495, ptr addrspace(1) %p500, align 4
  %v501 = add i32 %tid, 0
  %v502 = and i32 %v501, 1023
  %v503 = add i32 %v502, 0
  %v504 = zext i32 %v503 to i64
  %p505 = getelementptr i32, ptr addrspace(1) %c, i64 %v504
  %v506 = load i32, ptr addrspace(1) %p505, align 4
  %v507 = trunc i32 %v506 to i16
  %r508 = call i16 @air.simd_product.i16(i16 %v507)
  %v509 = zext i16 %r508 to i32
  %v510 = add i32 %tid, 25600
  %v511 = shl i32 %v510, 2
  %v512 = add i32 %v511, 0
  %v513 = zext i32 %v512 to i64
  %p514 = getelementptr i32, ptr addrspace(1) %o, i64 %v513
  store i32 %v509, ptr addrspace(1) %p514, align 4
  %v515 = add i32 %tid, 0
  %v516 = and i32 %v515, 1023
  %v517 = add i32 %v516, 0
  %v518 = zext i32 %v517 to i64
  %p519 = getelementptr i32, ptr addrspace(1) %c, i64 %v518
  %v520 = load i32, ptr addrspace(1) %p519, align 4
  %v521 = trunc i32 %v520 to i16
  %r522 = call i16 @air.simd_prefix_inclusive_sum.i16(i16 %v521)
  %v523 = zext i16 %r522 to i32
  %v524 = add i32 %tid, 26624
  %v525 = shl i32 %v524, 2
  %v526 = add i32 %v525, 0
  %v527 = zext i32 %v526 to i64
  %p528 = getelementptr i32, ptr addrspace(1) %o, i64 %v527
  store i32 %v523, ptr addrspace(1) %p528, align 4
  %v529 = add i32 %tid, 0
  %v530 = and i32 %v529, 1023
  %v531 = add i32 %v530, 0
  %v532 = zext i32 %v531 to i64
  %p533 = getelementptr i32, ptr addrspace(1) %c, i64 %v532
  %v534 = load i32, ptr addrspace(1) %p533, align 4
  %v535 = trunc i32 %v534 to i16
  %r536 = call i16 @air.simd_prefix_exclusive_sum.i16(i16 %v535)
  %v537 = zext i16 %r536 to i32
  %v538 = add i32 %tid, 27648
  %v539 = shl i32 %v538, 2
  %v540 = add i32 %v539, 0
  %v541 = zext i32 %v540 to i64
  %p542 = getelementptr i32, ptr addrspace(1) %o, i64 %v541
  store i32 %v537, ptr addrspace(1) %p542, align 4
  %v543 = add i32 %tid, 0
  %v544 = and i32 %v543, 1023
  %v545 = add i32 %v544, 0
  %v546 = zext i32 %v545 to i64
  %p547 = getelementptr i32, ptr addrspace(1) %c, i64 %v546
  %v548 = load i32, ptr addrspace(1) %p547, align 4
  %v549 = trunc i32 %v548 to i16
  %r550 = call i16 @air.simd_prefix_inclusive_product.i16(i16 %v549)
  %v551 = zext i16 %r550 to i32
  %v552 = add i32 %tid, 28672
  %v553 = shl i32 %v552, 2
  %v554 = add i32 %v553, 0
  %v555 = zext i32 %v554 to i64
  %p556 = getelementptr i32, ptr addrspace(1) %o, i64 %v555
  store i32 %v551, ptr addrspace(1) %p556, align 4
  %v557 = add i32 %tid, 0
  %v558 = and i32 %v557, 1023
  %v559 = add i32 %v558, 0
  %v560 = zext i32 %v559 to i64
  %p561 = getelementptr i32, ptr addrspace(1) %c, i64 %v560
  %v562 = load i32, ptr addrspace(1) %p561, align 4
  %v563 = trunc i32 %v562 to i16
  %r564 = call i16 @air.simd_prefix_exclusive_product.i16(i16 %v563)
  %v565 = zext i16 %r564 to i32
  %v566 = add i32 %tid, 29696
  %v567 = shl i32 %v566, 2
  %v568 = add i32 %v567, 0
  %v569 = zext i32 %v568 to i64
  %p570 = getelementptr i32, ptr addrspace(1) %o, i64 %v569
  store i32 %v565, ptr addrspace(1) %p570, align 4
  %v571 = add i32 %tid, 0
  %v572 = and i32 %v571, 1023
  %v573 = add i32 %v572, 0
  %v574 = zext i32 %v573 to i64
  %p575 = getelementptr i32, ptr addrspace(1) %c, i64 %v574
  %v576 = load i32, ptr addrspace(1) %p575, align 4
  %v577 = trunc i32 %v576 to i16
  %r578 = call i16 @air.quad_sum.i16(i16 %v577)
  %v579 = zext i16 %r578 to i32
  %v580 = add i32 %tid, 30720
  %v581 = shl i32 %v580, 2
  %v582 = add i32 %v581, 0
  %v583 = zext i32 %v582 to i64
  %p584 = getelementptr i32, ptr addrspace(1) %o, i64 %v583
  store i32 %v579, ptr addrspace(1) %p584, align 4
  %v585 = add i32 %tid, 0
  %v586 = and i32 %v585, 1023
  %v587 = add i32 %v586, 0
  %v588 = zext i32 %v587 to i64
  %p589 = getelementptr i32, ptr addrspace(1) %c, i64 %v588
  %v590 = load i32, ptr addrspace(1) %p589, align 4
  %v591 = trunc i32 %v590 to i16
  %r592 = call i16 @air.quad_prefix_inclusive_sum.i16(i16 %v591)
  %v593 = zext i16 %r592 to i32
  %v594 = add i32 %tid, 31744
  %v595 = shl i32 %v594, 2
  %v596 = add i32 %v595, 0
  %v597 = zext i32 %v596 to i64
  %p598 = getelementptr i32, ptr addrspace(1) %o, i64 %v597
  store i32 %v593, ptr addrspace(1) %p598, align 4
  %v599 = add i32 %tid, 0
  %v600 = and i32 %v599, 1023
  %v601 = add i32 %v600, 0
  %v602 = zext i32 %v601 to i64
  %p603 = getelementptr i32, ptr addrspace(1) %c, i64 %v602
  %v604 = load i32, ptr addrspace(1) %p603, align 4
  %v605 = trunc i32 %v604 to i16
  %r606 = call i16 @air.quad_prefix_exclusive_sum.i16(i16 %v605)
  %v607 = zext i16 %r606 to i32
  %v608 = add i32 %tid, 32768
  %v609 = shl i32 %v608, 2
  %v610 = add i32 %v609, 0
  %v611 = zext i32 %v610 to i64
  %p612 = getelementptr i32, ptr addrspace(1) %o, i64 %v611
  store i32 %v607, ptr addrspace(1) %p612, align 4
  %v613 = add i32 %tid, 0
  %v614 = and i32 %v613, 1023
  %v615 = add i32 %v614, 0
  %v616 = zext i32 %v615 to i64
  %p617 = getelementptr i32, ptr addrspace(1) %c, i64 %v616
  %v618 = load i32, ptr addrspace(1) %p617, align 4
  %v619 = trunc i32 %v618 to i16
  %r620 = call i16 @air.quad_prefix_exclusive_product.i16(i16 %v619)
  %v621 = zext i16 %r620 to i32
  %v622 = add i32 %tid, 33792
  %v623 = shl i32 %v622, 2
  %v624 = add i32 %v623, 0
  %v625 = zext i32 %v624 to i64
  %p626 = getelementptr i32, ptr addrspace(1) %o, i64 %v625
  store i32 %v621, ptr addrspace(1) %p626, align 4
  %v627 = add i32 %tid, 0
  %v628 = and i32 %v627, 1023
  %v629 = add i32 %v628, 0
  %v630 = zext i32 %v629 to i64
  %p631 = getelementptr i32, ptr addrspace(1) %c, i64 %v630
  %v632 = load i32, ptr addrspace(1) %p631, align 4
  %v634 = add i32 %tid, 0
  %v635 = and i32 %v634, 1023
  %v636 = add i32 %v635, 1024
  %v637 = zext i32 %v636 to i64
  %p638 = getelementptr i32, ptr addrspace(1) %c, i64 %v637
  %v639 = load i32, ptr addrspace(1) %p638, align 4
  %r641 = call i32 @llvm.smul.fix.sat.i32(i32 %v632, i32 %v639, i32 0)
  %v642 = add i32 %tid, 34816
  %v643 = shl i32 %v642, 2
  %v644 = add i32 %v643, 0
  %v645 = zext i32 %v644 to i64
  %p646 = getelementptr i32, ptr addrspace(1) %o, i64 %v645
  store i32 %r641, ptr addrspace(1) %p646, align 4
  %v647 = add i32 %tid, 0
  %v648 = and i32 %v647, 1023
  %v649 = add i32 %v648, 0
  %v650 = zext i32 %v649 to i64
  %p651 = getelementptr i32, ptr addrspace(1) %c, i64 %v650
  %v652 = load i32, ptr addrspace(1) %p651, align 4
  %v654 = add i32 %tid, 0
  %v655 = and i32 %v654, 1023
  %v656 = add i32 %v655, 1024
  %v657 = zext i32 %v656 to i64
  %p658 = getelementptr i32, ptr addrspace(1) %c, i64 %v657
  %v659 = load i32, ptr addrspace(1) %p658, align 4
  %r661 = call i32 @llvm.smul.fix.sat.i32(i32 %v652, i32 %v659, i32 1)
  %v662 = add i32 %tid, 35840
  %v663 = shl i32 %v662, 2
  %v664 = add i32 %v663, 0
  %v665 = zext i32 %v664 to i64
  %p666 = getelementptr i32, ptr addrspace(1) %o, i64 %v665
  store i32 %r661, ptr addrspace(1) %p666, align 4
  %v667 = add i32 %tid, 0
  %v668 = and i32 %v667, 1023
  %v669 = add i32 %v668, 0
  %v670 = zext i32 %v669 to i64
  %p671 = getelementptr i32, ptr addrspace(1) %c, i64 %v670
  %v672 = load i32, ptr addrspace(1) %p671, align 4
  %v674 = add i32 %tid, 0
  %v675 = and i32 %v674, 1023
  %v676 = add i32 %v675, 1024
  %v677 = zext i32 %v676 to i64
  %p678 = getelementptr i32, ptr addrspace(1) %c, i64 %v677
  %v679 = load i32, ptr addrspace(1) %p678, align 4
  %r681 = call i32 @llvm.smul.fix.sat.i32(i32 %v672, i32 %v679, i32 31)
  %v682 = add i32 %tid, 36864
  %v683 = shl i32 %v682, 2
  %v684 = add i32 %v683, 0
  %v685 = zext i32 %v684 to i64
  %p686 = getelementptr i32, ptr addrspace(1) %o, i64 %v685
  store i32 %r681, ptr addrspace(1) %p686, align 4
  %v687 = add i32 %tid, 0
  %v688 = and i32 %v687, 1023
  %v689 = add i32 %v688, 0
  %v690 = zext i32 %v689 to i64
  %p691 = getelementptr i32, ptr addrspace(1) %c, i64 %v690
  %v692 = load i32, ptr addrspace(1) %p691, align 4
  %v693 = trunc i32 %v692 to i16
  %v694 = add i32 %tid, 0
  %v695 = and i32 %v694, 1023
  %v696 = add i32 %v695, 1024
  %v697 = zext i32 %v696 to i64
  %p698 = getelementptr i32, ptr addrspace(1) %c, i64 %v697
  %v699 = load i32, ptr addrspace(1) %p698, align 4
  %v700 = trunc i32 %v699 to i16
  %r701 = call i16 @llvm.smul.fix.sat.i16(i16 %v693, i16 %v700, i32 0)
  %v702 = zext i16 %r701 to i32
  %v703 = add i32 %tid, 37888
  %v704 = shl i32 %v703, 2
  %v705 = add i32 %v704, 0
  %v706 = zext i32 %v705 to i64
  %p707 = getelementptr i32, ptr addrspace(1) %o, i64 %v706
  store i32 %v702, ptr addrspace(1) %p707, align 4
  %v708 = add i32 %tid, 0
  %v709 = and i32 %v708, 1023
  %v710 = add i32 %v709, 0
  %v711 = zext i32 %v710 to i64
  %p712 = getelementptr i32, ptr addrspace(1) %c, i64 %v711
  %v713 = load i32, ptr addrspace(1) %p712, align 4
  %v714 = trunc i32 %v713 to i16
  %v715 = add i32 %tid, 0
  %v716 = and i32 %v715, 1023
  %v717 = add i32 %v716, 1024
  %v718 = zext i32 %v717 to i64
  %p719 = getelementptr i32, ptr addrspace(1) %c, i64 %v718
  %v720 = load i32, ptr addrspace(1) %p719, align 4
  %v721 = trunc i32 %v720 to i16
  %r722 = call i16 @llvm.smul.fix.sat.i16(i16 %v714, i16 %v721, i32 8)
  %v723 = zext i16 %r722 to i32
  %v724 = add i32 %tid, 38912
  %v725 = shl i32 %v724, 2
  %v726 = add i32 %v725, 0
  %v727 = zext i32 %v726 to i64
  %p728 = getelementptr i32, ptr addrspace(1) %o, i64 %v727
  store i32 %v723, ptr addrspace(1) %p728, align 4
  %v729 = add i32 %tid, 0
  %v730 = and i32 %v729, 1023
  %v731 = add i32 %v730, 0
  %v732 = zext i32 %v731 to i64
  %p733 = getelementptr i32, ptr addrspace(1) %c, i64 %v732
  %v734 = load i32, ptr addrspace(1) %p733, align 4
  %v735 = trunc i32 %v734 to i16
  %v736 = add i32 %tid, 0
  %v737 = and i32 %v736, 1023
  %v738 = add i32 %v737, 1024
  %v739 = zext i32 %v738 to i64
  %p740 = getelementptr i32, ptr addrspace(1) %c, i64 %v739
  %v741 = load i32, ptr addrspace(1) %p740, align 4
  %v742 = trunc i32 %v741 to i16
  %r743 = call i16 @llvm.smul.fix.sat.i16(i16 %v735, i16 %v742, i32 15)
  %v744 = zext i16 %r743 to i32
  %v745 = add i32 %tid, 39936
  %v746 = shl i32 %v745, 2
  %v747 = add i32 %v746, 0
  %v748 = zext i32 %v747 to i64
  %p749 = getelementptr i32, ptr addrspace(1) %o, i64 %v748
  store i32 %v744, ptr addrspace(1) %p749, align 4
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
!20 = !{ptr @oracle_13, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
