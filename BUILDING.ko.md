# R Chromium 빌드하기 (x86)

[English](BUILDING.md) | **한국어**

배포되는 빌드는 32비트 Haiku(`x86_gcc2` 하이브리드)용 **Chromium 114.0.5735.199**입니다.
포트는 `chromium114_port/`에 있습니다. `chromium87_overlay/`,
`chromium108_port/`, `scripts/`는 이전 단계의 결과물로, 참고용으로 남겨 두었습니다.
아래에 따로 적은 한 가지 예외를 빼면 여기서 새로 빌드하는 것은 없습니다.

114를 쓰는 이유는, Rust가 기본으로 꺼져 있는 마지막 Chromium 마일스톤이기
때문입니다. Haiku x86용 Rust 툴체인은 없습니다(`chromium114_port/README.md`,
"Why 114 and not 110"). 114에는 업스트림 보안 수정이 더 이상 들어오지 않습니다.

크로스 컴파일로 진행하는 긴 빌드이고, 일부 단계는 수작업으로 진행되었습니다.
이 저장소의 스크립트로 확인하지 못한 내용에는 **(미검증)** 이라고 표시했습니다.

## 개요

- BeAPI 코드를 포함한 모든 코드를 **Haiku의 gcc 13.3**(`i586-pc-haiku`,
  `x86_gcc2` 하이브리드의 보조 x86 ABI)으로 컴파일합니다. 컴파일은 Linux
  컨테이너 안에서 진행합니다. 별도의 심 라이브러리는 없습니다. BeAPI를 상속한
  클래스는 빌드 안의 RTTI 컴파일 타깃에 들어 있습니다.
- 예외는 Skia의 `SkOpts.cpp` 하나입니다. 래퍼가 이 파일을 clang으로 보내서
  래스터 파이프라인이 SIMD를 쓰게 합니다.
- 포트는 Chromium 트리를 수정하는 `port/port-*.py` 스크립트 모음입니다. 통째로
  추가하는 파일은 `files/`에서 복사합니다. Qt는 어디에도 쓰지 않습니다.

## 준비물

- **arm64 호스트 위의 Linux 컨테이너.** 기록된 빌드는 Apple Silicon에서 colima로
  띄운 `debian:bookworm`(arm64)에서 진행했으며, VM에는 CPU 약 10개, 메모리 24 GB,
  디스크 120 GB를 주었습니다(`chromium114_port/crosstools/README.md`).
  스크립트는 arm64 호스트를 전제로 합니다. gn을 arm64용으로 직접 빌드하고, 호스트
  툴체인으로 `//build/toolchain/linux:arm64`를 지정합니다. x86_64 Linux
  호스트에서는 설정을 바꿔야 할 것입니다(미검증).
- **`qemu-i386`을 등록한 binfmt_misc.** V8에는 ia32 시뮬레이터가 없으므로
  `mksnapshot`은 32비트 x86 프로세스여야 합니다. 이 도구는 Debian의
  `gcc-i686-linux-gnu`로 빌드해 사용자 모드 qemu로 실행합니다. 에뮬레이션되는
  것은 이 도구 하나뿐이고, 나머지는 모두 네이티브로 실행됩니다.
- **대소문자를 구분하는 파일시스템.** macOS 바인드 마운트가 아니라 컨테이너
  자체 파일시스템에서 빌드하십시오. Haiku 트리에는 `Screenshot/`과
  `screenshot/`이 함께 있습니다.
- sysroot를 가져오고 테스트할 **Haiku x86 머신**이 필요합니다.
- **시간:** -24의 증분 빌드는 17초가 걸렸습니다. `content/shell`의 파일
  하나만 바꾼 증분 빌드는 약 15초입니다. -29의 메모리 압박 변경(mojom 하나와
  `render_process_host_impl.h`)은 CPU 6개에서 `-j8`로 1944단계를 22분에
  다시 빌드했습니다. 가장 큰 `content/browser` 파일 넷은 메모리가 모자라 gcc가
  죽었고, `-j3`으로 다시 돌린 두 번째 실행이 52초에 마쳤습니다. 클린 빌드는 여러 시간이
  걸리지만, 처음부터 끝까지 걸린 시간은 기록되어 있지 않습니다(미검증).
  `content_shell`은 약 275 MB(ELF32 i386)입니다.

