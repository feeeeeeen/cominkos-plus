# ComInkOS Plus の全体の構成

ComInkOS Plus は、Metalio E-INK 4 Plus（ESP32-S31、ESP-IDF 6.1、684×1216、16階調の電子ペーパー）向けの、コミックと画像の表示に特化したファームウェアである。この文書は、ファーム全体の層、タスク、メモリーの使い方、フォルダの構成、開発の決まりをまとめ、各設計書への入口とする。機能ごとの作りは、6. の各設計書に書く。

## 1. 層

純正ファームウェアのボードのドライバーだけを残し、その上に新しいアプリを載せている。純正から残したものと変更点は `UPSTREAM.md` を参照。

| 層 | 場所 | 内容 |
|---|---|---|
| アプリ | `main/app_main.cc` | 初期化、画面の切り替え、入力の振り分け、メインのループ |
| 画面ごとの処理 | `main/shelf/`、`main/viewer/`、`main/ui/` | 本棚・ホーム・書籍、読書（コミックと EPUB）、UI の部品 |
| 端末の機能 | `main/app/` | 画面の電源、フロントライト、スリープ、電源オフ、設定、診断の記録など |
| 部品 | `components/` | 画像の展開と処理、SIMD、UI フォント、EPUB の組版とフォント |
| ボードのドライバー | `main/boards/` | 画面（EPDiy）、タッチ、ボタン、電源、SD、USB、RTC、残量計など（純正から） |
| ESP-IDF | — | FreeRTOS、ドライバー（JPEG、PPA、SDMMC、TinyUSB など） |

- 純正の UI（LVGL）、クラウド、無線、音声の機能は使わない。
- アプリの設定とデータは SD の `/.cominkos-plus/`（`READER_DATA_DIR`）に置き、NVS には書かない（画面の書き換えの間にフラッシュへ書き込まないため）。ファイルの一覧は `storage-ja.md` の 3.1。
- 起動の安全装置と、SD からの更新は持たない。復旧は USB からの書き込みで行う。

### 1.1 画面の種類

`app_main.cc` の `Mode` が、今出している画面を表す。

| `Mode` | 画面 | 設計書 |
|---|---|---|
| `Shelf` | コミックの本棚 | `shelf-ja.md` |
| `Home` | ホーム（最近読んだ本） | `home-ja.md` |
| `Books` | 書籍（EPUB の一覧） | `epub-ja.md` |
| `Reading` | コミックの読書 | `page-pipeline-ja.md`、`ui-ja.md` |
| `Epub` | EPUB の読書 | `epub-ja.md` |
| `Settings` | 設定 | `settings-ja.md`、`ui-ja.md` |
| `Usb` | USB ドライブ | `storage-ja.md` |

### 1.2 メインのループ

- `app_main()` が初期化のあと `MainLoop()` に入る。ループは 20 ms ごと（`kLoopMs`）に、タッチ、ボタン、電源ボタンを見て、今の `Mode` の処理に渡す。
- 画面の書き換え（`viewer::ShowFrame()`／`ShowArea()`）は、メインのタスクだけが行う。書き換えの間（約 0.5 秒）、ループは止まる。
- ループの手が空いている時に行う仕事：本棚とホームの「先に描く」処理（`shelf-ja.md` の 8.、`home-ja.md` の 7.）、フロントライトの保存、電池の測定（1 秒ごと）、自動のスリープと電源オフの見張り、診断の記録の書き出し。

## 2. タスクと優先度とコア

ESP32-S31 は 2 コア。メインのタスクと画面の書き換えはコア 0、ページを作る処理はコア 1 を主に使う。

