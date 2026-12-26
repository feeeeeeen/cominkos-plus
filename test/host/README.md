# PC での画像処理の確認（MSVC）

ファームと同じソースで、CBZ から画面のバッファまでの処理を PC で動かして確かめる。実機がなくても、展開、縮小、16階調への変換、画面の向きへの並べ替えの誤りを見つけられる。

- 対象：`components/{page_image,progressive_jpeg,jpegdec,pngdec,miniz,libwebp}`、`main/viewer/{cbz_book,fb_blit}`
- ESP-IDF の関数（メモリ、ログ、時間、FreeRTOS）は `stubs/` の代わりを使う。補助のタスクは作れない扱いなので、すべて1つの流れで動く（実機では2コアで分担する部分がある）。
- PSRAM の容量は 32MB として扱う（`HOST_PSRAM_BYTES`）。

## リポジトリに入っていないもの

一部のテストと見本は、リポジトリに入っていないファイルを使う。動かすときは、自分で用意して置く。

- `image/sample/free/01.png`〜`03.png`：表紙やページに使う絵 3 枚（`make_free_cbz.py`、`shelf_prep_test`、`home_sample`、`reader_ui_sample` など）。自分で使ってよい絵を、この名前で置く。
- `sample/`：EPUB の見本を作るときの本（`epub_look_png.py`）。自分で用意した EPUB を置く。組版の確認だけなら、`tools/epub-check/` の確認用の EPUB が使える。
- `fonts/`：見本に使う書体（LINE Seed JP、Noto Sans JP など）。

これらを使わないテスト（スクリプトで作った本や図形だけで動くもの）は、そのまま動く。

## 使い方（PowerShell）

```powershell
test\host\build.cmd
$py = 'C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe'
& $py -I test\host\make_samples.py $env:TEMP\sample.cbz
test\host\build\page_view_cli.exe $env:TEMP\sample.cbz $env:TEMP none
```

- 3つ目の引数はディザ（`none`、`fs`、`atkinson`）。
- `settings_test.exe 作業用のフォルダー`：画質の設定（`settings.bin`、本ごとの上書き。項目を足す前の短いブロックも読める）と、端末の設定（`device.txt`：初期値、読み書き、手で書き換えた値、範囲外の値、知らないキー。画面の VCOM は mV で読み書きし、範囲外や刻みの間の値を丸めること）。波形の「強め」（値 3）の読み書き。ボタンの長押しとタッチボタンのダブルタップ：初期値が前の固定の動きと同じこと、13 個の役割、読み書き、範囲外、どの入力にも「設定」がないとき HOME の長押しに戻すこと。
- 確かめること：ページが自然順に並ぶ、画面に収まり縦横比が保たれる、階調が 0〜15、バッファを縦向きに読み戻すと変換後の画像と一致する、余白が白のまま、2コアの面積平均（`AreaParallel`）が1コアと同じ結果になる。
- `make_bench_jpegs.py` は、実機の測定版（`idf.py --preview -DCIP_BENCH=1 reconfigure build`、`main/app/bench.cc`）に埋め込む小さな JPEG（グレー、4:4:4、4:2:2、4:2:0）の `main/app/bench_jpegs.h` を作る。ハードウェアの JPEG デコーダーの出力の並びを、ソフトの結果と比べて確かめるためのもの。
- 出力：`page_NNN.pgm`（縦向き、読む人に見える形）と `page_NNN_native.pgm`（パネルの走査の向き）。
- `make_samples.py` は Pillow で図形を描いた画像だけで CBZ を作る（他人の画像は使わない）。WebP は、非可逆（拡大／展開しながら 1/2）、可逆、透明あり（下半分が白になるのが正しい）の4枚。
- PC では WebP の補助のタスクが作れないので「WebP worker task not made: one core」と出るが、正しい（1つの流れで展開する）。