스크립트에는 컨테이너 내부 구성이 고정되어 있습니다. Chromium 트리는
`/build/chromium114`, 크로스 툴은 `/build/generated.x86only` 아래, 컴파일러
래퍼는 `/build/xwrappers`에 있습니다. `/work` 바인드 마운트에는 스크립트,
sysroot tarball, `ninja.log`가 들어갑니다. 같은 구성을 쓰거나 스크립트의 경로를
고치십시오.

## 빌드 컨테이너

2026-10-28 이후 기록된 114 빌드는 모두 오래 띄워 둔 컨테이너 `rch114`에서
돌았습니다. `debian:bookworm`(arm64)을 `sleep infinity`로 띄우고 이름 붙은 볼륨
`haikubuild`를 `/build`에 마운트한 것이 전부입니다. 작업은 모두 `docker exec`와
`docker cp`로 했습니다. 만들 때 아무것도 적어 두지 않아서, 아래 내용은
2026-12-16에 멈춰 있던 컨테이너를 읽어 정리한 것입니다.

**컨테이너 자체에는 빌드 상태가 없습니다.** 설치한 패키지는 `port/build114.sh`의
목록뿐입니다(전체 787개, `nodejs` 18.20.4, `gcc-i686-linux-gnu` 12.2.0,
`ninja` 1.11.1). clang은 없었습니다. 쓰기 레이어의 나머지는 모두 임시 파일입니다.

- 이 저장소와 똑같은 `port/port-*.py` 사본
- `port/gngen.sh`가 쓰는 것과 똑같은 `args.gn` 백업
- `/tmp`의 ninja 로그와 strip한 `content_shell` 시험 빌드 10개쯤
- 종료된 R Telegram용 TDLib 빌드와 cmake 3.30.5 aarch64 tarball. 스크립트는 그
  저장소의 히스토리에 있습니다.

**빌드는 볼륨에 있습니다.** 2026-12-16 기준 내용(22 GB)은 다음과 같습니다.

| `/build` 아래 경로 | 크기 | 만든 것 |
| --- | --- | --- |
| `chromium114/` (그중 `out/haiku-x86`가 3.1 GB) | 16 GB | 릴리스 tarball, 포트 스크립트, `install-files.sh`, `gngen.sh`, `build114.sh` |
| `chromium-114.tar.xz`, `chromium-108.tar.xz` | 3.2 GB | 받은 그대로의 릴리스 tarball |
| `buildtools/` | 1.9 GB | `build-x86-only.sh`용 Haiku buildtools 체크아웃 |
| `generated.x86only/` | 834 MB | `crosstools/build-x86-only.sh`와 `install-sysroot.sh`(`i586-pc-haiku-gcc` 13.3.0과 sysroot) |
| `haiku/` | 304 MB | `build-x86-only.sh`용 Haiku 소스 체크아웃 |
| `generated.x86gcc2/` | 87 MB | 포기한 `x86_gcc2` 크로스 툴 시도. 참고용으로 남김 |
| `xwrappers/` | 36 KB | `port/setup-wrappers.sh` |
| `content_shell.stripped`, `rel26/`, `backup-*114/`, `cs114-*.log` | 0.7 GB | 릴리스 바이너리, 기능별 빌드의 백업과 로그 |

볼륨은 `rch114`보다 앞선 2026-09-25에, 툴체인을 빌드한 컨테이너가
만들었습니다(`crosstools/README.md`). 컨테이너를 지워도 볼륨은 지워지지
않습니다.

**컨테이너를 다시 만들 때**는 `chromium114_port/crosstools/Dockerfile`을
씁니다. 같은 패키지 목록을 설치하고, `setup-wrappers.sh`가 따로 설치하지 않아도
되도록 clang을 더합니다. 예전 컨테이너와 똑같이 맞추려면
`--build-arg WITH_CLANG=0`으로 빌드하십시오. 그런 다음 기존 볼륨에 붙여
띄웁니다.

```sh
docker build --platform linux/arm64 -t rchromium114-build chromium114_port/crosstools
docker run -d --name rch114 -v haikubuild:/build -v "$PWD":/work rchromium114-build
docker exec rch114 bash /work/chromium114_port/port/build114.sh
```

볼륨이 비어 있다면 먼저 그 안에서 아래 1-4단계를 진행하십시오.

예전 컨테이너의 파일시스템은 로컬 이미지 `renku/rch114:2026-12-16`(6.2 GB,
arm64)으로 스냅샷해 두었습니다. 이 스냅샷에 볼륨은 들어 있지 않습니다.

