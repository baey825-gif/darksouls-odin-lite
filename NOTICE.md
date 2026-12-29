# 출처와 저작권 표시

- **Bonfire** v0.6.2, https://github.com/dfdx047/Bonfire, GPL-3.0. 저작권은 dfdx047과 기여자들에게 있습니다. `patches/`는 이 소스를 고친 것이고 GPL-3.0을 따릅니다. 전문은 [LICENSE](LICENSE)에 있습니다.
- **DXVK**, **dxvk-native** 1.9.2b, https://github.com/Joshua-Ashton/dxvk-native, zlib 라이선스. Copyright (c) 2017-2021 Philip Rebohle, Copyright (c) 2019-2021 Joshua Ashton. 전문은 [docs/DXVK-LICENSE.txt](docs/DXVK-LICENSE.txt)에 있습니다. 여기서 만든 DXVK는 원본을 고친 판이며 원저작자의 배포판이 아닙니다.
- **minimp3**, https://github.com/lieff/minimp3, CC0 1.0. `fast/minimp3.h`에 그대로 들어 있습니다.
- **SDL** 3.4.14, https://github.com/libsdl-org/SDL, zlib 라이선스. 자바 파일을 빌드할 때 받습니다. 이 저장소에 들어 있지 않습니다.
- 소리 파일(FEV, FSB4)의 구조는 다음 저장소의 설명과 소스를 읽고 알아냈습니다. 코드는 새로 썼고 가져온 것은 없습니다: https://github.com/LU-Rebuilt/lu-assets, https://github.com/LU-Rebuilt/audio-tools, https://github.com/lcdr/lu_formats, https://github.com/xoreos/xoreos-tools
- **Capstone**, **NumPy**: 변환기가 불러 쓰는 파이썬 부품입니다. 이 저장소에 들어 있지 않습니다.
- 새로 만든 파일과 바꾼 부분: Copyright (C) 2026 이 저장소의 기여자들, GPL-3.0. 바꾼 점과 날짜는 [CHANGES.md](CHANGES.md)에 있습니다.

## 들어 있지 않은 것

다음은 게임 자료이거나 게임 코드에서 나온 것이라 넣지 않았습니다. 쓰는 사람이 자기 게임 파일로 만듭니다.

- 게임 실행 파일과 자료(`DARKSOULS.exe`, `dvdbnd*.bdt` 등), 세이브
- `hot.inc`, `hot2.inc`(게임 함수를 C로 옮긴 것)와 그것을 컴파일한 `libodinfast.so`
- 한국어 글, 글꼴, 메뉴 그림 묶음
- 완성된 앱 파일(.apk)

`libds1pc.so` 같은 엔진 부품도 넣지 않았습니다. 공식 Bonfire v0.6.2 앱에서 꺼내 씁니다.

`tools/recomp/functions.txt`, `private.txt`, `samples.json`, `native.txt`에는 함수의 주소와 기기에서 잰 표본 수만 있고 게임 코드는 없습니다.
