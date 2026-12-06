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
  %v364 = add i32 %tid, 0
  %v365 = and i32 %v364, 1023
  %v366 = add i32 %v365, 1024
  %v367 = zext i32 %v366 to i64
  %p368 = getelementptr i32, ptr addrspace(1) %c, i64 %v367
  %v369 = load i32, ptr addrspace(1) %p368, align 4
  %r371 = call i32 @llvm.smul.fix.sat.i32(i32 %v362, i32 %v369, i32 0)
  %v372 = add i32 %tid, 14336
  %v373 = shl i32 %v372, 2
  %v374 = add i32 %v373, 0
  %v375 = zext i32 %v374 to i64
  %p376 = getelementptr i32, ptr addrspace(1) %o, i64 %v375
  store i32 %r371, ptr addrspace(1) %p376, align 4
  %v377 = add i32 %tid, 0
  %v378 = and i32 %v377, 1023
  %v379 = add i32 %v378, 0
  %v380 = zext i32 %v379 to i64
  %p381 = getelementptr i32, ptr addrspace(1) %c, i64 %v380
  %v382 = load i32, ptr addrspace(1) %p381, align 4
  %v384 = add i32 %tid, 0
  %v385 = and i32 %v384, 1023
  %v386 = add i32 %v385, 1024
  %v387 = zext i32 %v386 to i64
  %p388 = getelementptr i32, ptr addrspace(1) %c, i64 %v387
  %v389 = load i32, ptr addrspace(1) %p388, align 4
  %r391 = call i32 @llvm.smul.fix.sat.i32(i32 %v382, i32 %v389, i32 1)
  %v392 = add i32 %tid, 15360
  %v393 = shl i32 %v392, 2
  %v394 = add i32 %v393, 0
  %v395 = zext i32 %v394 to i64
  %p396 = getelementptr i32, ptr addrspace(1) %o, i64 %v395
  store i32 %r391, ptr addrspace(1) %p396, align 4
  %v397 = add i32 %tid, 0
  %v398 = and i32 %v397, 1023
  %v399 = add i32 %v398, 0
  %v400 = zext i32 %v399 to i64
  %p401 = getelementptr i32, ptr addrspace(1) %c, i64 %v400
  %v402 = load i32, ptr addrspace(1) %p401, align 4
  %v404 = add i32 %tid, 0
  %v405 = and i32 %v404, 1023
  %v406 = add i32 %v405, 1024
  %v407 = zext i32 %v406 to i64
  %p408 = getelementptr i32, ptr addrspace(1) %c, i64 %v407
  %v409 = load i32, ptr addrspace(1) %p408, align 4
  %r411 = call i32 @llvm.smul.fix.sat.i32(i32 %v402, i32 %v409, i32 31)
  %v412 = add i32 %tid, 16384
  %v413 = shl i32 %v412, 2
  %v414 = add i32 %v413, 0
  %v415 = zext i32 %v414 to i64
  %p416 = getelementptr i32, ptr addrspace(1) %o, i64 %v415
  store i32 %r411, ptr addrspace(1) %p416, align 4
  %v417 = add i32 %tid, 0
  %v418 = and i32 %v417, 1023
  %v419 = add i32 %v418, 0
  %v420 = zext i32 %v419 to i64
  %p421 = getelementptr i32, ptr addrspace(1) %c, i64 %v420
  %v422 = load i32, ptr addrspace(1) %p421, align 4
  %v423 = trunc i32 %v422 to i16
  %v424 = add i32 %tid, 0
  %v425 = and i32 %v424, 1023
  %v426 = add i32 %v425, 1024
  %v427 = zext i32 %v426 to i64
  %p428 = getelementptr i32, ptr addrspace(1) %c, i64 %v427
  %v429 = load i32, ptr addrspace(1) %p428, align 4
  %v430 = trunc i32 %v429 to i16
  %r431 = call i16 @llvm.smul.fix.sat.i16(i16 %v423, i16 %v430, i32 0)
  %v432 = zext i16 %r431 to i32
  %v433 = add i32 %tid, 17408
  %v434 = shl i32 %v433, 2
  %v435 = add i32 %v434, 0
  %v436 = zext i32 %v435 to i64
  %p437 = getelementptr i32, ptr addrspace(1) %o, i64 %v436
  store i32 %v432, ptr addrspace(1) %p437, align 4
  %v438 = add i32 %tid, 0
  %v439 = and i32 %v438, 1023
  %v440 = add i32 %v439, 0
  %v441 = zext i32 %v440 to i64
  %p442 = getelementptr i32, ptr addrspace(1) %c, i64 %v441
  %v443 = load i32, ptr addrspace(1) %p442, align 4
  %v444 = trunc i32 %v443 to i16
  %v445 = add i32 %tid, 0
  %v446 = and i32 %v445, 1023
  %v447 = add i32 %v446, 1024
  %v448 = zext i32 %v447 to i64
  %p449 = getelementptr i32, ptr addrspace(1) %c, i64 %v448
  %v450 = load i32, ptr addrspace(1) %p449, align 4
  %v451 = trunc i32 %v450 to i16
  %r452 = call i16 @llvm.smul.fix.sat.i16(i16 %v444, i16 %v451, i32 8)
  %v453 = zext i16 %r452 to i32
  %v454 = add i32 %tid, 18432
  %v455 = shl i32 %v454, 2
  %v456 = add i32 %v455, 0
  %v457 = zext i32 %v456 to i64
  %p458 = getelementptr i32, ptr addrspace(1) %o, i64 %v457
  store i32 %v453, ptr addrspace(1) %p458, align 4
  %v459 = add i32 %tid, 0
  %v460 = and i32 %v459, 1023
  %v461 = add i32 %v460, 0
  %v462 = zext i32 %v461 to i64
  %p463 = getelementptr i32, ptr addrspace(1) %c, i64 %v462
  %v464 = load i32, ptr addrspace(1) %p463, align 4
  %v465 = trunc i32 %v464 to i16
  %v466 = add i32 %tid, 0
  %v467 = and i32 %v466, 1023
  %v468 = add i32 %v467, 1024
  %v469 = zext i32 %v468 to i64
  %p470 = getelementptr i32, ptr addrspace(1) %c, i64 %v469
  %v471 = load i32, ptr addrspace(1) %p470, align 4
  %v472 = trunc i32 %v471 to i16
  %r473 = call i16 @llvm.smul.fix.sat.i16(i16 %v465, i16 %v472, i32 15)
  %v474 = zext i16 %r473 to i32
  %v475 = add i32 %tid, 19456
  %v476 = shl i32 %v475, 2
  %v477 = add i32 %v476, 0
  %v478 = zext i32 %v477 to i64
  %p479 = getelementptr i32, ptr addrspace(1) %o, i64 %v478
  store i32 %v474, ptr addrspace(1) %p479, align 4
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