- `quantize_test.exe`：誤差拡散（Floyd-Steinberg）の 16階調化を、書き直す前の素直な処理（テストの中に残してある）と 1 画素ずつ比べる。大きさ、階調の数、絵柄、コントラストを変えた 576 通り。あわせて、余白を探す処理（`findMargins`）を、ハードの JPEG の出力と同じ並びのデータの上で動かして、`trimMargins` と比べる（72 通り）。同じ 72 通りで、絵を 1 回だけ読む今の `findMargins` と、3 回読む前の版（`findMarginsThreePass`）の範囲も比べ、ずれた件数と最大のずれを出す（作りの上では数画素ずれうる。今のところ 0 件）。最後に、自動レベルと全体の濃さ（29 項目）：ページの黒と白の測り方（`measureLevels`：山のあるページ、山のないページ、線だけのページ）、曲線が下がらないこと、黒と白が両端に合うこと、インクが段 0 のままで暗いトーンの段が残ること、全体の濃さで両端が動かず段階ごとに濃くなること、自動レベルなしのときコントラストの表が変わらないこと。
- `lut_test.exe`：画面の書き換えの行の変換（`main/boards/metalio-e-ink4-plus/display/output_common/lut_s31_fast.c`）。読まなくてよい組の印を使う変換を、素直な変換と 1 バイトずつ比べる（表 4 種類、幅 8 種類、行の中身 6 種類の 1,536 通り）。
- `waveform_stretch_test.exe`：表を伸ばす処理（`main/boards/metalio-e-ink4-plus/display/waveforms/my_waveform_stretch.c`。波形「強め」と残像の調査版 `-DCIP_GHOST=1` が使う）。純正の GC16 と GL16 の表で、伸ばさない指定（0／0）で表がそのまま戻ること、消去と黒押しを +2／+4 したとき、各組の消去の列と押しの列がちょうどその分だけ伸び、後ろの灰色の部分と最後の保持が変わらず、すべての組が同じ相で終わることを確かめる。続けて、ファームと同じ `my_waveform.c` を C として組み（ESP-IDF の代わりは `stubs_c/`）、`my_waveform_init()` が作る表を見る：標準の GC16／GL16 が純正どおり（GL16 は白 → 白の 1 回の押しを足したもの）、「強め」（`my_waveform_strong()`）の GC16 と GL16 が黒押し +4 の 52 相で、GL16 の白 → 白は 1 回だけ（終わりからの位置は標準と同じ）、DU は標準と同じ。引数に `show` を付けると、組ごとの並び（`.` 休み、`B` 黒へ、`W` 白へ）を出す。
- `components/simd` は、PC では C 版だけが動く。PIE の版は、実機の測定版（`-DCIP_BENCH=2`、`main/app/bench.cc` の `SimdCheck`）で C 版と比べる。

## 本棚の部品（`shelf_test.exe`）

`main/shelf/{library,thumbs,last_book}` を、ページの処理の流れと一緒に PC で動かす。次の起動で開く本の記録（`main/app/resume_book`）も。

```powershell
test\host\build\shelf_test.exe $env:TEMP\shelf_work $env:TEMP\sample.cbz
```

- 並び順（`ShelfNameLess()`）：本は題名の順、同じ題名はファイル名の順、フォルダーは名前の順、全角の数字も数として比べること。書籍の一覧（`ListEpubFolder()`）はファイル名の順のままのこと。日本語のファイル名を作るので、UTF-8 の manifest 付きでビルドする（`build.cmd`）。
- 1つ目の引数は作業用のフォルダー（空の状態から始める。中に小さな本棚とサムネイルのフォルダーを作る）。2つ目は `make_samples.py` で作った CBZ（`make_free_cbz.py` の `free_01.cbz` でもよい）。
- サムネイルの 16 個のフォルダ（`docs/shelf-ja.md`）：前の形（`thumbs/` の直下）のサムネイルを、移す前は古い場所から読めること、`MigrateThumbs()` が移すこと（読める中身が同じ、両方にあった時は両方を消す、書きかけを消す、印、2 回目は 0）。
- 本の題名（`BookTitle`：先頭の `[…]` `(…)` と全角の括弧、空白を外す。`docs/shelf-ja.md` の 3. の例など）と、最後に読んだ本の記録（`last_book`：書いて読み戻す、同じ本では書き直さない、`FolderContains`、キャッシュの削除で消えない）も確かめる。次の起動で開く本（`resume_book`）：書いて取り出すと消える、2 回目は何もない、空のファイルも消す、空や複数行のパスは書かない、しおりの記録に触れない。フォルダのサムネイルに選んだ本の記録（`folder_cover`）：選ぶ、選び方の順（記録が先、下のフォルダの記録も拾う、サムネイルを作れない・なくなった本は自動）、入れ替え、自動に戻す、なくなった本の行を落とす、500 行の上限。スリープ画面の表紙（`sleep_cover`）：書いて読み戻す、別の本で上書き、大きさ違い・切れた・長い・印違いのファイルは使わない、消す。
- 確かめること：フォルダーが先で自然順、`.` で始まる名前と本以外は出ない、フォルダーの表紙の選び方（並び順で中のフォルダーにも入る、作れない本は飛ばす）、サムネイルの作成と読み戻し、古いサムネイルの掃除（消えた本、同じ名前で差し替えた本、書きかけの `.tmp`。ほかのファイルは消さない）。
- 出力：作業用のフォルダーの `thumb.pgm`（サンプルのサムネイル）。
- POSIX の関数は `stubs/dirent.h`、`stubs/strings.h`、`stubs/posix_compat.h` の代わりを使う。データのフォルダーは `READER_DATA_DIR` を作業用のフォルダーの中に置き換えている。

## 画質パネルの途中の絵（`render_test.exe`）

```powershell
test\host\build\render_test.exe $env:TEMP\sample.cbz
```

