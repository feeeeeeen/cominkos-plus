# ハードウェア

Metalio E-INK 4 Plus の部品、ピン、バス、画面の電源、VCOM、領域表とビルドの設定、純正ファームから残したドライバーをまとめる。値は基板の定義（`main/boards/metalio-e-ink4-plus/config.h`）とビルドの設定のもの。画面の駆動と波形は `display-ja.md` の 1.〜5.、電源の状態は `power-ja.md` の 1.、純正ファームから取り込んだファイルと変えた点の一覧は `UPSTREAM.md` にある。

## 1. 部品

| 役目 | 部品 | つなぎ方 | 本ファームでの扱い |
|---|---|---|---|
| CPU | ESP32-S31（RISC-V、2 コア、320 MHz） | — | ESP-IDF 6.1 のプレビューのターゲット |
| フラッシュ | 16MB | DIO、80 MHz | 領域表は 6. |
| PSRAM | Octal、200 MHz | — | フレームバッファー、先読み、ページの作業用など |
| 画面 | E0470A14-AF（4.7 インチ、1216×684、16 階調） | パラレル 8 ビット。制御チップなし | CPU が LCD_CAM と RMT で直接駆動する（EPDiy をもとにしたドライバー）。UI は縦長の 684×1216 |
| 画面の電源 | TPS65185 | I²C 0x68、エキスパンダーの線 | 4. |
| タッチ | FT6336U | I²C 0x38、INT＝GPIO5 | 画面と、画面下のタッチボタン（3.3） |
| エキスパンダー | TCA9555（16 本） | I²C、INT＝GPIO2 | 3.1 |
| 残量計 | BQ27220 | I²C 0x55 | `power-ja.md` の 6. |
| 充電 IC | CX25601N | I²C 0x6B | 純正のドライバーのまま。電池の保護で電源オフを求める |
| RTC | PCF8563 | I²C 0x51 | 時計（`settings-ja.md` の 4.） |
| 加速度センサー | SC7A20H | I²C 0x19（または 0x18）、INT はエキスパンダーの INT と共有 | 初期化と、スリープの前に INT の線を放させるだけ。機能には使っていない |
| フロントライト | 寒色と暖色の LED | PWM 2 本（GPIO6、GPIO7） | LEDC、10 ビット（`display-ja.md` の 12.） |
| 振動モーター | — | エキスパンダーの P0.3 | 操作の振動（1 回 50 ms） |
| SD | microSD | SDMMC の 4-bit | `storage-ja.md` の 5. |
| USB | S31 の USB（High Speed） | アナログスイッチ（GPIO36）で経路を切り替え | USB のシリアル（ログと書き込み）、USB ドライブ（TinyUSB の MSC） |
| Bluetooth 音声チップ | BH1098 | UART1、I²S | VCOM の記録の読み出しだけ（5.）。音は試験版だけ |
| アンプとスピーカー | NS4150 | エキスパンダーの P0.4 | 通常版では切ったまま（`development-ja.md` の 5.） |
| カメラ、4G モデム | — | ピンの定義だけ | 使わない。電源は入れない |

- 対応しているのは、画面の電源が TPS65185、残量計が BQ27220 の基板だけ。画面の電源が SY7636A、残量計が CX2271 の基板もあるが、本ファームは見分けない：SY7636A の基板では、TPS65185 が見つからずに画面の電源の立ち上げをやり直し、再起動する。CX2271 の基板では残量が読めない。

- 無線（Wi-Fi、Bluetooth）は、機能としては使っていない。
- 書き換えは、温度を決まった値（25℃）として行う。波形の温度の区分は 1 つだけ（0〜50℃）で、温度による切り替えはしていない。TPS65185 のサーミスターの入力と残量計の温度を読む関数はあるが、使うのは調査用のビルドだけ（`development-ja.md` の 2.4）。


## 2. ピン

### 2.1 画面

