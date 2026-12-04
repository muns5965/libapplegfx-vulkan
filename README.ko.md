# libapplegfx-vulkan — Android / ARM64

[English](README.md) · [한국어](README.ko.md) · [원본 README](docs/archive/README-upstream.md) · [원본 저장소](https://github.com/MattJackson/libapplegfx-vulkan) · [이전 문서](docs/archive/README-before-2026-12-04.ko.md)

**현황 기준: 2026-12-04 (실험적 개발 브랜치).**

Matthew Jackson의 PVG/Metal→Vulkan 라이브러리를 기반으로 ARM64 VMAPPLE 및 Android 실행을 확장하는 연구용 포크입니다. AIR 변환 및 기존 Vulkan 엔진은 원본 기술을 기반으로 합니다.

## 목차

- [현재 개발 현황](#현재-개발-현황)
- [구조 및 소스 활용](#구조-및-소스-활용)
- [GPU 현황과 잔여 과제](#gpu-현황과-잔여-과제)
- [시험 및 다운로드](#시험-및-다운로드)
- [상세 문서 및 라이선스](#상세-문서-및-라이선스)

## 현재 개발 현황

| 영역 | 상태 | 근거 및 한계 |
| --- | --- | --- |
| IPSW 복원·iBoot·커널 | 기기 성공 보고 | S26 Ultra 복원 완료 clone-004 및 clone-005 실행 |
| Recovery 메인 화면 | 기기 확인 | 12월 4일 19:41 실행 및 화면 |
| 일반 macOS 데스크톱 | 미확인 | 005의 R3 NVRAM 변경 이후 일반 선택에도 BaseSystem 진입; 일반 부팅은 별도 초기 COW로 검증 필요 |
| ARM64 PVG / Vulkan | 실제 게스트 동작 확인 | 1920×1080 복구 화면; 전체 픽셀 정확도나 Metal API 호환성은 미검증 |
| COW 복제본 | 기기 확인 | 004 읽기 전용 기준, 005 별도 AUX/overlay |
| 상대 마우스 | 동작하나 정확도 문제 | 커서 피드백 0,0 고정, 추정 도착 |
| USB 절대좌표 태블릿 | 구현·호스트 시험 보고 | 최신 경로 고정·준비 조건 수정은 기기 미검증 |
| 오디오·네트워크 | 미검증 | 해당 시험에서 비활성화 |

코드 존재, 호스트 시험, CI 성공, 실제 기기 동작 및 시각적 정확도는 서로 다른 검증 단계입니다. 미검증은 실패 또는 미구현과 동일하지 않습니다.

## 구조 및 소스 활용

`macOS guest → Henge ARM64/JIT/MMU + VMAPPLE → PVG bridge → libapplegfx-vulkan → Vulkan driver → Android display`

| 구성 | 출처 / 활용 관계 | 관련 경로 |
| --- | --- | --- |
| ARM64 CPU/JIT/MMU, VMAPPLE | Henge 원본 기반, 공통 수정·확장 | Henge `host/vm.c`, `devices/vmapple.c` |
| Apple Metal 경로 | Henge 원본 플랫폼 경로 | Henge `devices/pvg_metal.m` |
| Android 실행·UI | Android 전용 포팅 및 확장 | Henge `android/`, `host/ui_runner_vm_clone.c` |
| 입력·USB | 공통 장치 코드 확장, Android UI 연결 | Henge `devices/xhci.c`, `host/input_inject.c`, `host/touch_input.c` |
| PVG 연결 | Henge와 외부 GPU 라이브러리 통합 | Henge `devices/pvg_lagfx.c` |
| AIR→SPIR-V, Vulkan 렌더링 | MattJackson/libapplegfx-vulkan 원본 기술 활용·확장 | lagfx `src/` |
| ARM64 PVG 실행·Info·PFN | lagfx 포크 확장 | lagfx `src/protocol/`, `src/handlers/compute/` |
| Qualcomm Vulkan | 기기 시스템 드라이버 | 외부 런타임 |
| Mesa Turnip / libadrenotools | 선택형 드라이버 및 로더 통합 | Henge `host/vk_turnip.c`, `tools/lagfx-clone-build.sh` |

[Henge](https://github.com/muns5965/Henge/tree/1d2262d) · [GPU 라이브러리](https://github.com/muns5965/libapplegfx-vulkan/tree/b081343)

SnapMetal, SnapAdreno, air2ir3, HyperWin은 기술 조사·참고 대상으로 구분합니다. 코드 도입 근거가 확인되기 전에는 실제 의존성 또는 구현 출처로 분류하지 않습니다. 위 표는 구성 요소 수준의 초기 출처표이며, 원본 대비 파일·함수 단위 전수 비교는 미완료입니다.

## GPU 현황과 잔여 과제

12월 4일 19:41 S26 Ultra 실행( Henge `7ec11ff`, lagfx `b081343`, Qualcomm, `no_tile_imageblock`)의 기존 로그 분석 기준: Draw 16,354건 중 16,226건 처리, 128건 생략(99.22% 처리율). GPU 제출 실패 0건. 이 수치는 해당 실행의 명령 처리율이지 전체 기능 구현율이나 픽셀 정확도가 아닙니다. 기본 프로필과 동일 조건 비교는 미완료입니다.

| 분류 | 대상 | 판단 |
| --- | --- | --- |
| P0 필수 수정 | Uber shader b3ff20df/a08c83bf, Vulkan -13 | BGRA8/RGBA16Float 파이프라인 실패 및 Draw 누락; 재현·수정 필요 |
| P1 정확도 | Blend, framebuffer fetch, gamma, 422f 등 | 실제 출력 영향 검증 후 수정 범위 결정 |
| P2 대체 처리 검증 | Tile/Imageblock, blit 314–317 | 대체 경로 및 동기화 동등성 검증 필요 |
| P3 성능 | JIT flush, swap, pipeline cache/async, readback | 정확도 유지 전제 최적화 |
| P4 의도적 No-op | blit 308–311, 322–323 | 최적화 힌트 또는 현재 미러링 구조상 불필요; 조건 변경 시 재검토 |
| PX 의미 미확인 | 부분 처리 Tag 및 기타 미확인 명령 | 원인과 실제 영향 확인 후 재분류 |

P0–PX는 초기 분류입니다. Tag 3/7, Draw 생략, 파이프라인 실패 등은 원인별 중복을 제거해야 합니다. 전체 고유 잔여 기능 수는 전수 조사 전까지 미확정입니다. 단순 stamp 완료나 오류 회피는 구현 성공으로 보지 않습니다.

## 시험 및 다운로드

- 최신 확인 APK: Henge [1d2262d](https://github.com/muns5965/Henge/commit/1d2262d), lagfx [b081343](https://github.com/muns5965/libapplegfx-vulkan/commit/b081343).
- [CI 실행](https://github.com/muns5965/Henge/actions/runs/47328799215) · [APK 아티팩트](https://github.com/muns5965/Henge/actions/runs/47328799215/artifacts/15838347318). APK 및 Turnip 작업 성공 확인; 최신 수정의 기기 시험은 미완료. 아티팩트는 만료될 수 있습니다.
- S26 Ultra (Android 17 / Adreno 840): 복구 화면 및 실제 GPU 렌더링 확인. Tab S8, Y700의 동일 빌드·동일 기능 검증은 미완료.
- 입력 시험: clone-005, USB 모드 A, USB 태블릿 ON; 실제 커서 위치와 클릭 확인.
- 일반 부팅 시험: 004 기준 새 COW 사용; 기존 004/005 보존. GPU 프로필 비교는 동일 초기 상태 및 설정 사용.

## 상세 문서 및 라이선스

- [GPU coverage census](https://github.com/muns5965/libapplegfx-vulkan/blob/b081343/docs/g7-gpu-coverage-census.md)
- [Blit 처리 및 동기화](https://github.com/muns5965/libapplegfx-vulkan/blob/b081343/docs/blit-coverage.md)
- [Henge 개발 기록](https://github.com/muns5965/Henge/blob/1d2262d/docs/research/followup-ledger.md)
- [기존 GPU 대응표](https://github.com/muns5965/libapplegfx-vulkan/blob/b081343/docs/metal-vulkan-compatibility.md) — 역사적 자료 포함, 최신 전수 검증표 아님.
- [원본 README](docs/archive/README-upstream.md) · [직전 README 보존본](docs/archive/README-before-2026-12-04.ko.md)
- [LICENSE](LICENSE). 원본 Matthew Jackson 및 기여자: MIT. 외부 구성 요소는 각 라이선스 적용. Apple macOS 및 ROM은 Apple의 별도 권리 대상입니다.

개발 상태가 변경되면 영문·한국어 문서와 검증 근거를 함께 갱신합니다. 과거 문서는 삭제하지 않습니다.