| タスク | 作る所 | コア | 優先度 | スタック | 役目 |
|---|---|---|---|---|---|
| メイン | ESP-IDF（`app_main.cc` で優先度を変える） | 0 | 2 | 32KB | 入力、画面の切り替え、画面の書き換えの相を進める、画面の電源の入切 |
| `epd_prep` × 2 | `display/render.c` | 0 と 1 に 1 つずつ | 最高（`configMAX_PRIORITIES - 1`） | 4KB（PSRAM） | 書き換えの間、行のデータを用意する |
| `simd` | `components/simd/simd.c` | 1 | 4 | 6KB | SIMD（PIE）の処理を引き受ける（4.3） |
| `page_cache` | `main/viewer/page_cache.cc` | 1 | 3 | 24KB（取れなければ PSRAM。2.2） | コミックの先読み。本を開いている間だけ |
| `thumb_worker` | `main/shelf/thumb_worker.cc` | 1 | 2 | 24KB | サムネイルと表紙の作成、古いデータの掃除 |
| `ImageRows` | `components/page_image/PageImage.cpp` | 固定しない | 1 | 4KB | 縮小の行を 2 つ目のコアで処理する |
| `JpegScans` | 同上 | 固定しない | 1 | 6KB | プログレッシブ JPEG の展開を 2 つ目のコアで処理する |
| `WebpRows` | `components/page_image/PageImageWebp.cpp` | 固定しない | 1 | 8KB | WebP の展開の間だけ、行を 2 つ目のコアで処理する |
| `epub` | `main/viewer/epub_view.cc` | 0 | 1 | 64KB（PSRAM） | EPUB の組版とページの用意。本を開いている間だけ |
| `touch_feed`、`metalio_keys`、`metalio_accel` | `main/boards/metalio-e-ink4-plus/` | 固定しない | 5 | 4KB、3KB、3KB | タッチ、ボタン、加速度センサーの見張り |
| `usb_vd_worker` | `main/boards/common/storage/usb_virtual_disk.cc` | 固定しない | 6 | 12KB | USB ドライブの入切の作業（入切のときに作る） |
| `bh1098` | `main/boards/metalio-e-ink4-plus/periph/bh1098.cc` | 固定しない | 1 | 4KB | 起動のあと、BH1098 への問い合わせを 1 回行って終わる（`power-ja.md` の 7.） |

### 2.1 優先度の決まり

- **メインのタスクは 2 にする**（`kMainTaskPriority`）。メインのタスクは、書き換えの波形の相を時間どおりに進め、画面の電源を入れる手順（I²C の合間の短い待ち）も進める。補助のタスク（優先度 1、コアを固定しない）と同じ優先度だと、10 ms の時間の割り当てを分け合い、相の始まりが最大 10 ms 遅れ、電源の立ち上げも 2〜3 倍に延びる。
- **補助のタスク（`ImageRows`、`JpegScans`、`WebpRows`）は 1 にする。** アイドルの優先度では 2 つ目のコアがほとんど使えない。メインより 1 つ下なので、コア 0 はメインが待っている間だけ使う。
- **先読み（`page_cache`）は 3**。読み手がページを待っている時に遅れないよう、メインより上にする。`epd_prep`（最高）よりはずっと下なので、書き換えの行の用意は邪魔しない。
- **サムネイル（`thumb_worker`）は 2**。先読みより下で、読書がいつも先。
- **`simd` は 4**。先読みの後ろで待たされないよう、先読みより上。入力のタスク（5）より下。
- 新しいタスクを足すときは、メインのタスクと同じ優先度でコア 0 を使うものにしない。

### 2.2 残り続けるタスクは起動のときに作る

- `ImageRows`、`JpegScans`、`simd` は、作ったら消さない。`app_main()` が、サムネイルのタスクを始める直前に `page_image::startHelpers()` と `simd_start()` で先に作る。
- 理由：FreeRTOS のタスクのスタックは、ふつうの `xTaskCreate…()` では内部 RAM のひと続きの領域に取られる。出入りするスタック（先読みの 24KB）のあとに残り続けるスタックが並ぶと、先読みを止めて空いた 24KB の穴がほかの空きとつながらず、小さな確保に欠かれて、次に 24KB が取れなくなる（本を閉じたあと、次の本が開けなくなる）。
- **残り続けるタスクや確保は、起動のときに先に作る。** あとから作ると、内部 RAM を細切れにする。
- 保険として、先読みのタスクは、内部 RAM で作れなければ PSRAM のスタックで作る（`xTaskCreatePinnedToCoreWithCaps()`。消すときは `vTaskDeleteWithCaps()`）。そのとき `page_cache: no 24576 B piece of internal RAM for the worker's stack …: in PSRAM` の警告を出す。PSRAM のスタックではページを作るのが遅くなる。

## 3. 画面の書き換えの間のボタンの押し

- 画面の書き換えの間（約 0.5 秒）、メインのループは入力を見られない。その間に押して離したボタンを失わないよう、ボタンを見張るタスク（`metalio_keys.cc`）が、キーごとに「押した／離した」と時刻を覚える（`main/app/key_events.h` の `Pending`）。
- メインのループは `MetalioKeys_TakeEvents()` で受け取り、そこから押し方（短押し、長押し）を組み立てる。
- 覚えるのは、キーごとに 1 回ぶんの押しだけ。ループが止まっている間の同じキーの連打は 1 回にまとめる（音量キーのページ送りが、あとからまとめて走らないようにするため）。
- 受け取ったあとのキーの状態は、いつも実際の状態と合う（「押したまま」に取り残されない）。
- 電源ボタンは別の経路で扱う。入力の全体は `ui-ja.md` の 9.。

