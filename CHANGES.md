# 원본에서 바꾼 점

바탕: Bonfire v0.6.2 (커밋 `769152a`), DXVK native 1.9.2b (커밋 `c8dc91f`).
바꾼 날짜: 2026-12-28 ~ 2026-12-29. GPL-3.0 5조 (a)에 따른 표시입니다.

## 앱 (`patches/0001-app.patch`)

| 파일 | 바꾼 점 | 날짜 |
|---|---|---|
| `app/build.gradle.kts` | 앱 이름표 `com.odinlite.darksouls`, 판 번호, 엔진을 빌드하지 않고 넣어 둔 `.so`를 씀, 다크 소울 2와 3 부품 검사 뺌 | 12-28, 12-29 |
| `AndroidManifest.xml` | 앱 이름 | 12-28 |
| `GameConfig.kt` | PC판 기본 해상도 1024x576, 한국어일 때 글 묶음 켜기, Mali에서 엑스박스판 `souls_host_2x_as_1x` 켜기 | 12-28 |
| `LauncherPrefs.kt`, `BonfireScreen.kt` | 처음 고르는 게임을 PC판으로, 엑스박스판 파일이 없으면 PC판을 고름, 한국어 추가 | 12-28, 12-29 |
| `LauncherViewModel.kt` | 공식 앱 새 판 안내를 자동으로 띄우지 않음, 한국어 추가 | 12-28 |
| `MoreAndSystemScreens.kt`, `locales_config.xml` | 언어 목록에 한국어 | 12-28 |
| `GameOverlay.kt` | 도전과제 화면 알림과 소리 뺌(기록은 남음) | 12-28 |
| `GameActivity.java`, `AutoPilot.kt` | 시험용 조작 받기를 배포 빌드에서도 켬. adb 셸(DUMP 권한)에서 보낸 것만 받음 | 12-28 |
| `PcGameActivity.kt` | `dxvk.conf` 써 주기, `libodinfast.so`를 엔진보다 먼저 올리기, 뒤쪽 단추(M1 달리기, M2 점프), 앱이 뒤로 가면 소리 멈추기 | 12-28, 12-29 |
| `gradle.properties` | 빌드 메모리 2GB | 12-28 |

## 그래픽 부품 (`patches/0002-dxvk-android.patch`, `overlay/pc/ports/dxvk_android/`)

DXVK 소스를 직접 담지 않고, Bonfire의 `prepare.py`가 받은 소스를 고치도록 이어 붙였습니다. (12-28)

- `bc_astc.h`: BC1, BC2, BC3 그림을 ASTC 4x4로 바꿈
- `odin_cube.h`: 24비트 큐브맵 바로잡기
- `odin_longjmp.h`: 게임의 setjmp와 longjmp
- 그림자 지도 크기, 16비트 픽셀 계산, 빈 메모리 돌려주기, 작은 그림 되읽기와 일꾼 고정 설정
- `odin_probe.h`, `odin_prof.h`, `odin_step.h`: 시험용. 설정에 파일 경로를 적지 않으면 동작하지 않음
- `libodinfast.so`를 불러오는 부분
- 화면이 꺼지거나 앱이 뒤로 가면 그리던 것을 마치고 스왑체인을 놓은 뒤, 새 화면이 생길 때까지 게임을 세워 둠 (`android_wsi.cpp`, `prepare.py`, 12-29)
- 컴파일 대상을 cortex-a73에서 cortex-a78로 바꿈 (12-29). 더 오래된 코어를 쓰는 기기에서는 되돌려야 할 수 있음

## 새로 만든 것

- `fast/`: 옮긴 함수를 감싸는 C 코드와, 실행 중에 원래 함수에 연결하는 코드 (12-28, 12-29)
- `fast/privopt.cpp`: 옮긴 함수의 스택 틀을 레지스터로 바꾸는 LLVM 도구 (12-29)
- `fast/osnd.c`, `fast/fmodhost.c`: 소리 부품과, 엔진의 빈 FMOD 자리에 연결하는 코드 (12-29)
- `tools/recomp/`: x86 함수를 C로 옮기는 변환기. `recomp.py`가 함수를 옮기고 `frames.py`가 스택 틀을 없앨 준비를 함 (12-28, 12-29)
- `tools/korean/`: 자기 PC판 게임 자료에서 공식 한국어 글과 글꼴을 꺼내는 도구 (12-28)
- `tools/extract_engine.py`, `build.sh`: 빌드용 (12-29)
- `overlay/app/src/main/res/values-ko/strings.xml`: 앱 메뉴 한국어 (12-28)

## 1.4판에서 1.5판으로 (12-29)

- 소리가 나게 함
- 옮긴 함수 413개에서 589개로, 그 가운데 312개는 스택 틀을 없앰
- 게임이 함수 표로 부르는 자리(간접 부름)에서 옮긴 함수를 바로 부름
- 뒤쪽 단추 M1, M2
- 화면 끄기와 앱 바꾸기 때 튕기지 않게 함
