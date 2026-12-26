# 画面

E-INK 4 Plus の電子ペーパー（4.7 インチ、1216×684、16階調）を書き換える仕組みをまとめる：EPDiy による駆動、フレームバッファー、波形、書き換えの入口（`ShowFrame()`／`ShowArea()`）、失敗からの回復、画面の電源（TPS65185）、VCOM、フロントライト。画面に出すフレームの作り方は `page-pipeline-ja.md`、描画の部品とパネルは `ui-ja.md`、部品とピンは `hardware-ja.md` に書く。

## 1. 構成

- パネルには制御チップが無い。CPU が、S31 の LCD_CAM からパラレル（8bit）で、波形の相ごとに全部の行のデータを送って直接駆動する。駆動のコードは EPDiy を S31 向けに手直ししたもので、純正ファームウェアから取り込んだ（`main/boards/metalio-e-ink4-plus/display/`。出どころ、変更点、ライセンスは `UPSTREAM.md` を参照）。
- 画面の電源は TPS65185。I²C のエキスパンダー（TCA9555）経由で入切する。

| 層 | 場所 | 役目 |
|---|---|---|
| 書き換えの入口 | `main/viewer/page_view.cc` | `ShowFrame()`、`ShowArea()`、`ShowFullRefresh()`。波形の選択、電源、失敗からの回復 |
| 画面の電源 | `main/app/panel_power.*` | 書き換えの間だけ電源を入れる |
| 重い処理を待たせる | `main/app/psram_gate.*` | 書き換えの間、裏の PSRAM の重い処理を止める |
| EPDiy の高い層 | `display/highlevel.c` | フレームバッファー、差分、`epd_hl_update_*` |
| EPDiy の描画 | `display/render.c`、`output_lcd/`、`output_common/` | 差分の計算、行のデータの用意（`epd_prep`）、LCD_CAM への出力 |
| 波形 | `display/waveforms/` | 相ごとの駆動の表 |
| ボード | `display/epd_board_metalio_eink4_plus.c`、`metalio_epd.c` | TPS65185 の手順、初期化（`MetalioEpd_Init()`） |

- **画面の書き換えは、必ず `viewer::ShowFrame()`／`ShowArea()` を通す。** EPDiy の `epd_hl_update_*` を直接呼ぶと、失敗からの回復（6.）、重い処理を待たせる仕組み（7.）、電源の入切（9.）が効かない。
- 画面に触るのはメインのタスクだけ。

## 2. フレームバッファーと座標

- パネルは横長（1216×684）。UI とページは縦長（684×1216、`EPD_LOGICAL_W`×`EPD_LOGICAL_H`）で扱う。縦の (x, y) は、バッファーの (y, 683 − x) に当たる（`epd_logical.h` の `epd_logical_to_physical()`）。
- フレームは 1 画素 4 ビット（0＝黒、15＝白）、1 バイトに 2 画素（偶数の x が下位 4 ビット）。1 枚は 1216 / 2 × 684 ＝ 415,872 バイト（`viewer::FrameBytes()`）。
- EPDiy の高い層（`EpdiyHighlevelState`、`MetalioEpd_Hl()` で得る）は、PSRAM に 3 つのバッファーを持つ。

| バッファー | 大きさ | 中身 |
|---|---|---|
| 前（`front_fb`） | 1 枚 | これから出す絵。`epd_hl_get_framebuffer()` が返す。アプリはここに描く |
| 後ろ（`back_fb`） | 1 枚 | パネルに今出ている（と EPDiy が考えている）絵 |
| 差分（`difference_fb`） | 2 枚ぶん | 1 画素 1 バイト（行き先 << 4 \| 今の値）。書き換えの相が読む |

- 書き換えは、前と後ろから差分を作り、波形の相ごとに差分の全部の行を読んで駆動し、成功したら前を後ろに写す。**失敗したときは後ろを更新しない**ので、後ろと実際のパネルがずれる（6.）。
- `ShowArea()` は縦の矩形 (x, y, w, h) を受け取り、バッファーの矩形（x＝y、y＝684 − x − w、幅＝h、高さ＝w）に直して渡す。

## 3. 書き換えの種類

`viewer::Refresh`（`page_view.h`）。

