# Upstream sources

This firmware starts from the vendor firmware of the Metalio E-INK 4 Plus.
The vendor application (LVGL UI, AI, cloud, 4G, camera, reader) was replaced
by a new comic reader application; the board drivers are kept.

## CloudZao/Metalio-E-INK4-Plus

- Repository: https://github.com/CloudZao/Metalio-E-INK4-Plus
- Imported commit: `2e85010` (v2.0.80)
- Later vendor changes taken into single files (the rest stays at v2.0.80):
  `7cfae83` (v2.0.83, 2026-11-26) for
  `common/storage/SdCardManager.*`, `config.h`
  (`POWER_DISCHARGE_MOTOR_PULSE_MS`), `display/epd_board_metalio_eink4_plus.c`
  (`kBtResetLowMs`), and the boot without a BH1098 power reset (in this
  firmware's own `periph/bh1098.*` and `app_main.cc`); `2742932` (v2.0.86,
  2026-12-02) was reviewed and its panel
  power-up and power-off were merged, then taken out again the same day
  (the panel darkened on this device; nothing of v2.0.86 is in the tree)
- License: MIT, see `LICENSE-Metalio-E-INK4-Plus`
  - The EPDiy-derived display driver under
    `main/boards/metalio-e-ink4-plus/display/` (`epdiy.c`, `highlevel.c`,
    `render.c`, `output_lcd/`, `output_common/` ...) is derived from
    [EPDiy](https://github.com/vroland/epdiy) and is treated as LGPL-3.0.
  - `main/boards/metalio-e-ink4-plus/display/waveforms/` 8-level waveforms:
    Apache-2.0, see `LICENSE.gray8` there.

Imported paths (from `git archive 2e85010`):

| Path | Notes |
|---|---|
| `CMakeLists.txt`, `main/`, `components/` | Firmware sources |
| `partitions/`, `partitions.csv` | Partition tables (`partitions/v1/16m.csv` is used) |
| `sdkconfig`, `sdkconfig.defaults`, `sdkconfig.defaults.esp32s31` | Board-tuned configuration |
| `tools/compress_binary.py`, `tools/generate_home_icon_pixels.py`, `tools/generate_quick_control_icons.py`, `tools/assets/pack_ap_fileman.py` | Scripts called by `main/CMakeLists.txt` |

Not imported: vendor `docs/`, `README*.md`, and the rest of `tools/`
(emulator, font sources, Windows tools, release scripts).

### Vendor files kept

Unchanged unless listed under "Modified":

- `main/boards/metalio-e-ink4-plus/`: `config.h`, `bus/`, `display/` (EPDiy
  port, board definition, waveforms, `metalio_epd.*`, `metalio_touch.*`),
  `input/`, `periph/` (`frontlight`, `metalio_accel`, `metalio_power`,
  `metalio_rtc`, `metalio_sd.h`)
- `main/boards/common/power/` (`bq27220_gauge`, `cx25601n`, `power_i2c`),
  `main/boards/common/sensor/` (`pcf8563`, `sc7a20h`),
  `main/boards/common/audio/simple_uart.hpp`,
  `main/boards/common/storage/` (`SdCardManager`, `usb_virtual_disk`: the
  vendor USB disk)
- `main/boards/common/power_policy/s31_sleep/` (`s31_sleep.cc`, `s31_sleep.h`,
  `s31_sleep_sdk.cmake`; copied 2026-11-26 at `2e85010`, CRLF kept): the
  S31 light sleep workarounds (three `--wrap`ed ESP-IDF functions, a patched
  copy of ESP-IDF's `port/esp32s31/pmu_sleep.c` made in the build folder,
  the boot bias setting, the sleep trace in RTC memory). Unchanged. First
  only in the light sleep test build; **in every build since 2026-11-26**
  (stage 2: the sleep is a light sleep, `main/app/light_sleep.cc`). The
  wraps pass through outside a light sleep and the patched lines of
  `pmu_sleep.c` are light sleep ones; the bias is written at every boot, as
  the vendor does. The installed ESP-IDF is not changed.
- `main/settings.*`, `partitions/`, `partitions.csv`, `sdkconfig*`

Modified:

| File | Change |
|---|---|
| `display/metalio_touch.c` | Includes the new `epd_logical.h` instead of the vendor `epd_font24.h` |
| `periph/metalio_sd.h` | Adds `METALIO_SD_MOUNT_POINT` |
| `common/power/cx25601n.cc` | Battery protection calls `PowerOff_Request()` instead of the vendor UI notice and `PowerPolicy`. `cx25601n_vreg_suspend_for_sleep()` suspends the charger task only while holding its lock and the shared I2C1 bus lock (2026-11-26): suspended inside an I2C step it kept the bus lock through the sleep entry, and the light sleep failed at the key mask (the vendor code has the same race) |
| `common/power/bq27220_gauge.cc` | The first sample after a boot (every wake from deep sleep is one) takes a full battery (4300 mV or more, not discharging) as full at once, instead of 95% for the 30 s hold |
| `common/power/bq27220_gauge.h` | The level is shown in 1% steps (`kSocStepPct` 5 -> 1; 2026-11-26, the user's choice). Still one step per 30 s, only down while discharging and only up while charging. The charger's "empty" shutdown (level 0, `cx25601n.cc`) now comes below 1% instead of below 5% |
| `common/sensor/pcf8563.cc` | No NTP time zone offset; the system clock stays in UTC |
| `common/storage/SdCardManager.*` | **v2.0.83 merged in** (internal pull-ups, the identification clock set at each try, a second try at 100 kHz for the mount and `InitRawCardForMsc()`, `GetLastInitError()`). Own changes kept: card clock of 40 MHz, back to 20 MHz until reboot after a failed mount or a data error at that clock (tried after the 100 kHz retry); DMA bounce buffer of 32 KB (vendor: 4 KB); `ClockKhz()` |
| `display/epd_board_metalio_eink4_plus.{c,h}` | Diagnostics (2026-11-30, `docs/storage-ja.md`): `epd_board_metalio_eink4_plus_poweron_report()` gives the last `epd_board_poweron()`'s number of tries, the step its first failed try stopped at (a name set at a few points of `epd_board_poweron_once()`), and the registers read when PWR_GOOD did not come (the values the driver already logged). The power-up sequence, its waits and its retries are unchanged |
| `input/metalio_keys.{cc,h}` | Each key's edges since the main loop last looked are kept (2026-12-02, `main/app/key_events.h`; `MetalioKeys_TakeEvents()`, new): the release of a hold seen before, and one press with its down time and its release (presses in between collapse into the latest one). Before, the loop only had "a key moved" and read the state, so a press and release both made during a panel update were lost. Cleared at init and by `MetalioKeys_MaskForSleep()` / `MetalioKeys_ResumeAfterSleep()`. Sampling, debounce, the power key's click and long press, `MetalioKeys_TakeEdge()` and `MetalioKeys_IsDown()` are unchanged. CRLF kept |
| `config.h`, `display/epd_board_metalio_eink4_plus.c`, `display/output_lcd/lcd_driver.c` | **v2.0.86 panel power: merged, then taken out** (2026-12-02,). With the shorter power-up (4 ms after WAKEUP, no wait after PWRUP) and XSTL / STV low while off, the parts of the screen that an update does not change darkened little by little on this device, at any VCOM tried. The three files are as before the merge. Do not shorten the power-up waits on this device |
| `config.h`, `display/epd_board_metalio_eink4_plus.c` | v2.0.83 values for the BH1098 power reset: motor discharge 500 -> 3000 ms, P14 low 1000 -> 3000 ms (the reset is now only used when the chip did not answer without it) |
| `sdkconfig` | Options of removed components dropped by the build system; `CONFIG_ESP_SYSTEM_ALLOW_RTC_FAST_MEM_AS_HEAP` off (the LP RAM is not heap) |
| `sdkconfig.defaults` | Main task stack of 32 KB |
| `sdkconfig.defaults.esp32s31` | `CONFIG_TINYUSB_MSC_BUFSIZE=32768`; the LP RAM out of the heap |
| `display/highlevel.c` (EPDiy, LGPL-3.0) | After a good draw, front -> back is copied on the GDMA (`main/app/dma_copy`) instead of `memcpy`: the full-screen path, and the area path when the area is the whole screen (lines without changes are already equal) |
| `display/render.c`, `display/output_common/render_context.*`, `display/output_lcd/render_lcd.c` (EPDiy, LGPL-3.0) | The frame difference is computed with the PIE on the task of `components/simd` (`simd_run()`); before a full-screen update, marks of the 16-pixel groups that a phase leaves alone (all unchanged, or all white on white) are made, and the line conversion skips reading those groups from PSRAM (`output_common/lut_s31_fast.*`, new); a test hook that makes updates fail (`-DCIP_FAULT`) |
| `display/waveforms/my_waveform.{c,h}` | `my_waveform_strong()`: the waveform "強め" (the full GC16 / GL16 with 4 more saturation phases, built once in PSRAM by `my_waveform_stretch.*`, new) |

New (not from the vendor): `main/app_main.cc`, `main/app/`, `main/shelf/`,
`main/viewer/`, `main/ui/`, `components/simd/`, `components/ui_font/`,
`display/epd_logical.h`, `display/output_common/lut_s31_fast.*`,
`display/waveforms/my_waveform_stretch.*`,
`periph/bh1098.*` (BH1098 bring-up and read-only VCOM record access,
replacing the vendor `metalio_audio` and `panel_vcom`).

Removed: the FT6336U touch firmware upgrade (`metalio_touch_upgrade.*`,
`ft6336u_upgrade_protocol.h`) and its firmware files
(`display/firmware/*.bin`; redistribution terms are unknown, so they were
never committed).

## UI fonts (`components/ui_font/source/`)

| File | Font | License | Use |
|---|---|---|---|
| `LINESeedJP_A_TTF_Rg.ttf`, `LINESeedJP_A_TTF_Bd.ttf` | LINE Seed JP, App TTF, Regular and Bold (distribution `LINESeedJP_20241105`, `App/TTF/`) | SIL OFL 1.1, Copyright 2020-2022 LY Corporation (`OFL-LINESeedJP.txt`) | The UI font since 2026-11-23 |
| `BIZUDGothic-Regular.ttf` | BIZ UDGothic Regular | SIL OFL 1.1, Copyright 2022 The BIZ UDGothic Project Authors (`OFL-BIZUDGothic.txt`, was `OFL.txt`) | The characters LINE Seed JP lacks (some shapes and symbols) |

The font files are not changed. `gen_ui_font.py` rasterises them at build
time into bitmaps in the build directory; the firmware carries those
bitmaps, not the font files.

## Image pipeline components (2026-11-21)

| Path | Source | License | Changes |
|---|---|---|---|
| `components/jpegdec/` | [bitbank2/JPEGDEC](https://github.com/bitbank2/JPEGDEC) at `86282979`, with the ComInkOS progressive-decode patches applied (ComInkOS `scripts/jpegdec_patches/`, copied from ComInkOS `.pio/libdeps/.../JPEGDEC` at ComInkOS `6775b37`) | Apache-2.0 (`LICENSE`) | Only `JPEGDEC.cpp`, `JPEGDEC.h`, `jpeg.inl`; the ESP32-S3 SIMD assembly is not built |
| `components/pngdec/` | [bitbank2/PNGdec](https://github.com/bitbank2/PNGdec) 1.1.6 (from ComInkOS `.pio/libdeps`) | Apache-2.0 (`LICENSE`) | `PNGdec.h`: `ESP_PLATFORM` added to the non-Arduino branch; `PNGDisplay.*` and the S3 assembly not copied; `PNG_MAX_BUFFERED_PIXELS=32802` as in ComInkOS |
| `components/miniz/` | [richgel999/miniz](https://github.com/richgel999/miniz) 11.0.2 amalgamated, from PaperS3BookReader `components/miniz` | MIT (in the source header) | None (build file only) |
| `components/progressive_jpeg/` | ComInkOS `lib/ProgressiveJpeg` at `6775b37` | MIT (ComInkOS) | None (build file only) |
| `components/page_image/` | ComInkOS `lib/PageImage` (`PageImage.*`, `PageImageWebp.*`) at `6775b37` | MIT (ComInkOS) | Arduino / ComInkOS helpers replaced by `page_image_port.h` (`PageImageWebp.cpp`: only the includes changed); thumbnails (`writeThumbBmp`) removed; `quantize()` takes `ToneSettings::levels` (16 here); the progressive JPEG work limit is 6 MB with 16 MB of PSRAM or more (3 MB otherwise); `Resample::AreaParallel` (the area average split over both cores with `RowHelper`, same pixels); `RowHelper` at priority 1 instead of the idle priority; Lanczos shrinks vertically first; `quantize()` takes levels and errors from tables, and Floyd-Steinberg carries its errors in variables (same output); `g_lanczosPassUs` for the bench; the vertical passes of the area average and Lanczos run with the PIE through `components/simd` (same output), and the area average's horizontal pass is written out for 2 to 4 taps; images are allocated on 64-byte boundaries with 64 bytes of slack; work memory is main RAM (`MALLOC_CAP_DMA`) or PSRAM, never the LP RAM; a hook around each chunk of rows (`g_rowChunkBegin` / `End`, for `main/app/psram_gate`); `GrayView` and `findMargins()` (the margins without cropping, also on the hardware JPEG decoder's packed output; one pass over the picture, `findMarginsThreePass()` kept to compare); `ToneSettings::autoTone` with `measureLevels()` (the page's own black and white at the ends, curves that keep the tones just above black apart) and `ToneSettings::darken` (a gamma on the finished curve) |
| `components/libwebp/` | [webmproject/libwebp](https://github.com/webmproject/libwebp) `v1.6.0` (`4fa21912`), copied from the ComInkOS submodule `third_party/libwebp` with the ComInkOS patch applied (ComInkOS `scripts/libwebp_patches/0001-gray-decode-hooks.patch`, also kept in `components/libwebp/patches/`) at ComInkOS `6775b37` | BSD-3-Clause (`COPYING`, `PATENTS`, `AUTHORS`) | Only the decoder (the files of upstream's libwebpdecoder, as ComInkOS `lib/WebP/library.json`); the SSE / NEON / MIPS / MSA / AVX2 and encoder files are not copied. The patch: `skip_uv` (Y only for gray) and `alloc_mb_data` / `free_mb_data` (per-row data in internal RAM) in `src/dec/{frame_dec.c,vp8_dec.c,vp8i_dec.h}` |
| `main/viewer/cbz_book.*` | PaperS3BookReader `src/comic/cbz_book.*` (miniz over stdio) and ComInkOS `lib/Cbz` (page filter, natural sort) | MIT | Rewritten in this project's style |

## EPUB components (`docs/epub-ja.md`)

Linked into the app from stage E2 (2026-11-28, `main/viewer/epub_view`);
also tested on the PC (`test/host/build_epub.cmd`).

| Path | Source | License | Changes |
|---|---|---|---|
| `components/expat/` | expat 2.7.3 as vendored by [zrn-ns/crosspoint-jp](https://github.com/zrn-ns/crosspoint-jp) `lib/expat` at `e38baec` | MIT (`COPYING`) | Copied as is (crosspoint-jp's `xmlparse.c` comments out the "no entropy source" `#error`); built with `XML_GE=0`, `XML_CONTEXT_BYTES=1024` (as crosspoint-jp), `XML_POOR_ENTROPY` |
| `components/epub/kinsoku.h` | crosspoint-jp `lib/Epub/Epub/Kinsoku.h` at `e38baec` | MIT (`components/epub/LICENSE-crosspoint-jp`: Dave Allie, aBER; Japanese additions by zrn-ns) | Same character classes; names and namespace, English comments, `AdjustBreak()` reads the words through an accessor |
| `components/epub/vertical_text.h` | crosspoint-jp `lib/GfxRenderer/VerticalTextUtils.h` at `e38baec` | MIT (as above) | Same upright ranges plus the general punctuation Japanese sets in its own em (dashes, ellipses, quotes, ※); fallback tables for fonts without a 'vert' form (turned brackets / long marks, 、。 moved), new |
| `components/epub/paragraph.*` | crosspoint-jp `lib/Epub/Epub/ParsedText.cpp` at `e38baec` | MIT (as above) | One layout on logical axes for lines and vertical columns (columns justified too), ruby per `<rt>` group, exact justification, no hyphenation / inline images / sub-sup / code frames, no automatic first-line indent; a word longer than a line is cut |
| `components/epub/chapter.*` | crosspoint-jp `lib/Epub/Epub/parsers/ChapterHtmlSlimParser.cpp` at `e38baec` | MIT (as above) | Word splitting, ruby, tate-chu-yoko and paging as there; whole file in memory, CSS with ancestors and in the document's writing mode, heading sizes, blank `<p><br/></p>` lines kept, `text-combine-upright`, illustration pages; no tables, lists, footnotes, `<pre>`, section cache |
| `components/epub/book.*`, `css.*`, `xml_walk.*` | Written for this firmware after crosspoint-jp's `Epub.cpp`, `parsers/{Container,ContentOpf,TocNav,TocNcx}Parser.cpp`, `css/CssParser.cpp` at `e38baec` | MIT (as above) | Rewritten: miniz instead of its ZipFile, no cache files, integer CSS lengths, descendant selectors, `@import` |
| `components/text_font/ft_font.*` | After the vendor's `main/display/font/ttf_face.cc` / `ttf_runtime.cc` (CloudZao/Metalio-E-INK4-Plus `2e85010`) and this project's FreeType test build (branch `claude/sharp-bardeen-d050cc`, `main/app/font_test.cc`, not merged) | MIT (`LICENSE-Metalio-E-INK4-Plus`) | Rewritten without LVGL: the file through an FT_Stream with a 4-way cache of 4 KB blocks (the vendor's), FreeType's memory through an allocator hook (PSRAM first on the device), flat advance and character tables, glyphs kept up to a byte limit; no worker task of its own (the caller's: `epub_view`'s task, stack in PSRAM); 'vert' table and a fallback face added |
| FreeType | `espressif/freetype` 2.14.3~1 (the component manager; `components/text_font/idf_component.yml`). On the PC, built in place from the vendor tree's `managed_components/` by `test/host/build_epub.cmd` (nothing copied) | **FTL** chosen (FreeType is FTL or GPLv2) | Built with `-O2 -fjump-tables -ftree-switch-conversion` (`main/CMakeLists.txt`). PC modules: `test/host/freetype_config/freetype/config/ftmodule.h` |

`components/text_font/vert_table.*` (reading GSUB 'vert' / 'vrt2') and
`components/epub/{frame,page_draw,text_font,layout,memory,position}.*` are
new. The test book (`test/host/epub_fixture.h`) is made-up text.

Memory changes (2026-11-28, `docs/epub-ja.md`): the kept pages
are compact (`layout.*`: a text buffer per page, 8 bytes a word, unlike
crosspoint-jp's string per word); the CSS keeps its selectors and
declarations as text and reads a rule at its first use (one sorted index,
unlike crosspoint-jp's map of vectors); expat and miniz take memory through
`memory.h` (PSRAM on the device).
