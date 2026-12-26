# R Chromium (x86)

[English](README.md) | **日本語** | [Italiano](README.it.md) | [한국어](README.ko.md)

32 ビット Haiku (i386) 向けの Chromium ベースのウェブブラウザです。Qt を使わず、
Haiku 自身のウィンドウシステム上で動作します。JavaScript を含む最新のサイト
(google.com、news.naver.com、news.google.co.kr) を描画し、アイコンのみの
戻る / 進む / 再読み込みボタンとアドレス欄を備えたネイティブツールバーを持ち、
日付ごとにまとめられた検索可能なブックマークを保存し、青い Chromium アイコンで
デスクトップにインストールされます。

このファイルはエンドユーザー向けのインストールガイドです。

![VAIO P 上の R Chromium で描画された韓国語版 Wikipedia](docs/screenshots/x86-wikipedia.png)

![日付ごとにまとめられたブックマークウィンドウ](docs/screenshots/x86-bookmarks.png)


## 必要条件

- 32 ビット x86 の Haiku (Sony VAIO P でテスト済み: Intel Atom Z520、RAM 2 GB)。
- Haiku 標準フォント (`/boot/system/data/fonts` 以下の `NotoSans*` と
  `NotoSansCJKjp-VF.otf`)。ハングルは CJK フォントで描画されます。
- ビルド済みの R Chromium (`content_shell` バイナリと、同じ場所にある
  `content_shell.pak`、`icudtl.dat`、`locales/`)。このリポジトリのビルドツリーが
  あればすでに含まれています。

## pkgman でインストール

ビルド済みのブラウザが `pkgman.rainygirl.com` パッケージリポジトリで公開されて
いるので、ビルドもチェックアウトも不要です。`x86_gcc2` ハイブリッド (一般的な
32 ビット環境で、VAIO P もこれ) では、x86 セカンダリツールチェインでビルドした
`rchromium_x86` パッケージです:

```sh
pkgman add-repo https://pkgman.rainygirl.com/x86_gcc2
pkgman install rchromium_x86
```

約 200 MB なので `/boot` にその分の空きが必要です。`/boot/system/apps/RChromium/`
に fontconfig ファイルと一緒にインストールされ、**Deskbar -> Applications** に
**R Chromium** が、`rchromium` コマンドが追加されます。削除は
`pkgman uninstall rchromium_x86` です。

`pkgman add-repo` が `Operation not supported` で失敗する場合、そのビルドの
pkgman のネットワークキットは TLS を扱えないので、HTTP のアドレスを使います:

```sh
yes | pkgman add-repo http://pkgman.rainygirl.com/x86_gcc2
pkgman install rchromium_x86
```

## チェックアウトからインストール

Haiku マシン上で、このリポジトリのチェックアウトからワンショットインストーラを
実行します:

```sh
sh install.sh
```

これだけです。Haiku に欠けている fontconfig ファイルを用意し、ブラウザの
バイナリを検証 (このマシンのリンカが壊した場合は修復) し、R Chromium を
`/boot/home/RChromium/` にコピーし、青い Chromium アイコン付きの
**R Chromium** ランチャーをデスクトップに置きます。

ビルドが既定以外の場所にある場合は、そのディレクトリを渡してください:

```sh
sh install.sh /path/to/dir/with/content_shell
```

(ソースからそのビルドを作る作業は別の、はるかに長い作業です。インストーラは
ビルド済みバイナリをインストールします。)

ソースからのビルド方法は [BUILDING.md](BUILDING.md)（英語）を参照してください。

## 実行

デスクトップの **R Chromium** をダブルクリックします。Google が開きます。
上部の欄にアドレスを入力して Enter を押してください -- `news.naver.com` のように
ホスト名だけ入力すると `https://news.naver.com/` になります。

シェルから:

```sh
"/boot/home/Desktop/R Chromium" https://news.naver.com/
```

## 使い方

- **戻る / 進む / 再読み込み** は左側の 3 つのアイコンボタンです。ページの
  読み込み中は再読み込みボタンが停止ボタンに変わります。