| 種類 | 動き | 使う所 |
|---|---|---|
| `Gc16` | 16階調、ちらつく。画面全体のときは**全部の画素を駆動する**（3.1） | 本を開いたとき、残像の消去、本棚などの画面の最初の表示、描き直し |
| `Gl16` | 16階調、ちらつきが少ない。変わる画素だけを駆動する | ページ送り、パネルの開閉、一部分の書き換え |
| `Du` | 速い白黒。変わる画素だけ | スライダーとフロントライトのパネルで、つまみや値を追いかける間（250 ms ごと） |

- GL16 は GC16 より速くはならない（相の数がほぼ同じ。4.）。違いはちらつきの少なさ。
- 書き換え 1 回の時間は、相の数 × 約 11.8 ms に、準備（差分の計算など、数十 ms）と、電源の立ち上げ（約 100 ms。先に入っていれば 0）を足したもの。

### 3.1 画面全体の GC16 は全画素を駆動する

- EPDiy の `epd_hl_update_screen()` は、前と同じ値の画素を駆動しない（`MODE_SKIP_UNCHANGED`）。これだけを使うと、白のまま変わらない部分（上下の余白など）は一度も駆動されず、少しずつ黒っぽくなり、ごみも残る。
- そのため `ShowFrame()` は、GC16 のときは `epd_hl_update_screen_full()`（`MODE_SKIP_UNCHANGED` を外し、全部の行を対象にする）を使う。GL16 と DU は `epd_hl_update_screen()`、`ShowArea()` は `epd_hl_update_area()` で、変わる画素だけ。
- `ShowFullRefresh()` は、今のフレームバッファーを、全画素・標準の波形の GC16 で描き直す（ボタンの役割「全画面の描き直し」）。

## 4. 波形

波形は、相ごとに「今の値 → 行き先」の画素をどちらへ押すか（何もしない／黒へ／白へ）を持つ表（`data[相][行き先][今の値 / 4]`、2 ビットずつ）。純正のもの（このパネル用）を使い、起動のとき `my_waveform_init()` で派生の表を作る。

`viewer::WaveformSet` と、画質の設定「波形」の対応：

| 設定 | `WaveformSet` | GC16 | GL16 | 中身 |
|---|---|---|---|---|
| 標準 | `Full` | 48 相 | 48 相 | `MY_WAVEFORM`（純正の完全な表） |
| 短め | `Trimmed` | 36 相 | 37 相 | `my_waveform_fast()`：標準の表から、消去の長さの上限と、黒へ押す部分の先頭を削った表（`my_waveform_trim.c`） |
| 8階調 | `Gray8` | 短めと同じ | 30 相 | GL16 だけ `my_waveform_gray8()`（8 階調用の表）。ページも 8 段で作る（`page-pipeline-ja.md` の 8.1） |
| 強め | `Strong` | 52 相 | 52 相 | `my_waveform_strong()`：標準の表の、目的の端へ押す部分を 4 相ずつ伸ばした表 |

- 選ぶのは `page_view.cc` の `PickWaveform()`。DU はどの設定でも `MY_WAVEFORM` の DU（20 相）。派生の表が作れなかったときは標準を使う。
- 波形の切り替えは、書き換えと書き換えの間にだけ行う（`epd_hl_waveform()`）。`ShowFrame()`／`ShowArea()` は、終わったら標準に戻す（ほかの画面は標準で描く）。
- 派生の表は 1 回だけ作り、PSRAM に置く。動いている表は書き換えない。
- 温度は固定の 25℃ を渡す。波形の温度の区分は 0〜50℃ の 1 つだけ。

### 4.1 GL16 の白

- 純正の GL16 の表は、白 → 白の画素を駆動しない。そのままだと白がだんだん汚れるので、白へ押す相の 1 つに、白 → 白の 1 回の押しを足してある（`my_waveform.c` の `gl16_white_tick()`）。短め、強めの表にも、作ったあとに同じものを足す。

### 4.2 強め