- `main/viewer/page_render` を PC で動かす（`docs/ui-ja.md`）。見本の本の全ページ × 6 通りの始まりの設定 × 15 通りの変更（続けて変える）で、取っておいた絵から作った画面（`RenderFromMemo()`）が、最初から作った画面（`RenderImage()`）と 1 バイトも違わないこと。ディザ、位置、シャープ、8階調は縮小後の絵から、余白カットは本を読まずに作られること。パネルを開いたときに用意した絵（`PrepareMemo()`）から始めた場合と、用意を途中で打ち切った場合も。
- ハードの JPEG 展開と PPA は PC にないので、使えないときと同じ代わり（ファイルの中）で、ソフトの経路を確かめる。
- 横表示（`docs/page-pipeline-ja.md`）：始まりの設定に値 3 と 4、変更に横表示への切り替えを足した。あわせて、横にするページの判定、大きさ（1216×684 の枠いっぱい、縦横比）、まわりの白と真ん中、「画像の位置」が効かないこと、値 3 の縦長のページが縦のままであること。本は `image/sample/free/` の絵だけから作る：

```powershell
$py = 'C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe'
& $py -I test\host\make_landscape_book.py $env:TEMP\landscape.cbz
test\host\build\render_test.exe $env:TEMP\landscape.cbz
```

- `render_test.exe 本 --hashes`：見開き分割 0〜2 の画面のハッシュを 1 行ずつ出す。横表示を入れる前のソース（`git show` で取り出した `page_render`、`page_view.h`、`fb_blit`）で `-DRENDER_TEST_OLD` を付けて組んだものと出力を比べると、0〜2 の絵が前と同じか分かる。

## ホームの前後のページを先に描く（`home_prep_test.exe`）

- 引数なし（作業用のフォルダーは作らない。絵はパスから作る模様をメモリーから渡す）。`docs/home-ja.md`：25 冊・3 ページの履歴で、先に描いた絵をめくった時に使った画面と、別の `HomeView` がその場で描いた画面を 1 バイトずつ比べる（見出しが変わらないことも）。絵ができた、履歴を読み直した、`ForgetPictures()`、`DropPrepared()` のあとに古い絵を出さないこと。39 項目。

## ホームの画面の見本（`home_sample.exe`、`home_look_png.py`）

```powershell
& 'C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe' -I test\host\home_look_png.py
```

- 2026-11-28、`docs/home-ja.md` の段階 2（段階 3 からは、ファームの部品 `main/shelf/home_view` で描く。並びは採用した S2）。`build.cmd` のあとに実行する。表紙は `image/sample/free/` の 3 枚だけから作る（18 通りの切り抜き。200×280 のサムネイル、300×420 の大きい表紙、比べるための 100×140）。無ければ灰色の模様。`home_sample.exe` が 8 つの場面を描いて確かめ、`image/ui-sample/` に `home_look_*.png`（場面ごと、一覧 `home_look_sheet.png`、小さい表紙の比べ `home_look_thumbs_compare.png`）を作る。
- 確かめること：見出し、上の枠の中身（表紙、題名、フォルダ、ページ、バー、日時、「本棚で見る」）、下の枠（見出し、サムネイル、ページの点）が、画面の中にあり、重ならないこと（8 つの場面で）。部品の動き：当たり判定（上の枠＝開く、「本棚で見る」、見出しの「本棚」、下の枠の本）、選ぶ、ページ送り、一覧が変わったときの選択、本棚のいちばん上の本のフォルダ名、縮小と引き伸ばし。

## スリープ画面と電源オフの画面の見本（`sleep_screen_sample.exe`、`sleep_look_png.py`）

```powershell
& 'C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe' -I test\host\sleep_look_png.py
```

- 2026-11-28、`docs/ui-ja.md`。`build.cmd` のあとに実行する。`image/sample/free/` の 2 枚（AI エージェントが作った絵。`03.png` を明るい表紙、`01.png` の濃さを 35% にしたものを暗い表紙。画面いっぱいに切り抜く。**ほかの `image/sample/` の画像は使わない**）から表紙を作り、`sleep_screen_sample.exe` で画面を描き、`image/ui-sample/` に `sleep_look_*.png`（案ごとにスリープと電源オフを左右に並べた 1 枚、表紙の印の一覧 `sleep_look_badges_sheet.png`、絵の画面の一覧 `sleep_look_pictures_sheet.png`）を作る。表紙の絵が無ければ、灰色の模様。
- 確かめること：印がすべて画面の中にあること。B・C・D はスリープと電源オフの文字が、広いほうに合わせた同じ札に入ること。絵が画面の幅（684px）であること。絵の画面の文字と版が、画面の中にあり、絵にかからず、重ならないこと（P0〜P3、中央と上寄せ）。

## ライトスリープの取っておいた画面（`kept_screen_test.exe`）

```powershell
test\host\build\kept_screen_test.exe
```

- `main/app/kept_screen`（`docs/power-ja.md` の 3.3）。起きたときに取っておいた絵を出すか：取っておいたものがない、絵の CRC が違う、開き直す本が違う・ない、ページが本の外、分割されていない画像の後半、本棚を取っておいたのに開き直す本がある、ではどれも出さないこと。本を画面を書き換えずに開き直したあと：位置、前半／後半、絵の CRC がすべて同じときだけ、そのままにすること（ほかは描き直す）。

