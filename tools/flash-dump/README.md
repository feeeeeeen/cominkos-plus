# フラッシュの読み出し（読み取りだけ）

端末のフラッシュ全体を読み出して、純正の状態のバックアップを取るためのスクリプト。**端末には何も書き込まない。**

- 読み出したものは、プロジェクトの `backup/`（git の管理外）に置く。
- ComInkOS の `tools/flash-dump/` を 2026-11-19 にコピーし、2026-11-21 に E-INK 4 Plus（ESP32-S31）向けに直した。
  - 読み出す範囲を、16MB 固定から「検出したフラッシュの大きさ」に変えた。チップの種類とフラッシュの ID を表示する。
  - `verify_flash.py` は、ファイルの大きさの分だけ照合する。
- **E-INK 4（ESP32-S3）では使えたが、E-INK 4 Plus（ESP32-S31）の実機ではまだ試していない。** 2026-11-21 に確かめたのは次のとおり。
  - ESP-IDF v6.1 に付いてくる esptool 5.6.0 に、使っている関数（`detect_chip`、`run_stub`、`read_flash`、`flash_md5sum`、`flash_id`）がある。
  - S31 用の stub（`targets/stub_flasher/2/esp32s31.json`、新しい世代）がある。espefuse 5.6.0 も S31 に対応している。
  - 模擬のチップで、読み出し、途中で止まったときの読み直し、照合が動く。

## なぜ esptool の `read-flash` をそのまま使わないか

E-INK 4（Windows、ESP32-S3 の USB Serial/JTAG）で 16MB を読もうとして、次の問題が起きた。

1. **進み具合の表示で落ちる。** esptool が表示する █ の文字を cp932 で出せず、`UnicodeEncodeError` になる。→ `PYTHONIOENCODING=utf-8`、`PYTHONUTF8=1` にする。
2. **大きなまとまりで読むと、途中で止まる**（「The chip stopped responding」「Serial data stream stopped」）。
   - 止まる場所はデータの中身で決まるようで、同じ場所で同じ大きさなら毎回止まる。小さく分ければ読める。
   - 1回止まると、そのあとは小さく読んでも失敗する。**ポートを閉じてつなぎ直す**と直る。

`dump_flash.py` は、esptool をライブラリとして使い、1回つないだまま 1KB ずつ読む。失敗したら、つなぎ直してから 256 バイト、64 バイトと小さくして読み直す。途中から再開もできる。`verify_flash.py` は、チップの中で計算した MD5（`FLASH_MD5SUM`）とファイルの MD5 を 1MB ごとに比べる。チップの中の計算はデータを送らないので、転送の不具合の影響を受けない。

S31 で同じ問題が起きるかは分からない。起きなければ `read-flash` でもよいが、手順はこのスクリプトにそろえる。

## 手順（E-INK 4 Plus）

### 0. つなぐ前に（純正ファームの画面で）

- 純正ファームの版と、BH1098 のファームの版（1.08 以降か）を控える。
- 設定の「画面」に出る VCOM（黒の濃さ）の値を控える。パネルのラベルが見えれば、その値も控える。**この値は BH1098 の中にあり、フラッシュの読み出しには含まれない。**
- 純正ファームの「USB 転送」（USB ドライブ）は**使わない**。使うと ANA_SW（GPIO36）が Low になり、USB の経路が USB ドライブに切り替わって、USB シリアルが消える。

### 1. 準備（PowerShell）

```powershell
. C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1
$env:PYTHONIOENCODING='utf-8'; $env:PYTHONUTF8='1'
$py = 'C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe'
$date = Get-Date -Format yyyyMMdd
```

- 使うのは、ESP-IDF v6.1 の Python と esptool 5.6.0。PlatformIO の Python と esptool 5.3.0 は使わない。

### 2. COM ポートを探す

端末を USB でつなぎ、起こしておく（スリープ中はポートを開けない）。

```powershell
Get-CimInstance Win32_SerialPort | Select-Object DeviceID, Description, PNPDeviceID
```

- S31 の USB Serial/JTAG は、`VID_303A&PID_1001` のはず（esptool の `USB_JTAG_SERIAL_PID`＝0x1001）。
- 出なければ、ケーブルを替える。それでも出なければ、純正ファームが USB ドライブにしていないかを確かめる。

### 3. ダウンロードモードに入れて、stub を動かす

`COMx` は手順 2 で見つけたポートに置き換える。

```powershell
& $py -m esptool --chip esp32s31 --port COMx --before usb-reset --after no-reset flash-id
```

- 「Stub flasher running.」と、フラッシュの ID と大きさ（16MB のはず）が出ればよい。
- 入れないとき：**BOOT ボタンを押したまま**同じコマンドを実行する（E-INK 4 では、純正ファームが動いている間は自動リセットだけでは入れず、BOOT を押す必要があった）。Plus の BOOT は GPIO61。これでダウンロードモードに入るかは、実機で確かめる。
- ダウンロードモードに入った直後に COM ポートが消える場合は、ROM の間に ANA_SW（GPIO36）の状態で USB の経路が変わっている可能性がある。そのときは結果を記録して、やり方を考え直す。

### 4. 読み出す（stub が動いたまま。リセットしない）

```powershell
& $py -I tools\flash-dump\dump_flash.py COMx backup\eink4plus_vendor_$date.bin
```

- 最初に `chip ESP32-S31 ...`、`flash id ...`、`flash size 16 MB` が出る。チップが ESP32-S31 でない、または 16MB でないときは、止めて確かめる。
- 途中で止まったら、表示された位置から再開できる：`dump_flash.py COMx backup\<名前>.bin 0x<位置>`
- E-INK 4 では、16MB を 1KB ずつ読むのに約4分かかった。

### 5. 確かめる

```powershell
& $py -I tools\flash-dump\verify_flash.py COMx backup\eink4plus_vendor_$date.bin
```

「ALL OK」が出ればよい。表示された sha256 も記録する。

### 6. eFuse とセキュリティの状態を読む（読み取りだけ）

```powershell
& $py -m espefuse --port COMx --before no-reset summary > backup\efuse_summary_$date.txt
& $py -m esptool --port COMx --before no-reset --after no-reset get-security-info > backup\security_info_$date.txt
```

- `summary` と `get-security-info` は読むだけ。**`burn-*` のコマンドは絶対に使わない。**
- セキュアブートとフラッシュの暗号化が無効かを確かめる。有効なら、ここで止める。

### 7. 普段の起動に戻す

```powershell
& $py -m esptool --port COMx --before no-reset --after hard-reset chip-id
```

### 8. 読み出したものを調べる（PC の上だけ）

領域表（0x8000 から 0xC00 バイト）を取り出して読む。

```powershell
& $py -I -c "import sys; d=open(sys.argv[1],'rb').read(); open(sys.argv[2],'wb').write(d[0x8000:0x8C00])" backup\eink4plus_vendor_$date.bin backup\partitions_$date.bin
& $py $env:IDF_PATH\components\partition_table\gen_esp32part.py backup\partitions_$date.bin
```

- 純正 v2.0.80 の領域表（`partitions/v1/16m.csv`）と同じかを比べる。違えば、出荷時のファームが別の版の可能性がある。
- ブートローダーは 0x2000 にある（S3 の 0x0 と違う）。
