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
- **시간:** -24의 증분 빌드는 17초가 걸렸습니다. 클린 빌드는 여러 시간이
  걸리지만, 처음부터 끝까지 걸린 시간은 기록되어 있지 않습니다(미검증).
  `content_shell`은 약 275 MB(ELF32 i386)입니다.

스크립트에는 컨테이너 내부 구성이 고정되어 있습니다. Chromium 트리는
`/build/chromium114`, 크로스 툴은 `/build/generated.x86only` 아래, 컴파일러
래퍼는 `/build/xwrappers`에 있습니다. `/work` 바인드 마운트에는 스크립트,
sysroot tarball, `ninja.log`가 들어갑니다. 같은 구성을 쓰거나 스크립트의 경로를
고치십시오.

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
         recaptcha-time shell-downloads; do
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
  `RCH_INSTALL_AFTER=<초>`. `scripts/sendkeys.cpp`를 쓰면 사람이 키보드 앞에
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

Chrome은 메모리가 부족해지면 한동안 보지 않은 탭을 내려놓습니다. R Chromium
114(이 포트)는 이렇게 할 수 없고, 어떤 스위치로도 바뀌지 않습니다(arm64와
x86_64의 154 포트는 이제 할 수 있습니다. 아래 참고).

- **메모리 압박 감시기가 없습니다.** `content/browser/browser_main_loop.cc`의
  `CreateMemoryPressureMonitor()`는 Apple, Windows, Fuchsia, Linux,
  ChromeOS(154에서는 Android도)에서만 `MultiSourceMemoryPressureMonitor`를
  만들고 Haiku에서는 null을 돌려줍니다.
  `SystemMemoryPressureEvaluator::CreateDefaultSystemEvaluator()`에도 Haiku
  경우가 없습니다. 그래서 `MemoryPressureListener`는 아무 신호도 받지 못하고,
  렌더러는 메모리가 부족해도 캐시를 비우거나 V8 GC를 앞당기지 않습니다.
- **탭 관리자가 없습니다.** 브라우저가 content_shell이라
  `chrome/browser/resource_coordinator`와 `performance_manager`가 빌드되지
  않습니다. 그걸 조정하는 Chrome 기능 플래그나 `chrome://discards`는 작동할
  대상이 없습니다. 셸의 `chrome.tabs`는 `discarded: false,
  autoDiscardable: true`만 알려 주고 `tabs.discard`는 없습니다.
- **기본 동작이 없습니다.** 114에는 `WebContents::Discard()`가 없고
  `SetWasDiscarded()`만 있습니다(154에는 `features::kWebContentsDiscard` 뒤에
  `Discard()`가 있습니다).
- **바깥에서도 방법이 없습니다.** 원격 디버깅 포트 없이는(런처는 열지
  않습니다) 스크립트가 브라우저에 닿을 수 없습니다. 렌더러 팀을 죽이는 것은
  창과 대응하지 않고(저메모리 모드에서는 렌더러 둘이 모든 페이지를 맡습니다),
  content_shell은 렌더러가 죽은 페이지를 다시 불러오지 않습니다.

그래서 런처는 경고만 합니다(`packaging/memory-watch.sh`, README "Low-memory
warning"). VAIO P(x86, 저메모리 모드)에서 한 페이지가 `window.open`으로 연 세
창(Wikipedia, Hacker News, BBC News)으로 쟀을 때 사용 메모리가 229 MB와
261 MB 늘었고, 감시 프로세스는 648 KB를 쓰며, 경고는 한 번만 떴고(시험용
기준 1700 MB) 감시는 브라우저와 함께 끝났습니다.

154 포트(renkuos-rchromium-arm64, arm64 -35와 x86_64 -26)에는 이제 Haiku 메모리
압박 평가기가 있고, 수준을 렌더러에 전달하며, CRITICAL에서 가장 오래 쓰지 않은
뒤 창을 내려놓습니다. 패치는 그쪽 BUILDING.md의 "Memory pressure and
discarding"에 있습니다. 114는 바꾸지 않았습니다. 154 패치 말고도 필요한 것:

1. **평가기** (154와 같은
   `components/memory_pressure/system_memory_pressure_evaluator_haiku.{h,cc}`,
   114의 `base::MemoryPressureListener::MemoryPressureLevel` 표기로).
   114는 Haiku용 `base::GetSystemMemoryInfo()`를 선언만 하고 정의하지
   않으므로 `get_system_info()`를 직접 읽습니다. 그리고
   `CreateDefaultSystemEvaluator()`와 `CreateMemoryPressureMonitor()`의
   `#if`에 `BUILDFLAG(IS_HAIKU)`.
2. **렌더러로 전달.** 114에서는 세 곳에서 Android 전용입니다.
   `content/common/child_process.mojom`의 `ChildProcess.OnMemoryPressure`,
   `content/child/child_thread_impl.cc`의 처리기,
   `render_process_host_impl.h`의 선언과 함께
   `RenderProcessHostImpl::NotifyMemoryPressureToRenderer()`, 그리고 그것을
   부를 `RenderProcessHostImpl`의 리스너. 없으면 브라우저 프로세스만
   듣습니다(저메모리 모드에서는 네트워크 서비스 포함).
3. **154 패치가 만난 커널 버그.** CRITICAL에서 브라우저는 discardable 공유
   메모리를 `madvise(MADV_FREE)`로 비운 뒤 해제하는데, Haiku의
   `discard_area_range()`가 공유 매핑의 캐시를 잠근 채 두어 `munmap()`이
   커널 패닉("_mutex_lock(): double lock")을 일으킵니다. 154 저장소의
   `port-memory-pressure.py`처럼 `base/memory/discardable_shared_memory.cc`에서
   Haiku일 때 그 `madvise()`를 빼야 합니다.
4. **discarder.** 114에는 제자리 `Discard()`가 없습니다. 같은
   `BrowserContext`로 새 `WebContents`를 만들어
   `CopyStateFrom(&old->GetController(), /*needs_reload=*/true)`,
   `SetWasDiscarded(true)` 한 뒤 `Shell`에 바꿔 끼웁니다. `Shell`이
   `web_contents_`를 소유하고 창을 거기에 묶으므로
   `Shell::ReplaceWebContents()`가 필요하고, 여기의
   `shell_platform_delegate_aura.cc`도 따라가야 합니다(`ToolbarWidgets()`
   맵과 확장 훅이 `WebContents*`를 키로 씀). x86 ozone 창이 활성화를 알려야
   셸이 마지막으로 쓴 창을 알고, 내려놓은 창이 활성화될 때
   `LoadIfNecessary()`를 부를 수 있습니다(다른 창 뒤의 Haiku 창은 Aura에 계속
   VISIBLE이라 `WasShown()`이 오지 않습니다). 방문 기록은 남고 입력 내용과
   스크롤 위치는 사라집니다.
5. 페이지를 내려놓을 때의 **알림**(154는 `notify`와 창 제목을 씁니다).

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