## 1. 크로스 툴체인과 sysroot

```sh
bash chromium114_port/crosstools/build-x86-only.sh   # Haiku configure --build-cross-tools x86 -> i586-pc-haiku-gcc 13.3.0
bash chromium114_port/crosstools/install-sysroot.sh  # /work/haiku-sysroot.tar.gz 를 풂
bash chromium114_port/crosstools/testcross.sh        # 테스트 프로그램을 컴파일하고 링크
```

- `x86_gcc2`는 단독으로 빌드할 수 없고, gcc 2.95는 arm64 호스트에서는 아예
  빌드되지 않습니다. Chromium은 보조 x86 ABI로 컴파일하므로 둘 다 필요 없습니다.
- **sysroot는 Haiku x86 머신에서 `tar -czh`로 가져오십시오.**
  `develop/lib/x86`의 라이브러리는 실행 중인 시스템을 가리키는 심볼릭
  링크입니다. `-h` 없이 묶으면 링크가 끊어진 채로 넘어오고, ld가
  `cannot find -lroot`를 보고합니다. `install-sysroot.sh`는 tarball 최상위에
  `headers/`와 `lib/x86/`가 있다고 가정합니다. Haiku 머신에서 실행할, 이 구성을
  만들어 낼 것으로 보이는 명령은 다음과 같습니다(미검증).

  ```sh
  cd /boot/system/develop && tar -czhf haiku-sysroot.tar.gz headers lib
  ```

## 2. Chromium 114.0.5735.199 받기

gclient 체크아웃이 아니라 `114.0.5735.199`의 공식 **릴리스 tarball**을 써서
`/build/chromium114`에 풉니다. 그다음 다음을 실행합니다.

```sh
bash chromium114_port/port/fetch-missing-sources.sh /build/chromium114
bash chromium114_port/port/build-gn-arm64.sh       # arm64용 gn; 번들된 gn은 x86-64
```

tarball에는 `BUILD.gn`이 여전히 참조하는 테스트 데이터가 빠져 있습니다.
`fetch-missing-sources.sh`는 이 파일들을 태그에서 받아 오거나 자리 표시용 파일을
만듭니다. `build-gn-arm64.sh`는 `apt-get`으로 빌드 패키지를 설치하고
`tools/gn/out-arm64/gn`을 만듭니다.

## 3. 포트 적용

`port-*.py`는 Chromium 루트를 인자로 받습니다. 두 스크립트는 예외로 파일을
받습니다. `port-build-config.py`는 `build/build_config.h`를,
`port-buildconfig-gn.py`는 `build/config/BUILDCONFIG.gn`을 받습니다. 각
스크립트는 수정이 이미 적용되었는지 스스로 확인하므로 다시 실행해도 안전합니다.
기준으로 삼는 코드가 사라졌으면 `PATTERN NOT FOUND`를 출력합니다.

**전체를 실행하는 드라이버 스크립트는 없고**, 전체 순서도 기록되어 있지
않습니다. 기록된 규칙은 `port-fd0-workaround.py`를 `port-haiku-platform.py`
다음에 실행해야 한다는 것 하나뿐입니다. 의존 관계를 따른 무난한 순서는 다음과
같습니다(미검증).

```sh
P=chromium114_port/port; S=/build/chromium114
python3 $P/port-build-config.py   $S/build/build_config.h
python3 $P/port-buildconfig-gn.py $S/build/config/BUILDCONFIG.gn
for p in gn-all target-guards os-detection os-asserts third-party-os \
         haiku-platform fd0-workaround compile-fixes libevent datapipe-size \
         sandbox hid-haiku extensions shell-chrome video msvdx \
         shell-external-protocol shell-load-first shell-ua-switch \
         recaptcha-time shell-downloads memory-pressure shell-chrome-object; do
	python3 $P/port-$p.py $S
done
```

그다음 통째로 추가하는 파일을 복사합니다. Haiku 툴체인과 gn 설정
(`build/config/haiku/`, `build/toolchain/haiku/`, `build/toolchain/i686linux/`)은
**`chromium108_port/files/build/`에만 있으며**, 114 스크립트와 `gngen.sh`가 이를
참조합니다. 이것을 먼저 설치한 뒤 114의 파일을 설치하십시오(`chromium108_port`
단계는 미검증).