- **ブックマーク**: 星 (★) で現在のページをブックマークし、一覧 (≡) で
  ブックマークウィンドウを開きます。日付ごと (今日、昨日、それ以降は日付) に
  まとめられ、検索欄に入力するとタイトルと URL で即時に絞り込まれます。項目を
  ダブルクリックすると開きます。同じページを再度ブックマークすると、重複せず
  「今日」に移動します。ブックマークはプレーンテキストファイル
  `~/config/settings/RChromium/bookmarks` に、1 件につき 1 行
  `<unix 秒> <url> <タイトル>` (タブ区切り) で保存されるため、再インストール後も
  残り、手で編集やバックアップができます。
- **ウィンドウ**: ウィンドウの角をドラッグしてサイズを変えると、ページが新しい
  サイズに合わせて再レイアウトされます。新しいウィンドウを開くリンクは、現在の
  ウィンドウからずらした位置に別の R Chromium ウィンドウとして開きます。
  ウィンドウを閉じるとそのページが閉じ、最後のウィンドウを閉じると R Chromium
  が終了します。

## 既定のブラウザ

R Chromium が自分から既定のブラウザになることはありません。ほかのアプリ
(メール、Terminal の `open https://...`、R oca、文書の中のリンク) で開く
リンクと HTML ファイルを R Chromium で開くには、リストボタン (≡) から
**Default browser...** で **Make default** を選ぶか、
`rchromium --default-browser on` を実行します。もう一度開いて **Stop using
R Chromium** を選ぶと (または `rchromium --default-browser off`)、もとの
アプリに、記録がなければ WebPositive に戻します。
`rchromium --default-browser status` は `on` か `off` を表示します。

`application/x-vnd.Be.URL.http`、`application/x-vnd.Be.URL.https`、
`text/html` の優先アプリケーションを R Chromium にし (FileTypes で変えるのと
同じです)、リンクはランチャー (`application/x-vnd.rainygirl-RChromium`)、HTML
ファイルはその隣の **Open in R Chromium**
(`application/x-vnd.rainygirl-RChromium-open`) が受け取ります。Open in R
Chromium は Tracker や `open` が送るファイルをランチャーに渡す小さなアプリです。
もとのアプリは `~/config/settings/rchromium/default-browser` に
記録します。R Chromium がすでに動いていればリンクはその新しいウィンドウで
開き、動いていなければリンクを開いて起動します。

## メモリプロファイル

ランチャーは RAM の量 (`sysinfo -mem`) を読んでプロファイルを選びます。

| プロファイル | RAM | ランチャーが有効にするもの |
| --- | --- | --- |
| small | 1536 MB 未満 (1 GB のマシン) | レンダラープロセス 1 個の省メモリモード、低スペックモード、メモリセーバー |
| moderate | 2560 MB 未満 (2 GB のマシン。VAIO P は 2037 MB と表示) | レンダラープロセス 2 個の省メモリモード、メモリセーバー |
| full | 2560 MB 以上、または RAM が分からないとき | なし: Chromium の既定 |

レンダラーを 1 個にすると V8 と Blink 1 組分のメモリが減りますが、1 つの
ページがクラッシュやハングをすると他のページも巻き込みます。JavaScript ヒープは
`--js-flags=--max-old-space-size` でこれ以上は下げません。ローエンドデバイス
モードがすでに V8 を RAM 512 MB 向け (レンダラーごとに old generation 128 MB)
にしており、全ページが 1 つのレンダラーを共有するので、さらに下げると大きな
ページが動かなくなります。

