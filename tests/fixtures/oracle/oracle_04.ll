target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
declare half @llvm.exp2.f16(half)
declare half @llvm.exp10.f16(half)
declare half @llvm.log.f16(half)
declare half @llvm.log2.f16(half)
declare half @llvm.log10.f16(half)
declare half @llvm.sin.f16(half)
declare half @llvm.cos.f16(half)
declare half @llvm.tan.f16(half)
declare half @llvm.canonicalize.f16(half)
declare float @llvm.powi.f32.i32(float, i32)
declare i1 @llvm.is.fpclass.f32(float, i32)
declare float @llvm.vector.reduce.fmax.v4f32(<4 x float>)
declare float @llvm.vector.reduce.fmin.v4f32(<4 x float>)
declare float @air.fabs.f32(float)
declare float @air.floor.f32(float)
declare float @air.ceil.f32(float)
declare float @air.trunc.f32(float)
declare float @air.fract.f32(float)
declare float @air.sqrt.f32(float)
declare float @air.rsqrt.f32(float)
declare float @air.exp.f32(float)
declare float @air.exp2.f32(float)
declare float @air.log.f32(float)
declare float @air.log2.f32(float)
declare float @air.sin.f32(float)
declare float @air.cos.f32(float)
declare float @air.sign.f32(float)
declare float @air.saturate.f32(float)
declare float @air.round.f32(float)
declare float @air.fast_fabs.f32(float)
declare float @air.fast_floor.f32(float)
declare float @air.fast_ceil.f32(float)
declare float @air.fast_trunc.f32(float)
declare float @air.fast_fract.f32(float)
declare float @air.fast_sqrt.f32(float)
declare float @air.fast_rsqrt.f32(float)
declare float @air.fast_exp.f32(float)
declare float @air.fast_exp2.f32(float)
declare float @air.fast_log.f32(float)
declare float @air.fast_log2.f32(float)
declare float @air.fast_sin.f32(float)
declare float @air.fast_cos.f32(float)
declare float @air.fast_sign.f32(float)
declare float @air.fast_saturate.f32(float)
declare float @air.fast_round.f32(float)
declare float @air.precise_fabs.f32(float)
declare float @air.precise_floor.f32(float)
declare float @air.precise_ceil.f32(float)
define void @oracle_04(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
entry:
  %t64 = zext i32 %tid to i64
  %v1 = add i32 %tid, 0
  %v2 = and i32 %v1, 1023
  %v3 = add i32 %v2, 0
  %v4 = zext i32 %v3 to i64
  %p5 = getelementptr i32, ptr addrspace(1) %c, i64 %v4
  %v6 = load i32, ptr addrspace(1) %p5, align 4
  %v8 = bitcast i32 %v6 to float
  %v7 = fptrunc float %v8 to half
  %r9 = call half @llvm.exp2.f16(half %v7)
  %v10 = bitcast half %r9 to i16
  %v11 = zext i16 %v10 to i32
  %v12 = add i32 %tid, 0
  %v13 = shl i32 %v12, 2
  %v14 = add i32 %v13, 0
  %v15 = zext i32 %v14 to i64
  %p16 = getelementptr i32, ptr addrspace(1) %o, i64 %v15
  store i32 %v11, ptr addrspace(1) %p16, align 4
  %v17 = add i32 %tid, 0
  %v18 = and i32 %v17, 1023
  %v19 = add i32 %v18, 0
  %v20 = zext i32 %v19 to i64
  %p21 = getelementptr i32, ptr addrspace(1) %c, i64 %v20
  %v22 = load i32, ptr addrspace(1) %p21, align 4
  %v24 = bitcast i32 %v22 to float
  %v23 = fptrunc float %v24 to half
  %r25 = call half @llvm.exp10.f16(half %v23)
  %v26 = bitcast half %r25 to i16
  %v27 = zext i16 %v26 to i32
  %v28 = add i32 %tid, 1024
  %v29 = shl i32 %v28, 2
  %v30 = add i32 %v29, 0
  %v31 = zext i32 %v30 to i64
  %p32 = getelementptr i32, ptr addrspace(1) %o, i64 %v31
  store i32 %v27, ptr addrspace(1) %p32, align 4
  %v33 = add i32 %tid, 0
  %v34 = and i32 %v33, 1023
  %v35 = add i32 %v34, 0
  %v36 = zext i32 %v35 to i64
  %p37 = getelementptr i32, ptr addrspace(1) %c, i64 %v36
  %v38 = load i32, ptr addrspace(1) %p37, align 4
  %v40 = bitcast i32 %v38 to float
  %v39 = fptrunc float %v40 to half
  %r41 = call half @llvm.log.f16(half %v39)
  %v42 = bitcast half %r41 to i16
  %v43 = zext i16 %v42 to i32
  %v44 = add i32 %tid, 2048
  %v45 = shl i32 %v44, 2
  %v46 = add i32 %v45, 0
  %v47 = zext i32 %v46 to i64
  %p48 = getelementptr i32, ptr addrspace(1) %o, i64 %v47
  store i32 %v43, ptr addrspace(1) %p48, align 4
  %v49 = add i32 %tid, 0
  %v50 = and i32 %v49, 1023
  %v51 = add i32 %v50, 0
  %v52 = zext i32 %v51 to i64
  %p53 = getelementptr i32, ptr addrspace(1) %c, i64 %v52
  %v54 = load i32, ptr addrspace(1) %p53, align 4
  %v56 = bitcast i32 %v54 to float
  %v55 = fptrunc float %v56 to half
  %r57 = call half @llvm.log2.f16(half %v55)
  %v58 = bitcast half %r57 to i16
  %v59 = zext i16 %v58 to i32
  %v60 = add i32 %tid, 3072
  %v61 = shl i32 %v60, 2
  %v62 = add i32 %v61, 0
  %v63 = zext i32 %v62 to i64
  %p64 = getelementptr i32, ptr addrspace(1) %o, i64 %v63
  store i32 %v59, ptr addrspace(1) %p64, align 4
  %v65 = add i32 %tid, 0
  %v66 = and i32 %v65, 1023
  %v67 = add i32 %v66, 0
  %v68 = zext i32 %v67 to i64
  %p69 = getelementptr i32, ptr addrspace(1) %c, i64 %v68
  %v70 = load i32, ptr addrspace(1) %p69, align 4
  %v72 = bitcast i32 %v70 to float
  %v71 = fptrunc float %v72 to half
  %r73 = call half @llvm.log10.f16(half %v71)
  %v74 = bitcast half %r73 to i16
  %v75 = zext i16 %v74 to i32
  %v76 = add i32 %tid, 4096
  %v77 = shl i32 %v76, 2
  %v78 = add i32 %v77, 0
  %v79 = zext i32 %v78 to i64
  %p80 = getelementptr i32, ptr addrspace(1) %o, i64 %v79
  store i32 %v75, ptr addrspace(1) %p80, align 4
  %v81 = add i32 %tid, 0
  %v82 = and i32 %v81, 1023
  %v83 = add i32 %v82, 0
  %v84 = zext i32 %v83 to i64
  %p85 = getelementptr i32, ptr addrspace(1) %c, i64 %v84
  %v86 = load i32, ptr addrspace(1) %p85, align 4
  %v88 = bitcast i32 %v86 to float
  %v87 = fptrunc float %v88 to half
  %r89 = call half @llvm.sin.f16(half %v87)
  %v90 = bitcast half %r89 to i16
  %v91 = zext i16 %v90 to i32
  %v92 = add i32 %tid, 5120
  %v93 = shl i32 %v92, 2
  %v94 = add i32 %v93, 0
  %v95 = zext i32 %v94 to i64
  %p96 = getelementptr i32, ptr addrspace(1) %o, i64 %v95
  store i32 %v91, ptr addrspace(1) %p96, align 4
  %v97 = add i32 %tid, 0
  %v98 = and i32 %v97, 1023
  %v99 = add i32 %v98, 0
  %v100 = zext i32 %v99 to i64
  %p101 = getelementptr i32, ptr addrspace(1) %c, i64 %v100
  %v102 = load i32, ptr addrspace(1) %p101, align 4
  %v104 = bitcast i32 %v102 to float
  %v103 = fptrunc float %v104 to half
  %r105 = call half @llvm.cos.f16(half %v103)
  %v106 = bitcast half %r105 to i16
  %v107 = zext i16 %v106 to i32
  %v108 = add i32 %tid, 6144
  %v109 = shl i32 %v108, 2
  %v110 = add i32 %v109, 0
  %v111 = zext i32 %v110 to i64
  %p112 = getelementptr i32, ptr addrspace(1) %o, i64 %v111
  store i32 %v107, ptr addrspace(1) %p112, align 4
  %v113 = add i32 %tid, 0
  %v114 = and i32 %v113, 1023
  %v115 = add i32 %v114, 0
  %v116 = zext i32 %v115 to i64
  %p117 = getelementptr i32, ptr addrspace(1) %c, i64 %v116
  %v118 = load i32, ptr addrspace(1) %p117, align 4
  %v120 = bitcast i32 %v118 to float
  %v119 = fptrunc float %v120 to half
  %r121 = call half @llvm.tan.f16(half %v119)
  %v122 = bitcast half %r121 to i16
  %v123 = zext i16 %v122 to i32
  %v124 = add i32 %tid, 7168
  %v125 = shl i32 %v124, 2
  %v126 = add i32 %v125, 0
  %v127 = zext i32 %v126 to i64
  %p128 = getelementptr i32, ptr addrspace(1) %o, i64 %v127
  store i32 %v123, ptr addrspace(1) %p128, align 4
  %v129 = add i32 %tid, 0
  %v130 = and i32 %v129, 1023
  %v131 = add i32 %v130, 0
  %v132 = zext i32 %v131 to i64
  %p133 = getelementptr i32, ptr addrspace(1) %c, i64 %v132
  %v134 = load i32, ptr addrspace(1) %p133, align 4
  %v136 = bitcast i32 %v134 to float
  %v135 = fptrunc float %v136 to half
  %r137 = call half @llvm.canonicalize.f16(half %v135)
  %v138 = bitcast half %r137 to i16
  %v139 = zext i16 %v138 to i32
  %v140 = add i32 %tid, 8192
  %v141 = shl i32 %v140, 2
  %v142 = add i32 %v141, 0
  %v143 = zext i32 %v142 to i64
  %p144 = getelementptr i32, ptr addrspace(1) %o, i64 %v143
  store i32 %v139, ptr addrspace(1) %p144, align 4
  %v145 = add i32 %tid, 0
  %v146 = and i32 %v145, 1023
  %v147 = add i32 %v146, 0
  %v148 = zext i32 %v147 to i64
  %p149 = getelementptr i32, ptr addrspace(1) %c, i64 %v148
  %v150 = load i32, ptr addrspace(1) %p149, align 4
  %v151 = bitcast i32 %v150 to float
  %v152 = add i32 %tid, 0
  %v153 = and i32 %v152, 1023
  %v154 = add i32 %v153, 1024
  %v155 = zext i32 %v154 to i64
  %p156 = getelementptr i32, ptr addrspace(1) %c, i64 %v155
  %v157 = load i32, ptr addrspace(1) %p156, align 4
  %r159 = call float @llvm.powi.f32.i32(float %v151, i32 %v157)
  %v160 = bitcast float %r159 to i32
  %v161 = add i32 %tid, 9216
  %v162 = shl i32 %v161, 2
  %v163 = add i32 %v162, 0
  %v164 = zext i32 %v163 to i64
  %p165 = getelementptr i32, ptr addrspace(1) %o, i64 %v164
  store i32 %v160, ptr addrspace(1) %p165, align 4
  %v166 = add i32 %tid, 0
  %v167 = and i32 %v166, 1023
  %v168 = add i32 %v167, 0
  %v169 = zext i32 %v168 to i64
  %p170 = getelementptr i32, ptr addrspace(1) %c, i64 %v169
  %v171 = load i32, ptr addrspace(1) %p170, align 4
  %v172 = bitcast i32 %v171 to float
  %r173 = call i1 @llvm.is.fpclass.f32(float %v172, i32 3)
  %v174 = zext i1 %r173 to i32
  %v175 = add i32 %tid, 10240
  %v176 = shl i32 %v175, 2
  %v177 = add i32 %v176, 0
  %v178 = zext i32 %v177 to i64
  %p179 = getelementptr i32, ptr addrspace(1) %o, i64 %v178
  store i32 %v174, ptr addrspace(1) %p179, align 4
  %v180 = add i32 %tid, 0
  %v181 = and i32 %v180, 1023
  %v182 = add i32 %v181, 0
  %v183 = zext i32 %v182 to i64
  %p184 = getelementptr i32, ptr addrspace(1) %c, i64 %v183
  %v185 = load i32, ptr addrspace(1) %p184, align 4
  %v186 = bitcast i32 %v185 to float
  %v187 = insertelement <4 x float> poison, float %v186, i32 0
  %v188 = add i32 %tid, 1
  %v189 = and i32 %v188, 1023
  %v190 = add i32 %v189, 0
  %v191 = zext i32 %v190 to i64
  %p192 = getelementptr i32, ptr addrspace(1) %c, i64 %v191
  %v193 = load i32, ptr addrspace(1) %p192, align 4
  %v194 = bitcast i32 %v193 to float
  %v195 = insertelement <4 x float> %v187, float %v194, i32 1
  %v196 = add i32 %tid, 2
  %v197 = and i32 %v196, 1023
  %v198 = add i32 %v197, 0
  %v199 = zext i32 %v198 to i64
  %p200 = getelementptr i32, ptr addrspace(1) %c, i64 %v199
  %v201 = load i32, ptr addrspace(1) %p200, align 4
  %v202 = bitcast i32 %v201 to float
  %v203 = insertelement <4 x float> %v195, float %v202, i32 2
  %v204 = add i32 %tid, 3
  %v205 = and i32 %v204, 1023
  %v206 = add i32 %v205, 0
  %v207 = zext i32 %v206 to i64
  %p208 = getelementptr i32, ptr addrspace(1) %c, i64 %v207
  %v209 = load i32, ptr addrspace(1) %p208, align 4
  %v210 = bitcast i32 %v209 to float
  %v211 = insertelement <4 x float> %v203, float %v210, i32 3
  %r212 = call float @llvm.vector.reduce.fmax.v4f32(<4 x float> %v211)
  %v213 = bitcast float %r212 to i32
  %v214 = add i32 %tid, 11264
  %v215 = shl i32 %v214, 2
  %v216 = add i32 %v215, 0
  %v217 = zext i32 %v216 to i64
  %p218 = getelementptr i32, ptr addrspace(1) %o, i64 %v217
  store i32 %v213, ptr addrspace(1) %p218, align 4
  %v219 = add i32 %tid, 0
  %v220 = and i32 %v219, 1023
  %v221 = add i32 %v220, 0
  %v222 = zext i32 %v221 to i64
  %p223 = getelementptr i32, ptr addrspace(1) %c, i64 %v222
  %v224 = load i32, ptr addrspace(1) %p223, align 4
  %v225 = bitcast i32 %v224 to float
  %v226 = insertelement <4 x float> poison, float %v225, i32 0
  %v227 = add i32 %tid, 1
  %v228 = and i32 %v227, 1023
  %v229 = add i32 %v228, 0
  %v230 = zext i32 %v229 to i64
  %p231 = getelementptr i32, ptr addrspace(1) %c, i64 %v230
  %v232 = load i32, ptr addrspace(1) %p231, align 4
  %v233 = bitcast i32 %v232 to float
  %v234 = insertelement <4 x float> %v226, float %v233, i32 1
  %v235 = add i32 %tid, 2
  %v236 = and i32 %v235, 1023
  %v237 = add i32 %v236, 0
  %v238 = zext i32 %v237 to i64
  %p239 = getelementptr i32, ptr addrspace(1) %c, i64 %v238
  %v240 = load i32, ptr addrspace(1) %p239, align 4
  %v241 = bitcast i32 %v240 to float
  %v242 = insertelement <4 x float> %v234, float %v241, i32 2
  %v243 = add i32 %tid, 3
  %v244 = and i32 %v243, 1023
  %v245 = add i32 %v244, 0
  %v246 = zext i32 %v245 to i64
  %p247 = getelementptr i32, ptr addrspace(1) %c, i64 %v246
  %v248 = load i32, ptr addrspace(1) %p247, align 4
  %v249 = bitcast i32 %v248 to float
  %v250 = insertelement <4 x float> %v242, float %v249, i32 3
  %r251 = call float @llvm.vector.reduce.fmin.v4f32(<4 x float> %v250)
  %v252 = bitcast float %r251 to i32
  %v253 = add i32 %tid, 12288
  %v254 = shl i32 %v253, 2
  %v255 = add i32 %v254, 0
  %v256 = zext i32 %v255 to i64
  %p257 = getelementptr i32, ptr addrspace(1) %o, i64 %v256
  store i32 %v252, ptr addrspace(1) %p257, align 4
  %v258 = add i32 %tid, 0
  %v259 = and i32 %v258, 1023
  %v260 = add i32 %v259, 0
  %v261 = zext i32 %v260 to i64
  %p262 = getelementptr i32, ptr addrspace(1) %c, i64 %v261
  %v263 = load i32, ptr addrspace(1) %p262, align 4
  %v264 = bitcast i32 %v263 to float
  %r265 = call float @air.fabs.f32(float %v264)
  %v266 = bitcast float %r265 to i32
  %v267 = add i32 %tid, 13312
  %v268 = shl i32 %v267, 2
  %v269 = add i32 %v268, 0
  %v270 = zext i32 %v269 to i64
  %p271 = getelementptr i32, ptr addrspace(1) %o, i64 %v270
  store i32 %v266, ptr addrspace(1) %p271, align 4
  %v272 = add i32 %tid, 0
  %v273 = and i32 %v272, 1023
  %v274 = add i32 %v273, 0
  %v275 = zext i32 %v274 to i64
  %p276 = getelementptr i32, ptr addrspace(1) %c, i64 %v275
  %v277 = load i32, ptr addrspace(1) %p276, align 4
  %v278 = bitcast i32 %v277 to float
  %r279 = call float @air.floor.f32(float %v278)
  %v280 = bitcast float %r279 to i32
  %v281 = add i32 %tid, 14336
  %v282 = shl i32 %v281, 2
  %v283 = add i32 %v282, 0
  %v284 = zext i32 %v283 to i64
  %p285 = getelementptr i32, ptr addrspace(1) %o, i64 %v284
  store i32 %v280, ptr addrspace(1) %p285, align 4
  %v286 = add i32 %tid, 0
  %v287 = and i32 %v286, 1023
  %v288 = add i32 %v287, 0
  %v289 = zext i32 %v288 to i64
  %p290 = getelementptr i32, ptr addrspace(1) %c, i64 %v289
  %v291 = load i32, ptr addrspace(1) %p290, align 4
  %v292 = bitcast i32 %v291 to float
  %r293 = call float @air.ceil.f32(float %v292)
  %v294 = bitcast float %r293 to i32
  %v295 = add i32 %tid, 15360
  %v296 = shl i32 %v295, 2
  %v297 = add i32 %v296, 0
  %v298 = zext i32 %v297 to i64
  %p299 = getelementptr i32, ptr addrspace(1) %o, i64 %v298
  store i32 %v294, ptr addrspace(1) %p299, align 4
  %v300 = add i32 %tid, 0
  %v301 = and i32 %v300, 1023
  %v302 = add i32 %v301, 0
  %v303 = zext i32 %v302 to i64
  %p304 = getelementptr i32, ptr addrspace(1) %c, i64 %v303
  %v305 = load i32, ptr addrspace(1) %p304, align 4
  %v306 = bitcast i32 %v305 to float
  %r307 = call float @air.trunc.f32(float %v306)
  %v308 = bitcast float %r307 to i32
  %v309 = add i32 %tid, 16384
  %v310 = shl i32 %v309, 2
  %v311 = add i32 %v310, 0
  %v312 = zext i32 %v311 to i64
  %p313 = getelementptr i32, ptr addrspace(1) %o, i64 %v312
  store i32 %v308, ptr addrspace(1) %p313, align 4
  %v314 = add i32 %tid, 0
  %v315 = and i32 %v314, 1023
  %v316 = add i32 %v315, 0
  %v317 = zext i32 %v316 to i64
  %p318 = getelementptr i32, ptr addrspace(1) %c, i64 %v317
  %v319 = load i32, ptr addrspace(1) %p318, align 4
  %v320 = bitcast i32 %v319 to float
  %r321 = call float @air.fract.f32(float %v320)
  %v322 = bitcast float %r321 to i32
  %v323 = add i32 %tid, 17408
  %v324 = shl i32 %v323, 2
  %v325 = add i32 %v324, 0
  %v326 = zext i32 %v325 to i64
  %p327 = getelementptr i32, ptr addrspace(1) %o, i64 %v326
  store i32 %v322, ptr addrspace(1) %p327, align 4
  %v328 = add i32 %tid, 0
  %v329 = and i32 %v328, 1023
  %v330 = add i32 %v329, 0
  %v331 = zext i32 %v330 to i64
  %p332 = getelementptr i32, ptr addrspace(1) %c, i64 %v331
  %v333 = load i32, ptr addrspace(1) %p332, align 4
  %v334 = bitcast i32 %v333 to float
  %r335 = call float @air.sqrt.f32(float %v334)
  %v336 = bitcast float %r335 to i32
  %v337 = add i32 %tid, 18432
  %v338 = shl i32 %v337, 2
  %v339 = add i32 %v338, 0
  %v340 = zext i32 %v339 to i64
  %p341 = getelementptr i32, ptr addrspace(1) %o, i64 %v340
  store i32 %v336, ptr addrspace(1) %p341, align 4
  %v342 = add i32 %tid, 0
  %v343 = and i32 %v342, 1023
  %v344 = add i32 %v343, 0
  %v345 = zext i32 %v344 to i64
  %p346 = getelementptr i32, ptr addrspace(1) %c, i64 %v345
  %v347 = load i32, ptr addrspace(1) %p346, align 4
  %v348 = bitcast i32 %v347 to float
  %r349 = call float @air.rsqrt.f32(float %v348)
  %v350 = bitcast float %r349 to i32
  %v351 = add i32 %tid, 19456
  %v352 = shl i32 %v351, 2
  %v353 = add i32 %v352, 0
  %v354 = zext i32 %v353 to i64
  %p355 = getelementptr i32, ptr addrspace(1) %o, i64 %v354
  store i32 %v350, ptr addrspace(1) %p355, align 4
  %v356 = add i32 %tid, 0
  %v357 = and i32 %v356, 1023
  %v358 = add i32 %v357, 0
  %v359 = zext i32 %v358 to i64
  %p360 = getelementptr i32, ptr addrspace(1) %c, i64 %v359
  %v361 = load i32, ptr addrspace(1) %p360, align 4
  %v362 = bitcast i32 %v361 to float
  %r363 = call float @air.exp.f32(float %v362)
  %v364 = bitcast float %r363 to i32
  %v365 = add i32 %tid, 20480
  %v366 = shl i32 %v365, 2
  %v367 = add i32 %v366, 0
  %v368 = zext i32 %v367 to i64
  %p369 = getelementptr i32, ptr addrspace(1) %o, i64 %v368
  store i32 %v364, ptr addrspace(1) %p369, align 4
  %v370 = add i32 %tid, 0
  %v371 = and i32 %v370, 1023
  %v372 = add i32 %v371, 0
  %v373 = zext i32 %v372 to i64
  %p374 = getelementptr i32, ptr addrspace(1) %c, i64 %v373
  %v375 = load i32, ptr addrspace(1) %p374, align 4
  %v376 = bitcast i32 %v375 to float
  %r377 = call float @air.exp2.f32(float %v376)
  %v378 = bitcast float %r377 to i32
  %v379 = add i32 %tid, 21504
  %v380 = shl i32 %v379, 2
  %v381 = add i32 %v380, 0
  %v382 = zext i32 %v381 to i64
  %p383 = getelementptr i32, ptr addrspace(1) %o, i64 %v382
  store i32 %v378, ptr addrspace(1) %p383, align 4
  %v384 = add i32 %tid, 0
  %v385 = and i32 %v384, 1023
  %v386 = add i32 %v385, 0
  %v387 = zext i32 %v386 to i64
  %p388 = getelementptr i32, ptr addrspace(1) %c, i64 %v387
  %v389 = load i32, ptr addrspace(1) %p388, align 4
  %v390 = bitcast i32 %v389 to float
  %r391 = call float @air.log.f32(float %v390)
  %v392 = bitcast float %r391 to i32
  %v393 = add i32 %tid, 22528
  %v394 = shl i32 %v393, 2
  %v395 = add i32 %v394, 0
  %v396 = zext i32 %v395 to i64
  %p397 = getelementptr i32, ptr addrspace(1) %o, i64 %v396
  store i32 %v392, ptr addrspace(1) %p397, align 4
  %v398 = add i32 %tid, 0
  %v399 = and i32 %v398, 1023
  %v400 = add i32 %v399, 0
  %v401 = zext i32 %v400 to i64
  %p402 = getelementptr i32, ptr addrspace(1) %c, i64 %v401
  %v403 = load i32, ptr addrspace(1) %p402, align 4
  %v404 = bitcast i32 %v403 to float
  %r405 = call float @air.log2.f32(float %v404)
  %v406 = bitcast float %r405 to i32
  %v407 = add i32 %tid, 23552
  %v408 = shl i32 %v407, 2
  %v409 = add i32 %v408, 0
  %v410 = zext i32 %v409 to i64
  %p411 = getelementptr i32, ptr addrspace(1) %o, i64 %v410
  store i32 %v406, ptr addrspace(1) %p411, align 4
  %v412 = add i32 %tid, 0
  %v413 = and i32 %v412, 1023
  %v414 = add i32 %v413, 0
  %v415 = zext i32 %v414 to i64
  %p416 = getelementptr i32, ptr addrspace(1) %c, i64 %v415
  %v417 = load i32, ptr addrspace(1) %p416, align 4
  %v418 = bitcast i32 %v417 to float
  %r419 = call float @air.sin.f32(float %v418)
  %v420 = bitcast float %r419 to i32
  %v421 = add i32 %tid, 24576
  %v422 = shl i32 %v421, 2
  %v423 = add i32 %v422, 0
  %v424 = zext i32 %v423 to i64
  %p425 = getelementptr i32, ptr addrspace(1) %o, i64 %v424
  store i32 %v420, ptr addrspace(1) %p425, align 4
  %v426 = add i32 %tid, 0
  %v427 = and i32 %v426, 1023
  %v428 = add i32 %v427, 0
  %v429 = zext i32 %v428 to i64
  %p430 = getelementptr i32, ptr addrspace(1) %c, i64 %v429
  %v431 = load i32, ptr addrspace(1) %p430, align 4
  %v432 = bitcast i32 %v431 to float
  %r433 = call float @air.cos.f32(float %v432)
  %v434 = bitcast float %r433 to i32
  %v435 = add i32 %tid, 25600
  %v436 = shl i32 %v435, 2
  %v437 = add i32 %v436, 0
  %v438 = zext i32 %v437 to i64
  %p439 = getelementptr i32, ptr addrspace(1) %o, i64 %v438
  store i32 %v434, ptr addrspace(1) %p439, align 4
  %v440 = add i32 %tid, 0
  %v441 = and i32 %v440, 1023
  %v442 = add i32 %v441, 0
  %v443 = zext i32 %v442 to i64
  %p444 = getelementptr i32, ptr addrspace(1) %c, i64 %v443
  %v445 = load i32, ptr addrspace(1) %p444, align 4
  %v446 = bitcast i32 %v445 to float
  %r447 = call float @air.sign.f32(float %v446)
  %v448 = bitcast float %r447 to i32
  %v449 = add i32 %tid, 26624
  %v450 = shl i32 %v449, 2
  %v451 = add i32 %v450, 0
  %v452 = zext i32 %v451 to i64
  %p453 = getelementptr i32, ptr addrspace(1) %o, i64 %v452
  store i32 %v448, ptr addrspace(1) %p453, align 4
  %v454 = add i32 %tid, 0
  %v455 = and i32 %v454, 1023
  %v456 = add i32 %v455, 0
  %v457 = zext i32 %v456 to i64
  %p458 = getelementptr i32, ptr addrspace(1) %c, i64 %v457
  %v459 = load i32, ptr addrspace(1) %p458, align 4
  %v460 = bitcast i32 %v459 to float
  %r461 = call float @air.saturate.f32(float %v460)
  %v462 = bitcast float %r461 to i32
  %v463 = add i32 %tid, 27648
  %v464 = shl i32 %v463, 2
  %v465 = add i32 %v464, 0
  %v466 = zext i32 %v465 to i64
  %p467 = getelementptr i32, ptr addrspace(1) %o, i64 %v466
  store i32 %v462, ptr addrspace(1) %p467, align 4
  %v468 = add i32 %tid, 0
  %v469 = and i32 %v468, 1023
  %v470 = add i32 %v469, 0
  %v471 = zext i32 %v470 to i64
  %p472 = getelementptr i32, ptr addrspace(1) %c, i64 %v471
  %v473 = load i32, ptr addrspace(1) %p472, align 4
  %v474 = bitcast i32 %v473 to float
  %r475 = call float @air.round.f32(float %v474)
  %v476 = bitcast float %r475 to i32
  %v477 = add i32 %tid, 28672
  %v478 = shl i32 %v477, 2
  %v479 = add i32 %v478, 0
  %v480 = zext i32 %v479 to i64
  %p481 = getelementptr i32, ptr addrspace(1) %o, i64 %v480
  store i32 %v476, ptr addrspace(1) %p481, align 4
  %v482 = add i32 %tid, 0
  %v483 = and i32 %v482, 1023
  %v484 = add i32 %v483, 0
  %v485 = zext i32 %v484 to i64
  %p486 = getelementptr i32, ptr addrspace(1) %c, i64 %v485
  %v487 = load i32, ptr addrspace(1) %p486, align 4
  %v488 = bitcast i32 %v487 to float
  %r489 = call float @air.fast_fabs.f32(float %v488)
  %v490 = bitcast float %r489 to i32
  %v491 = add i32 %tid, 29696
  %v492 = shl i32 %v491, 2
  %v493 = add i32 %v492, 0
  %v494 = zext i32 %v493 to i64
  %p495 = getelementptr i32, ptr addrspace(1) %o, i64 %v494
  store i32 %v490, ptr addrspace(1) %p495, align 4
  %v496 = add i32 %tid, 0
  %v497 = and i32 %v496, 1023
  %v498 = add i32 %v497, 0
  %v499 = zext i32 %v498 to i64
  %p500 = getelementptr i32, ptr addrspace(1) %c, i64 %v499
  %v501 = load i32, ptr addrspace(1) %p500, align 4
  %v502 = bitcast i32 %v501 to float
  %r503 = call float @air.fast_floor.f32(float %v502)
  %v504 = bitcast float %r503 to i32
  %v505 = add i32 %tid, 30720
  %v506 = shl i32 %v505, 2
  %v507 = add i32 %v506, 0
  %v508 = zext i32 %v507 to i64
  %p509 = getelementptr i32, ptr addrspace(1) %o, i64 %v508
  store i32 %v504, ptr addrspace(1) %p509, align 4
  %v510 = add i32 %tid, 0
  %v511 = and i32 %v510, 1023
  %v512 = add i32 %v511, 0
  %v513 = zext i32 %v512 to i64
  %p514 = getelementptr i32, ptr addrspace(1) %c, i64 %v513
  %v515 = load i32, ptr addrspace(1) %p514, align 4
  %v516 = bitcast i32 %v515 to float
  %r517 = call float @air.fast_ceil.f32(float %v516)
  %v518 = bitcast float %r517 to i32
  %v519 = add i32 %tid, 31744
  %v520 = shl i32 %v519, 2
  %v521 = add i32 %v520, 0
  %v522 = zext i32 %v521 to i64
  %p523 = getelementptr i32, ptr addrspace(1) %o, i64 %v522
  store i32 %v518, ptr addrspace(1) %p523, align 4
  %v524 = add i32 %tid, 0
  %v525 = and i32 %v524, 1023
  %v526 = add i32 %v525, 0
  %v527 = zext i32 %v526 to i64
  %p528 = getelementptr i32, ptr addrspace(1) %c, i64 %v527
  %v529 = load i32, ptr addrspace(1) %p528, align 4
  %v530 = bitcast i32 %v529 to float
  %r531 = call float @air.fast_trunc.f32(float %v530)
  %v532 = bitcast float %r531 to i32
  %v533 = add i32 %tid, 32768
  %v534 = shl i32 %v533, 2
  %v535 = add i32 %v534, 0
  %v536 = zext i32 %v535 to i64
  %p537 = getelementptr i32, ptr addrspace(1) %o, i64 %v536
  store i32 %v532, ptr addrspace(1) %p537, align 4
  %v538 = add i32 %tid, 0
  %v539 = and i32 %v538, 1023
  %v540 = add i32 %v539, 0
  %v541 = zext i32 %v540 to i64
  %p542 = getelementptr i32, ptr addrspace(1) %c, i64 %v541
  %v543 = load i32, ptr addrspace(1) %p542, align 4
  %v544 = bitcast i32 %v543 to float
  %r545 = call float @air.fast_fract.f32(float %v544)
  %v546 = bitcast float %r545 to i32
  %v547 = add i32 %tid, 33792
  %v548 = shl i32 %v547, 2
  %v549 = add i32 %v548, 0
  %v550 = zext i32 %v549 to i64
  %p551 = getelementptr i32, ptr addrspace(1) %o, i64 %v550
  store i32 %v546, ptr addrspace(1) %p551, align 4
  %v552 = add i32 %tid, 0
  %v553 = and i32 %v552, 1023
  %v554 = add i32 %v553, 0
  %v555 = zext i32 %v554 to i64
  %p556 = getelementptr i32, ptr addrspace(1) %c, i64 %v555
  %v557 = load i32, ptr addrspace(1) %p556, align 4
  %v558 = bitcast i32 %v557 to float
  %r559 = call float @air.fast_sqrt.f32(float %v558)
  %v560 = bitcast float %r559 to i32
  %v561 = add i32 %tid, 34816
  %v562 = shl i32 %v561, 2
  %v563 = add i32 %v562, 0
  %v564 = zext i32 %v563 to i64
  %p565 = getelementptr i32, ptr addrspace(1) %o, i64 %v564
  store i32 %v560, ptr addrspace(1) %p565, align 4
  %v566 = add i32 %tid, 0
  %v567 = and i32 %v566, 1023
  %v568 = add i32 %v567, 0
  %v569 = zext i32 %v568 to i64
  %p570 = getelementptr i32, ptr addrspace(1) %c, i64 %v569
  %v571 = load i32, ptr addrspace(1) %p570, align 4
  %v572 = bitcast i32 %v571 to float
  %r573 = call float @air.fast_rsqrt.f32(float %v572)
  %v574 = bitcast float %r573 to i32
  %v575 = add i32 %tid, 35840
  %v576 = shl i32 %v575, 2
  %v577 = add i32 %v576, 0
  %v578 = zext i32 %v577 to i64
  %p579 = getelementptr i32, ptr addrspace(1) %o, i64 %v578
  store i32 %v574, ptr addrspace(1) %p579, align 4
  %v580 = add i32 %tid, 0
  %v581 = and i32 %v580, 1023
  %v582 = add i32 %v581, 0
  %v583 = zext i32 %v582 to i64
  %p584 = getelementptr i32, ptr addrspace(1) %c, i64 %v583
  %v585 = load i32, ptr addrspace(1) %p584, align 4
  %v586 = bitcast i32 %v585 to float
  %r587 = call float @air.fast_exp.f32(float %v586)
  %v588 = bitcast float %r587 to i32
  %v589 = add i32 %tid, 36864
  %v590 = shl i32 %v589, 2
  %v591 = add i32 %v590, 0
  %v592 = zext i32 %v591 to i64
  %p593 = getelementptr i32, ptr addrspace(1) %o, i64 %v592
  store i32 %v588, ptr addrspace(1) %p593, align 4
  %v594 = add i32 %tid, 0
  %v595 = and i32 %v594, 1023
  %v596 = add i32 %v595, 0
  %v597 = zext i32 %v596 to i64
  %p598 = getelementptr i32, ptr addrspace(1) %c, i64 %v597
  %v599 = load i32, ptr addrspace(1) %p598, align 4
  %v600 = bitcast i32 %v599 to float
  %r601 = call float @air.fast_exp2.f32(float %v600)
  %v602 = bitcast float %r601 to i32
  %v603 = add i32 %tid, 37888
  %v604 = shl i32 %v603, 2
  %v605 = add i32 %v604, 0
  %v606 = zext i32 %v605 to i64
  %p607 = getelementptr i32, ptr addrspace(1) %o, i64 %v606
  store i32 %v602, ptr addrspace(1) %p607, align 4
  %v608 = add i32 %tid, 0
  %v609 = and i32 %v608, 1023
  %v610 = add i32 %v609, 0
  %v611 = zext i32 %v610 to i64
  %p612 = getelementptr i32, ptr addrspace(1) %c, i64 %v611
  %v613 = load i32, ptr addrspace(1) %p612, align 4
  %v614 = bitcast i32 %v613 to float
  %r615 = call float @air.fast_log.f32(float %v614)
  %v616 = bitcast float %r615 to i32
  %v617 = add i32 %tid, 38912
  %v618 = shl i32 %v617, 2
  %v619 = add i32 %v618, 0
  %v620 = zext i32 %v619 to i64
  %p621 = getelementptr i32, ptr addrspace(1) %o, i64 %v620
  store i32 %v616, ptr addrspace(1) %p621, align 4
  %v622 = add i32 %tid, 0
  %v623 = and i32 %v622, 1023
  %v624 = add i32 %v623, 0
  %v625 = zext i32 %v624 to i64
  %p626 = getelementptr i32, ptr addrspace(1) %c, i64 %v625
  %v627 = load i32, ptr addrspace(1) %p626, align 4
  %v628 = bitcast i32 %v627 to float
  %r629 = call float @air.fast_log2.f32(float %v628)
  %v630 = bitcast float %r629 to i32
  %v631 = add i32 %tid, 39936
  %v632 = shl i32 %v631, 2
  %v633 = add i32 %v632, 0
  %v634 = zext i32 %v633 to i64
  %p635 = getelementptr i32, ptr addrspace(1) %o, i64 %v634
  store i32 %v630, ptr addrspace(1) %p635, align 4
  %v636 = add i32 %tid, 0
  %v637 = and i32 %v636, 1023
  %v638 = add i32 %v637, 0
  %v639 = zext i32 %v638 to i64
  %p640 = getelementptr i32, ptr addrspace(1) %c, i64 %v639
  %v641 = load i32, ptr addrspace(1) %p640, align 4
  %v642 = bitcast i32 %v641 to float
  %r643 = call float @air.fast_sin.f32(float %v642)
  %v644 = bitcast float %r643 to i32
  %v645 = add i32 %tid, 40960
  %v646 = shl i32 %v645, 2
  %v647 = add i32 %v646, 0
  %v648 = zext i32 %v647 to i64
  %p649 = getelementptr i32, ptr addrspace(1) %o, i64 %v648
  store i32 %v644, ptr addrspace(1) %p649, align 4
  %v650 = add i32 %tid, 0
  %v651 = and i32 %v650, 1023
  %v652 = add i32 %v651, 0
  %v653 = zext i32 %v652 to i64
  %p654 = getelementptr i32, ptr addrspace(1) %c, i64 %v653
  %v655 = load i32, ptr addrspace(1) %p654, align 4
  %v656 = bitcast i32 %v655 to float
  %r657 = call float @air.fast_cos.f32(float %v656)
  %v658 = bitcast float %r657 to i32
  %v659 = add i32 %tid, 41984
  %v660 = shl i32 %v659, 2
  %v661 = add i32 %v660, 0
  %v662 = zext i32 %v661 to i64
  %p663 = getelementptr i32, ptr addrspace(1) %o, i64 %v662
  store i32 %v658, ptr addrspace(1) %p663, align 4
  %v664 = add i32 %tid, 0
  %v665 = and i32 %v664, 1023
  %v666 = add i32 %v665, 0
  %v667 = zext i32 %v666 to i64
  %p668 = getelementptr i32, ptr addrspace(1) %c, i64 %v667
  %v669 = load i32, ptr addrspace(1) %p668, align 4
  %v670 = bitcast i32 %v669 to float
  %r671 = call float @air.fast_sign.f32(float %v670)
  %v672 = bitcast float %r671 to i32
  %v673 = add i32 %tid, 43008
  %v674 = shl i32 %v673, 2
  %v675 = add i32 %v674, 0
  %v676 = zext i32 %v675 to i64
  %p677 = getelementptr i32, ptr addrspace(1) %o, i64 %v676
  store i32 %v672, ptr addrspace(1) %p677, align 4
  %v678 = add i32 %tid, 0
  %v679 = and i32 %v678, 1023
  %v680 = add i32 %v679, 0
  %v681 = zext i32 %v680 to i64
  %p682 = getelementptr i32, ptr addrspace(1) %c, i64 %v681
  %v683 = load i32, ptr addrspace(1) %p682, align 4
  %v684 = bitcast i32 %v683 to float
  %r685 = call float @air.fast_saturate.f32(float %v684)
  %v686 = bitcast float %r685 to i32
  %v687 = add i32 %tid, 44032
  %v688 = shl i32 %v687, 2
  %v689 = add i32 %v688, 0
  %v690 = zext i32 %v689 to i64
  %p691 = getelementptr i32, ptr addrspace(1) %o, i64 %v690
  store i32 %v686, ptr addrspace(1) %p691, align 4
  %v692 = add i32 %tid, 0
  %v693 = and i32 %v692, 1023
  %v694 = add i32 %v693, 0
  %v695 = zext i32 %v694 to i64
  %p696 = getelementptr i32, ptr addrspace(1) %c, i64 %v695
  %v697 = load i32, ptr addrspace(1) %p696, align 4
  %v698 = bitcast i32 %v697 to float
  %r699 = call float @air.fast_round.f32(float %v698)
  %v700 = bitcast float %r699 to i32
  %v701 = add i32 %tid, 45056
  %v702 = shl i32 %v701, 2
  %v703 = add i32 %v702, 0
  %v704 = zext i32 %v703 to i64
  %p705 = getelementptr i32, ptr addrspace(1) %o, i64 %v704
  store i32 %v700, ptr addrspace(1) %p705, align 4
  %v706 = add i32 %tid, 0
  %v707 = and i32 %v706, 1023
  %v708 = add i32 %v707, 0
  %v709 = zext i32 %v708 to i64
  %p710 = getelementptr i32, ptr addrspace(1) %c, i64 %v709
  %v711 = load i32, ptr addrspace(1) %p710, align 4
  %v712 = bitcast i32 %v711 to float
  %r713 = call float @air.precise_fabs.f32(float %v712)
  %v714 = bitcast float %r713 to i32
  %v715 = add i32 %tid, 46080
  %v716 = shl i32 %v715, 2
  %v717 = add i32 %v716, 0
  %v718 = zext i32 %v717 to i64
  %p719 = getelementptr i32, ptr addrspace(1) %o, i64 %v718
  store i32 %v714, ptr addrspace(1) %p719, align 4
  %v720 = add i32 %tid, 0
  %v721 = and i32 %v720, 1023
  %v722 = add i32 %v721, 0
  %v723 = zext i32 %v722 to i64
  %p724 = getelementptr i32, ptr addrspace(1) %c, i64 %v723
  %v725 = load i32, ptr addrspace(1) %p724, align 4
  %v726 = bitcast i32 %v725 to float
  %r727 = call float @air.precise_floor.f32(float %v726)
  %v728 = bitcast float %r727 to i32
  %v729 = add i32 %tid, 47104
  %v730 = shl i32 %v729, 2
  %v731 = add i32 %v730, 0
  %v732 = zext i32 %v731 to i64
  %p733 = getelementptr i32, ptr addrspace(1) %o, i64 %v732
  store i32 %v728, ptr addrspace(1) %p733, align 4
  %v734 = add i32 %tid, 0
  %v735 = and i32 %v734, 1023
  %v736 = add i32 %v735, 0
  %v737 = zext i32 %v736 to i64
  %p738 = getelementptr i32, ptr addrspace(1) %c, i64 %v737
  %v739 = load i32, ptr addrspace(1) %p738, align 4
  %v740 = bitcast i32 %v739 to float
  %r741 = call float @air.precise_ceil.f32(float %v740)
  %v742 = bitcast float %r741 to i32
  %v743 = add i32 %tid, 48128
  %v744 = shl i32 %v743, 2
  %v745 = add i32 %v744, 0
  %v746 = zext i32 %v745 to i64
  %p747 = getelementptr i32, ptr addrspace(1) %o, i64 %v746
  store i32 %v742, ptr addrspace(1) %p747, align 4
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
!20 = !{ptr @oracle_04, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
