# R Chromium (x86)

[English](README.md) | [日本語](README.ja.md) | [Italiano](README.it.md) | **한국어**

32비트 Haiku(i386)용 Chromium 기반 웹 브라우저입니다. Qt 없이 Haiku 자체
윈도우 시스템 위에서 동작합니다. JavaScript를 포함한 최신 사이트
(google.com, news.naver.com, news.google.co.kr)를 렌더링하고, 아이콘만으로
구성된 뒤로 / 앞으로 / 새로 고침 버튼과 주소 입력란을 갖춘 네이티브 툴바를
제공하며, 날짜별로 묶인 검색 가능한 북마크를 저장하고, 파란 Chromium
아이콘으로 데스크톱에 설치됩니다.

이 문서는 최종 사용자용 설치 안내입니다.

![VAIO P의 R Chromium에서 렌더링된 한국어 위키백과](docs/screenshots/x86-wikipedia.png)

![날짜별로 묶인 북마크 창](docs/screenshots/x86-bookmarks.png)


## 요구 사항

- 32비트 x86 Haiku (Sony VAIO P에서 테스트: Intel Atom Z520, RAM 2 GB).
- Haiku 표준 글꼴 (`/boot/system/data/fonts` 아래의 `NotoSans*`와
  `NotoSansCJKjp-VF.otf`). 한글은 CJK 글꼴로 렌더링됩니다.
- 빌드된 R Chromium (`content_shell` 바이너리와 같은 위치의
  `content_shell.pak`, `icudtl.dat`, `locales/`). 이 저장소의 빌드 트리가
  있다면 이미 들어 있습니다.

## pkgman으로 설치

빌드된 브라우저가 `pkgman.rainygirl.com` 패키지 저장소에 올라가 있어서, 빌드나
체크아웃 없이 설치할 수 있습니다. `x86_gcc2` 하이브리드(일반적인 32비트 설치,
VAIO P가 쓰는 것)에서는 x86 보조 툴체인으로 빌드된 `rchromium_x86` 패키지입니다:

```sh
pkgman add-repo https://pkgman.rainygirl.com/x86_gcc2
pkgman install rchromium_x86
```

약 200 MB이니 `/boot`에 그만큼 여유 공간이 있어야 합니다.
`/boot/system/apps/RChromium/`에 fontconfig 파일과 함께 설치되고,
**Deskbar -> Applications**에 **R Chromium**이, `rchromium` 명령이 추가됩니다.
제거는 `pkgman uninstall rchromium_x86`입니다.

`pkgman add-repo`가 `Operation not supported`로 실패하면 그 빌드의 pkgman
네트워크 킷이 TLS를 못 하는 것이니 HTTP 주소를 사용합니다:

```sh
yes | pkgman add-repo http://pkgman.rainygirl.com/x86_gcc2
pkgman install rchromium_x86
```

## 체크아웃에서 설치

Haiku 머신에서 이 저장소를 체크아웃한 뒤 원샷 설치 스크립트를 실행합니다:

```sh
sh install.sh
```

이것으로 끝입니다. Haiku에 없는 fontconfig 파일을 준비하고, 브라우저
바이너리를 검증(이 머신의 링커가 손상시킨 경우 복구)하고, R Chromium을
`/boot/home/RChromium/`에 복사하고, 파란 Chromium 아이콘이 달린
**R Chromium** 실행기를 데스크톱에 놓습니다.

빌드가 기본 위치가 아닌 다른 곳에 있다면 그 디렉터리를 넘겨 주세요:

```sh
sh install.sh /path/to/dir/with/content_shell
```

(소스에서 빌드하는 일은 별도의 훨씬 긴 작업입니다. 설치 스크립트는 이미
빌드된 바이너리를 설치합니다.)

소스에서 빌드하는 방법은 [BUILDING.ko.md](BUILDING.ko.md)를 참고하십시오.

## 실행