`~/config/settings/rchromium/launcher.conf` の `memory_profile=small`・
`moderate`・`full`・`auto` (既定)、または `RCH_MEMORY_PROFILE` でプロファイルを
手で選べます。`low_memory`・`low_end`・`memory_saver` を `on` か `off` にすると
プロファイルの選択より優先され、コマンドラインのスイッチはランチャーの同じ
スイッチより優先されます (ランチャーは自分のものを外し、
`--disable-low-end-device-mode` を渡すと `--enable-low-end-device-mode` が
外れます)。すべての設定は、ランチャーの隣の `launcher.conf.example`
(`/boot/system/apps/RChromium/launcher.conf.example`) に説明付きで載っています。
`launcher.conf` にコピーし、使う行の `#` を消してください。

ブラウザーを起動せずに、ランチャーが何をなぜ選ぶかを見るには:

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

リポジトリの `sh tests/launcher-test.sh` は、偽の `sysinfo` (1 GB、2 GB、
4 GB、RAM 不明。設定とコマンドラインの上書き) でランチャーの選択を試験します。
`bash` があればどのマシンでも動きます。

## 省メモリモード

small と moderate のプロファイル (RAM 2.5 GB 未満。VAIO P は 2 GB) では、ランチャーが Chromium 114 の
スイッチ `--enable-low-end-device-mode`、`--disable-site-isolation-trials`、
`--renderer-process-limit=2`、`--enable-features=NetworkServiceInProcess2`、
`--disable-features=SpareRendererForSitePerProcess,BackForwardCache` を付けます
(small では `--renderer-process-limit=1`)。
VAIO P で同じ 3 ページを開くと、システムの使用メモリの増加は 433/471 MB から
371/327 MB に、プロセスは 9-11 個から 4 個になります。その代わりサイト分離は
オフになり、2 つのレンダラーを複数のページで共有し、JavaScript ヒープの上限は
139 MB になります。詳しくは英語版 README の "Low-memory mode" を見てください。

`~/config/settings/rchromium/launcher.conf` に `low_memory=on`・`off`・`auto`
(既定) のどれかを書くか、起動時に `RCH_LOW_MEMORY=1` / `0` を設定します。

small プロファイル、Atom、または論理 CPU が 2 個以下で 2 GHz 未満のマシンでは、ランチャーが
`--disable-smooth-scrolling` と `--force-prefers-reduced-motion` も付けます
(英語版 README の "Low-end mode")。VAIO P では `prefers-reduced-motion` に従う
アニメーションのある試験ページが毎秒 9.3 フレーム・CPU 179% から 29.3 フレーム・
133% になりました。`launcher.conf` に `low_end=on`・`off`・`auto` (既定) を
書くか、`RCH_LOW_END=1` / `0` を設定します。

## 更新のお知らせ

起動すると、ランチャーがバックグラウンドで (1 日に 1 回まで) リポジトリに新しい
`rchromium_x86` があるかを確かめ、あれば通知します。R AppMarket か
`pkgman update rchromium_x86` で更新してください。起動は遅くならず
(確認は起動の 30 秒後)、ネットワークがなければ何も表示しません。止めるには
`launcher.conf` に `update_check=off` と書くか、`RCH_UPDATE_CHECK=0` を設定します。

## メモリ不足の警告

R Chromium の実行中、ランチャーは 20 秒ごとに空きメモリを確かめます
(`sysinfo -mem`)。256 MB を下回ると通知を出し、システムのメモリが尽きる前に
ウィンドウを閉じられるようにします。警告は一度だけで、空きメモリが基準の 1.5 倍
より上に戻ってから再び警告します。監視はブラウザーと一緒に終わり、使うメモリは
1 MB 未満です。

止めるには `~/config/settings/rchromium/launcher.conf` に `memory_warning=off`、
基準を変えるには `memory_warning_mb=400` のように MB で書きます。1 回だけなら
`RCH_MEMORY_WARNING=0` と `RCH_MEMORY_WARNING_MB=<MB>` を設定します。

## メモリが少ないとき

空きメモリが減ると、R Chromium は Chrome と同じように自分でメモリを空けます。

- 空きが RAM の 25 % (VAIO P の 2 GB では約 510 MB) を下回ると、ページは作り
  直せるもの (キャッシュした画像とフォント、JavaScript のガベージ) を手放します。