## 変換データの保存（`store_test.exe`）

```powershell
test\host\build\store_test.exe $env:TEMP\store_work
```

- `main/viewer/page_store` を PC で動かす（見開きの分割）。`stubs_store/` に fsync と CRC32 の代わり。画面 1 枚は 4KB にしてある。
- 分割が「なし」：保存のキーが前の式と同じこと、1 ページ 1 つの表、後半はないこと、開き直しても残ること。分割あり：キーが別、表が 1 ページ 2 つ、分けない画像の印、両方の半分の読み書き、開き直し、壊れた後半は使わないこと、分割を「なし」に戻すと 1 ページ 1 つの表で作り直すこと。

## 並べ替え（`blit_test.exe`）

```powershell
test\host\build\blit_test.exe
```

- `main/viewer/fb_blit` の並べ替えを、前の素直な形（`blit_reference.inc`）と比べる。大きさ、位置（中央／上／下）、8階調の表、コントラストを変えた 300 通りで、`BlitLevels` と `ComposePage`（白で埋める処理と16階調化を一緒に）が全く同じ画面になることを確かめる。

## UI フォント（`ui_font_test.exe`、`ui_font_collect_test.py`、`ui_font_sample.exe`）

```powershell
test\host\build\ui_font_test.exe test\host\build\ui_font\ui_font_large.txt test\host\build\ui_font\ui_font_largeBold.txt
& 'C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe' -I test\host\ui_font_collect_test.py
test\host\build\ui_font_sample.exe test\host\build\ui_font_sample.pgm
```

- `build.cmd` が `components/ui_font/gen_ui_font.py` で、今のソースから大（32px の行、Regular と Bold）と小（24px の行）の表を `build\ui_font\` に作り、`ui_font.cc` と一緒に組む。フォントと引数はファームのビルド（`components/ui_font/CMakeLists.txt`）と同じ。Pillow が要るので ESP-IDF の Python を使う。
- `ui_font_test.exe`：表の形（並び、字形の詰め方、行からのはみ出しの大きさ）、`Advance`／`Lookup` が表と合うこと、よく使う字（`あ 本 g j y W 0` など）の墨が行に収まること（大は Regular と Bold の両方）、英字の幅が字ごとに違うこと、Bold が同じ字を持ち同じ送り幅であること、小の Bold は Regular になること、`TextWidth`、LINE Seed JP に無い字（`▶ ◀`）が BIZ UDゴシックで埋まっていること、大に無い字が小の字形で基準線を合わせて描かれること（ログは 1 回だけ）、どちらにも無い字の幅。引数に `ui_font_large.txt`（と `ui_font_largeBold.txt`）を渡すと、集めた字がすべてあることも確かめる。
- `ui_font_collect_test.py`：文字列リテラルの集め方。コメント、文字のリテラル、`#include` は飛ばす。ログや確認のマクロ（`ESP_LOGx`、`ESP_RETURN_ON_*` など）の中は集めない。`u8"…"`、`\u` のエスケープ、生の文字列、`1'000` を正しく扱う。ファームのソースで、UI の文言が集まり、純正のドライバーのログだけにある字が入らないこと。
- `ui_font_sample.exe 出力.pgm`：主な文言（「本棚」「設定」「画質の共通設定」など）、数字、題名の例を、大・大 Bold・小で、ファームと同じ `main/ui/canvas.cc` で 684×1216 の 16 階調に描く。行の範囲を薄い灰色の帯で、基準線を左端の印で示す。下に、サムネイルのない本の題名の折り返しの例。

## 描画の部品（`canvas_test.exe`）

```powershell
test\host\build\canvas_test.exe test\host\build\canvas_sample.pgm
```

- `main/ui/canvas` の角丸の四角（塗りと枠）、円（塗りと枠）、多角形、1bit の絵（`main/ui/icons.h`）を、ファームと同じ 16 階調の画面で描いて確かめる（30 項目）：半径 0 が `FillRect`／`StrokeRect` と同じ、角の外が白く中が黒い、縁に中間の濃さがある、上下左右の対称、面積が理論値の 1〜2% 以内、枠の太さと、枠の中が変わらないこと、しおりの V の切れ込み、点が 3 つ未満なら何も描かない、絵のビットの位置と数。
- 引数に出力の `.pgm` を渡すと、部品を並べた見本（スイッチ、ラジオ、ページの点、山形、ボタン、影付きのポップアップ、しおり、フォルダの形を実寸で、角と斜めの辺を 5 倍で）を描く。

## 本棚の見本（`shelf_sample.exe`）

```powershell
test\host\build\shelf_sample.exe $env:TEMP\shelf_sample_work $env:TEMP\sample.cbz test\host\build\shelf_sample
```

