target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
declare half @air.exp.f16(half)
declare half @air.exp2.f16(half)
declare half @air.log.f16(half)
declare half @air.log2.f16(half)
declare half @air.sin.f16(half)
declare half @air.cos.f16(half)
declare half @air.sign.f16(half)
declare half @air.saturate.f16(half)
declare half @air.round.f16(half)
declare half @air.fast_fabs.f16(half)
declare half @air.fast_floor.f16(half)
declare half @air.fast_ceil.f16(half)
declare half @air.fast_trunc.f16(half)
declare half @air.fast_fract.f16(half)
declare half @air.fast_sqrt.f16(half)
declare half @air.fast_rsqrt.f16(half)
declare half @air.fast_exp.f16(half)
declare half @air.fast_exp2.f16(half)
declare half @air.fast_log.f16(half)
declare half @air.fast_log2.f16(half)
declare half @air.fast_sin.f16(half)
declare half @air.fast_cos.f16(half)
declare half @air.fast_sign.f16(half)
declare half @air.fast_saturate.f16(half)
declare half @air.fast_round.f16(half)
declare half @air.precise_fabs.f16(half)
declare half @air.precise_floor.f16(half)
declare half @air.precise_ceil.f16(half)
declare half @air.precise_trunc.f16(half)
declare half @air.precise_fract.f16(half)
declare half @air.precise_sqrt.f16(half)
declare half @air.precise_rsqrt.f16(half)
declare half @air.precise_exp.f16(half)
declare half @air.precise_exp2.f16(half)
declare half @air.precise_log.f16(half)
declare half @air.precise_log2.f16(half)
declare half @air.precise_sin.f16(half)
declare half @air.precise_cos.f16(half)
declare half @air.precise_sign.f16(half)
declare half @air.precise_saturate.f16(half)
declare half @air.precise_round.f16(half)
declare half @air.log10.f16(half)
declare half @air.exp10.f16(half)
declare half @air.rint.f16(half)
declare half @air.tan.f16(half)
declare half @air.asin.f16(half)
declare half @air.acos.f16(half)
declare half @air.atan.f16(half)
define void @oracle_07(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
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
  %r9 = call half @air.exp.f16(half %v7)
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
  %r25 = call half @air.exp2.f16(half %v23)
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
  %r41 = call half @air.log.f16(half %v39)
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
  %r57 = call half @air.log2.f16(half %v55)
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
  %r73 = call half @air.sin.f16(half %v71)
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
  %r89 = call half @air.cos.f16(half %v87)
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
  %r105 = call half @air.sign.f16(half %v103)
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
  %r121 = call half @air.saturate.f16(half %v119)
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
  %r137 = call half @air.round.f16(half %v135)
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
  %v152 = bitcast i32 %v150 to float
  %v151 = fptrunc float %v152 to half
  %r153 = call half @air.fast_fabs.f16(half %v151)
  %v154 = bitcast half %r153 to i16
  %v155 = zext i16 %v154 to i32
  %v156 = add i32 %tid, 9216
  %v157 = shl i32 %v156, 2
  %v158 = add i32 %v157, 0
  %v159 = zext i32 %v158 to i64
  %p160 = getelementptr i32, ptr addrspace(1) %o, i64 %v159
  store i32 %v155, ptr addrspace(1) %p160, align 4
  %v161 = add i32 %tid, 0
  %v162 = and i32 %v161, 1023
  %v163 = add i32 %v162, 0
  %v164 = zext i32 %v163 to i64
  %p165 = getelementptr i32, ptr addrspace(1) %c, i64 %v164
  %v166 = load i32, ptr addrspace(1) %p165, align 4
  %v168 = bitcast i32 %v166 to float
  %v167 = fptrunc float %v168 to half
  %r169 = call half @air.fast_floor.f16(half %v167)
  %v170 = bitcast half %r169 to i16
  %v171 = zext i16 %v170 to i32
  %v172 = add i32 %tid, 10240
  %v173 = shl i32 %v172, 2
  %v174 = add i32 %v173, 0
  %v175 = zext i32 %v174 to i64
  %p176 = getelementptr i32, ptr addrspace(1) %o, i64 %v175
  store i32 %v171, ptr addrspace(1) %p176, align 4
  %v177 = add i32 %tid, 0
  %v178 = and i32 %v177, 1023
  %v179 = add i32 %v178, 0
  %v180 = zext i32 %v179 to i64
  %p181 = getelementptr i32, ptr addrspace(1) %c, i64 %v180
  %v182 = load i32, ptr addrspace(1) %p181, align 4
  %v184 = bitcast i32 %v182 to float
  %v183 = fptrunc float %v184 to half
  %r185 = call half @air.fast_ceil.f16(half %v183)
  %v186 = bitcast half %r185 to i16
  %v187 = zext i16 %v186 to i32
  %v188 = add i32 %tid, 11264
  %v189 = shl i32 %v188, 2
  %v190 = add i32 %v189, 0
  %v191 = zext i32 %v190 to i64
  %p192 = getelementptr i32, ptr addrspace(1) %o, i64 %v191
  store i32 %v187, ptr addrspace(1) %p192, align 4
  %v193 = add i32 %tid, 0
  %v194 = and i32 %v193, 1023
  %v195 = add i32 %v194, 0
  %v196 = zext i32 %v195 to i64
  %p197 = getelementptr i32, ptr addrspace(1) %c, i64 %v196
  %v198 = load i32, ptr addrspace(1) %p197, align 4
  %v200 = bitcast i32 %v198 to float
  %v199 = fptrunc float %v200 to half
  %r201 = call half @air.fast_trunc.f16(half %v199)
  %v202 = bitcast half %r201 to i16
  %v203 = zext i16 %v202 to i32
  %v204 = add i32 %tid, 12288
  %v205 = shl i32 %v204, 2
  %v206 = add i32 %v205, 0
  %v207 = zext i32 %v206 to i64
  %p208 = getelementptr i32, ptr addrspace(1) %o, i64 %v207
  store i32 %v203, ptr addrspace(1) %p208, align 4
  %v209 = add i32 %tid, 0
  %v210 = and i32 %v209, 1023
  %v211 = add i32 %v210, 0
  %v212 = zext i32 %v211 to i64
  %p213 = getelementptr i32, ptr addrspace(1) %c, i64 %v212
  %v214 = load i32, ptr addrspace(1) %p213, align 4
  %v216 = bitcast i32 %v214 to float
  %v215 = fptrunc float %v216 to half
  %r217 = call half @air.fast_fract.f16(half %v215)
  %v218 = bitcast half %r217 to i16
  %v219 = zext i16 %v218 to i32
  %v220 = add i32 %tid, 13312
  %v221 = shl i32 %v220, 2
  %v222 = add i32 %v221, 0
  %v223 = zext i32 %v222 to i64
  %p224 = getelementptr i32, ptr addrspace(1) %o, i64 %v223
  store i32 %v219, ptr addrspace(1) %p224, align 4
  %v225 = add i32 %tid, 0
  %v226 = and i32 %v225, 1023
  %v227 = add i32 %v226, 0
  %v228 = zext i32 %v227 to i64
  %p229 = getelementptr i32, ptr addrspace(1) %c, i64 %v228
  %v230 = load i32, ptr addrspace(1) %p229, align 4
  %v232 = bitcast i32 %v230 to float
  %v231 = fptrunc float %v232 to half
  %r233 = call half @air.fast_sqrt.f16(half %v231)
  %v234 = bitcast half %r233 to i16
  %v235 = zext i16 %v234 to i32
  %v236 = add i32 %tid, 14336
  %v237 = shl i32 %v236, 2
  %v238 = add i32 %v237, 0
  %v239 = zext i32 %v238 to i64
  %p240 = getelementptr i32, ptr addrspace(1) %o, i64 %v239
  store i32 %v235, ptr addrspace(1) %p240, align 4
  %v241 = add i32 %tid, 0
  %v242 = and i32 %v241, 1023
  %v243 = add i32 %v242, 0
  %v244 = zext i32 %v243 to i64
  %p245 = getelementptr i32, ptr addrspace(1) %c, i64 %v244
  %v246 = load i32, ptr addrspace(1) %p245, align 4
  %v248 = bitcast i32 %v246 to float
  %v247 = fptrunc float %v248 to half
  %r249 = call half @air.fast_rsqrt.f16(half %v247)
  %v250 = bitcast half %r249 to i16
  %v251 = zext i16 %v250 to i32
  %v252 = add i32 %tid, 15360
  %v253 = shl i32 %v252, 2
  %v254 = add i32 %v253, 0
  %v255 = zext i32 %v254 to i64
  %p256 = getelementptr i32, ptr addrspace(1) %o, i64 %v255
  store i32 %v251, ptr addrspace(1) %p256, align 4
  %v257 = add i32 %tid, 0
  %v258 = and i32 %v257, 1023
  %v259 = add i32 %v258, 0
  %v260 = zext i32 %v259 to i64
  %p261 = getelementptr i32, ptr addrspace(1) %c, i64 %v260
  %v262 = load i32, ptr addrspace(1) %p261, align 4
  %v264 = bitcast i32 %v262 to float
  %v263 = fptrunc float %v264 to half
  %r265 = call half @air.fast_exp.f16(half %v263)
  %v266 = bitcast half %r265 to i16
  %v267 = zext i16 %v266 to i32
  %v268 = add i32 %tid, 16384
  %v269 = shl i32 %v268, 2
  %v270 = add i32 %v269, 0
  %v271 = zext i32 %v270 to i64
  %p272 = getelementptr i32, ptr addrspace(1) %o, i64 %v271
  store i32 %v267, ptr addrspace(1) %p272, align 4
  %v273 = add i32 %tid, 0
  %v274 = and i32 %v273, 1023
  %v275 = add i32 %v274, 0
  %v276 = zext i32 %v275 to i64
  %p277 = getelementptr i32, ptr addrspace(1) %c, i64 %v276
  %v278 = load i32, ptr addrspace(1) %p277, align 4
  %v280 = bitcast i32 %v278 to float
  %v279 = fptrunc float %v280 to half
  %r281 = call half @air.fast_exp2.f16(half %v279)
  %v282 = bitcast half %r281 to i16
  %v283 = zext i16 %v282 to i32
  %v284 = add i32 %tid, 17408
  %v285 = shl i32 %v284, 2
  %v286 = add i32 %v285, 0
  %v287 = zext i32 %v286 to i64
  %p288 = getelementptr i32, ptr addrspace(1) %o, i64 %v287
  store i32 %v283, ptr addrspace(1) %p288, align 4
  %v289 = add i32 %tid, 0
  %v290 = and i32 %v289, 1023
  %v291 = add i32 %v290, 0
  %v292 = zext i32 %v291 to i64
  %p293 = getelementptr i32, ptr addrspace(1) %c, i64 %v292
  %v294 = load i32, ptr addrspace(1) %p293, align 4
  %v296 = bitcast i32 %v294 to float
  %v295 = fptrunc float %v296 to half
  %r297 = call half @air.fast_log.f16(half %v295)
  %v298 = bitcast half %r297 to i16
  %v299 = zext i16 %v298 to i32
  %v300 = add i32 %tid, 18432
  %v301 = shl i32 %v300, 2
  %v302 = add i32 %v301, 0
  %v303 = zext i32 %v302 to i64
  %p304 = getelementptr i32, ptr addrspace(1) %o, i64 %v303
  store i32 %v299, ptr addrspace(1) %p304, align 4
  %v305 = add i32 %tid, 0
  %v306 = and i32 %v305, 1023
  %v307 = add i32 %v306, 0
  %v308 = zext i32 %v307 to i64
  %p309 = getelementptr i32, ptr addrspace(1) %c, i64 %v308
  %v310 = load i32, ptr addrspace(1) %p309, align 4
  %v312 = bitcast i32 %v310 to float
  %v311 = fptrunc float %v312 to half
  %r313 = call half @air.fast_log2.f16(half %v311)
  %v314 = bitcast half %r313 to i16
  %v315 = zext i16 %v314 to i32
  %v316 = add i32 %tid, 19456
  %v317 = shl i32 %v316, 2
  %v318 = add i32 %v317, 0
  %v319 = zext i32 %v318 to i64
  %p320 = getelementptr i32, ptr addrspace(1) %o, i64 %v319
  store i32 %v315, ptr addrspace(1) %p320, align 4
  %v321 = add i32 %tid, 0
  %v322 = and i32 %v321, 1023
  %v323 = add i32 %v322, 0
  %v324 = zext i32 %v323 to i64
  %p325 = getelementptr i32, ptr addrspace(1) %c, i64 %v324
  %v326 = load i32, ptr addrspace(1) %p325, align 4
  %v328 = bitcast i32 %v326 to float
  %v327 = fptrunc float %v328 to half
  %r329 = call half @air.fast_sin.f16(half %v327)
  %v330 = bitcast half %r329 to i16
  %v331 = zext i16 %v330 to i32
  %v332 = add i32 %tid, 20480
  %v333 = shl i32 %v332, 2
  %v334 = add i32 %v333, 0
  %v335 = zext i32 %v334 to i64
  %p336 = getelementptr i32, ptr addrspace(1) %o, i64 %v335
  store i32 %v331, ptr addrspace(1) %p336, align 4
  %v337 = add i32 %tid, 0
  %v338 = and i32 %v337, 1023
  %v339 = add i32 %v338, 0
  %v340 = zext i32 %v339 to i64
  %p341 = getelementptr i32, ptr addrspace(1) %c, i64 %v340
  %v342 = load i32, ptr addrspace(1) %p341, align 4
  %v344 = bitcast i32 %v342 to float
  %v343 = fptrunc float %v344 to half
  %r345 = call half @air.fast_cos.f16(half %v343)
  %v346 = bitcast half %r345 to i16
  %v347 = zext i16 %v346 to i32
  %v348 = add i32 %tid, 21504
  %v349 = shl i32 %v348, 2
  %v350 = add i32 %v349, 0
  %v351 = zext i32 %v350 to i64
  %p352 = getelementptr i32, ptr addrspace(1) %o, i64 %v351
  store i32 %v347, ptr addrspace(1) %p352, align 4
  %v353 = add i32 %tid, 0
  %v354 = and i32 %v353, 1023
  %v355 = add i32 %v354, 0
  %v356 = zext i32 %v355 to i64
  %p357 = getelementptr i32, ptr addrspace(1) %c, i64 %v356
  %v358 = load i32, ptr addrspace(1) %p357, align 4
  %v360 = bitcast i32 %v358 to float
  %v359 = fptrunc float %v360 to half
  %r361 = call half @air.fast_sign.f16(half %v359)
  %v362 = bitcast half %r361 to i16
  %v363 = zext i16 %v362 to i32
  %v364 = add i32 %tid, 22528
  %v365 = shl i32 %v364, 2
  %v366 = add i32 %v365, 0
  %v367 = zext i32 %v366 to i64
  %p368 = getelementptr i32, ptr addrspace(1) %o, i64 %v367
  store i32 %v363, ptr addrspace(1) %p368, align 4
  %v369 = add i32 %tid, 0
  %v370 = and i32 %v369, 1023
  %v371 = add i32 %v370, 0
  %v372 = zext i32 %v371 to i64
  %p373 = getelementptr i32, ptr addrspace(1) %c, i64 %v372
  %v374 = load i32, ptr addrspace(1) %p373, align 4
  %v376 = bitcast i32 %v374 to float
  %v375 = fptrunc float %v376 to half
  %r377 = call half @air.fast_saturate.f16(half %v375)
  %v378 = bitcast half %r377 to i16
  %v379 = zext i16 %v378 to i32
  %v380 = add i32 %tid, 23552
  %v381 = shl i32 %v380, 2
  %v382 = add i32 %v381, 0
  %v383 = zext i32 %v382 to i64
  %p384 = getelementptr i32, ptr addrspace(1) %o, i64 %v383
  store i32 %v379, ptr addrspace(1) %p384, align 4
  %v385 = add i32 %tid, 0
  %v386 = and i32 %v385, 1023
  %v387 = add i32 %v386, 0
  %v388 = zext i32 %v387 to i64
  %p389 = getelementptr i32, ptr addrspace(1) %c, i64 %v388
  %v390 = load i32, ptr addrspace(1) %p389, align 4
  %v392 = bitcast i32 %v390 to float
  %v391 = fptrunc float %v392 to half
  %r393 = call half @air.fast_round.f16(half %v391)
  %v394 = bitcast half %r393 to i16
  %v395 = zext i16 %v394 to i32
  %v396 = add i32 %tid, 24576
  %v397 = shl i32 %v396, 2
  %v398 = add i32 %v397, 0
  %v399 = zext i32 %v398 to i64
  %p400 = getelementptr i32, ptr addrspace(1) %o, i64 %v399
  store i32 %v395, ptr addrspace(1) %p400, align 4
  %v401 = add i32 %tid, 0
  %v402 = and i32 %v401, 1023
  %v403 = add i32 %v402, 0
  %v404 = zext i32 %v403 to i64
  %p405 = getelementptr i32, ptr addrspace(1) %c, i64 %v404
  %v406 = load i32, ptr addrspace(1) %p405, align 4
  %v408 = bitcast i32 %v406 to float
  %v407 = fptrunc float %v408 to half
  %r409 = call half @air.precise_fabs.f16(half %v407)
  %v410 = bitcast half %r409 to i16
  %v411 = zext i16 %v410 to i32
  %v412 = add i32 %tid, 25600
  %v413 = shl i32 %v412, 2
  %v414 = add i32 %v413, 0
  %v415 = zext i32 %v414 to i64
  %p416 = getelementptr i32, ptr addrspace(1) %o, i64 %v415
  store i32 %v411, ptr addrspace(1) %p416, align 4
  %v417 = add i32 %tid, 0
  %v418 = and i32 %v417, 1023
  %v419 = add i32 %v418, 0
  %v420 = zext i32 %v419 to i64
  %p421 = getelementptr i32, ptr addrspace(1) %c, i64 %v420
  %v422 = load i32, ptr addrspace(1) %p421, align 4
  %v424 = bitcast i32 %v422 to float
  %v423 = fptrunc float %v424 to half
  %r425 = call half @air.precise_floor.f16(half %v423)
  %v426 = bitcast half %r425 to i16
  %v427 = zext i16 %v426 to i32
  %v428 = add i32 %tid, 26624
  %v429 = shl i32 %v428, 2
  %v430 = add i32 %v429, 0
  %v431 = zext i32 %v430 to i64
  %p432 = getelementptr i32, ptr addrspace(1) %o, i64 %v431
  store i32 %v427, ptr addrspace(1) %p432, align 4
  %v433 = add i32 %tid, 0
  %v434 = and i32 %v433, 1023
  %v435 = add i32 %v434, 0
  %v436 = zext i32 %v435 to i64
  %p437 = getelementptr i32, ptr addrspace(1) %c, i64 %v436
  %v438 = load i32, ptr addrspace(1) %p437, align 4
  %v440 = bitcast i32 %v438 to float
  %v439 = fptrunc float %v440 to half
  %r441 = call half @air.precise_ceil.f16(half %v439)
  %v442 = bitcast half %r441 to i16
  %v443 = zext i16 %v442 to i32
  %v444 = add i32 %tid, 27648
  %v445 = shl i32 %v444, 2
  %v446 = add i32 %v445, 0
  %v447 = zext i32 %v446 to i64
  %p448 = getelementptr i32, ptr addrspace(1) %o, i64 %v447
  store i32 %v443, ptr addrspace(1) %p448, align 4
  %v449 = add i32 %tid, 0
  %v450 = and i32 %v449, 1023
  %v451 = add i32 %v450, 0
  %v452 = zext i32 %v451 to i64
  %p453 = getelementptr i32, ptr addrspace(1) %c, i64 %v452
  %v454 = load i32, ptr addrspace(1) %p453, align 4
  %v456 = bitcast i32 %v454 to float
  %v455 = fptrunc float %v456 to half
  %r457 = call half @air.precise_trunc.f16(half %v455)
  %v458 = bitcast half %r457 to i16
  %v459 = zext i16 %v458 to i32
  %v460 = add i32 %tid, 28672
  %v461 = shl i32 %v460, 2
  %v462 = add i32 %v461, 0
  %v463 = zext i32 %v462 to i64
  %p464 = getelementptr i32, ptr addrspace(1) %o, i64 %v463
  store i32 %v459, ptr addrspace(1) %p464, align 4
  %v465 = add i32 %tid, 0
  %v466 = and i32 %v465, 1023
  %v467 = add i32 %v466, 0
  %v468 = zext i32 %v467 to i64
  %p469 = getelementptr i32, ptr addrspace(1) %c, i64 %v468
  %v470 = load i32, ptr addrspace(1) %p469, align 4
  %v472 = bitcast i32 %v470 to float
  %v471 = fptrunc float %v472 to half
  %r473 = call half @air.precise_fract.f16(half %v471)
  %v474 = bitcast half %r473 to i16
  %v475 = zext i16 %v474 to i32
  %v476 = add i32 %tid, 29696
  %v477 = shl i32 %v476, 2
  %v478 = add i32 %v477, 0
  %v479 = zext i32 %v478 to i64
  %p480 = getelementptr i32, ptr addrspace(1) %o, i64 %v479
  store i32 %v475, ptr addrspace(1) %p480, align 4
  %v481 = add i32 %tid, 0
  %v482 = and i32 %v481, 1023
  %v483 = add i32 %v482, 0
  %v484 = zext i32 %v483 to i64
  %p485 = getelementptr i32, ptr addrspace(1) %c, i64 %v484
  %v486 = load i32, ptr addrspace(1) %p485, align 4
  %v488 = bitcast i32 %v486 to float
  %v487 = fptrunc float %v488 to half
  %r489 = call half @air.precise_sqrt.f16(half %v487)
  %v490 = bitcast half %r489 to i16
  %v491 = zext i16 %v490 to i32
  %v492 = add i32 %tid, 30720
  %v493 = shl i32 %v492, 2
  %v494 = add i32 %v493, 0
  %v495 = zext i32 %v494 to i64
  %p496 = getelementptr i32, ptr addrspace(1) %o, i64 %v495
  store i32 %v491, ptr addrspace(1) %p496, align 4
  %v497 = add i32 %tid, 0
  %v498 = and i32 %v497, 1023
  %v499 = add i32 %v498, 0
  %v500 = zext i32 %v499 to i64
  %p501 = getelementptr i32, ptr addrspace(1) %c, i64 %v500
  %v502 = load i32, ptr addrspace(1) %p501, align 4
  %v504 = bitcast i32 %v502 to float
  %v503 = fptrunc float %v504 to half
  %r505 = call half @air.precise_rsqrt.f16(half %v503)
  %v506 = bitcast half %r505 to i16
  %v507 = zext i16 %v506 to i32
  %v508 = add i32 %tid, 31744
  %v509 = shl i32 %v508, 2
  %v510 = add i32 %v509, 0
  %v511 = zext i32 %v510 to i64
  %p512 = getelementptr i32, ptr addrspace(1) %o, i64 %v511
  store i32 %v507, ptr addrspace(1) %p512, align 4
  %v513 = add i32 %tid, 0
  %v514 = and i32 %v513, 1023
  %v515 = add i32 %v514, 0
  %v516 = zext i32 %v515 to i64
  %p517 = getelementptr i32, ptr addrspace(1) %c, i64 %v516
  %v518 = load i32, ptr addrspace(1) %p517, align 4
  %v520 = bitcast i32 %v518 to float
  %v519 = fptrunc float %v520 to half
  %r521 = call half @air.precise_exp.f16(half %v519)
  %v522 = bitcast half %r521 to i16
  %v523 = zext i16 %v522 to i32
  %v524 = add i32 %tid, 32768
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
  %v536 = bitcast i32 %v534 to float
  %v535 = fptrunc float %v536 to half
  %r537 = call half @air.precise_exp2.f16(half %v535)
  %v538 = bitcast half %r537 to i16
  %v539 = zext i16 %v538 to i32
  %v540 = add i32 %tid, 33792
  %v541 = shl i32 %v540, 2
  %v542 = add i32 %v541, 0
  %v543 = zext i32 %v542 to i64
  %p544 = getelementptr i32, ptr addrspace(1) %o, i64 %v543
  store i32 %v539, ptr addrspace(1) %p544, align 4
  %v545 = add i32 %tid, 0
  %v546 = and i32 %v545, 1023
  %v547 = add i32 %v546, 0
  %v548 = zext i32 %v547 to i64
  %p549 = getelementptr i32, ptr addrspace(1) %c, i64 %v548
  %v550 = load i32, ptr addrspace(1) %p549, align 4
  %v552 = bitcast i32 %v550 to float
  %v551 = fptrunc float %v552 to half
  %r553 = call half @air.precise_log.f16(half %v551)
  %v554 = bitcast half %r553 to i16
  %v555 = zext i16 %v554 to i32
  %v556 = add i32 %tid, 34816
  %v557 = shl i32 %v556, 2
  %v558 = add i32 %v557, 0
  %v559 = zext i32 %v558 to i64
  %p560 = getelementptr i32, ptr addrspace(1) %o, i64 %v559
  store i32 %v555, ptr addrspace(1) %p560, align 4
  %v561 = add i32 %tid, 0
  %v562 = and i32 %v561, 1023
  %v563 = add i32 %v562, 0
  %v564 = zext i32 %v563 to i64
  %p565 = getelementptr i32, ptr addrspace(1) %c, i64 %v564
  %v566 = load i32, ptr addrspace(1) %p565, align 4
  %v568 = bitcast i32 %v566 to float
  %v567 = fptrunc float %v568 to half
  %r569 = call half @air.precise_log2.f16(half %v567)
  %v570 = bitcast half %r569 to i16
  %v571 = zext i16 %v570 to i32
  %v572 = add i32 %tid, 35840
  %v573 = shl i32 %v572, 2
  %v574 = add i32 %v573, 0
  %v575 = zext i32 %v574 to i64
  %p576 = getelementptr i32, ptr addrspace(1) %o, i64 %v575
  store i32 %v571, ptr addrspace(1) %p576, align 4
  %v577 = add i32 %tid, 0
  %v578 = and i32 %v577, 1023
  %v579 = add i32 %v578, 0
  %v580 = zext i32 %v579 to i64
  %p581 = getelementptr i32, ptr addrspace(1) %c, i64 %v580
  %v582 = load i32, ptr addrspace(1) %p581, align 4
  %v584 = bitcast i32 %v582 to float
  %v583 = fptrunc float %v584 to half
  %r585 = call half @air.precise_sin.f16(half %v583)
  %v586 = bitcast half %r585 to i16
  %v587 = zext i16 %v586 to i32
  %v588 = add i32 %tid, 36864
  %v589 = shl i32 %v588, 2
  %v590 = add i32 %v589, 0
  %v591 = zext i32 %v590 to i64
  %p592 = getelementptr i32, ptr addrspace(1) %o, i64 %v591
  store i32 %v587, ptr addrspace(1) %p592, align 4
  %v593 = add i32 %tid, 0
  %v594 = and i32 %v593, 1023
  %v595 = add i32 %v594, 0
  %v596 = zext i32 %v595 to i64
  %p597 = getelementptr i32, ptr addrspace(1) %c, i64 %v596
  %v598 = load i32, ptr addrspace(1) %p597, align 4
  %v600 = bitcast i32 %v598 to float
  %v599 = fptrunc float %v600 to half
  %r601 = call half @air.precise_cos.f16(half %v599)
  %v602 = bitcast half %r601 to i16
  %v603 = zext i16 %v602 to i32
  %v604 = add i32 %tid, 37888
  %v605 = shl i32 %v604, 2
  %v606 = add i32 %v605, 0
  %v607 = zext i32 %v606 to i64
  %p608 = getelementptr i32, ptr addrspace(1) %o, i64 %v607
  store i32 %v603, ptr addrspace(1) %p608, align 4
  %v609 = add i32 %tid, 0
  %v610 = and i32 %v609, 1023
  %v611 = add i32 %v610, 0
  %v612 = zext i32 %v611 to i64
  %p613 = getelementptr i32, ptr addrspace(1) %c, i64 %v612
  %v614 = load i32, ptr addrspace(1) %p613, align 4
  %v616 = bitcast i32 %v614 to float
  %v615 = fptrunc float %v616 to half
  %r617 = call half @air.precise_sign.f16(half %v615)
  %v618 = bitcast half %r617 to i16
  %v619 = zext i16 %v618 to i32
  %v620 = add i32 %tid, 38912
  %v621 = shl i32 %v620, 2
  %v622 = add i32 %v621, 0
  %v623 = zext i32 %v622 to i64
  %p624 = getelementptr i32, ptr addrspace(1) %o, i64 %v623
  store i32 %v619, ptr addrspace(1) %p624, align 4
  %v625 = add i32 %tid, 0
  %v626 = and i32 %v625, 1023
  %v627 = add i32 %v626, 0
  %v628 = zext i32 %v627 to i64
  %p629 = getelementptr i32, ptr addrspace(1) %c, i64 %v628
  %v630 = load i32, ptr addrspace(1) %p629, align 4
  %v632 = bitcast i32 %v630 to float
  %v631 = fptrunc float %v632 to half
  %r633 = call half @air.precise_saturate.f16(half %v631)
  %v634 = bitcast half %r633 to i16
  %v635 = zext i16 %v634 to i32
  %v636 = add i32 %tid, 39936
  %v637 = shl i32 %v636, 2
  %v638 = add i32 %v637, 0
  %v639 = zext i32 %v638 to i64
  %p640 = getelementptr i32, ptr addrspace(1) %o, i64 %v639
  store i32 %v635, ptr addrspace(1) %p640, align 4
  %v641 = add i32 %tid, 0
  %v642 = and i32 %v641, 1023
  %v643 = add i32 %v642, 0
  %v644 = zext i32 %v643 to i64
  %p645 = getelementptr i32, ptr addrspace(1) %c, i64 %v644
  %v646 = load i32, ptr addrspace(1) %p645, align 4
  %v648 = bitcast i32 %v646 to float
  %v647 = fptrunc float %v648 to half
  %r649 = call half @air.precise_round.f16(half %v647)
  %v650 = bitcast half %r649 to i16
  %v651 = zext i16 %v650 to i32
  %v652 = add i32 %tid, 40960
  %v653 = shl i32 %v652, 2
  %v654 = add i32 %v653, 0
  %v655 = zext i32 %v654 to i64
  %p656 = getelementptr i32, ptr addrspace(1) %o, i64 %v655
  store i32 %v651, ptr addrspace(1) %p656, align 4
  %v657 = add i32 %tid, 0
  %v658 = and i32 %v657, 1023
  %v659 = add i32 %v658, 0
  %v660 = zext i32 %v659 to i64
  %p661 = getelementptr i32, ptr addrspace(1) %c, i64 %v660
  %v662 = load i32, ptr addrspace(1) %p661, align 4
  %v664 = bitcast i32 %v662 to float
  %v663 = fptrunc float %v664 to half
  %r665 = call half @air.log10.f16(half %v663)
  %v666 = bitcast half %r665 to i16
  %v667 = zext i16 %v666 to i32
  %v668 = add i32 %tid, 41984
  %v669 = shl i32 %v668, 2
  %v670 = add i32 %v669, 0
  %v671 = zext i32 %v670 to i64
  %p672 = getelementptr i32, ptr addrspace(1) %o, i64 %v671
  store i32 %v667, ptr addrspace(1) %p672, align 4
  %v673 = add i32 %tid, 0
  %v674 = and i32 %v673, 1023
  %v675 = add i32 %v674, 0
  %v676 = zext i32 %v675 to i64
  %p677 = getelementptr i32, ptr addrspace(1) %c, i64 %v676
  %v678 = load i32, ptr addrspace(1) %p677, align 4
  %v680 = bitcast i32 %v678 to float
  %v679 = fptrunc float %v680 to half
  %r681 = call half @air.exp10.f16(half %v679)
  %v682 = bitcast half %r681 to i16
  %v683 = zext i16 %v682 to i32
  %v684 = add i32 %tid, 43008
  %v685 = shl i32 %v684, 2
  %v686 = add i32 %v685, 0
  %v687 = zext i32 %v686 to i64
  %p688 = getelementptr i32, ptr addrspace(1) %o, i64 %v687
  store i32 %v683, ptr addrspace(1) %p688, align 4
  %v689 = add i32 %tid, 0
  %v690 = and i32 %v689, 1023
  %v691 = add i32 %v690, 0
  %v692 = zext i32 %v691 to i64
  %p693 = getelementptr i32, ptr addrspace(1) %c, i64 %v692
  %v694 = load i32, ptr addrspace(1) %p693, align 4
  %v696 = bitcast i32 %v694 to float
  %v695 = fptrunc float %v696 to half
  %r697 = call half @air.rint.f16(half %v695)
  %v698 = bitcast half %r697 to i16
  %v699 = zext i16 %v698 to i32
  %v700 = add i32 %tid, 44032
  %v701 = shl i32 %v700, 2
  %v702 = add i32 %v701, 0
  %v703 = zext i32 %v702 to i64
  %p704 = getelementptr i32, ptr addrspace(1) %o, i64 %v703
  store i32 %v699, ptr addrspace(1) %p704, align 4
  %v705 = add i32 %tid, 0
  %v706 = and i32 %v705, 1023
  %v707 = add i32 %v706, 0
  %v708 = zext i32 %v707 to i64
  %p709 = getelementptr i32, ptr addrspace(1) %c, i64 %v708
  %v710 = load i32, ptr addrspace(1) %p709, align 4
  %v712 = bitcast i32 %v710 to float
  %v711 = fptrunc float %v712 to half
  %r713 = call half @air.tan.f16(half %v711)
  %v714 = bitcast half %r713 to i16
  %v715 = zext i16 %v714 to i32
  %v716 = add i32 %tid, 45056
  %v717 = shl i32 %v716, 2
  %v718 = add i32 %v717, 0
  %v719 = zext i32 %v718 to i64
  %p720 = getelementptr i32, ptr addrspace(1) %o, i64 %v719
  store i32 %v715, ptr addrspace(1) %p720, align 4
  %v721 = add i32 %tid, 0
  %v722 = and i32 %v721, 1023
  %v723 = add i32 %v722, 0
  %v724 = zext i32 %v723 to i64
  %p725 = getelementptr i32, ptr addrspace(1) %c, i64 %v724
  %v726 = load i32, ptr addrspace(1) %p725, align 4
  %v728 = bitcast i32 %v726 to float
  %v727 = fptrunc float %v728 to half
  %r729 = call half @air.asin.f16(half %v727)
  %v730 = bitcast half %r729 to i16
  %v731 = zext i16 %v730 to i32
  %v732 = add i32 %tid, 46080
  %v733 = shl i32 %v732, 2
  %v734 = add i32 %v733, 0
  %v735 = zext i32 %v734 to i64
  %p736 = getelementptr i32, ptr addrspace(1) %o, i64 %v735
  store i32 %v731, ptr addrspace(1) %p736, align 4
  %v737 = add i32 %tid, 0
  %v738 = and i32 %v737, 1023
  %v739 = add i32 %v738, 0
  %v740 = zext i32 %v739 to i64
  %p741 = getelementptr i32, ptr addrspace(1) %c, i64 %v740
  %v742 = load i32, ptr addrspace(1) %p741, align 4
  %v744 = bitcast i32 %v742 to float
  %v743 = fptrunc float %v744 to half
  %r745 = call half @air.acos.f16(half %v743)
  %v746 = bitcast half %r745 to i16
  %v747 = zext i16 %v746 to i32
  %v748 = add i32 %tid, 47104
  %v749 = shl i32 %v748, 2
  %v750 = add i32 %v749, 0
  %v751 = zext i32 %v750 to i64
  %p752 = getelementptr i32, ptr addrspace(1) %o, i64 %v751
  store i32 %v747, ptr addrspace(1) %p752, align 4
  %v753 = add i32 %tid, 0
  %v754 = and i32 %v753, 1023
  %v755 = add i32 %v754, 0
  %v756 = zext i32 %v755 to i64
  %p757 = getelementptr i32, ptr addrspace(1) %c, i64 %v756
  %v758 = load i32, ptr addrspace(1) %p757, align 4
  %v760 = bitcast i32 %v758 to float
  %v759 = fptrunc float %v760 to half
  %r761 = call half @air.atan.f16(half %v759)
  %v762 = bitcast half %r761 to i16
  %v763 = zext i16 %v762 to i32
  %v764 = add i32 %tid, 48128
  %v765 = shl i32 %v764, 2
  %v766 = add i32 %v765, 0
  %v767 = zext i32 %v766 to i64
  %p768 = getelementptr i32, ptr addrspace(1) %o, i64 %v767
  store i32 %v763, ptr addrspace(1) %p768, align 4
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
!20 = !{ptr @oracle_07, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