- 12 % (VAIO P では約 245 MB) を下回ると、いちばん長く後ろにあったウィンドウの
  ページも破棄します (そのウィンドウが 5 分以上使われていない場合)。ページを
  閉じてメモリを空け、ウィンドウは残します。タイトルに
  "(unloaded to free memory)" が付き、どのページかを通知します。そのウィンドウ
  に切り替えるとページを読み込み直します (Chrome と同じく、フォームの入力内容と
  スクロール位置は失われます)。使っているウィンドウ、音を出しているページ、
  読み込み中のページは破棄せず、破棄は 30 秒に 1 ウィンドウまでです。

```
memory_pressure=30,15    # launcher.conf: RAM に対する空きの割合 % (既定 25,12)
memory_pressure=off      # メモリプレッシャーへの対応をしない
discard_after_min=10     # 10 分以上使っていないウィンドウだけを破棄 (既定 5)
discard_after_min=off    # キャッシュは空けるが、ウィンドウは破棄しない
```

1 回だけなら `RCH_MEMORY_PRESSURE` と `RCH_DISCARD_AFTER_MIN` を使います。
インストールした Web アプリは既定値を使います。arm64・x86_64 向けの 154
ビルドと同じ設定です。

**メモリセーバー**は、使っていないウィンドウを早めに破棄します。small と
moderate のプロファイルでは自動で有効になり、空きが RAM の 30 % (VAIO P で
約 610 MB) を下回るとキャッシュを空け、20 % (約 405 MB) を下回ると 2 分以上
後ろにあったウィンドウを破棄します (無効なら 25 %、12 %、5 分)。
`memory_pressure` と `discard_after_min` を書いた場合はそちらが優先です。

```
memory_saver=on          # launcher.conf: RAM 2.5 GB 以上でも有効
memory_saver=off         # 25,12 と 5 分
memory_saver=auto        # small と moderate で有効 (既定)
```

1 回だけなら `RCH_MEMORY_SAVER=1` / `0` を使います。Chrome 自身のメモリ
セーバー (`HighEfficiencyMode`、`Local State` の
`performance_tuning.high_efficiency_mode` 設定) は Chrome の `chrome/` 層の
ポリシーで、`content_shell` をもとにしたこのブラウザーにはその層がなく、
その設定を読むものがありません。そのためランチャーはプロファイルを書き換えません。

## ディスク使用量

ブラウザーのキャッシュは、ディスクに合った上限に保たれます。プロファイルの
あるボリュームの空きが 4 GB 未満なら 64 MB、それ以外は 256 MB です。ページ・
スクリプト・GPU のキャッシュの合計が上限の 2 倍を超えていると、ランチャーが
ブラウザーを起動する前にそれらを空にします (Chromium 114 はキャッシュサイズの
指定を受け付けないため、この方法で上限を守ります。VAIO P ではこの確認は 1 秒
未満です)。

```
disk_cache_mb=128        # launcher.conf: MB 単位の固定の上限
disk_cache_mb=auto       # 空き容量から 64 または 256 MB (既定)
disk_cache_mb=off        # 上限なし
```

1 回だけなら `RCH_DISK_CACHE_MB=<MB>` を設定します。

すぐに容量を空けるには、R Chromium のウィンドウ (インストールした Web アプリ
を含む) をすべて閉じてから次を実行します。

```sh
rchromium --clean-profile
```

`~/config/settings/RChromium` (または後ろに指定したディレクトリ) のプロファイル
のキャッシュ -- ページ・スクリプト・GPU のキャッシュ、Service Worker のキャッ
シュ、残った blob ファイル -- を削除し、空いた容量を表示します。

```
Cleaned the caches in /boot/home/config/settings/RChromium:
  Cache: 7 MB
  Code Cache: 194 KB
  GPUCache: 562 KB
  DawnCache: 562 KB
  blob_storage: 12 KB
Freed 8 MB. Cookies, history, bookmarks, site data and settings are untouched.
```