- 広いグレーと黒に、前のページが少し残るのを減らすための表。伸びるのは、消去のすぐあとに目的の端（白が行き先なら白、ほかは黒）へ続けて押す部分を持つ遷移だけ。書き換えは 4 相ぶん（約 47 ms）長い（GC16、GL16 とも 52 相。PC のテスト `waveform_stretch_test` が確かめる）。
- 作り方（`my_waveform_stretch.c` の `my_waveform_stretch()`）：表の遷移の 1 つ 1 つを［休み］［消去］［押し］［グレーの尾］［保持］に分けて読み、押しの部分を 4 相伸ばして、終わりをそろえ直す（グレーの尾の位置は変わらない）。何もしない遷移（GL16 の白 → 白）は、何もしないまま。
- ページは標準と同じ 16 段で作る。失敗からの回復と、全画面の描き直しの GC16 は、標準の表のまま。

### 4.3 選び方の目安

- 短い波形ほど速いが、同じ場所が何度も同じ値で書かれる画面（文字のページ）では、残像が目立つ。EPUB のページは、設定によらず標準で書き換える（`epub-ja.md` の 7.6）。
- 8階調は、グラデーションの多いページでは品質が下がる。

## 5. 書き換えの流れ

`ShowFrame(frame, update_ms, refresh, waveforms)`：

1. `frame` があれば、前のバッファーに写す（`nullptr` なら、前のバッファーに描いてあるものを出す）。
2. 波形を選ぶ（`PickWaveform()`）。
3. 画面の電源を入れる（`PanelPower_On()`。指が触れた時に入れてあれば、待ちは 0）。
4. 書き換える（`DrawRecovering()`：重い処理を待たせて、EPDiy の書き換えを呼ぶ。失敗したら 6. の手順）。
5. 画面の電源を切る（`PanelPower_Used()`）。
6. 相の時間を確かめる（8.）。波形を標準に戻す。

- `ShowArea(x, y, w, h, refresh, waveforms)` は、前のバッファーの縦の矩形だけを書き換える。流れは同じ。
- `ShowImage()` は、`RenderImage()` で前のバッファーに直接描いて `ShowFrame()` を呼ぶ。
- `LastPowerOnMs()` は、最後の書き換えが電源の立ち上げに使った時間。
- `MetalioEpd_Ready()` が偽（初期化できていない）なら、何もせず `false`。

### 5.1 EPDiy の中

- **差分の計算**（`render.c`）：前と後ろの行を比べて差分の行を作り、変わった行と列の印を付ける。1 行の処理は SIMD（`simd_interlace_4bpp()`）で、全部の行の処理を 1 回の `simd_run()` で `simd` のタスクに渡し、メインのタスクは終わるのを待つ（メインのタスクで PIE を使わないため。`page-pipeline-ja.md` の 13.）。
- **行の用意**：`epd_prep` のタスク 2 つ（コアごとに 1 つ、優先度 `configMAX_PRIORITIES - 1`、スタックは PSRAM の 4KB）が、相ごとに、差分の各行を波形の表に通して、パネルに送るバイト列（1 画素 2 ビット）にし、行の待ち行列に入れる。LCD_CAM がそこから取り出して送る。
- **相を進める**：メインのタスクが、相の始まりの時刻を合わせながら、相を 1 つずつ進める。
- 成功したら、前を後ろに写す。画面全体のときは DMA のコピー（`main/app/dma_copy`）、一部分のときは変わった行だけ。**DMA のコピーは、書き換えの前後にだけ行う**（書き換えの最中に並べて走らせると、書き換えが失敗する）。

### 5.2 行の用意が読む量を減らす

差分は PSRAM にあり、行の用意の時間の大半は、それを読む時間である（1 行 約 28 µs のうち、約 22 µs）。両方のコアの大部分を使うので、裏の処理が進まず、行の用意の余裕も小さい。そこで、読まなくてよい所を読まない（`output_common/lut_s31_fast.c`）。

- 書き換えの前に 1 回、差分の各行の 16 画素の組ごとに、2 つの印を付ける（`epd_lut_idle_bits()`）：「全部変わらない」「全部、白のまま」。印は内部 RAM に置く。
- 相の表が、変わらない画素を駆動しない相（ページ送りの GL16 など）では、1 つ目の印の組を、読まずに 0 のバイトにする。白 → 白だけを駆動しない相では、2 つ目の印の組を同じく扱う（`epd_lut_idle_kind()` が、表からどちらが使えるかを決める）。
- それ以外は、今までどおり表を通す。出るバイト列は、印を使わないときと同じ（PC のテスト `lut_test`）。
- 書き換えのたびに、印の付いた組の割合がログに出る（`update: N% of the 16-pixel groups unchanged, …`）。