```sh
bash $P/install-files.sh chromium108_port/files/build $S/build
bash $P/install-files.sh chromium114_port/files $S
```

## 4. 구성과 빌드

```sh
bash chromium114_port/port/setup-wrappers.sh   # gcc-x86/g++-x86 등의 이름, SkOpts.cpp용 clang
bash chromium114_port/port/gngen.sh            # gn gen out/haiku-x86
bash chromium114_port/port/build114.sh         # ninja -k0 content_shell -> /work/ninja.log; JOBS (기본 10)
```

전체 gn 인자와 각각의 이유는 `port/gngen.sh`에 있습니다. 주요 인자는
`target_cpu="x86"`, `is_clang=false`, `use_custom_libcxx=false`,
`enable_rust=false`, `ozone_platform="haiku"`와
`ozone_extra_path="//haiku_port/ozone_extra.gni"`,
`v8_snapshot_toolchain="//build/toolchain/i686linux:x86"`,
`v8_enable_pointer_compression=false`(호스트의 torque와 32비트 타깃을 맞추기
위함), ANGLE의 GL·Vulkan 백엔드를 끈 `use_egl=true`,
`treat_warnings_as_errors=false`, `dcheck_always_on=false`, `symbol_level=0`입니다.
64비트 포트에 필요한 할당자 플래그(`use_partition_alloc_as_malloc` 등)는 여기서는
설정하지 않습니다.

`build114.sh`는 빌드 의존성을 `apt-get`으로 설치합니다. devtools가 배포판의
`node`를 쓰게 하고, x86-64 `esbuild`를 같은 버전의 arm64 빌드로 바꿉니다. 출력에는
실패한 엣지의 요약이 나옵니다.

바이너리에 Qt가 없는지 확인하십시오. `readelf -d content_shell | grep NEEDED`에
`libbe.so`가 있고 `libQt5*`는 없어야 합니다. (`make verify-no-qt`는 예전
오버레이만 검사하고 `chromium114_port/`는 보지 않습니다.)

## 5. 패키징

`content_shell`은 크로스 `strip`으로 strip합니다. 이 저장소에는 `rchromium_x86`의
`.PackageInfo`가 없으므로, 새 패키지는 이전에 배포된 hpkg에서 시작합니다. Haiku
머신에서 다음을 실행합니다.

```sh
mkdir work && cd work
package extract /boot/system/packages/rchromium_x86-*.hpkg
cp -f <new>/content_shell apps/RChromium/content_shell
# .PackageInfo 의 리비전을 올려야 pkgman이 변경을 인식함
package create -0 -C . -i .PackageInfo ../rchromium_x86-<new>.hpkg
pkgman install -y ../rchromium_x86-<new>.hpkg
```

- **압축.** `package create`의 기본값은 레벨 9입니다. 1.33 GHz Atom에서는 두
  시간이 넘도록 끝나지 않았습니다. `-0`은 1분이면 끝나지만, 패키지 크기가
  92 MB가 아니라 233 MB가 됩니다. 기록된 -26 릴리스는 `-z zlib`으로
  만들었습니다.
- **파일을 `/boot/system/packages`에 직접 복사하지 말고 `pkgman install`을
  쓰십시오.** packagefs는 `administrative/activated-packages`를 읽으므로, 손으로
  복사한 파일은 무시됩니다.
- 패키지 문제를 고치려고 `pkgman full-sync`나 `pkgman update`를 실행하지
  마십시오. 둘 다 시스템 전체를 업그레이드합니다.