## 4. メモリーの決まり

| 種類 | 大きさ | 使い道 |
|---|---|---|
| 内部 RAM | 読書中の空きは約 90KB（目安） | タスクのスタック、速さが要る小さな作業領域、DMA 用のバッファー |
| PSRAM | 16MB | フレームバッファー、ページの絵、先読みの枠、展開の出力、フォントのキャッシュなど大きいもの全部 |
| LP RAM | 32KB（0x2E000000 から） | **ヒープとしては使わない**（4.2）。置くのは、ディープスリープの間に残すメモ（`deep_sleep.cc` の `RTC_NOINIT_ATTR`）だけ |

### 4.1 内部 RAM

- 内部 RAM は少ない。大きい物は PSRAM に置く。内部 RAM を使う機能（大きな表など）は足しにくい。
- 内部 RAM から取られる主なもの：タスクのスタック、SD の転送バッファー（32KB、`SdCardManager`）、USB ドライブのバッファー（32KB、`CONFIG_TINYUSB_MSC_BUFSIZE`。USB ドライブの間）、書き換えの行の印（`display-ja.md` の 5.2）。
- **ESP-IDF の `malloc` は、16 バイト以下の確保を内部 RAM に置く**（`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16`。それより大きい確保は PSRAM が先）。長く残る小さな確保を大量に作ると、内部 RAM を使い切る。数の多い小さなデータは、まとめた配列にして PSRAM に置く。
- ページを作る処理の作業領域（`components/page_image` の `allocWork()`／`allocLine()`：縮小の重みの表、行のバッファーなど）は、速さのために、内部 RAM にひと続きの空きがあれば残す量を決めずに使い、無ければ PSRAM に回る。そのため、**内部 RAM の空きの「最小」の値は余裕の目安にならない**（ページを作っている間は使い切る作りである）。余裕を見るときは、何も作っていない時の空きと、いちばん大きいひと続きの空きを見る。
- PSRAM に回れない内部 RAM の確保（タスクのスタック、USB ドライブのバッファー）は、ひと続きの空きが要る。合計の空きがあっても、細切れだと失敗する（2.2）。

### 4.2 LP RAM を使わない

- LP RAM はヒープから外してある（`CONFIG_ESP_SYSTEM_ALLOW_RTC_FAST_MEM_AS_HEAP` は無効）。有効だと、内部 RAM に空きの塊が無い時に `MALLOC_CAP_INTERNAL` の確保が LP RAM に置かれる。
- LP RAM は遅い（そこに置いた表を読む処理が 15〜30 倍遅くなる）。さらに、PIE（SIMD）は LP RAM から正しく読めず、絵が縞模様になる。
- **速さが要る確保は `MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA` にし、取れなければ PSRAM に回す。** `MALLOC_CAP_INTERNAL` だけにしない。

### 4.3 PSRAM と SIMD（PIE）

- PSRAM の読み書きの速さは約 100MB/s。画面の書き換えは、その間じゅう PSRAM から差分を読み続ける（約 68MB/s）。裏で PSRAM を全力で使う処理（縮小、PPA、大きなコピー、DMA）が重なると、書き換えが失敗する。重い処理は、書き換えの間は待たせる（`main/app/psram_gate`。`display-ja.md` の 7.）。
- **SIMD（PIE）の処理は、必ず `simd_run()` に渡す**（`components/simd`）。S31 の PIE はコア 1 にしかなく、コア 0 で PIE を使ったタスクは、FreeRTOS がコア 1 に固定し直す。メインのタスクがそうなると、先読みより優先度が低いので書き換えの相が遅れ、画面が乱れる。詳しくは `page-pipeline-ja.md` の 13.
- PSRAM を読む時間が大半の処理は、計算を減らしても速くならない。速くする変更の確かめ方は `development-ja.md` の 4.1。

## 5. フォルダの構成