데스크톱의 **R Chromium**을 더블클릭합니다. Google이 열립니다. 상단 입력란에
주소를 입력하고 Enter를 누르세요 -- `news.naver.com`처럼 호스트만 입력하면
`https://news.naver.com/`이 됩니다.

셸에서 실행하려면:

```sh
"/boot/home/Desktop/R Chromium" https://news.naver.com/
```

## 사용법

- **뒤로 / 앞으로 / 새로 고침**은 왼쪽의 아이콘 버튼 세 개입니다. 페이지를
  불러오는 동안 새로 고침 버튼은 중지 버튼으로 바뀝니다.
- **북마크**: 별(★)은 현재 페이지를 북마크하고, 목록(≡)은 북마크 창을
  엽니다. 북마크는 날짜별(오늘, 어제, 그 다음은 날짜)로 묶이며, 검색란에
  입력하는 즉시 제목과 URL로 필터링됩니다. 항목을 더블클릭하면 열립니다.
  같은 페이지를 다시 북마크하면 중복되지 않고 오늘로 옮겨집니다. 북마크는
  일반 텍스트 파일 `~/config/settings/RChromium/bookmarks`에 북마크당 한 줄
  `<unix 초> <url> <제목>` 형식(탭 구분)으로 저장되므로 재설치 후에도
  남고, 직접 편집하거나 백업할 수 있습니다.
- **창**: 창 모서리를 끌어 크기를 바꾸면 페이지가 새 크기에 맞게 다시
  배치됩니다. 새 창을 여는 링크는 현재 창에서 비켜난 별도의 R Chromium
  창으로 열립니다. 창을 닫으면 그 페이지가 닫히고, 마지막 창을 닫으면
  R Chromium이 종료됩니다.

## 기본 브라우저

R Chromium은 스스로 기본 브라우저가 되지 않습니다. 다른 앱(메일, Terminal의
`open https://...`, R oca, 문서 안의 링크)에서 여는 링크와 HTML 파일을
R Chromium에서 열려면 목록 버튼(≡)을 눌러 **Default browser...**에서
**Make default**를 고르거나 `rchromium --default-browser on`을 실행합니다.
다시 열어 **Stop using R Chromium**을 고르면(또는
`rchromium --default-browser off`) 원래 열던 앱에게, 기록이 없으면
WebPositive에게 돌려줍니다. `rchromium --default-browser status`는 `on`이나
`off`를 출력합니다.

`application/x-vnd.Be.URL.http`, `application/x-vnd.Be.URL.https`,
`text/html`의 기본 앱(preferred application)을 R Chromium으로 바꾸고
(FileTypes에서 바꾸는 것과 같습니다): 링크는 런처
(`application/x-vnd.rainygirl-RChromium`)가, HTML 파일은 그 옆의 **Open in R
Chromium**(`application/x-vnd.rainygirl-RChromium-open`)이 받습니다. Open in R
Chromium은 Tracker와 `open`이 보내는 파일을 런처에 넘겨 주는 작은 앱입니다.
원래 앱은 `~/config/settings/rchromium/default-browser`에
기록해 둡니다. R Chromium이 이미 실행 중이면 링크는 그 R Chromium의 새 창에서
열리고, 아니면 R Chromium이 그 링크로 시작합니다.

## 메모리 프로필

런처는 RAM 크기(`sysinfo -mem`)를 읽어 프로필을 고릅니다.

| 프로필 | RAM | 런처가 켜는 것 |
| --- | --- | --- |
| small | 1536 MB 미만(1 GB 기계) | 렌더러 프로세스 하나인 저메모리 모드, 저사양 모드, 메모리 세이버 |
| moderate | 2560 MB 미만(2 GB 기계, VAIO P는 2037 MB로 보임) | 렌더러 프로세스 둘인 저메모리 모드, 메모리 세이버 |
| full | 2560 MB 이상, 또는 RAM을 알 수 없을 때 | 없음: Chromium 기본값 |