런처 스크립트나 다시 빌드한 바이너리만 바꿀 때는 빌드도 Haiku 머신도 필요
없습니다. renkuos-rchromium-arm64의 `packaging/replace-in-hpkg.sh`가 배포된
패키지를 풀고, 파일을 기존 파일 위에 덮어쓰고, 파일 속성을 모두 지운 뒤 있어야
할 것만 다시 붙이고, 리비전을 정하고, 이전 패키지의 압축 방식으로 다시 만듭니다. -29는
이렇게 -28에서 만들었습니다(바이너리 `"apps/RChromium/R Chromium=<strip-x86으로
strip한 content_shell>"`, 런처, `memory-watch.sh`,
`documentation/packages/rchromium_x86/` 아래 README 넷; arm64 Haiku 빌드
컨테이너 안에서 13초). 그 컨테이너나 Haiku에서 돌리십시오. Linux용 `package`와
`addattr`는 빌드 트리의 속성 에뮬레이션에 inode 번호별로 속성을 두고 지운 파일의
것도 잊지 않으므로, 스크립트는 이 도구들을 실행마다 빈 디렉터리를 쓰는 라이브러리
사본으로 돌립니다. 결과 패키지의 파일 속성은 여섯 개뿐이고 스크립트가 이를
확인합니다. `rchromium.sh`에는 `BEOS:ICON`(`rchromium.hvif`), `BEOS:TYPE`
text/x-shellscript, `BEOS:APP_SIG` application/x-vnd.rainygirl-RChromium이,
브라우저인 `R Chromium`에는 같은 아이콘, 자체 시그니처
application/x-vnd.rchromium-native, ELF 애플리케이션 타입이 붙습니다. -31까지는
설치된 rchromium_x86의 `SYS:PACKAGE` 속성 등이 패키지에서 패키지로 옮겨
다녔으며, -32에는 이 여섯 개만 있습니다. -36부터 들어가는 `Open in R Chromium`에는
ELF 애플리케이션 타입, 자체 시그니처 application/x-vnd.rainygirl-RChromium-open,
아이콘의 세 개가 더 붙습니다.
-31부터는 `packaging/launcher.conf.example`도 `apps/RChromium/launcher.conf.example`로
런처 옆에 넣고, -36부터는 `packaging/default-browser.sh`와
`Open in R Chromium`(`packaging/opener/`, `sh packaging/opener/build.sh
<cross-tools>/bin/i586-pc-haiku-g++ "" <출력 파일>`로 빌드해 strip; README
"기본 브라우저")도 넣습니다. `sh tests/launcher-test.sh`는 가짜 `sysinfo`로 런처의 선택을
시험합니다(`bash`만 있으면 됨).
스크립트가 덮어쓰는 파일은 원래 모드를 유지하고, 새 파일은 755(`documentation/`
아래는 644)가 됩니다(-35까지는 쓰는 파일을 모두 755로 만들었습니다).

릴리스 배포는 메인테이너가 합니다.

## 6. 실제 하드웨어에서 테스트

실행 테스트는 실제 Haiku x86 머신에서 합니다(기준 기기는 Sony VAIO P, Atom
Z520, 2 GB). R Chromium 검증에는 QEMU를 쓰지 않습니다.

- `--disable-in-process-stack-traces`로 실행하십시오. 그러면 크래시 시그널이
  Haiku의 `debug_server`로 가고, `default_action report`로 설정되어 있으면 전체
  보고서가 만들어집니다. 이 플랫폼에서 Chromium 자체 핸들러는
  `[end of stack trace]`만 출력합니다.
- 느린 페이지가 꼭 멈춘 것은 아닙니다. x.com은 Atom에서 처음 로드할 때 몇 분이
  걸렸습니다.
- 환경 변수 스위치: `RCH_APP_NAME`, `RCH_NO_TOOLBAR`, `RCH_MSVDX=0`,
  `RCH_MSVDX_FIRMWARE`, `RCH_VP9=1`, `RCH_FD0_PROBE=1`,
  `RCH_INSTALL_AFTER=<초>`, `RCH_DRY_RUN=1`(런처가 메모리 프로필과 각 선택의 이유를 `# ` 줄로, 이어서 넘길 스위치를 출력하고, 브라우저·업데이트 확인·메모리 감시·캐시 정리를 시작하지 않고 끝냄). `scripts/sendkeys.cpp`를 쓰면 사람이 키보드 앞에
  없어도 페이지에 입력할 수 있습니다.
- `install.sh <content_shell이 있는 디렉터리>`로 패키징 없이 빌드를 설치할 수
  있습니다. 기본 디렉터리는 예전 Chromium 87 빌드를 가리키므로, 디렉터리를 꼭
  지정하십시오.
- `scripts/check-on-device.sh user@host`는 설치된 R Chromium을 ssh로
  점검합니다. 테스트 확장으로 `chrome.cookies`를, 그 머신의 gcc2로 컴파일한
  `imeprobe`로 입력기 위치 응답(한자 목록이 글자 아래에 뜨는지)을 확인하고,
  항목마다 PASS/FAIL을 출력합니다. 자신이 띄운 브라우저 프로세스만 종료하고
  임시 디렉터리를 지웁니다. renkuos-rchromium-arm64의
  `smoke/run.sh --cookies --ime`과 같은 점검입니다. 옵션은 `--help`에
  있습니다.