## 6. 書き換えの失敗からの回復

書き換えは、行の用意が間に合わないと途中で失敗する（EPDiy のログ `line buffer underrun`）。失敗すると、パネルは描きかけのまま残り、EPDiy の「後ろ」は書き換えの前のまま、という食い違った状態になる。`page_view.cc` の `DrawRecovering()` が、次の順に回復する。

1. **同じ書き換えをもう一度行う。** 残りの変化が描かれる。
2. それも失敗したら、画面の電源を切って 0.2 秒待ち（裏の処理に時間を渡す。電源も入れたままにしない）、入れ直して、**画面全体・全画素の GC16**（標準の波形）を行う（`DrawClean()`）。最大 2 回。途中で止まった GC16 は画面が反転して見えるので、もう 1 回行う。
3. それも失敗したら、「パネルの状態が分からない」の印（`s_panel_unknown`）を立てる。**次の書き換えは、種類によらず、画面全体・全画素の GC16 にする。** 全画素を駆動するまで、変わる画素だけの書き換えでは、描きかけの絵が残るため。

- `ShowArea()` の失敗も同じ手順で回復する。
- 失敗の数は `viewer::g_update_failures`（起動からの合計）。数えるのは、最初の 1 回が失敗した書き換え。失敗のログには、そのとき裏で何をしていたか（`SetBackgroundStage()` が覚える段階の名前：`extract`、`decode`、`trim`、`resize`、`sharpen`、`quantize/layout`、`store read`、`store write`。何もなければ `idle`）が出る。
- わざと失敗させて回復を確かめるビルドがある（`-DCIP_FAULT=K`。`development-ja.md` の 2.3）。

## 7. PSRAM の取り合い（psram_gate）

書き換えの間、行の用意は PSRAM から差分を読み続ける（約 68MB/s。PSRAM の速さは約 100MB/s）。裏の処理が PSRAM を全力で使うと、行の用意が間に合わず、6. の失敗になる。`main/app/psram_gate` が、両者を分ける。

| 側 | 関数 | 誰が |
|---|---|---|
| 重い処理 | `PsramGate_HeavyBegin()`／`HeavyEnd()`、`PsramGateScope` | 縮小の行のまとまり（8 行ごと、2 つのタスクとも）、PPA の縮小、大きな PSRAM のコピー（64KB ごと）、EPUB の組版とページを描く処理 |
| 止める側 | `PsramGate_HoldBegin()`／`HoldEnd()` | 書き換え 1 回ごと（`page_view.cc` の `UpdateHold`） |

- 止めている間、重い処理は `HeavyBegin()` で待つ。止める側は、すでに動いている重い処理が終わるのを待ってから進む（行のまとまりは約 1 ms、PPA の縮小は数十 ms）。重い処理どうしは一緒に動ける。
- 縮小の行のまとまりは、`page_image::g_rowChunkBegin`／`g_rowChunkEnd` に掛ける（`UpdateHold` が最初の 1 回に設定する）。
- **止めている間に、先読みのタスクの終わりを待たない**（先読みが重い処理の入口で待っていると、互いに待ち続ける）。
- 重い処理は、区切りを短くする（1 回が長いと、書き換えの始まりがそのぶん遅れる）。
- 新しく PSRAM を全力で使う処理（大きなコピー、ハードウェアの転送）を足すときは、重い処理として包み、裏でページを作りながらめくる測定で、失敗が出ないことを確かめる。
- EPUB の組版も、ページの区切りごとに重い処理を終えて始め直すので、書き換えの間は待つ（`epub-ja.md` の 7.5）。

## 8. 相の時間

- 相は約 11.8 ms ごとに進む。相の始まりが遅れると、パネルは前の相の電圧を長く受け続け、階調が狂う（EPDiy はエラーを出さない）。
- 相を進めるのはメインのタスクなので、**メインのタスクが CPU を取れることが条件**になる：優先度は 2（補助のタスクより上）、PIE を使わない（コア 1 に固定されないため）。`overview-ja.md` の 2.1。
- `ShowFrame()`／`ShowArea()` は、書き換えのあとに相の間隔を確かめ（`epd_lcd_get_timing()`）、いちばん長い間隔が 20 ms 以上なら、警告 `late waveform phase: period avg … min … max … us (core …)` を出す。この警告が出たら、メインのタスクを遅らせるものを探す。