렌더러를 하나로 줄이면 V8과 Blink 한 벌만큼의 메모리를 아끼지만, 한 페이지가
죽거나 멈추면 다른 페이지도 함께 영향을 받습니다. JavaScript 힙은
`--js-flags=--max-old-space-size`로 더 줄이지 않습니다. 저사양 기기 모드가
이미 V8을 512 MB RAM 기준(렌더러당 old generation 128 MB)으로 잡고, 모든
페이지가 렌더러 하나를 나눠 쓰므로 힙을 더 줄이면 큰 페이지가 실패합니다.

`~/config/settings/rchromium/launcher.conf`의 `memory_profile=small`,
`moderate`, `full`, `auto`(기본값) 또는 `RCH_MEMORY_PROFILE`로 프로필을 직접
고를 수 있습니다. `low_memory`, `low_end`, `memory_saver`를 `on`이나 `off`로
쓰면 프로필의 선택보다 우선하고, 명령줄에 준 스위치는 런처의 같은 스위치보다
우선합니다(런처가 자기 것을 빼며, `--disable-low-end-device-mode`를 주면
`--enable-low-end-device-mode`가 빠집니다). 모든 설정은 런처 옆의
`launcher.conf.example`(`/boot/system/apps/RChromium/launcher.conf.example`)에
설명과 함께 있습니다. `launcher.conf`로 복사한 뒤 쓰려는 줄의 `#`을 지우세요.

브라우저를 띄우지 않고 런처가 무엇을 왜 골랐는지 보려면:

```
$ RCH_DRY_RUN=1 rchromium
# profile: moderate (RAM 2037 MB, below 2560 MB)
# low_memory: on (profile moderate)
# low_end: on (CPU: 2 Intel Atom™ Z520, revision 106c2 running at 1333MHz)
# memory_saver: on (profile moderate)
# memory_pressure: 30,20 (memory saver)
# discard_after_min: 2 (memory saver)
--enable-features=NetworkServiceInProcess2
...
```

저장소의 `sh tests/launcher-test.sh`는 가짜 `sysinfo`(1 GB, 2 GB, 4 GB, RAM
불명; 설정과 명령줄 덮어쓰기)로 런처의 선택을 시험합니다. `bash`만 있으면
어느 기계에서나 돌아갑니다.

## 저메모리 모드

small과 moderate 프로필(RAM 2.5 GB 미만, VAIO P는 2 GB)에서는 런처가 Chromium 114 스위치
`--enable-low-end-device-mode`, `--disable-site-isolation-trials`,
`--renderer-process-limit=2`, `--enable-features=NetworkServiceInProcess2`,
`--disable-features=SpareRendererForSitePerProcess,BackForwardCache`를
붙입니다(small 프로필은 `--renderer-process-limit=1`). VAIO P에서 같은 세 페이지를 열었을 때 시스템 사용 메모리 증가가
433/471 MB에서 371/327 MB로 줄고, 프로세스는 9-11개에서 4개가 됩니다.
대신 사이트 격리가 꺼지고, 렌더러 두 개를 여러 페이지가 나눠 쓰며,
JavaScript 힙 한도가 139 MB가 됩니다. 자세한 내용은 영어 README의
"Low-memory mode"를 보세요.

`~/config/settings/rchromium/launcher.conf`에 `low_memory=on`, `off`, `auto`
(기본값) 중 하나를 쓰거나, 실행할 때 `RCH_LOW_MEMORY=1` / `0`을 설정합니다.
직접 준 `--enable-features` / `--disable-features`는 런처의 목록과 합쳐지고,
거기 적은 기능은 런처의 목록에서 빠집니다.

## 저사양 모드

