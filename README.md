# 다크 소울 1 PC판 실행기, 오딘 라이트용 고침

[Bonfire](https://github.com/dfdx047/Bonfire) v0.6.2의 다크 소울 1 PC판(Prepare to Die Edition) 실행 부분을 AYN 오딘 라이트에 맞게 고친 것입니다. 이 저장소에는 원본에 얹는 고침과 도구만 있습니다. 게임 파일, 게임에서 뽑은 글과 글꼴, 완성된 앱 파일은 없습니다. PC판 게임이 있어야 하고, 앱은 직접 빌드해야 합니다.

[English summary](#english-summary)

## 시험한 기기

오딘 라이트 한 대에서만 시험했습니다. Mali-G68 MC4(드라이버 r26p0), 안드로이드 11, 램 4GB입니다.

오딘 라이트보다 빠른 기기라면 돌아갈 가능성이 높지만 확인한 것은 아닙니다. 부품을 Cortex-A78에 맞춰 컴파일하므로 Cortex-A76보다 오래된 CPU에서는 켜지지 않을 수 있습니다. 스냅드래곤(Adreno) 기기는 시험한 적이 없습니다. 다른 기기에서 해 보셨다면 기기 이름과 결과를 Issues에 남겨 주십시오.

시험에 쓴 게임 실행 파일은 Bonfire가 지원 판본으로 적어 둔 것과 SHA-1이 다릅니다. 지원 판본으로는 아직 시험하지 않았습니다.

## 바꾼 것

- **게임 함수 다시 컴파일**: 시간을 많이 쓰는 게임 함수 589개를 x86 코드에서 C로 옮겨 컴파일하고, 실행할 때 원래 함수 자리에 연결합니다. 그 가운데 312개는 게임 메모리에 있던 스택 틀까지 레지스터로 옮겼습니다. 옮긴 함수는 원래 함수와 결과를 대조해 같은 것만 씁니다. 원래 함수는 그대로 남아 있어 설정 한 줄로 되돌릴 수 있습니다.
- **그림 메모리**: Mali는 PC판 그림의 압축 형식(BC)을 읽지 못해 원본은 그림을 풀어서 올립니다. 이를 ASTC로 바꿔 올려 게임이 쓰는 메모리가 약 2.3GB에서 1.7GB로 줄었습니다.
- **반사 그림 오류**: 지역 반사 그림(24비트 큐브맵)을 32비트로 읽어 젖은 벽에 파란 점이 반짝이고 화면이 어둡던 문제를 고쳤습니다.
- **튕김**: 게임의 `longjmp`가 동작하지 않아 Lua 오류가 나면 꺼지던 문제를 고쳤습니다.
- **GPU 계산**: 픽셀 셰이더 계산의 일부를 16비트로 하고, 그림자 지도를 2048에서 1024로 줄였습니다.
- **소리와 단추**: 아래에 따로 적었습니다.
- **화면 끄기**: 켜 둔 채 화면이 꺼지거나 다른 앱으로 가면 그래픽 장치를 잃던 문제를 고쳤습니다.
- **앱**: 기본 해상도 1024x576, 한국어 메뉴, 도전과제 알림 끄기(기록은 남음), 공식 앱 새 판 안내 끄기.

자세한 목록과 날짜는 [CHANGES.md](CHANGES.md)에 있습니다.

## 속도

오딘 라이트, 기본 해상도(1024x576), 초당 장수입니다. 2026-12-29에 지역마다 한 자리에서 쟀습니다. 「원래 함수」와 1.4판은 소리가 없는 상태이고, 1.5판은 소리를 내면서 잰 값입니다.

| 지역 | 원래 함수 | 1.4판 | 1.5판 |
|---|---:|---:|---:|
| 데몬 유적 | 18.6 | 33.5 | 45.0 |
| 병자의 마을 | 30.9 | 44.1 | 38.8 |
| 우라실 | 32.5 | 38.4 | 31.7 |
| 성 밖 마을 | 35.8 | 44.9 | 44.3 |
| 제사장 | 35.9 | 41.4 | 41.4 |
| 최초의 화로 | 37 | 38 | 36.9 |
| 검은 숲 | 37.4 | 49.5 | 44.8 |
| 센의 고성 | 40.2 | 43.9 | 47.2 |
| 아노르 론도 | 46.5 | 57.8 | 57.5 |

1.5판은 CPU 일을 더 줄인 판이라 CPU가 한계인 데몬 유적과 센의 고성만 빨라졌습니다. 나머지는 GPU가 한계라 오르지 않습니다. 병자의 마을, 우라실, 검은 숲은 1.4판보다 낮게 나왔습니다. 이 셋은 지역을 옮긴 직후 5초만 잰 값이고, 제사장도 그렇게 재면 37.1이었다가 자리를 잡은 뒤 41.4가 나왔습니다. 1.5판이 실제로 느려졌는지는 제사장에서만 확인했고(차이 없음), 이 세 곳은 아직 확인하지 않았습니다.

## 소리

원본 v0.6.2의 PC판은 소리가 나지 않습니다. 게임이 쓰는 FMOD 자리가 비어 있기 때문입니다. 1.5판부터 게임 자료의 FEV, FSB 파일을 직접 읽어 소리를 내는 부품(`fast/osnd.c`, `fast/fmodhost.c`)을 넣었습니다. 효과음은 기기에서 나오는 것을 확인했습니다. 배경음과 보스 음악이 원래와 같은지는 아직 확인하지 않았습니다.

## 단추

오딘 뒤쪽 단추를 씁니다.

- M1: 달리기와 걷기 바꾸기. 달리기로 두면 스틱만 밀어도 달립니다.
- M2: 점프. 스틱을 민 채로 누릅니다. 물속에서는 게임이 점프를 막습니다.

## 아직 안 되는 것

- 마법과 주술은 시험하지 않았습니다.
- 이어서 켜 둔 시험은 가장 긴 것이 약 9분입니다.
- 게임 함수 연결과 소리는 공식 Bonfire v0.6.2 앱에 든 `libds1pc.so`에서만 동작합니다. 다른 판이면 연결하지 않고 원래 함수로 돕니다.

세이브는 따로 복사해 두고 쓰는 편이 안전합니다.

## 빌드와 설치

리눅스나 WSL에서 합니다. 순서와 필요한 것은 [docs/BUILD.md](docs/BUILD.md)에 있습니다. 요약하면 이렇습니다.

```bash
cp config.env.example config.env   # 경로를 적는다
./build.sh all                     # 소스 받기, 고침 얹기, 부품과 앱 빌드
./build.sh korean                  # 한글이 필요하면 app 전에 부른다
./build.sh app
```

만든 앱에는 자기 게임 실행 파일에서 옮긴 코드가 들어갑니다. 자기 기기에만 설치하고 앱 파일을 나누지 마십시오.

## 설정

그래픽과 속도 설정은 기기의 `Android/data/com.odinlite.darksouls/files/user_data/ds1_pc/dxvk_cache/dxvk.conf`에 있습니다. 앱이 켤 때마다 이 파일을 다시 쓰므로, 직접 고치려면 첫 줄을 `# 직접`으로 바꾸십시오. 항목 설명은 [docs/SETTINGS.md](docs/SETTINGS.md)에 있습니다.

### 원래 게임 함수로 되돌리기

`dxvk.conf` 첫 줄을 `# 직접`으로 바꾸고 `d3d9.fastGame = 1`을 `d3d9.fastGame = 0`으로 고친 뒤 게임을 다시 켭니다. 이상한 동작이 보이면 먼저 이렇게 해서 다시 컴파일한 함수 때문인지 가려 보십시오.

## 라이선스

GPL-3.0입니다([LICENSE](LICENSE)). 원본 Bonfire는 dfdx047과 기여자들의 것이고, DXVK는 zlib 라이선스입니다. 출처와 저작권 표시는 [NOTICE.md](NOTICE.md)에 있습니다. 이 저장소는 게임 제작사나 Bonfire 제작자와 관계가 없습니다.

## English summary

Patches for the Dark Souls PC (Prepare to Die Edition) runtime of [Bonfire](https://github.com/dfdx047/Bonfire) v0.6.2, aimed at the AYN Odin Lite (Mali-G68 MC4, driver r26p0, Android 11, 4 GB RAM). That is the only device tested. Faster devices are likely to work but this is unconfirmed: the libraries are compiled for Cortex-A78, so CPUs older than Cortex-A76 may fail to start, and Adreno GPUs are untested. Please report your device and result in Issues. The game executable used for testing has a different SHA-1 from the one Bonfire lists as supported; the listed one has not been tested yet.

This repository has patches and tools only: no game files, no extracted text or fonts, no built app. You need your own copy of the PC game and have to build the app yourself.

What it changes:

- 589 hot game functions are translated from x86 to C with your own executable, compiled, and hooked in at run time. For 312 of them the guest stack frame is moved into registers as well. Only functions whose results matched the originals are used. The originals stay in place; `d3d9.fastGame = 0` switches back.
- BC textures are converted to ASTC instead of being unpacked, which lowers memory use from about 2.3 GB to 1.7 GB.
- 24-bit cube maps are read correctly (blue sparkles on wet walls, dark image).
- The guest's `longjmp` works, which fixes crashes after Lua errors.
- Sound: upstream leaves the FMOD calls of the PC version empty. A small player for the game's FEV/FSB files fills them. Effects were confirmed on the device; music has not been compared with the original.
- The game survives screen off and app switching (the surface is released and recreated).
- The rear buttons work: M1 toggles run and walk, M2 jumps.
- Part of the pixel shader math runs at 16 bits, and the shadow map is 1024 instead of 2048.

The table above lists frames per second at 1024x576, one spot per area: original functions, version 1.4, version 1.5. The first two are without sound, 1.5 is with sound. Demon Ruins went from 18.6 to 33.5 to 45.0. Most other areas are limited by the GPU, so 1.5 does not raise them. Blighttown, Oolacile and Darkroot measured lower in 1.5 than in 1.4; those are 5-second readings right after a teleport, and only Firelink was rechecked (no difference between the two methods).

Not tested: magic, and sessions longer than about 9 minutes.

See [docs/BUILD.md](docs/BUILD.md) for the build steps (Korean, commands are in `build.sh`). Do not distribute the app you build: it contains code derived from the game. License: GPL-3.0.