## 9. 画面の電源

`main/app/panel_power`。TPS65185 の電源（正負の駆動電圧と VCOM）を入切する。メインのタスクだけが呼ぶ。

### 9.1 決まり

- **書き換えの間だけ入れる。** 書き換えが終わったら、すぐ切る（`PanelPower_Used()`）。電源を入れたまま止まった絵を出していると、VCOM がかかり続け、白い部分に前の絵が少しずつ染み出す。
- **切ってから 100 ms は入れ直さない**（`PANEL_POWER_MIN_OFF_MS`）。TPS65185 の電源を落とす手順が終わる前に入れ直すと、立ち上げに失敗する。`PanelPower_OnFrom()` は、足りない時間を待ってから入れる。
- 画面を止めて待つ所（ページができるのを待つ、など）では、先に切る。

### 9.2 立ち上げ

- 立ち上げは約 100 ms かかる（TPS65185 を起こす → 50 ms 待つ → 立ち上げの順番を書く → PWRUP → 50 ms 待つ → PWR_GOOD を待つ）。
- **待ちの長さを縮めない。** PWRUP のあとの待ちは、VCOM が落ち着く時間を兼ねているとみられる（PWR_GOOD は VCOM を見ていない）。縮めると、書き換えが起きない部分が少しずつ黒くなるなど、画面が崩れる。
- 立ち上げに失敗したら（PWR_GOOD が来ない）、ドライバーが電源を切って 100 ms 待ち、やり直す（やり直しは 3 回まで。ログ `TPS power-on retry N/3`）。それでも入らなければ再起動する（`esp_restart()`）。
- 立ち上げのたびに、切ってからの時間、かかった時間、やり直しの数を診断の記録に数える（`storage-ja.md` の 8.2 と 8.3）。

### 9.3 指が触れた時に先に入れる

- 指が触れた時に `PanelPower_Warm()` で電源を入れておき、ページ送りを約 0.1 秒縮める。
- 300 ms（`PANEL_POWER_WARM_MS`）のうちに書き換えが始まらなければ、`PanelPower_Tick()`（メインのループから呼ぶ）が切る。
- メインのタスクがページを待つ間（`comic_reader.cc` の `TakeWaiting()`）も同じ決まりで、300 ms を過ぎたら切ってから待つ。

### 9.4 関数

| 関数 | 動き |
|---|---|
| `PanelPower_On()`／`PanelPower_OnFrom(source)` | 入れる（入っていれば何もしない）。かかった時間（ms）を返す |
| `PanelPower_Warm()` | 触れた時の先入れ |
| `PanelPower_Used()` | 書き換えが終わった：切る |
| `PanelPower_Tick()` | 先入れのまま書き換えが無ければ切る |
| `PanelPower_Off()` | 今すぐ切る（電源オフ、USB ドライブ、スリープの前） |
| `PanelPower_IsOn()` | 入っているか |

## 10. VCOM

- VCOM は、パネルごとに合わせる基準の電圧。端末の値は、パネルの記録（BH1098 の中に保存されている値）で、読めなければ −1200 mV（`config.h` の `EPD_VCOM_MV`）。記録は、起動の最初の画面のあとに裏で読む（`power-ja.md` の 7.）。
- 端末の設定「画面の VCOM」（`device.txt` の `panelVcomMv`）で、端末の値のかわりに −1000〜−2000 mV（200 mV 刻み、6 通り）を選べる。初期値は「端末の値」（`settings-ja.md` の 2.3）。
- 使う値が変わるとき（起動時と設定を変えたときの `app_main.cc` の `ApplyVcomSetting()`、パネルの記録が読めたとき）は、画面の電源を切ってから `epd_set_vcom()` に渡す。次の書き換えから効く。
- 黒、暗いグレー、白の残像の出方が VCOM で変わる。合わない値で長く使うと焼き付きの元になりうるので、設定の画面に注意書きを出す。
- 使っている値と出どころ（パネルの記録／初期値／設定）は、「このデバイスについて」に出る（`system_info`）。

## 11. 残像の消去と描き直し

