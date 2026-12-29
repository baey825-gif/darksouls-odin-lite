# 빌드 순서

[English](BUILD.md)

우분투 26.04(WSL 포함)를 기준으로 적었습니다. 더 오래된 우분투에는 `clang-21`이 없을 수 있습니다.

## 필요한 것

- PC판 게임 폴더. `DARKSOULS.exe`와 `dvdbnd0~3.bdt`, `.bhd5`가 있는 곳
- 공식 `Bonfire-v0.6.2.apk` ([배포 쪽](https://github.com/dfdx047/Bonfire/releases/tag/v0.6.2))
- JDK 17, 안드로이드 SDK(platform 36), NDK r28c(28.2.13676358)
- LLVM 21 (`clang-21`, `llvm-21-dev`). 다른 판을 쓰려면 `config.env`의 `LLVM_VER`를 바꿉니다. 21에서만 시험했습니다.
- `git cmake ninja-build glslang-tools spirv-tools python3`, 파이썬 부품 `capstone`(5.x)과 `numpy`

```bash
sudo apt install git cmake ninja-build glslang-tools spirv-tools python3-capstone python3-numpy openjdk-17-jdk clang-21 llvm-21-dev
cp config.env.example config.env    # 경로를 자기 것으로 고친다
```

## 순서

| 명령 | 하는 일 |
|---|---|
| `./build.sh source` | Bonfire v0.6.2를 받아 `patches/`를 넣고 `overlay/`를 덮음. SDL 3.4.14의 자바 파일도 받음 |
| `./build.sh engine` | 공식 앱에서 엔진 `.so`를 꺼내 `jniLibs`에 넣음 |
| `./build.sh dxvk` | DXVK native 1.9.2b를 받아 고쳐 컴파일 |
| `./build.sh fast` | 자기 실행 파일로 `hot.inc`와 `hot2.inc`를 만들고, 소리 부품과 함께 `libodinfast.so`로 컴파일. 3분쯤 걸림 |
| `./build.sh korean` | (고르기) 자기 게임 자료에서 한국어 묶음을 꺼내 앱에 넣음 |
| `./build.sh app` | 앱을 만듦. 결과는 `app/build/outputs/apk/release/app-release.apk` |

`./build.sh all`은 `korean`만 빼고 차례로 합니다. `engine`은 공식 앱의 `libdxvk_android.so`도 꺼내 놓으므로, 따로 부를 때는 반드시 `dxvk`보다 먼저 부르십시오. 서명 열쇠를 따로 두지 않으면 자기 PC의 디버그 열쇠로 서명됩니다. 열쇠가 바뀌면 덮어 설치가 되지 않고, 앱을 지우면 게임 파일과 세이브도 함께 지워지므로 열쇠를 보관하십시오.

## hot.inc 만들기

`hot.inc`는 게임 함수를 C로 옮긴 파일이라 저장소에 없습니다. 자기 실행 파일로 만듭니다.

```bash
python3 tools/recomp/recomp.py /경로/DARKSOULS.exe hot.inc
```

약 11MB짜리 파일이 나옵니다. 정상이면 「함수 589개 가운데 589개를 옮김」이라고 나옵니다. 숫자가 다르면 실행 파일의 판이 다르거나, 코드 구역이 압축 또는 암호화되어 있는 것입니다. 그럴 때는 `fast` 단계를 건너뛰어도 됩니다. 앱은 `libodinfast.so`가 없으면 원래 함수로 돌고, 소리는 나지 않습니다.

그다음 `frames.py`가 `hot2.inc`와 `sel.inc`를 만들고, `privopt`가 `tools/recomp/private.txt`에 적힌 함수의 스택 틀을 레지스터로 바꿉니다. 이 목록에는 원래 함수와 대조해 통과한 것만 있습니다. **대조를 한 번도 거치지 않은 함수를 넣지 마십시오.** 다른 함수의 중간을 가리키는 주소 하나를 대조 없이 넣었다가 게임이 켜자마자 꺼진 적이 있습니다.

옮기지 않는 함수를 늘리려면 `fast/hold.inc`에 주소를 적습니다. 결과를 CPU 깃발로 돌려주는 함수는 바꾸면 안 됩니다. `0xacfb38`이 그 예입니다.

## 한국어 묶음

PC판 자료 안에 공식 한국어 글과 글꼴이 들어 있습니다. `build_pc.py`가 이것을 꺼내 영어 자리에 놓을 낱개 파일 7개로 만듭니다. 앱에 넣는 대신 기기의 `Android/data/com.odinlite.darksouls/files/mods/ds1_pc/ptbr/`에 복사해도 됩니다. 앱 언어가 한국어면 처음부터 켜져 있고, 아니면 앱 설정에서 글 묶음을 켭니다.

## 설치

```bash
adb install -r app-release.apk
```

앱을 한 번 켠 다음 게임 가져오기로 PC판 게임 폴더를 고릅니다.