| パス | 内容 |
|---|---|
| `CMakeLists.txt`、`sdkconfig`、`sdkconfig.defaults*`、`partitions.csv`、`partitions/`、`dependencies.lock` | ビルドの設定と領域表（使う表は `partitions/v1/16m.csv`） |
| `main/app_main.cc` | 初期化、画面の切り替え、入力、メインのループ |
| `main/app/` | 画面の電源（`panel_power`）、フロントライト（`light`）、スリープと電源オフ、読書への復帰（`resume_book`）、端末の設定（`device_settings`、`system_info`）、時計、診断の記録（`diag*`）、スクリーンショット、`psram_gate`、`dma_copy`、`key_events.h`、`screen_cycle.h`、開発用のビルドだけのコード（`bench`、`ghost_test`、`sleep_test`、`audio_test` など） |
| `main/shelf/` | 本棚、ホーム、書籍の画面、サムネイル、履歴 |
| `main/viewer/` | コミックの読み込みとページの処理、先読み、変換データの保存、画質の設定、EPUB の読書の画面 |
| `main/ui/` | 描画（`canvas`）、パネル、スライダー、設定の画面、ステータスバーなど |
| `main/boards/` | 純正のボードのドライバー（`metalio-e-ink4-plus/`：基板の定義 `config.h`、バス、画面、入力、周辺。`common/`：電源、センサー、SD、USB など） |
| `main/compat/`、`main/settings.*` | 純正のドライバーが使う、純正のアプリの部分の代わり |
| `components/page_image`、`jpegdec`、`pngdec`、`libwebp`、`miniz`、`progressive_jpeg` | 画像の展開と処理 |
| `components/simd` | SIMD（PIE）の処理と、同じ結果を出す C 版 |
| `components/ui_font` | UI フォント（ビルドのたびに作る） |
| `components/epub`、`text_font`、`expat` | EPUB の読み込みと組版、フォント |
| `test/host/` | PC でのテストと見本（`development-ja.md` の 3.） |
| `tools/` | フラッシュの読み出し（`flash-dump/`）、スリープと電源オフの絵の変換（`sleep-image/`）、組版の確認用の EPUB（`epub-check/`） |
| `image/` | スリープと電源オフの絵の元の画像（`tools/sleep-image/` で `main/ui/sleep_images.h` にする） |
| `docs/` | 設計書（6.） |
| `README.md`、`UPSTREAM.md`、`NOTICE.md`、`LICENSE*` | 使い方、取り込んだコードの出どころ、ライセンス |

## 6. 設計書の一覧

| 文書 | 内容 |
|---|---|
| `overview-ja.md` | この文書：層、タスクと優先度とコア、メモリーの決まり、フォルダの構成、開発の決まり |
| `page-pipeline-ja.md` | コミックのページを作る処理：本（CBZ／ZIP）の読み込み、展開（JPEG のソフトとハード、プログレッシブ、PNG、WebP）、ハードの展開の前のメモリーの確かめ、余白カット、縮小、シャープ、階調、16階調化、見開き分割、横表示、先読み、変換データの保存、読んだ位置、SIMD（PIE）の決まり |
| `display-ja.md` | 画面：EPDiy の駆動、フレームバッファー、書き換えの種類、波形、書き換えの流れと失敗からの回復、PSRAM の取り合い（`psram_gate`）、相の時間、画面の電源、VCOM、残像の消去、フロントライト |
| `shelf-ja.md` | コミックの本棚：フォルダの読み込みと並び、題名の規則、画面の作り、サムネイル、フォルダのサムネイル、しおり、前後のページを先に描く仕組み、本のメニュー、ページのスライダー、操作 |
| `home-ja.md` | ホーム（最近読んだ本）：画面の作り、履歴、表紙の絵、操作、役割「ホーム」と画面の回り方、先に描く仕組み |
| `ui-ja.md` | UI の部品と入力：`Canvas`、UI フォント、アイコン、ステータスバー、パネルとメニュー、設定の画面の作り、スリープと電源オフの画面、USB ドライブの画面、入力（キー、タッチ、役割、振動） |
| `settings-ja.md` | 設定：端末の設定（`device.txt` の形式、全項目、ボタンの役割、版の読み替え）、画質の設定（全項目、共通と本ごと、ファイルの形式、古い形式の読み替え）、日付と時刻 |
| `power-ja.md` | 電源：起動の流れ、読んでいた本への復帰、スリープ（ライト／ディープ）と起床、自動のスリープと電源オフ、電源オフ、スリープ画面と電源オフの画面に出すもの、電池の残量、BH1098 |
| `storage-ja.md` | SD に置くデータ：`/.cominkos-plus/` の一覧と形式、記録を書き換える決まり、小分けのフォルダー、SD のつなぎ方、読書キャッシュの削除、USB ドライブ、診断の記録、スクリーンショット |
| `epub-ja.md` | EPUB（開発中）：構成、本の読み込み、組版、ページと位置、ページの描画、フォント、リーダーの処理と画面、書籍の画面、メモリーの決まり、SD のファイル、PC のテスト |
| `development-ja.md` | 開発：ビルドと書き込み、測定版と試験版のスイッチ（`CIP_*`）、PC のテスト、変更の確かめ方と決まり、スピーカーの経路（試験版だけ） |
| `hardware-ja.md` | ハードウェア：部品、ピン、エキスパンダーと入力、画面の電源、VCOM、領域表とビルドの設定、純正ファームから残したドライバー |