| 信号 | GPIO | 備考 |
|---|---|---|
| D0〜D7 | 8〜15 | データ |
| XCL | 16 | ソース側のクロック |
| XLE | 17 | ラッチ |
| XOE | 18 | 出力の有効 |
| XSTL | 4 | ソース側の開始 |
| MODE | 19 | ゲート側のモード |
| CKV | 40 | ゲート側のクロック（RMT で出す） |
| SPV | 35 | ゲート側の開始 |
| BORDER | 37 | 縁 |

- **XSTL、MODE、アナログスイッチ、RTC の INT のピンは、基板の版で違う。**`config.h` の値は、いまの版の基板のもの。古い版の基板に書き込むときは、ここを合わせる。

### 2.2 バスと周辺

| 役目 | GPIO |
|---|---|
| I²C（SDA／SCL） | 0／1（`I2C_NUM_1`、100 kHz。3. の部品が全部つながる） |
| エキスパンダーの INT | 2（加速度センサーの INT と共有。スリープからの起床に使う） |
| タッチの INT | 5 |
| フロントライト（寒色／暖色） | 6／7 |
| SDMMC（CLK／CMD／D0〜D3） | 24／25／20〜23 |
| アナログスイッチ（USB の経路） | 36 |
| BH1098 の UART（TX／RX） | 39／38（115200 bps） |
| I²S（BCLK／WS／DOUT／DIN） | 42／43／44／45（16 kHz。試験版だけ） |
| BOOT ボタン | 61 |
| コンソール | UART0、115200 bps。USB のシリアルにも出す |

## 3. エキスパンダーと入力

### 3.1 TCA9555 の線

| 線 | 向き | 役目 |
|---|---|---|
| P0.0 | 出力 | TPS65185 の VCOM_CTRL |
| P0.1 | 出力 | TPS65185 の PWRUP |
| P0.2 | 出力 | TPS65185 の WAKEUP |
| P0.3 | 出力 | 振動モーター（High で回る） |
| P0.4 | 出力 | アンプの有効（High で入る） |
| P0.5 | 出力 | 画面まわり（とカメラ）の電源。スリープの間は切る |
| P0.7 | 入力 | TPS65185 の PWR_GOOD |
| P1.0 | 入力 | 音量＋ |
| P1.1 | 入力 | 音量－ |
| P1.2 | 出力 | タッチのリセット（4G、カメラのリセットと共有） |
| P1.3 | 出力 | 電源を切るパルス |
| P1.4 | 出力 | 4G、Bluetooth 音声チップ、アンプの共通の電源 |
| P1.6 | 入力 | RTC の INT |
| P1.7 | 入力 | 電源ボタン |

- エキスパンダーの入力が変わると、INT（GPIO2）が Low になる。キーのタスクがこれを見て読む。
- **スリープの間は、電源ボタンだけが INT を動かすようにする**（音量キーを出力にする）。INT が Low のまま眠ると、すぐ起きる（`power-ja.md` の 3.2）。
- P1.4 を切ると、BH1098 の電源も落ちる。入れ直すとき、純正の手順は、残りの電気を抜くために振動モーターを 3 秒回す（`power-ja.md` の 7.）。

### 3.2 物理のボタン

| ボタン | つなぎ先 | 備考 |
|---|---|---|
| BOOT | GPIO61 | 起動のモードの選択と兼用 |
| 音量＋／音量－ | エキスパンダーの P1.0／P1.1 | |
| 電源 | エキスパンダーの P1.7 | 3 秒の長押しは、キーのタスクが見る（`POWER_LONG_PRESS_MS`） |

- 電源オフは、P1.3 にパルスを送って行う（100 ms ずつの High／Low を 15 回。切れるまで繰り返す）。
- 押したことの記録（書き換えの間の取りこぼしを防ぐ仕組み）は `ui-ja.md` の 9.3、
役割の割り当ては `settings-ja.md` の 2.4。

### 3.3 画面下のタッチボタン

- 画面の下の枠にある HOME／PREV／NEXT は、ボタンではなく、**タッチの座標**で判定する。
- タッチの生の座標で、Y＝1600 の近く、X＝100（HOME）、200（PREV）、300（NEXT）の近く（`TOUCH_VK_*`）。アプリは、前後 50 の範囲を当たりとする（`app_main.cc` の `HitBezelKey()`）。
- タッチのチップのファームは書き換えない（純正の書き換えの機能は取り除いてある。`UPSTREAM.md` を参照）。