- `main/shelf/shelf_view` を、ファームと同じフォントと `main/ui/canvas`、本物のサムネイルで描く。1 つ目の引数の作業用のフォルダーは空から始め、小さな本棚（サムネイルのある本とない本、長い題名、読んだ割合、フォルダー、2 階層下に最後に読んだ本）を作る。2 つ目は `make_samples.py` の CBZ。
- 出力：`<3 つ目の引数>_root1.pgm`（ルートの 1 ページ目：しおり、点）、`_root2.pgm`（2 ページ目）、`_sub.pgm`（下の階層：「←」の見出し、点なし）、`_header_clock.pgm`（見出しの時計）、`_menu.pgm`（本の長押しのメニュー、`main/ui/item_menu`）、`_slider.pgm`（ページのスライダー：左が 1 ページ目、ページの最初の名前）。
- 確かめること：タップの当たり（セル、題名、最後の行、点の帯はタイルでない、見出し）、点が出ること、見出しだけの描き直しが帯の外を変えないこと、1 ページなら点がないこと。ページの点：2 ページ以上で下の端から 64px がスライダー、1 ページでは反応しない、ページの最初の名前、ページへ飛ぶ。本のメニュー：項目がなければ開かない、真ん中に題名と行、題名の行は何もしない、項目を選ぶと閉じる、外のタップで閉じる。
- 日本語のファイル名を Windows の `fopen`／`opendir` で扱うため、UTF-8 のマニフェスト（`utf8.manifest`）を付けて組む。

## 本棚の前後のページを先に描く（`shelf_prep_test.exe`）

```powershell
$py = 'C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe'
& $py -I test\host\make_free_cbz.py $env:TEMP\free_cbz
test\host\build\shelf_prep_test.exe $env:TEMP\shelf_prep_work $env:TEMP\free_cbz
```

- `make_free_cbz.py` は `image/sample/free/` の 3 枚から、1 ページの CBZ を 3 冊作る（`free_01.cbz`〜）。
- `main/shelf/shelf_view` の先に描く仕組み（`docs/shelf-ja.md`）：2 つのフォルダと 30 冊、4 ページの本棚で、先に描いた絵をめくった時に使った画面と、別の `ShelfView` がその場で描いた画面を 1 バイトずつ比べる（次へ、前へ、最後のページ、途中まで描いた絵、見出しが変わったあと、スライダーで隣へ）。サムネイルができた、しおりと読んだ位置が変わった、別のフォルダを読んだ、`ForgetCovers()`、`DropPrepared()` のあとに古い絵を出さないこと。窓（めくった向きに 2 ページ、反対側に 1 ページ。資料の 8.）：描く順、めくったあとも窓に残るページを持つこと、続けてめくっても 2 つ先まで使えること、仕事の数え方（`ShelfView::Times`）。75 項目。
- `shelf_sample.exe` と同じく UTF-8 のマニフェストを付けて組む。

## 設定の画面の見本（`settings_sample.exe`）

```powershell
test\host\build\settings_sample.exe test\host\build\settings_sample
```

- `main/ui/settings_screen` を、ファームと同じフォントと `main/ui/canvas` で描く（端末の設定と画質の設定は初期値）。
- 出力：`<引数>_tab0.pgm`〜`_tab3.pgm`（各タブ。操作の 2 ページ目は `_tab2p2.pgm`）、`_quality.pgm`（画質の共通設定）、`_choices.pgm`、`_double.pgm`（ダブルタップの 13 個の役割と注意の 1 行）、`_folders.pgm`、`_confirm.pgm`、`_info.pgm`（ポップアップ）、`_datetime.pgm`（時計を合わせるポップアップ）、`_tab3_unset.pgm`／`_tab3_set.pgm`（「日付と時刻」の行の値）。
- 確かめること：すべての行と見出しがどこかのページに載ること、見出しがページの最後に来ないこと、行が一覧の範囲（y=144〜1208）に収まること、見出しのタップで何も起きないこと、オン／オフの行のタップで値が変わること、タブのタップ、上下のスワイプでのページ送り、画質の共通設定への出入り、ポップアップの開閉。「電源」の 2 項目がシステムのタブにあること、ダブルタップのポップアップが画面に収まり、題が「画面下の PREV のダブルタップ」の形で、13 番目が「スリープ」であること。

## USB ドライブの画面（`usb_screen_sample.exe`）

`main/ui/usb_screen`（状態ごとの画面）と `main/app/usb_exit_hint`（終わり方の文言を、ボタンの割り当てから作る）。文言の確かめと、状態ごとの見本（`<出力>_usb_<状態>.pgm`）。

```
test\host\build\usb_screen_sample.exe test\host\build\usb
```

## 読書中の部品の見本（`reader_ui_sample.exe`：画質パネル、スライダー、フロントライト、ステータスバー）

```powershell
test\host\build\reader_ui_sample.exe test\host\build\reader_ui
```