small 프로필이거나, Atom이거나, 논리 CPU가 2개 이하이고 2 GHz보다 느린 기계(VAIO P: Atom Z520,
1.33 GHz)에서는 런처가 CPU 시간을 아끼는 스위치 두 개를 더 붙입니다.
`--disable-smooth-scrolling`(휠 한 칸이 애니메이션 없이 바로 이동)과
`--force-prefers-reduced-motion`(페이지에 `prefers-reduced-motion: reduce`를
알려, 많은 사이트가 CSS 애니메이션, 캐러셀, 패럴랙스를 끕니다). VAIO P에서
reduced motion이면 꺼지는 애니메이션이 있는 시험 페이지가 초당 9.3프레임,
CPU 179%(200% 중)에서 29.3프레임, 133%가 되었습니다. reduced motion을 묻지
않는 페이지는 그대로입니다. 자세한 내용은 영어 README의 "Low-end mode"를
보세요.

`launcher.conf`에 `low_end=on`, `off`, `auto`(기본값)를 쓰거나 실행할 때
`RCH_LOW_END=1` / `0`을 설정합니다. `single_process=on`(또는
`RCH_SINGLE_PROCESS=1`)은 브라우저와 렌더러를 한 프로세스에서 돌립니다. 같은
페이지에서 초당 9.1프레임이 11.1프레임이 되었지만, 한 페이지가 죽으면 모든
창이 함께 닫히므로 기본값은 꺼짐입니다.

## 업데이트 알림

실행하면 런처가 백그라운드에서 하루에 한 번까지만 저장소에 더 새로운
`rchromium_x86`이 있는지 확인하고, 있으면 알림을 띄웁니다. R AppMarket에서,
또는 `pkgman update rchromium_x86`으로 업데이트하세요. 시작을 늦추지 않고
(실행 30초 뒤에 확인), 네트워크가 없으면 조용히 넘어갑니다. 끄려면
`launcher.conf`에 `update_check=off`를 쓰거나 `RCH_UPDATE_CHECK=0`을
설정하세요.

## 메모리 부족 경고

R Chromium이 실행되는 동안 런처가 20초마다 남은 메모리를 확인합니다
(`sysinfo -mem`). 256 MB보다 적게 남으면 알림을 띄워, 시스템 메모리가 바닥나기
전에 창을 닫을 수 있게 합니다. 한 번 경고한 뒤에는 남은 메모리가 기준의 1.5배
위로 회복되어야 다시 경고합니다. 감시는 브라우저와 함께 끝나고 1 MB도 쓰지
않습니다.

끄려면 `~/config/settings/rchromium/launcher.conf`에 `memory_warning=off`를,
기준을 바꾸려면 `memory_warning_mb=400`처럼 MB 단위로 쓰세요. 한 번만 바꿀
때는 `RCH_MEMORY_WARNING=0`, `RCH_MEMORY_WARNING_MB=<MB>`를 설정합니다.

## 메모리가 부족할 때

여유 메모리가 줄어들면 R Chromium은 Chrome처럼 스스로 메모리를 비웁니다.

- 여유 메모리가 RAM의 25 %(VAIO P의 2 GB에서는 약 510 MB) 아래로 내려가면
  페이지들이 다시 만들 수 있는 것들(캐시된 이미지와 글꼴, JavaScript 가비지)을
  버립니다.
- 12 %(VAIO P에서는 약 245 MB) 아래로 내려가면 가장 오래 뒤에 있던 창의 페이지도
  내려놓습니다(그 창이 5분 이상 쓰이지 않았을 때). 페이지를 닫아 메모리를
  비우고 창은 남겨 두며, 창 제목에 "(unloaded to free memory)"가 붙고 어떤
  페이지인지 알림이 뜹니다. 그 창으로 돌아가면 페이지를 다시 불러옵니다(Chrome
  처럼 입력하던 내용과 스크롤 위치는 사라집니다). 지금 쓰는 창, 소리를 내는
  페이지, 아직 불러오는 페이지는 내려놓지 않으며, 30초에 창 하나까지만
  내려놓습니다.

```
memory_pressure=30,15    # launcher.conf: RAM 대비 여유 비율 % (기본 25,12)
memory_pressure=off      # 메모리 압박 처리를 하지 않음
discard_after_min=10     # 10분 이상 안 쓴 창만 내려놓음 (기본 5)
discard_after_min=off    # 캐시는 비우되 창은 내려놓지 않음
```