## 4. 画面の電源

- 画面の高い電圧（ソース、ゲート、VCOM）は TPS65185 が作る。画面を書き換えるときだけ入れ、終わったら切る（`display-ja.md` の 9.）。
- 立ち上げの手順（`display/epd_board_metalio_eink4_plus.c`。レジスターの読み書きは `bus/tps65185.c`）：PWRUP を Low にして WAKEUP を High → 50 ms 待つ → IC が応答するか確かめる → 立ち上げの順番のレジスターを書く → PWRUP と VCOM_CTRL を High → 50 ms 待つ → PWR_GOOD（P0.7）を待つ（200 ms まで）→ 有効にするレジスターと VCOM の値を書く → 電源の状態のレジスターの値が 0xFA（全部の電圧がそろった）になるのを待つ → パネルへの出力を有効にする。
- 失敗したら、切って 100 ms 待ってからやり直す（3 回まで）。それでも入らなければ再起動する。やり直しは診断の記録に残る（どの段で失敗したかも。`storage-ja.md` の 8.3）。
- **立ち上げの待ちを縮めない。**待ちの時間は、VCOM が落ち着く時間を兼ねている。縮めると、書き換えが起きない部分が少しずつ黒くなるなど、画面が崩れる。
- **電源を入れたまま待たせない。**入れたままにすると、絵が染み出す。切ってから 100 ms は入れ直さない。
- スリープの間は、TPS65185 を眠らせ、画面のバスの端子を Low で保持する。

## 5. VCOM

- パネルごとの VCOM の値は、BH1098 の中の記録（データ番号 470）にある。**この記録が読めれば、その値を使う。**
- 読めなければ、基板の初期値（`config.h` の `EPD_VCOM_MV`）を使う。
- どちらの場合も、設定「画面の VCOM」で選んだ値があれば、それを使う（`settings-ja.md` の 2.3）。
- 記録は読むだけで、書き込む経路は持たない。読み出しの手順と時機は `power-ja.md` の 7.。

## 6. 領域表とビルドの設定

### 6.1 領域表（`partitions/v1/16m.csv`）

純正の区切りのまま使う。

| 名前 | 種類 | 番地 | 大きさ | 本ファームでの扱い |
|---|---|---|---|---|
| （ブートローダー） | — | 0x2000 | — | 純正のものをそのまま使う |
| （領域表） | — | 0x8000 | — | |
| `nvs` | data／nvs | 0x9000 | 16K | 純正のドライバー（RTC、フロントライト、充電）が持つ値だけ。アプリの設定は SD に置く |
| `otadata` | data／ota | 0xd000 | 8K | |
| `phy_init` | data／phy | 0xf000 | 4K | |
| `model` | data／spiffs | 0x10000 | 400K | 使わない |
| `ota_0` | app | 0x80000 | 5M | アプリ |
| `ota_1` | app | 0x580000 | 5M | 使わない（SD や無線からの更新は持たない） |
| `resources` | data／spiffs | 0xa80000 | 400K | 使わない |
| `font_data` | data／0x40 | 0xae4000 | 5M | 使わない。フォント用に空けてある |
| `coredump` | data／coredump | 0xfe4000 | 64K | |

- **ブートローダーの番地は 0x2000**（ESP32-S3 などの 0x0 と違う）。
- ブートローダーのロールバックは無効。起動の安全装置は持たず、復旧は USB からの書き込みで行う。
- UI フォントはアプリの中に入っている（`font_data` は使わない）。EPUB の書体は SD に置く（`epub-ja.md` の 6.1）。

### 6.2 ビルドの設定（`sdkconfig`）の主な値