## 메모리 압박과 페이지 내려놓기(discard)

Chrome은 메모리가 부족해지면 한동안 보지 않은 탭을 내려놓습니다. Haiku의
Chromium 114에는 그 부품이 하나도 없었습니다. `CreateMemoryPressureMonitor()`는
Haiku에서 감시기를 만들지 않았고,
`SystemMemoryPressureEvaluator::CreateDefaultSystemEvaluator()`에는 Haiku 경우가
없었고, 렌더러에 수준을 알리는 경로는 Android 전용이었고, content_shell에는 탭
관리자가 없으며(`chrome://discards`와 이를 조정하는 Chrome 기능은 작동할 대상이
없음), 114에는 제자리 `WebContents::Discard()`가 없습니다. 이제 포트가 모두
갖추었습니다. 154 포트(renkuos-rchromium-arm64, "Memory pressure and
discarding")를 따랐고 스위치도 같아서 런처 하나로 둘 다 씁니다.

**포트가 더하는 것** (`chromium114_port/port/port-memory-pressure.py`,
`chromium114_port/files/components/memory_pressure/`, 셸 델리게이트, ozone 창):

1. **Haiku 평가기**,
   `components/memory_pressure/system_memory_pressure_evaluator_haiku.{h,cc}`.
   154의 것을 114의 `base::MemoryPressureListener::MemoryPressureLevel` 표기로
   옮겼습니다. 5초마다 `get_system_info()`를 직접 읽습니다(114는 Haiku용
   `base::GetSystemMemoryInfo()`를 선언만 하고 정의하지 않음). 여유 메모리는
   `(max_pages - used_pages) * B_PAGE_SIZE`, 곧 `sysinfo -mem`이 보여 주는
   값입니다. RAM의 한 비율 아래면 MODERATE, 다른 비율 아래면 CRITICAL에 투표하며,
   새 수준은 곧바로, 계속되는 MODERATE는 10초마다, CRITICAL은 5초마다
   알립니다. `--rch-memory-pressure=<moderate>,<critical>`(퍼센트, 기본
   `25,12`: VAIO P의 2037 MB 중 509 MB와 244 MB; `off`면 끔). 스크립트가 이를
   컴포넌트의 `BUILD.gn`에 넣고, `CreateDefaultSystemEvaluator()`가 돌려주게
   하고, `CreateMemoryPressureMonitor()`에 `BUILDFLAG(IS_HAIKU)`를 더합니다.
2. **수준이 렌더러까지 갑니다.** 114에서는 네 곳이 Android 전용이었고 모두
   Haiku에도 열었습니다. `content/common/child_process.mojom`의
   `ChildProcess.OnMemoryPressure`(`[EnableIf=is_android]`를
   `content/common/BUILD.gn`이 Android와 Haiku에 켜는
   `memory_pressure_to_child` 기능으로 바꿈), `content/child/child_thread_impl.{h,cc}`의
   처리기, 선언과 함께 `RenderProcessHostImpl::NotifyMemoryPressureToRenderer()`.
   Haiku에서는 `render_process_host_impl.cc`의 `MemoryPressureListener`가 모든
   수준을 살아 있는 모든 렌더러에 보내고, 렌더러의 리스너가 Blink 캐시를 비우고
   V8 가비지를 모읍니다. `RenderThreadImpl`의 Android 재정의(사용자 수준 신호)는
   Android에만 둡니다. `--single-process`에서는 브라우저 리스너가 이미 들었으므로
   자식 쪽은 아무것도 하지 않습니다.
3. **공유 메모리에 `madvise()`를 하지 않습니다.** CRITICAL에서 브라우저는
   discardable 공유 메모리를 `madvise(MADV_FREE)`로 비우고 나중에 해제하는데,
   Haiku의 `discard_area_range()`가 공유 매핑의 캐시를 잠근 채 두어 `munmap()`이
   커널 패닉("_mutex_lock(): double lock")을 일으킵니다(arm64의 154 포트에서
   발견). 스크립트는 Haiku에서 `DiscardableSharedMemory::Purge()`와
   `ReleaseMemoryIfPossible()`(뒤의 것은 기본으로 꺼진
   `ReleaseDiscardableFreeListPages` 뒤에 있음) 둘 다의 `madvise()`를 뺍니다.
   빌드 뒤 `obj/base/base/discardable_shared_memory.o`에 `nm`을 돌려 `madvise`가
   나오지 않아야 합니다.
4. **셸의 discarder** (`shell_platform_delegate_aura.cc`의 `ShellDiscarder`).
   CRITICAL에서 가장 오래 뒤에 있던 창을 내려놓습니다. 활성 창, 소리를 내거나
   캡처 중이거나 아직 불러오는 창, http(s)가 아닌 페이지는 제외하고,
   `--rch-discard=<분>`(기본 5; `off`면 끔) 이상 쓰지 않은 창만, 30초에 하나까지.
   114에는 제자리 `Discard()`가 없으므로 같은 `BrowserContext`로 숨긴 채 렌더러
   없이 새 `WebContents`를 만들어
   `CopyStateFrom(&old->GetController(), /*needs_reload=*/true)`,
   `SetWasDiscarded(true)` 하고, `ToolbarWidgets()` 항목을 옮긴 뒤
   `Shell::ReplaceWebContents()`(스크립트가 추가: 델리게이트,
   `WebContentsObserver`, 확장 훅, 창)로 바꿔 끼웁니다. 옛 `WebContents`는
   페이지의 프레임과 함께 없어지고, 맡은 페이지가 없어진 렌더러는 끝납니다.
   교체본은 창이 활성화될 때까지 **창에 넣지 않습니다.** aura 창을 보이기만 해도
   `WebContentsViewAura`가 VISIBLE로 알리고 내비게이션 컨트롤러가 곧바로 다시
   불러오기 때문입니다(첫 시험 빌드가 바로 그래서 모든 페이지를 내려놓자마자
   다시 불러왔습니다).
5. **BWindow의 활성화.** 여기서는 Aura가 활성화를 추적하지 않고, 다른 창 뒤의
   Haiku 창은 Aura에 계속 VISIBLE이므로 `BrowserNativeWindow::WindowActivated()`
   (`haiku_beapi_views.cc`)가 셸이 `ui::SetWindowActivationCallback()`
   (`haiku_browser_chrome.h`)으로 정한 콜백을 부릅니다(툴바 유무와 상관없음).
   discarder는 이것으로 마지막 활성 시각을 따로 기록하며, 새 창은 Haiku가 그렇다고
   알려야 활성으로 칩니다. 내려놓은 창이 활성화되면 교체본을 창에 넣고
   (`SetContents()`, 그 안의 `WasShown()`이 불러옴) 제목을 되돌립니다.
6. **사용자에게 알립니다.** 창 제목에 " (unloaded to free memory)"가 다시
   불러올 때까지 붙고, `notify` 알림("A page was unloaded to free memory", 메시지
   ID `rchromium-discard`)이 런처 아이콘과 함께 페이지를 알려 줍니다. 로그에는
   `[RCH] memory is critical; discarded <url> (inactive N s)`,
   `[RCH] reloading discarded <url>`, 내려놓을 창이 없으면 1분에 한 번
   `[RCH] memory is critical; no window to discard (<창별 이유>)`가 남습니다.

런처는 `launcher.conf`에서 `--rch-memory-pressure`와 `--rch-discard`를 넘깁니다
(`memory_pressure=25,12`, `discard_after_min=5`; README "Low memory"). 설치한
웹 앱의 런처는 둘 다 넘기지 않아 기본값을 씁니다. Chrome처럼 방문 기록은 남고
입력 내용과 스크롤 위치는 사라집니다. 메모리 부족 경고
(`packaging/memory-watch.sh`)는 그대로 둡니다. Chromium은 페이지를 내려놓기
전까지 사용자에게 아무것도 알리지 않기 때문입니다.

**VAIO P에서 시험** (x86, Atom Z520, 2 GB, 저메모리 모드, 설치된 패키지 옆
시험 디렉터리에서 별도 프로필로). `--rch-memory-pressure=99,98`(처음부터
CRITICAL)과 `--rch-discard=1`로, 로컬 페이지 하나가 `window.open`으로 연 세
창(Hacker News, BBC News; 연 페이지는 이어서 Wikipedia로 이동):

- 평가기가 기준을 기록하고 첫 확인에서 0 -> 2가 되었습니다. 세 창이 하나씩,
  각각 60, 87, 91초 비활성 상태에서 30초 이상 간격으로 내려놓아졌습니다(BBC는
  한 번 아직 불러오는 중이라 건너뜀). 제목은 모두 "... (unloaded to free
  memory)"였고, 스스로 다시 불러온 페이지는 없었습니다.