- `main/ui/quality_panel`（画質パネル）と `main/ui/page_slider`（ページ送りのスライダー）を、ファームと同じフォントと `main/ui/canvas` で、仮のページの絵の上に重ねて画面全体（684×1216）で描く。
- 出力：`<引数>_panel_common.pgm`（共通設定）、`_panel_book.pgm`（本を開いて 1 項目だけ違う：太い枠と本のボタン）、`_panel_chips_many.pgm`（全体の濃さ：7 つの値）、`_panel_chips_long.pgm`（残像の消去：長い値）、`_slider_first.pgm`／`_slider_middle.pgm`／`_slider_last.pgm`、`_zoom.pgm`（つまみ、タイルの角（3px と 1px）、ボタンの角、今の値の札の角を 8 倍に拡大）。
- 確かめること：パネルの高さ（約 230px 以下、画面の下の端）と、値を選ぶ状態でも同じ高さ、タイルと札がパネルの中で重ならない、すべての名前と値がタイルに左右 4px あけて入る、タップの動き（タイル → 札、別の値で変更、今の値でタイルへ、見出しで戻る、外で閉じる、本のボタンは本の値がないとき何もしない、×）、スライダーの帯の高さ（144px）と、ページの対応が前と同じこと（右端で 1、左端で最後、中央で 120 中 61）。
- フロントライトのパネルとステータスバー（2026-11-23 に足した）：`_light_on.pgm`（オン、明るさ 40%、暖かさ 60%）、`_light_off_charging.pgm`（オフ、暖かさ 0%、充電中 100%）、`_light_100.pgm`（両方 100%）、`_light_min.pgm`（明るさ 1%、暖かさ 0%、電池の値がわからない）、`_status_bottom_all.pgm`（下、全部の項目、長い題名）、`_status_top_charging.pgm`（上、太いバー、充電中）、`_status_bottom_some.pgm`（下、ページ数と電池だけ、バーなし）、`_slider_shelf.pgm`（本棚のスライダー：左が 1 ページ目、数字の横に名前）、`_sleep_cover.pgm`（表紙のスリープ画面の札「スリープ中」）、`_poweroff_cover.pgm`（表紙の電源オフの画面の札「電源オフ」）、`_zoom_light.pgm`（太陽のオンとオフ、更新の絵、ボタンの角、カプセルの端（黒と灰色）と値の境目、ステータスバーの電池を 5 倍に拡大）。ライトの制御（`main/app/light.cc`）は、値だけを持つ代わりを使う。
- フロントライトで確かめること：高さ（340px 以下、画面の上の端）、値の行がパネルの中、－ と ＋ の 1 ずつの変化と長押しの繰り返し（0.45 秒後から）、当たりの帯がボタンの行の上 8px まで（前と同じ）、カプセルの左右の端で 1% と 100%、中央で 50%、太陽でオフ、更新の絵で閉じて描き直し、パネルの下で閉じる。ステータスバーで確かめること：帯の高さ（文字の行 32px ＋ バー）。

## EPUB（段階 E0、`epub_test.exe`、`epub_sample.exe`、`epub_look_png.py`）

2026-11-28、`docs/epub-ja.md` の段階 E0。`components/{epub,expat,text_font}` を PC で動かす。`build.cmd` の最後に `build_epub.cmd` を呼ぶ（単独でも回せる）。

- FreeType は、純正ファームの `reference/Metalio-E-INK4-Plus/managed_components/espressif__freetype/` のソースを、写さずにそのまま組む（`build\epub\freetype.lib`。一度作ったら作り直さない。作り直すときは消す）。モジュールの一覧は `freetype_config/`。
- 部品は C++17、例外なし（`/D_HAS_EXCEPTIONS=0`）で組む。

```powershell
test\host\build\epub_test.exe $env:TEMP components\ui_font\source\LINESeedJP_A_TTF_Rg.ttf components\ui_font\source\BIZUDGothic-Regular.ttf "?fonts\Noto_Sans_JP\static\NotoSansJP-Regular.ttf" "?fonts\Noto_Serif_JP\static\NotoSerifJP-Regular.ttf"
```

