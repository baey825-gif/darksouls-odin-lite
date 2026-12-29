# dxvk.conf 설명

위치: `Android/data/com.odinlite.darksouls/files/user_data/ds1_pc/dxvk_cache/dxvk.conf`

앱이 켤 때마다 다시 씁니다. 첫 줄이 `# 직접`으로 시작하면 앱이 건드리지 않습니다. 바꾼 값은 게임을 다시 켜야 적용됩니다.

앱이 써 주는 값:

```
d3d9.bcToAstc = True
d3d9.fixCube24 = True
d3d9.floatEmulation = True
d3d9.shadowSize = 1024
d3d9.halfPrecision = True
d3d9.fastGame = 1
```

| 항목 | 뜻 | 끄거나 바꾸면 |
|---|---|---|
| `d3d9.bcToAstc` | BC로 압축된 그림을 ASTC로 바꿔 GPU에 올림 | 그림을 풀어서 올려 메모리를 약 600MB 더 씀 |
| `d3d9.fixCube24` | 24비트 큐브맵을 제대로 읽음 | 젖은 벽에 파란 점이 반짝이고 어두워짐 |
| `d3d9.floatEmulation` | 0으로 나눈 값 등을 D3D9 방식으로 다룸 (DXVK에 있던 항목) | 다른 고침이 켜져 있으면 차이를 보지 못함 |
| `d3d9.shadowSize` | 2048 그림자 지도를 이 크기로 만듦. 0이면 게임이 달라는 대로 | 0이면 그림자 가장자리가 고와지고 GPU 일이 늘어남 |
| `d3d9.halfPrecision` | 픽셀 셰이더에서 내적과 초월함수를 뺀 계산을 16비트로 | `False`면 GPU 시간이 늘어남 |
| `d3d9.fastGame` | 다시 컴파일한 게임 함수. 1 켬, 0 끔 | 0이면 원래 함수로 돌고 느려짐 |

넣어 두었지만 기본으로 끈 것:

| 항목 | 뜻 | 끈 까닭 |
|---|---|---|
| `d3d9.evictManagedOnUnlock` | 그림을 두 벌 들고 있지 않음 (DXVK에 있던 항목) | 메모리는 200MB쯤 줄지만 45장이 37장으로 떨어짐 |
| `d3d9.lazyTinyReadback` | 16x16 이하 그림을 되읽을 때 GPU를 기다리지 않음 | 기본 설정에서 뺌 |
| `d3d9.pinThreads` | 바쁜 일꾼을 빠른 코어에 고정 | 기본 설정에서 뺌 |

앱의 `pc_dxvk_fp16`은 켜지 마십시오. 모든 계산을 16비트로 바꾸는 설정이라 화면이 까매집니다.

## 시험용 항목

- `d3d9.fastGame = 2`: 옮긴 함수를 사본에서 먼저 돌리고 원래 함수와 결과를 비교합니다. 많이 느려집니다. 결과는 DXVK 기록에 `[ODIN-FAST]`로 남습니다.
- `d3d9.fastGame = 3`: 앱 폴더의 `odin_fastlist.txt`에 적은 주소의 함수만 옮긴 것으로 돌립니다. 문제가 있는 함수를 가려낼 때 씁니다.
- `d3d9.odinStats = True`: 무엇을 기다리느라 멈추는지 5초마다 기록합니다.
- `d3d9.odinProbe = <파일 경로>`: 게임이 켜진 채로 셰이더 상수를 바꾸거나 시간을 많이 쓰는 함수를 찾습니다. 쓰는 법은 `odin_probe.h` 첫머리에 있습니다.
- `d3d9.odinStep = <파일 경로>`: 정한 장수만큼 돌고 멈춥니다. 스크립트로 조작할 때 씁니다.

앱 폴더(`Android/data/com.odinlite.darksouls/files/`)에 파일을 두어 켜는 것:

- `odin_nosound`: 소리 부품을 끼우지 않습니다. 소리가 문제인지 가릴 때 씁니다.
- `odin_snddebug`: 나가는 소리를 `odin_snd.pcm`(16비트 스테레오 48kHz)으로 남깁니다. 남길 길이는 `odin_snddump` 파일에 초로 적습니다.