- 読書中のページ送りは、画質の設定「残像の消去」で決まる（`comic_reader.cc` の `NextRefresh()`）：毎ページ（いつも GC16）、5／10／20 ページごとに GC16（その間は GL16）、しない（いつも GL16）。本を開いたとき、画質の設定を変えたとき、今のページの描き直し（`ReaderRedraw()`）は GC16。
- EPUB は、GL16 で送り、10 回に 1 回 GC16（`epub-ja.md` の 7.6）。
- 本棚、ホームなどの画面は、入ったときに GC16、その中の動き（ページ切替、パネル）は GL16 か、一部分の書き換え。
- ボタンの役割「描き直し」は今の画面を描き直し、「全画面の描き直し」は `ShowFullRefresh()`（全画素・標準の波形の GC16）。フロントライトのパネルにも、パネルを閉じて下の画面を GC16 で描き直すボタンがある。

## 12. フロントライト

`main/app/light`。純正のドライバー（`periph/frontlight.h` の `Frontlight`：冷と暖の 2 系統の LED、PWM）の上に、状態と保存を持つ。

- 状態：オン／オフ、明るさ（1〜100%。オフの間も値は残る）、暖かさ（0＝冷〜100＝暖）。初期値はオフ、40%、50%。
- `SetBrightness()` はライトをオンにする。`SetWarmth()` はオンにしない。
- 保存：SD の `/.cominkos-plus/light.bin`（8 バイト：`"CIPL"`、版、オン、明るさ、暖かさ）。変えてから 2 秒たったら書く（`light::Tick()`。スライダーを動かしている間に何度も書かない）。パネルを閉じたときは `SaveNow()`。USB ドライブの間は書かない。
- 起動のとき、端末の設定「起動時にライトを戻す」がオフなら、保存がオンでも消灯で始める（明るさと暖かさは残す）。
- フロントライトのパネル（上の端から下へのスワイプ）は `ui-ja.md` の 5.2。

## 13. 気をつけること

- 書き換えは `ShowFrame()`／`ShowArea()` を通す（1.）。
- 画面の電源を入れたまま待たせない。切ってから 100 ms は入れ直さない。立ち上げの待ちを縮めない（9.）。
- 画面全体をきれいにする書き換えは、全画素を駆動する（3.1）。`epd_hl_update_screen()` の GC16 では、変わらない白が駆動されない。
- メインのタスクを遅らせない：優先度 2 を保つ、メインのタスクで PIE を使わない、書き換えの間に PSRAM を全力で使う処理を走らせない（7.、8.）。
- 失敗のあとは、EPDiy の「後ろ」とパネルがずれている。回復は全画素の GC16 で行う（6.）。
- `display/` のファイルは純正からのもので、改行は CRLF。直すときは改行を保ち、変更点を `UPSTREAM.md` に書く。
- 波形を足すときは、白 → 白の扱い（4.1）と、動いている表を書き換えないこと（4.）を守る。

## 14. 関係するソース

- `main/viewer/page_view.h`、`page_view.cc`：`ShowFrame()`、`ShowArea()`、`ShowFullRefresh()`、`DrawRecovering()`、`PickWaveform()`、`Refresh`、`WaveformSet`
- `main/app/panel_power.*`、`main/app/psram_gate.*`、`main/app/dma_copy.*`
- `main/app/light.*`、`main/boards/metalio-e-ink4-plus/periph/frontlight.*`
- `main/app_main.cc`：`ApplyVcomSetting()`、`kMainTaskPriority`
- `main/boards/metalio-e-ink4-plus/display/`
  - `metalio_epd.*`、`epd_logical.h`：初期化、縦の座標
  - `highlevel.c`：バッファー、`epd_hl_update_screen()`、`epd_hl_update_screen_full()`、`epd_hl_update_area()`
  - `render.c`、`output_lcd/render_lcd.c`、`output_lcd/lcd_driver.c`：差分、行の用意、相、LCD_CAM
  - `output_common/lut_s31_fast.*`：行の変換と印
  - `waveforms/my_waveform.*`、`my_waveform_trim.*`、`my_waveform_stretch.*`：波形
  - `epd_board_metalio_eink4_plus.c`：TPS65185 の手順
- `main/boards/metalio-e-ink4-plus/config.h`：`EPD_VCOM_MV` など
- `components/simd/`：`simd_interlace_4bpp()`
- `test/host/`：`lut_test`、`waveform_stretch_test`