Cookie、履歴、ブックマーク、サイトのデータ、拡張機能、設定には触れません。
R Chromium の実行中は何も削除せず、その旨を表示します。

## 既知の制限

- **ウェブストレージは起動間で保持されません。** Cookie、localStorage、
  サイトのログインは 1 セッションのみ有効です。これは意図的な動作です
  (ブラウザはストレージをメモリ上で扱います)。ブックマークは影響を受けません。
- **重いページは Atom では遅いです。** news.naver.com は 1.5-2.5 秒、
  news.google.co.kr は JavaScript が 1.33 GHz コアで CPU 律速となるため
  6-8 秒かかります。ハードウェアの限界であり、バグではありません。
- ページはソフトウェアで描画します(Haiku には Chromium が使える GL が
  ありません)。ランチャーが `--disable-gpu` を渡しているのはそのためです。
- **Sony VAIO P では動画をハードウェアでデコードします。** H.264 を GMA500
  チップセットのビデオデコーダーが処理し、YouTube を 360p で再生できます。
  パッケージをインストールすると、そのデコーダー用の Intel ファームウェア
  `msvdx_firmware` も一緒に入ります。Intel のライセンスに従い無改変で再配布して
  おり、ライセンス全文(`COPYING`)は
  `/boot/system/documentation/packages/msvdx_firmware` にあります。ほかの機種や
  VP9、AV1 の動画はソフトウェアでデコードします。`RCH_MSVDX=0` で無効にできます。
- これは Chromium 87 の非公式移植です。Chromium のスケジュールに沿った上流の
  セキュリティ更新は受けません。重要なアカウントには使わないでください。

## トラブルシューティング

- **インストーラが "embedded blob verification FAILED -- not installing" と
  表示する。** 指定したバイナリは壊れたリンク出力です (このマシンのリンカは
  V8 の一部を壊すことがあります)。検証済みビルドからインストールしてください --
  `/boot/home/content_shell.last-good` は常に検証済みです -- または検証付き
  リンクスクリプトで再ビルドしてください (`docs/history/2026-08-chromium87-setup-and-status.md`)。
- **文字が表示されない / ページに文字が出るとすぐブラウザが終了する。**
  `/boot/home/rchromium-fonts.conf` がないか読めません。インストーラを再実行
  するか、`assets/rchromium-fonts.conf` を手でそこにコピーしてください。
- **起動直後にページが空白のまま。** デスクトップのランチャー、またはランチャーの
  フラグ付きで起動したか確認してください。特に `--disable-gpu-compositing` は
  このバックエンドで必須です。
- **Qt 非依存の確認:** `readelf -d /boot/home/RChromium/content_shell | grep NEEDED`
  の出力に `libbe.so` などが並び、`libQt5*` がないことを確認します。

## 拡張機能

Chrome 拡張 (Manifest V3) は、プロファイルの `Extensions` フォルダー
(`~/config/settings/RChromium/Extensions`) から読み込みます。展開した拡張 1 つが
フォルダー 1 つです。`--load-extension=<dir>` で 1 回だけ読み込むこともできます。action の
ある拡張はツールバーにバッジ付きのボタンが付き、押すとポップアップが小さなウィンドウで
開きます。`tabs`、`action`、`webNavigation`、`declarativeNetRequest`、`storage`、
`scripting`、コンテンツスクリプト、`chrome.cookies`(-26 から)が動きます。アラビア語とカラー絵文字のフォントがパッケージに入っています。

ページはそれぞれのプロセスで描画され、そのプロセスは Web コンテンツを扱う前に root 権限を
手放します。乗っ取られたページがユーザーのファイルを書き込むことはできませんが、完全な
サンドボックスではありません。

## 貢献者

- [idumych](https://github.com/idumych) -- 拡張機能、レンダラーのサンドボックス、
  マルチプロセス、アラビア語とカラー絵文字のフォント (arm64・x86_64 版の Chromium 154
  向けに書かれ、この版に移植)

## AI に関する開示

このプログラムは Claude と共に書かれました。