한 번만 바꿀 때는 `RCH_MEMORY_PRESSURE`, `RCH_DISCARD_AFTER_MIN`을 씁니다.
설치한 웹 앱은 기본값을 씁니다. arm64·x86_64용 154 빌드와 같은 설정입니다.

**메모리 세이버**는 쓰지 않는 창을 더 일찍 내려놓습니다. small과 moderate
프로필에서는 저절로 켜집니다. 여유 메모리가 RAM의 30 %(VAIO P에서 약 610 MB)
아래면 캐시를 비우고, 20 %(약 405 MB) 아래면 2분 이상 뒤에 있던 창을
내려놓습니다(꺼져 있으면 25 %, 12 %, 5분). `memory_pressure`와
`discard_after_min`을 직접 쓰면 그 값이 우선합니다.

```
memory_saver=on          # launcher.conf: RAM이 2.5 GB 이상이어도 켬
memory_saver=off         # 25,12와 5분
memory_saver=auto        # small과 moderate 프로필에서 켬 (기본값)
```

한 번만 바꿀 때는 `RCH_MEMORY_SAVER=1` / `0`을 씁니다. Chrome 자체의 메모리
세이버(`HighEfficiencyMode`, `Local State`의
`performance_tuning.high_efficiency_mode` 설정)는 Chrome의 `chrome/` 계층에
있는 정책인데, `content_shell` 기반인 이 브라우저에는 그 계층이 없어 그 설정을
읽는 곳이 없습니다. 그래서 런처는 프로필 파일을 고치지 않습니다.

## 디스크 사용량

브라우저 캐시는 디스크에 맞는 한도로 유지됩니다. 프로필이 있는 볼륨의 여유
공간이 4 GB보다 적으면 64 MB, 아니면 256 MB입니다. 페이지·스크립트·GPU 캐시를
합친 크기가 한도의 두 배를 넘으면 런처가 브라우저를 시작하기 전에 비웁니다
(Chromium 114는 캐시 크기 설정을 받지 않아서 이렇게 한도를 지킵니다. VAIO
P에서 이 확인은 1초도 걸리지 않습니다).

```
disk_cache_mb=128        # launcher.conf: MB 단위 고정 한도
disk_cache_mb=auto       # 여유 공간에 따라 64 또는 256 MB (기본값)
disk_cache_mb=off        # 한도 없음
```

한 번만 바꿀 때는 `RCH_DISK_CACHE_MB=<MB>`를 설정합니다.

지금 바로 공간을 비우려면 R Chromium 창(설치한 웹 앱 포함)을 모두 닫고
다음을 실행합니다.

```sh
rchromium --clean-profile
```

`~/config/settings/RChromium`(또는 뒤에 적은 디렉터리)에 있는 프로필의
캐시 -- 페이지·스크립트·GPU 캐시, 서비스 워커 캐시, 남은 blob 파일 -- 를 지우고
얼마나 비웠는지 알려 줍니다.

```
Cleaned the caches in /boot/home/config/settings/RChromium:
  Cache: 7 MB
  Code Cache: 194 KB
  GPUCache: 562 KB
  DawnCache: 562 KB
  blob_storage: 12 KB
Freed 8 MB. Cookies, history, bookmarks, site data and settings are untouched.
```

쿠키, 방문 기록, 북마크, 사이트 데이터, 확장 기능, 설정은 건드리지 않습니다.
R Chromium이 실행 중이면 아무것도 지우지 않고 그렇다고 알려 줍니다.

## 알려진 제한

- **웹 저장소가 실행 사이에 유지되지 않습니다.** 쿠키, localStorage, 사이트
  로그인은 한 세션 동안만 유효합니다. 의도된 동작입니다(브라우저가 저장소를
  메모리에서 운용합니다). 북마크는 영향을 받지 않습니다.