- `epub_test.exe`：作り物の文章の小さな EPUB（`epub_fixture.h`。miniz で作業用のフォルダーに書く）で確かめる。本の構成（題名、著者、言語、綴じの向き、読む順、目次、表紙、パスの解決）、CSS（子孫セレクター、詳細度、`@import`、`@media` とコメントを外す、長さ）、禁則（行頭・行末・分離禁止）、段落の組み方（行末そろえ、追い出し、ルビの割り付けと行をまたぐルビ）、章の組版（縦書きの文書の `padding-top` が字下げになる、見出しの大きさと後ろのアキ、縦中横、横倒し、`text-combine-upright`、`display:none`、中央そろえと太字、空行、挿絵のページ）、描画（縦用の字形の差し替えと、差し替えなしのときの回転・移動）、GSUB の読み込み（作った表：型 1 の形式 1・2、型 7、関係ない機能、壊れた表）。2 つ目からの引数のフォントを FreeType で開き、`vert` の表を確かめる（、。「」『』（）ー… に縦用の字形があること、字の箱の位置）。先頭に `?` を付けたパスは、ファイルが無ければ飛ばす（`fonts/` は git の管理外）。字の寸法の決まった代わりのフォントを使うので、位置は 1 画素まで決まる。
- `epub_sample.exe 本.epub 出力先 --font …`：ページを PGM に描く。使い方はソースの先頭。`--list`（ページごとの行・字・ルビ・見出し・挿絵）、`--stats`（フォントの寸法、`vert` の表、本で使う字のうち縦用の字形がある字、フォントに無い字）、`--dump N`（ページ N の行の位置）。本文は出さない（数と、無い字 1 字ずつだけ）。
- `epub_look_png.py`：`sample/` の本（自分で用意して置く。リポジトリには入っていない）から見本を作り、`image/ui-sample/` に `epub_look_<書体>_*.png` を書く。書体は LINE Seed JP と、`fonts/` にあれば Noto Sans JP と Noto Serif JP（Regular と Bold の静的なファイル）。書体ごとに、フォントに無い字も出す。書体を横に並べた比べは `epub_look_faces.png`。設定は 縦／横 × 28／34／40px、行送り 160／175／200%、余白 2 通り。ページは `--list` から選ぶ（初めの本文、ルビの多いページ、見出し、挿絵）。一覧 `epub_look_sheet.png`、大きさの比べ `epub_look_sizes.png`、ルビのある行の拡大 `epub_look_ruby.png`、字形の比べ `epub_look_glyphs.png`（作り物の本の字形の行を 40px で、`vert` を すべて／句読点だけ／なし の 3 通り、2 倍）。
- 2026-11-29（組版の残り、`docs/epub-ja.md`）：作り物の本に 3 章（傍点と上付き・下付き、外字と小さい画像と表、長いルビと句読点の多い段落）を足した（読む順は 8 つ）。`epub_test.exe` に傍点、上付き・下付き、ぶら下げ、長いルビ、1 字ぶんの画像、表、全章の行のはみ出しとルビの重なりの確かめを足した。`epub_sample.exe --list` に `marks`／`scripts`／`pictures`（語の数）を足し、小さい画像を端末と同じ形で展開する。`epub_look_png.py --typeset` は、この件の見本だけを `image/ui-sample/epub_typeset_*.png` に書く（作り物の章を 3 つの書体の縦と横、長いルビ、ぶら下げ、`sample/` の本の傍点と上付きのページ）。
- 2026-11-28（段階 E2）：`epub_test.exe` に、読んだ位置のファイル（`components/epub/position.*`）、ページの `first_char` と `PageForChar()`（文字の大きさを変えても同じ字のページ）、ページごとの呼び出しで組むのを止めること、時間の内訳、FreeType の読み込みのキャッシュと字のキャッシュの上限（小さい上限でも、ファイル全体を読んだときと送り幅と字の絵が同じこと）を足した。2 つ目の引数のフォントで確かめる。
- 2026-11-28（メモリーの直し、`docs/epub-ja.md`）：`epub_sample.exe` は C++ の `new` と、expat・miniz の確保（`epub::SetMemoryHooks()`）を数え、いちばん長い章が持つ量と、16 バイト以下の確保（実機の `malloc` が内部 RAM に置くもの）の数を出す。`--hash` で全ページを描いてフレームの CRC を出す。`epub_hash.ps1 出力.txt` は、3 冊と作り物の本を縦と横で描いた CRC を 1 つのファイルに書く（直す前と後のファイルが同じなら、ページは同じ）。
- 2026-11-28（段階 E3、`docs/epub-ja.md`）：`epub_test.exe` に、文字の設定（`components/epub/text_settings.*`。初期値の組み方の値が E2 と同じこと、読み書きと丸め）、書体のまとめ方（`components/text_font/font_catalog.*`。ファイル名からファミリーと太さ、太さの設定からのファイルの選び方）、本の中の割合と位置の行き来と章の番号（`components/epub/book_position.*`）、`id` の位置の記録、扉のページ（`p-titlepage`。1 ページで真ん中）を足した。作り物の本の読む順は 5 つ（扉を足した）。`epub_ui_test.exe [出力先]`（`build.cmd` で作る）：文字の設定のパネル（`main/ui/text_panel`。タイルと全項目の札がシートの中で重ならず、名前が入ること、太さの札の絞り込み、タップの動き）、目次（`main/ui/toc_list`。行が画面の中、タップで正しい項目）、スライダーの「目次」のボタン（帯の中、押しても動かし始めない）、ステータスバーの章の番号。出力先を渡すと PGM を書く。初期値のままなら、扉のページのほかは E2 と同じページが出る（`epub_hash.ps1` で照合）。

## EPUB の本棚とホーム（段階 E4、`epub_shelf_test.exe`）

```powershell
test\host\build\epub_shelf_test.exe $env:TEMP\epub_shelf_work $env:TEMP\epub_shelf_out
```