- 사용 메모리(`sysinfo -mem`): 브라우저 전 417 MB, 세 페이지에서 730 MB, 셋 다
  내려놓은 뒤 529 MB(-201 MB). R Chromium 팀은 셋 288 MB에서 둘 139 MB가 되었고,
  페이지를 맡았던 렌더러(159 MB)가 끝났습니다.
- 창 활성화(화면 보호기가 화면을 차지하고 있어 app_server가 보내는
  B_WINDOW_ACTIVATED 메시지를 `hey <team> _ACT Window 1 with
  active=bool(true)`로 보냄)는 Hacker News를 새 렌더러로 다시 불러오고 제목을
  되돌렸습니다. 비활성으로 돌리자 64초 뒤 다시 내려놓았습니다.
- 두 번에 걸친 약 15분의 CRITICAL 동안 커널 패닉은 없었습니다.
- 기본값은 "moderate below 509 MB, critical below 244 MB of 2037 MB"와
  "inactive for 5 min"을 기록했고, 둘 다 `off`, 그리고 `30,15` / `10`도 런처를
  거쳐 그대로 전달되었습니다.
- 알림 자체는 볼 수 없었습니다(화면 보호기가 떠 있었음).

## 디스크 사용량

런처는 프로필 볼륨의 여유 공간으로 캐시 한도를 정합니다(`disk_cache_mb`,
README "Disk use"). Chromium 114의 content_shell은 `--disk-cache-size`를
읽지 않으므로(Chrome은 `chrome/`에서 읽음), 런처는 그것을 넘기기만 하고 캐시
크기는 직접 관리합니다. 브라우저를 시작하기 전에
`packaging/clean-profile.sh --if-over <한도의 2배>`가 HTTP, 코드, GPU 캐시의
합이 한도의 두 배를 넘었으면 비웁니다. VAIO P(Atom Z520)에서 캐시 53 MB로 이
확인은 약 0.7초 걸립니다. `rchromium --clean-profile`은 같은 스크립트로 서비스
워커 캐시를 포함한 모든 캐시를 비웁니다. R Chromium 프로세스가 하나라도 돌고
있으면 거부합니다. Haiku의 `ps`는 명령줄을 64자에서 잘라 브라우저가 어느
프로필을 열었는지 알 수 없기 때문입니다. Chromium에는 이제 따로 된 미디어
캐시가 없으므로 `--media-cache-size`는 넘기지 않습니다.