| 設定 | 値 | 備考 |
|---|---|---|
| ターゲット | `esp32s31` | |
| CPU | 320 MHz | |
| フラッシュ | 16MB、DIO、80 MHz | |
| PSRAM | Octal、200 MHz | |
| コンソール | UART0 115200、USB のシリアルにも出す | |
| C++ の例外 | 無効 | `new (std::nothrow)` を使う |
| メインのタスクのスタック | 32KB | |
| FreeRTOS の刻み | 100 Hz | |
| LP RAM をヒープに入れる | 無効 | LP RAM は遅く、PIE が正しく読めない（`overview-ja.md` の 4.2） |
| `CONFIG_TINYUSB_MSC_BUFSIZE` | 32768 | USB ドライブのバッファー（`storage-ja.md` の 7.3） |
| セキュアブート、フラッシュの暗号化 | 無効 | |
| アプリのロールバック | 無効 | |

## 7. 純正ファームから残したドライバー

純正ファームのうち、**基板のドライバーだけ**を残し、その上のアプリ（UI、クラウド、4G、音声など）は置き換えた。残したファイル、変えた点、取り除いたものの一覧は `UPSTREAM.md` にある。ここには置き場所と役目だけをまとめる。

| 場所 | 中身 |
|---|---|
| `main/boards/metalio-e-ink4-plus/config.h` | 基板の定義（ピン、番地、定数） |
| `main/boards/metalio-e-ink4-plus/display/` | 画面の駆動（EPDiy をもとにしたもの。LCD_CAM と RMT の出力 `output_lcd/`、行の変換 `output_common/`、波形 `waveforms/`）、基板ごとの電源の手順、タッチ |
| `main/boards/metalio-e-ink4-plus/bus/` | I²C のバス、TCA9555、TPS65185 |
| `main/boards/metalio-e-ink4-plus/input/` | キー、振動 |
| `main/boards/metalio-e-ink4-plus/periph/` | フロントライト、加速度センサー、充電と残量（基板の側）、RTC、SD、BH1098 |
| `main/boards/common/power/` | 残量計 BQ27220、充電 IC CX25601N |
| `main/boards/common/sensor/` | PCF8563、SC7A20H |
| `main/boards/common/storage/` | SD（`SdCardManager`）、USB ドライブ（`usb_virtual_disk`） |
| `main/boards/common/power_policy/s31_sleep/` | S31 のライトスリープの回避策（`power-ja.md` の 3.6） |
| `main/boards/common/audio/` | UART の小さな包み（`simple_uart.hpp`。BH1098 とのやり取りに使う） |

ライセンス：

- 純正ファームは MIT（`LICENSE-Metalio-E-INK4-Plus`）。
- 画面の駆動（`display/`）は EPDiy をもとにしたもので、LGPL-3.0（`display/LICENSE-EPDiy`）。ほかの部分と分けて置いてある。
- タッチのチップのファームのデータは、取り込んでいない。

直すときの注意：

- これらのファイルは改行が CRLF。直すときは改行を保つ（`development-ja.md` の 4.4）。
- 変えた点は `UPSTREAM.md` に足す。純正の新しい版と比べるときの手がかりになる。

## 関係するソース

| ファイル | 内容 |
|---|---|
| `main/boards/metalio-e-ink4-plus/config.h` | ピン、番地、定数、VCOM の初期値 |
| `main/boards/metalio-e-ink4-plus/bus/tps65185.{c,h}`、`pca9555.{c,h}`、`metalio_i2c1.{c,h}` | 画面の電源 IC、エキスパンダー、I²C |
| `main/boards/metalio-e-ink4-plus/display/epd_board_metalio_eink4_plus.c` | 画面の電源の入切、スリープの前後の端子の扱い |
| `main/boards/metalio-e-ink4-plus/input/metalio_keys.{cc,h}`、`metalio_vibe.{cc,h}` | キーのタスク、振動 |
| `main/boards/metalio-e-ink4-plus/periph/` | 周辺の部品のドライバー |
| `main/boards/common/` | 残量計、充電 IC、RTC、加速度センサー、SD、USB ドライブ、ライトスリープの回避策 |
| `partitions/v1/16m.csv`、`sdkconfig` | 領域表、ビルドの設定 |
| `UPSTREAM.md` | 純正ファームから取り込んだものと、変えた点 |