- 2026-11-28、`docs/epub-ja.md`。`build.cmd` で作る。1 つ目の引数は作業用のフォルダー（空の `.epub` を並べた本棚を作る）、2 つ目（省略可）に PGM を書く。題名は作り物だけ（本の本文は使わない）。
- 確かめること：索引（`main/shelf/epub_index`：行の読み書き、タブと改行の置き換え、壊れた行を飛ばす、大きさと時刻が同じときだけ使う、書いて読む、消す）、読んだ位置の割合と章（`components/epub/position`：前の形の行も読める、範囲外は捨てる、全部を読む）、役割「ホーム」の順番と起動時の画面（`main/app/screen_cycle.h`）、履歴の 2 つの種類（`main/shelf/recent_books`：本棚ごとのしおり）、書籍の一覧（`main/shelf/epub_shelf_view`：部品が画面と自分の行の中、重ならない、タップ、ページ、フォルダ、空の画面）、EPUB を混ぜたホーム（`main/shelf/home_view`：著者と章、「書籍」と「本棚」のボタン）、文字の表紙（`main/ui/text_cover`：自分の四角の外を塗らない）、大のフォント（これらの画面が大きく描く文言の字が、すべて大のフォントにあること）。
- `shelf_sample.exe` は本の絵（`main/ui/screen_icons`）、`home_sample.exe` は縮小（`main/shelf/packed_scale`。`home_view.cc` から移した）と文字の表紙も組む。

## ハードの JPEG 展開の判定とやり直し（`jpeg_room_test.exe`）

```powershell
test\host\build\jpeg_room_test.exe image\sample\free\01.png image\sample\free\02.png image\sample\free\03.png
```

- 2026-11-30、`docs/page-pipeline-ja.md`。`main/viewer/jpeg_room` の判定（大きい 4:4:4 のページがソフトに回る、ふつうの大きさはハードのまま、境目、`PpaScale()` が前の計算と同じ）と、`main/viewer/page_render` のやり直し（ハードの代わりの関数で「展開できて、そのあとメモリーが足りない」を作り、ソフトの経路と同じ画面になる、1 回だけ、キャンセルではしない、画質パネルの取り置き）。
- 画像は `image/sample/free/` のものだけを使う。

## 診断の記録（`diag_test.exe`）

`main/app/{diag_core,diag_ring}`（`docs/storage-ja.md`）。引数は作業用のフォルダー。

- D1：区切りの分け方、回数の表（足し方、ファイルの読み書き、版ごとの節、壊れたファイルは新しく始める、本体が無ければ `.tmp` を読む、CRLF）、やり直した回の 1 行の形、大きさの上限と `.1` の 1 世代。
- D2：ログの輪（古い行から消える、長い行を切る）、記録を始める行の判定（レベル、除く行の一覧、数字を除いた同じ行）、記録の前後の行、同じ行と近すぎる記録の扱い、時間で閉じる、眠る前に閉じる、写す前に消えた行。

## 画面の書き換えの間のボタンの押し（`key_events_test.exe`）

`main/app/key_events.h`（`docs/overview-ja.md`「画面の書き換えの間のボタンの押し」）。キーのタスクの記録（`Pending`）と、メインのループの読み方（`EdgesFor`、`Press`）を、`MainLoop()` と同じ順に組んで確かめる。引数はない。

- 止まっている間に押して離す → 短押しの役割 1 回（BOOT、長押しのない音量キー）。2 回や 4 回押しても 1 回。
- 止まっている間に長押しの時間を過ぎてから離す → 長押しの役割 1 回、短押しはしない。押したまま届けば、次のループで長押し。
- すぐ見えた押しと離し、押している間の長押し（前と同じ）。
- 押す → 離す → 押す は押したままで終わる。押したままの所に「離す → 押す（→ 離す）」が来た時の順。スリープでの消去（眠る前の押しを行わない、記録とループの状態のずれを直す）。

## 操作音（`key_sound_test.exe`）

`main/app/key_sound.*`（`docs/development-ja.md`）。7 つのボタン × 3 つの押し方 × 3 つの音色 × 3 つの大きさの全部の音を作って確かめる。引数はなくてよい。

- 長さ（短押し 40 ms、長押し 120 ms、ダブルタップ 100 ms）、後ろにはみ出さないこと。
- 始めと終わりの値が 0、鳴り始めがなめらか、最大の値がちょうどその大きさ（−30／−24／−18 dBFS）、32767 に届かない（割れない）。
- 短押しは後ろの 4 分の 1 が前の 4 分の 1 より十分小さい（消えていく）。ダブルタップは 2 つの音の間が無音。
- 高さ：正弦波の 40 ms の中の、上向きに 0 をまたぐ回数がボタンの高さどおりで、案の低い順（電源、PREV、音量－、NEXT、HOME、音量＋、BOOT）に増えること。長押しの 2 つ目の音が 1 つ目より高いこと。
- 21 個をまとめた表（`Fill()`）の並びと長さ。

引数にフォルダーを付けると、大（−18 dBFS）の全部の音を WAV で書き出す（PC で聞く用。端末のスピーカーとは鳴り方が違う）。