## 함정

- **한 출력 디렉터리에서 ninja를 두 개 실행하지 마십시오.** ninja를 시작하기
  전에 별도 단계로 `ps`를 확인하십시오.
- **경고를 하나씩 고치지 말고, 경고가 오류가 되지 않게 하십시오
  (`treat_warnings_as_errors=false`).** 지금까지 `content_shell`의 실패는 모두
  `-Werror`가 오류로 바꾼 GCC 13.3 경고였고, 실제 결함은 아니었습니다. 전역
  설정을 바꿀 때마다 트리 전체가 다시 빌드됩니다.
- **깨끗한 컴파일 로그는 실행 결과에 대해 아무것도 증명하지 않습니다.** 작업이
  끝났다고 할 수 있는 것은 Haiku 창에 페이지가 렌더링될 때입니다.
- **ssh 세션이 연결된 상태에서 테스트 머신을 재부팅하지 마십시오**
  (`shutdown -r`). sshd 정리 과정에서 커널 패닉이 납니다.
- **VAIO P에서 CPU를 오래 쓰는 작업을 돌리면 무선 연결이 끊길 수 있습니다.**
  로밍한 뒤 새 주소를 받지 못합니다. 압축처럼 무거운 작업은 그 머신에서
  돌리지 마십시오.
- `haiku_kernel_patches/K0001`-`K0004`는 로컬 Haiku 커널·라이브러리 패치입니다.
  `K0002`(libnetwork가 fd 0을 닫는 문제)는 포트가 자체적으로 우회합니다.

더 읽을거리: `chromium114_port/README.md`(114 작업 기록: 부딪힌 문제와 해결
방법), `chromium114_port/crosstools/README.md`, `docs/history/`.