- **무거운 페이지는 Atom에서 느립니다.** news.naver.com은 1.5-2.5초,
  news.google.co.kr은 JavaScript가 1.33 GHz 코어에서 CPU 병목이라 6-8초가
  걸립니다. 하드웨어 한계이며 버그가 아닙니다.
- 페이지는 소프트웨어로 렌더링합니다(Haiku에는 Chromium이 쓸 GL이 없음).
  실행기가 `--disable-gpu`를 넘기는 이유입니다.
- **Sony VAIO P에서는 영상을 하드웨어로 디코딩합니다.** H.264를 GMA500 칩셋의
  비디오 디코더가 처리해 YouTube가 360p로 재생됩니다. 패키지를 설치하면 그
  디코더용 인텔 펌웨어인 `msvdx_firmware`가 함께 설치됩니다. 인텔 라이선스에
  따라 수정 없이 재배포하며, 라이선스 전문(`COPYING`)은
  `/boot/system/documentation/packages/msvdx_firmware`에 있습니다. 다른 기기와
  VP9, AV1 영상은 소프트웨어로 디코딩합니다. `RCH_MSVDX=0`으로 끌 수 있습니다.
- Chromium 87의 비공식 포트입니다. Chromium 일정에 맞춘 상류 보안 업데이트를
  받지 않으므로 민감한 계정에는 사용하지 마세요.

## 문제 해결

- **설치 스크립트가 "embedded blob verification FAILED -- not installing"이라고
  합니다.** 지정한 바이너리가 손상된 링크 결과물입니다(이 머신의 링커가 V8
  일부를 손상시킬 수 있음). 검증된 빌드로 설치하세요 --
  `/boot/home/content_shell.last-good`은 항상 검증된 빌드입니다 -- 또는
  검증 링크 스크립트로 다시 빌드하세요(`docs/history/2026-08-chromium87-setup-and-status.md`).
- **글자가 보이지 않거나 / 페이지에 글자가 나타나자마자 브라우저가 종료됩니다.**
  `/boot/home/rchromium-fonts.conf`가 없거나 읽을 수 없습니다. 설치
  스크립트를 다시 실행하거나 `assets/rchromium-fonts.conf`를 직접 복사하세요.
- **실행 직후 페이지가 빈 채로 남아 있습니다.** 데스크톱 실행기나 실행기의
  플래그로 시작했는지 확인하세요. 특히 `--disable-gpu-compositing`은 이
  백엔드에서 필수입니다.
- **Qt가 없는지 확인:** `readelf -d /boot/home/RChromium/content_shell | grep NEEDED`
  결과에 `libbe.so` 등이 나열되고 `libQt5*`는 없어야 합니다.

## 확장 기능

Chrome 확장(Manifest V3)은 프로필의 `Extensions` 폴더
(`~/config/settings/RChromium/Extensions`)에서 불러옵니다. 압축을 푼 확장 하나가 폴더
하나입니다. `--load-extension=<dir>`로 한 번만 불러올 수도 있습니다. action이 있는 확장은
툴바에 배지가 붙은 버튼이 생기고, 누르면 팝업이 작은 창으로 열립니다. `tabs`, `action`,
`webNavigation`, `declarativeNetRequest`, `storage`, `scripting`, 콘텐츠 스크립트,
`chrome.cookies`(-26판부터)가 동작합니다. 아랍어와 컬러 이모지
폰트가 패키지에 들어 있습니다.

페이지는 각자의 프로세스에서 렌더링되고, 이 프로세스는 웹 콘텐츠를 다루기 전에 root 권한을
버립니다. 그래서 공격당한 페이지가 사용자 파일을 쓸 수 없지만, 완전한 샌드박스는 아닙니다.

## 기여자

- [idumych](https://github.com/idumych) -- 확장 기능, 렌더러 샌드박스, 멀티프로세스,
  아랍어·컬러 이모지 폰트(arm64·x86_64 포트의 Chromium 154용으로 작성, 이 포트에 이식)

## AI 고지

이 프로그램은 Claude와 함께 작성되었습니다.