## 7. 開発の決まり

### 7.1 ビルド

- `main/CMakeLists.txt` はソースを GLOB で集める。ファイルを足したら `idf.py --preview reconfigure` を行う。
- C++ の例外は無効（`CONFIG_COMPILER_CXX_EXCEPTIONS` は無効）。確保の失敗を見る所は `new (std::nothrow)` か `heap_caps_*` を使う。
- 大の UI フォントは、ソースの文字列リテラルから使う字を集めて作る。画面に出す文言を足す場所の決まりは `ui-ja.md` の 2.3。

### 7.2 外から取り込んだコード

- 純正のボードのドライバー（`main/boards/`）は改行が CRLF。直すときは改行を保つ。
- **ROM と同じ名前の関数を持つライブラリを足すときは、map ファイルで確かめる。** S31 の ROM のリンカースクリプトは、miniz の一部の関数を ROM の古い版に割り当てていて、そのまま使うとスタックが壊れる。`components/miniz` は関数に `cip_` の別名を付けて避けている。
- 取り込んだコードの出どころと変更点は `UPSTREAM.md` に書く。

### 7.3 画面

- 画面の書き換えは `viewer::ShowFrame()`／`ShowArea()` を通す。EPDiy の `epd_hl_update_*` を直接呼ばない（失敗からの回復と、重い処理を待たせる仕組みが効かなくなる）。
- 画面の電源を入れたまま待たせない。切ってから 100 ms は入れ直さない（`display-ja.md` の 9.）。
- 画面に触るのはメインのタスクだけ。裏のタスクは PSRAM のフレームに描き、メインのタスクが写して書き換える。

### 7.4 速さとメモリー

- 実機で画素ごとに計算する処理に `double`／`float` を使わない（整数にする。画素の数だけ繰り返す処理では、大きな差になる。PC の見本では差が出ないので、実機のログで時間を確かめる）。
- 裏で PSRAM を全力で使う処理を足すときは、`psram_gate` の「重い処理」として包み、裏でページを作りながらめくる測定で、書き換えの失敗が出ないことを確かめる。
- SIMD の処理は `simd_run()` に渡す（4.3）。SIMD ありと C 版の結果は、いつも同じバイトにする。
- 内部 RAM のつもりで LP RAM を使わない（4.2）。長く残る 16 バイト以下の確保を大量に作らない（4.1）。残り続けるタスクは起動のときに作る（2.2）。
- 大きい確保の前には、取れるかを確かめ、取れない時の動き（別の経路に回す、その機能をやめる）を決めておく。確保に失敗しても再起動させない。

### 7.5 SD の記録

- 記録を書き換える所は「`.tmp` に書く → 本体を消す → 名前を変える」の順にし、読む側は本体が無ければ `.tmp` を見る（例外は `storage-ja.md` の 2.1）（`storage-ja.md` の 2.1）。
- 本ごとのファイルを置くフォルダは、数が増える所では 16 個のフォルダに小分けにする（ファイルの多いフォルダは、開くだけで遅い。`storage-ja.md` の 2.3）。

### 7.6 ログ

- 正常な動きを `ESP_LOGW`／`ESP_LOGE` で出さない。警告とエラーの行は、診断の記録のきっかけになる（`storage-ja.md` の 8.4）。
- 時間のかかる処理は、ログに段階ごとの時間を出す（先読みの `page N ready` の行、`bookshelf shown` の行など）。

## 8. 関係するソース

- `main/app_main.cc`：`app_main()`、`MainLoop()`、`Mode`、`kMainTaskPriority`
- `main/viewer/page_cache.cc`、`main/shelf/thumb_worker.cc`、`main/viewer/epub_view.cc`：裏のタスク
- `components/page_image/PageImage.cpp`（`RowHelper`、`ScanHelper`、`startHelpers()`、`allocWork()`）、`components/page_image/PageImageWebp.cpp`
- `components/simd/simd.c`、`simd.h`
- `main/boards/metalio-e-ink4-plus/display/render.c`（`epd_prep`）
- `main/app/key_events.h`、`main/boards/metalio-e-ink4-plus/input/metalio_keys.cc`
- `main/app/psram_gate.*`、`main/app/panel_power.*`
- `main/app/deep_sleep.cc`：ディープスリープの間に残すメモ
- `sdkconfig`、`sdkconfig.defaults*`
