@echo off
rem Builds build\page_view_cli.exe with MSVC (Visual Studio with the C++ tools).
rem Same sources as the firmware: components\{page_image,progressive_jpeg,
rem jpegdec,pngdec,miniz,libwebp} and main\viewer\{cbz_book,fb_blit}; ESP-IDF calls
rem come from stubs\.
setlocal
set HERE=%~dp0
set ROOT=%HERE%..\..
set C=%ROOT%\components
set VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -property installationPath`) do set VS=%%i
where cl >nul 2>nul || call "%VS%\Common7\Tools\VsDevCmd.bat" -arch=x64 -no_logo >nul || exit /b 1
if not exist "%HERE%build" mkdir "%HERE%build"
rem libwebp's decoder (components\libwebp), as webp.lib. HAVE_CONFIG_H with the
rem empty stubs\src\webp\config.h keeps the x64 SSE paths off (their files are
rem not in components\libwebp, as on the device).
set W=%C%\libwebp\src
if not exist "%HERE%build\webp" mkdir "%HERE%build\webp"
cl /nologo /c /O2 /W1 /utf-8 /DHAVE_CONFIG_H /I"%HERE%stubs" /I"%C%\libwebp" /I"%W%" ^
  "%W%\dec\alpha_dec.c" "%W%\dec\buffer_dec.c" "%W%\dec\frame_dec.c" "%W%\dec\idec_dec.c" "%W%\dec\io_dec.c" ^
  "%W%\dec\quant_dec.c" "%W%\dec\tree_dec.c" "%W%\dec\vp8_dec.c" "%W%\dec\vp8l_dec.c" "%W%\dec\webp_dec.c" ^
  "%W%\dsp\alpha_processing.c" "%W%\dsp\cpu.c" "%W%\dsp\dec.c" "%W%\dsp\dec_clip_tables.c" "%W%\dsp\filters.c" ^
  "%W%\dsp\lossless.c" "%W%\dsp\rescaler.c" "%W%\dsp\upsampling.c" "%W%\dsp\yuv.c" ^
  "%W%\utils\bit_reader_utils.c" "%W%\utils\color_cache_utils.c" "%W%\utils\filters_utils.c" ^
  "%W%\utils\huffman_utils.c" "%W%\utils\palette.c" "%W%\utils\quant_levels_dec_utils.c" ^
  "%W%\utils\random_utils.c" "%W%\utils\rescaler_utils.c" "%W%\utils\thread_utils.c" "%W%\utils\utils.c" ^
  /Fo"%HERE%build\webp\\" || exit /b 1
lib /nologo /out:"%HERE%build\webp.lib" "%HERE%build\webp\*.obj" || exit /b 1
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /D__LINUX__ /D_USE_MATH_DEFINES /DPNG_MAX_BUFFERED_PIXELS=32802 /FI"%HERE%stubs\host_compat.h" ^
  /I"%HERE%stubs" /I"%C%\page_image" /I"%C%\simd" /I"%C%\progressive_jpeg" /I"%C%\jpegdec\src" /I"%C%\pngdec\src" ^
  /I"%C%\miniz\include" /I"%C%\libwebp" /I"%W%" /I"%ROOT%\main\viewer" ^
  "%HERE%page_view_cli.cpp" ^
  "%ROOT%\main\viewer\cbz_book.cc" "%ROOT%\main\viewer\fb_blit.cc" ^
  "%C%\page_image\PageImage.cpp" "%C%\simd\simd.c" "%C%\page_image\PageImageWebp.cpp" ^
  "%C%\progressive_jpeg\ProgressiveJpeg.cpp" ^
  "%C%\jpegdec\src\JPEGDEC.cpp" ^
  "%C%\pngdec\src\PNGdec.cpp" "%C%\pngdec\src\adler32.c" "%C%\pngdec\src\crc32.c" "%C%\pngdec\src\infback.c" ^
  "%C%\pngdec\src\inffast.c" "%C%\pngdec\src\inflate.c" "%C%\pngdec\src\inftrees.c" "%C%\pngdec\src\zutil.c" ^
  "%C%\miniz\miniz.c" "%HERE%build\webp.lib" ^
  /Fo"%HERE%build\\" /Fe"%HERE%build\page_view_cli.exe" || exit /b 1
rem render_test.exe: main\viewer\page_render (pictures kept while the quality panel
rem is open, Q1 / Q2): frames from them against frames made from the start.
if not exist "%HERE%build\render" mkdir "%HERE%build\render"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /D__LINUX__ /D_USE_MATH_DEFINES /DPNG_MAX_BUFFERED_PIXELS=32802 /FI"%HERE%stubs\host_compat.h" ^
  /I"%HERE%stubs" /I"%C%\page_image" /I"%C%\simd" /I"%C%\progressive_jpeg" /I"%C%\jpegdec\src" /I"%C%\pngdec\src" ^
  /I"%C%\miniz\include" /I"%C%\libwebp" /I"%W%" /I"%ROOT%\main\viewer" ^
  /I"%ROOT%\main\boards\metalio-e-ink4-plus\display" ^
  "%HERE%render_test.cpp" "%ROOT%\main\viewer\page_render.cc" ^
  "%ROOT%\main\viewer\cbz_book.cc" "%ROOT%\main\viewer\fb_blit.cc" ^
  "%C%\page_image\PageImage.cpp" "%C%\simd\simd.c" "%C%\page_image\PageImageWebp.cpp" ^
  "%C%\progressive_jpeg\ProgressiveJpeg.cpp" ^
  "%C%\jpegdec\src\JPEGDEC.cpp" ^
  "%C%\pngdec\src\PNGdec.cpp" "%C%\pngdec\src\adler32.c" "%C%\pngdec\src\crc32.c" "%C%\pngdec\src\infback.c" ^
  "%C%\pngdec\src\inffast.c" "%C%\pngdec\src\inflate.c" "%C%\pngdec\src\inftrees.c" "%C%\pngdec\src\zutil.c" ^
  "%C%\miniz\miniz.c" "%HERE%build\webp.lib" ^
  /Fo"%HERE%build\render\\" /Fe"%HERE%build\render_test.exe" || exit /b 1
rem jpeg_room_test.exe IMAGE...: the hardware JPEG decode's room check (main\viewer\jpeg_room) and
rem the retry in software after running out of memory (page_render; docs/page-pipeline-ja.md).
if not exist "%HERE%build\jpeg_room" mkdir "%HERE%build\jpeg_room"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /D__LINUX__ /D_USE_MATH_DEFINES /DPNG_MAX_BUFFERED_PIXELS=32802 /FI"%HERE%stubs\host_compat.h" ^
  /I"%HERE%stubs" /I"%C%\page_image" /I"%C%\simd" /I"%C%\progressive_jpeg" /I"%C%\jpegdec\src" /I"%C%\pngdec\src" ^
  /I"%C%\miniz\include" /I"%C%\libwebp" /I"%W%" /I"%ROOT%\main\viewer" ^
  /I"%ROOT%\main\boards\metalio-e-ink4-plus\display" ^
  "%HERE%jpeg_room_test.cpp" "%ROOT%\main\viewer\jpeg_room.cc" "%ROOT%\main\viewer\page_render.cc" ^
  "%ROOT%\main\viewer\fb_blit.cc" ^
  "%C%\page_image\PageImage.cpp" "%C%\simd\simd.c" "%C%\page_image\PageImageWebp.cpp" ^
  "%C%\progressive_jpeg\ProgressiveJpeg.cpp" ^
  "%C%\jpegdec\src\JPEGDEC.cpp" ^
  "%C%\pngdec\src\PNGdec.cpp" "%C%\pngdec\src\adler32.c" "%C%\pngdec\src\crc32.c" "%C%\pngdec\src\infback.c" ^
  "%C%\pngdec\src\inffast.c" "%C%\pngdec\src\inflate.c" "%C%\pngdec\src\inftrees.c" "%C%\pngdec\src\zutil.c" ^
  "%C%\miniz\miniz.c" "%HERE%build\webp.lib" ^
  /Fo"%HERE%build\jpeg_room\\" /Fe"%HERE%build\jpeg_room_test.exe" || exit /b 1
rem settings_test.exe: main\viewer\reading_settings (file and block formats) and
rem main\app\device_settings (key=value file), main\app\clock_fields (date arithmetic).
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /I"%ROOT%\main\viewer" /I"%ROOT%\main\app" /I"%ROOT%\main\ui" ^
  "%HERE%settings_test.cpp" "%ROOT%\main\viewer\reading_settings.cc" "%ROOT%\main\app\device_settings.cc" ^
  "%ROOT%\main\app\clock_fields.cc" ^
  /Fo"%HERE%build\\" /Fe"%HERE%build\settings_test.exe" || exit /b 1
rem kept_screen_test.exe: main\app\kept_screen (the light sleep's kept screen, stage 3a).
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /I"%ROOT%\main\app" ^
  "%HERE%kept_screen_test.cpp" "%ROOT%\main\app\kept_screen.cc" ^
  /Fo"%HERE%build\\" /Fe"%HERE%build\kept_screen_test.exe" || exit /b 1
rem store_test.exe: main\viewer\page_store (spread split: two entries a page;
rem without it, the format and key as before). stubs_store\ has fsync and the CRC.
if not exist "%HERE%build\store" mkdir "%HERE%build\store"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /DREADER_DATA_DIR="\"store_data\"" /FI"%HERE%stubs\posix_compat.h" ^
  /I"%HERE%stubs_store" /I"%HERE%stubs" /I"%C%\page_image" /I"%ROOT%\main\viewer" ^
  "%HERE%store_test.cpp" "%ROOT%\main\viewer\page_store.cc" ^
  /Fo"%HERE%build\store\\" /Fe"%HERE%build\store_test.exe" || exit /b 1
rem shelf_test.exe: main\shelf\{library,thumbs,last_book} with the page pipeline
rem (thumbnails) and main\app\resume_book. The UTF-8 manifest: Japanese file
rem names in the listing's order checks.
if not exist "%HERE%build\shelf" mkdir "%HERE%build\shelf"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /D__LINUX__ /D_USE_MATH_DEFINES /DPNG_MAX_BUFFERED_PIXELS=32802 /DREADER_DATA_DIR="\"shelf_data\"" ^
  /FI"%HERE%stubs\host_compat.h" /FI"%HERE%stubs\posix_compat.h" ^
  /I"%HERE%stubs" /I"%C%\page_image" /I"%C%\simd" /I"%C%\progressive_jpeg" /I"%C%\jpegdec\src" /I"%C%\pngdec\src" ^
  /I"%C%\miniz\include" /I"%C%\libwebp" /I"%W%" /I"%ROOT%\main\viewer" /I"%ROOT%\main\shelf" /I"%ROOT%\main\app" ^
  "%HERE%shelf_test.cpp" "%ROOT%\main\shelf\library.cc" "%ROOT%\main\shelf\thumbs.cc" ^
  "%ROOT%\main\shelf\last_book.cc" "%ROOT%\main\shelf\recent_books.cc" "%ROOT%\main\shelf\folder_cover.cc" "%ROOT%\main\app\resume_book.cc" ^
  "%ROOT%\main\viewer\cbz_book.cc" ^
  "%C%\page_image\PageImage.cpp" "%C%\simd\simd.c" "%C%\page_image\PageImageWebp.cpp" ^
  "%C%\progressive_jpeg\ProgressiveJpeg.cpp" ^
  "%C%\jpegdec\src\JPEGDEC.cpp" ^
  "%C%\pngdec\src\PNGdec.cpp" "%C%\pngdec\src\adler32.c" "%C%\pngdec\src\crc32.c" "%C%\pngdec\src\infback.c" ^
  "%C%\pngdec\src\inffast.c" "%C%\pngdec\src\inflate.c" "%C%\pngdec\src\inftrees.c" "%C%\pngdec\src\zutil.c" ^
  "%C%\miniz\miniz.c" "%HERE%build\webp.lib" ^
  /Fo"%HERE%build\shelf\\" /Fe"%HERE%build\shelf_test.exe" ^
  /link /MANIFEST:EMBED /MANIFESTINPUT:"%HERE%utf8.manifest" || exit /b 1
rem blit_test.exe: main\viewer\fb_blit against the plain version (blit_reference.inc).
if not exist "%HERE%build\blit" mkdir "%HERE%build\blit"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /D__LINUX__ /D_USE_MATH_DEFINES /DPNG_MAX_BUFFERED_PIXELS=32802 /FI"%HERE%stubs\host_compat.h" ^
  /I"%HERE%." /I"%HERE%stubs" /I"%C%\page_image" /I"%C%\simd" /I"%C%\progressive_jpeg" /I"%C%\jpegdec\src" /I"%C%\pngdec\src" ^
  /I"%C%\miniz\include" /I"%C%\libwebp" /I"%W%" /I"%ROOT%\main\viewer" ^
  "%HERE%blit_test.cpp" "%ROOT%\main\viewer\fb_blit.cc" ^
  "%C%\page_image\PageImage.cpp" "%C%\simd\simd.c" "%C%\page_image\PageImageWebp.cpp" ^
  "%C%\progressive_jpeg\ProgressiveJpeg.cpp" ^
  "%C%\jpegdec\src\JPEGDEC.cpp" ^
  "%C%\pngdec\src\PNGdec.cpp" "%C%\pngdec\src\adler32.c" "%C%\pngdec\src\crc32.c" "%C%\pngdec\src\infback.c" ^
  "%C%\pngdec\src\inffast.c" "%C%\pngdec\src\inflate.c" "%C%\pngdec\src\inftrees.c" "%C%\pngdec\src\zutil.c" ^
  "%C%\miniz\miniz.c" "%HERE%build\webp.lib" ^
  /Fo"%HERE%build\blit\\" /Fe"%HERE%build\blit_test.exe" || exit /b 1
rem quantize_test.exe: page_image::quantize() (Floyd-Steinberg) against the loop it replaced.
if not exist "%HERE%build\quantize" mkdir "%HERE%build\quantize"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /D__LINUX__ /D_USE_MATH_DEFINES /DPNG_MAX_BUFFERED_PIXELS=32802 /FI"%HERE%stubs\host_compat.h" ^
  /I"%HERE%." /I"%HERE%stubs" /I"%C%\page_image" /I"%C%\simd" /I"%C%\progressive_jpeg" /I"%C%\jpegdec\src" /I"%C%\pngdec\src" ^
  /I"%C%\miniz\include" /I"%C%\libwebp" /I"%W%" /I"%ROOT%\main\viewer" ^
  "%HERE%quantize_test.cpp" ^
  "%C%\page_image\PageImage.cpp" "%C%\simd\simd.c" "%C%\page_image\PageImageWebp.cpp" ^
  "%C%\progressive_jpeg\ProgressiveJpeg.cpp" ^
  "%C%\jpegdec\src\JPEGDEC.cpp" ^
  "%C%\pngdec\src\PNGdec.cpp" "%C%\pngdec\src\adler32.c" "%C%\pngdec\src\crc32.c" "%C%\pngdec\src\infback.c" ^
  "%C%\pngdec\src\inffast.c" "%C%\pngdec\src\inflate.c" "%C%\pngdec\src\inftrees.c" "%C%\pngdec\src\zutil.c" ^
  "%C%\miniz\miniz.c" "%HERE%build\webp.lib" ^
  /Fo"%HERE%build\quantize\\" /Fe"%HERE%build\quantize_test.exe" || exit /b 1
rem lut_test.exe: the S31 line conversion of the panel update against the plain loop.
if not exist "%HERE%build\lut" mkdir "%HERE%build\lut"
set D=%ROOT%\main\boards\metalio-e-ink4-plus\display\output_common
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /I"%D%" ^
  "%HERE%lut_test.cpp" "%D%\lut_s31_fast.c" ^
  /Fo"%HERE%build\lut\\" /Fe"%HERE%build\lut_test.exe" || exit /b 1
rem waveform_stretch_test.exe: the longer gray tables (display\waveforms\my_waveform_stretch.c)
rem on the vendor's GC16 and GL16, and the strong waveform as my_waveform.c builds it
rem (compiled as C here, with the C stand-ins of stubs_c\).
if not exist "%HERE%build\waveform" mkdir "%HERE%build\waveform"
set WF=%ROOT%\main\boards\metalio-e-ink4-plus\display
cl /nologo /c /O2 /std:c11 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /I"%HERE%stubs_c" /I"%WF%" /I"%WF%\waveforms" ^
  "%WF%\waveforms\my_waveform_stretch.c" "%WF%\waveforms\my_waveform.c" "%WF%\waveforms\my_waveform_trim.c" ^
  /Fo"%HERE%build\waveform\\" || exit /b 1
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /I"%WF%" /I"%WF%\waveforms" ^
  "%HERE%waveform_stretch_test.cpp" "%HERE%build\waveform\my_waveform_stretch.obj" ^
  "%HERE%build\waveform\my_waveform.obj" "%HERE%build\waveform\my_waveform_trim.obj" ^
  /Fo"%HERE%build\waveform\\" /Fe"%HERE%build\waveform_stretch_test.exe" || exit /b 1
rem ui_font_test.exe and ui_font_sample.exe: components\ui_font with tables generated
rem from this tree's sources by gen_ui_font.py (needs Pillow: the ESP-IDF Python has it),
rem with the same fonts and line heights as components\ui_font\CMakeLists.txt.
if not exist "%HERE%build\ui_font" mkdir "%HERE%build\ui_font"
set PY=C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe
set F=%C%\ui_font
set RG=%F%\source\LINESeedJP_A_TTF_Rg.ttf
set FB=%F%\source\BIZUDGothic-Regular.ttf
set BD=%F%\source\LINESeedJP_A_TTF_Bd.ttf
rem The collected sources: as UI_FONT_COLLECT_DIRS in components\ui_font\CMakeLists.txt.
set COLLECT="%ROOT%\main" "%C%\epub\text_settings.cc" "%C%\text_font\font_catalog.cc"
"%PY%" -I "%F%\gen_ui_font.py" --ttf "%RG%" --fit-ttf "%RG%" "%BD%" --fallback-ttf "%FB%" --cell 32 --name large ^
  --out-dir "%HERE%build\ui_font" --collect %COLLECT% --exclude "%ROOT%\main\app\ghost_test.cc" || exit /b 1
"%PY%" -I "%F%\gen_ui_font.py" --ttf "%BD%" --fit-ttf "%RG%" "%BD%" --fallback-ttf "%FB%" ^
  --cell 32 --name largeBold --out-dir "%HERE%build\ui_font" --collect %COLLECT% --exclude "%ROOT%\main\app\ghost_test.cc" || exit /b 1
"%PY%" -I "%F%\gen_ui_font.py" --ttf "%RG%" --fallback-ttf "%FB%" --cell 24 --name small ^
  --out-dir "%HERE%build\ui_font" || exit /b 1
set UF="%F%\ui_font.cc" "%HERE%build\ui_font\ui_font_large.cc" "%HERE%build\ui_font\ui_font_largeBold.cc" "%HERE%build\ui_font\ui_font_small.cc"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /I"%HERE%stubs" /I"%F%" /I"%ROOT%\main\viewer" ^
  "%HERE%ui_font_test.cpp" "%ROOT%\main\viewer\reading_settings.cc" %UF% ^
  /Fo"%HERE%build\ui_font\\" /Fe"%HERE%build\ui_font_test.exe" || exit /b 1
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /I"%HERE%stubs" /I"%F%" /I"%ROOT%\main\ui" ^
  "%HERE%ui_font_sample.cpp" "%ROOT%\main\ui\canvas.cc" %UF% ^
  /Fo"%HERE%build\ui_font\\" /Fe"%HERE%build\ui_font_sample.exe" || exit /b 1
rem canvas_test.exe: the shapes of main\ui\canvas (rounded rectangles, circles,
rem polygons, masks); with an argument, a sheet of them as a PGM.
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_USE_MATH_DEFINES /I"%HERE%stubs" /I"%F%" /I"%ROOT%\main\ui" ^
  "%HERE%canvas_test.cpp" "%ROOT%\main\ui\canvas.cc" %UF% ^
  /Fo"%HERE%build\ui_font\\" /Fe"%HERE%build\canvas_test.exe" || exit /b 1
rem shelf_sample.exe: main\shelf\shelf_view drawn on the canvas with real thumbnails
rem (pictures of the bookshelf, and layout checks). The UTF-8 manifest lets the
rem Japanese file names of its sample library work with the narrow file calls.
if not exist "%HERE%build\shelf_sample" mkdir "%HERE%build\shelf_sample"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /D__LINUX__ /D_USE_MATH_DEFINES /DPNG_MAX_BUFFERED_PIXELS=32802 /DREADER_DATA_DIR="\"shelf_data\"" ^
  /FI"%HERE%stubs\host_compat.h" /FI"%HERE%stubs\posix_compat.h" ^
  /I"%HERE%stubs" /I"%C%\page_image" /I"%C%\simd" /I"%C%\progressive_jpeg" /I"%C%\jpegdec\src" /I"%C%\pngdec\src" ^
  /I"%C%\miniz\include" /I"%C%\libwebp" /I"%W%" /I"%ROOT%\main\viewer" /I"%ROOT%\main\shelf" ^
  /I"%F%" /I"%ROOT%\main\ui" ^
  "%HERE%shelf_sample.cpp" "%ROOT%\main\shelf\shelf_view.cc" "%ROOT%\main\shelf\library.cc" ^
  "%ROOT%\main\shelf\thumbs.cc" "%ROOT%\main\shelf\last_book.cc" "%ROOT%\main\shelf\recent_books.cc" "%ROOT%\main\shelf\folder_cover.cc" ^
  "%ROOT%\main\ui\item_menu.cc" "%ROOT%\main\ui\page_slider.cc" "%ROOT%\main\ui\canvas.cc" ^
  "%ROOT%\main\ui\battery_icon.cc" "%ROOT%\main\ui\screen_icons.cc" %UF% ^
  "%ROOT%\main\viewer\cbz_book.cc" ^
  "%C%\page_image\PageImage.cpp" "%C%\simd\simd.c" "%C%\page_image\PageImageWebp.cpp" ^
  "%C%\progressive_jpeg\ProgressiveJpeg.cpp" ^
  "%C%\jpegdec\src\JPEGDEC.cpp" ^
  "%C%\pngdec\src\PNGdec.cpp" "%C%\pngdec\src\adler32.c" "%C%\pngdec\src\crc32.c" "%C%\pngdec\src\infback.c" ^
  "%C%\pngdec\src\inffast.c" "%C%\pngdec\src\inflate.c" "%C%\pngdec\src\inftrees.c" "%C%\pngdec\src\zutil.c" ^
  "%C%\miniz\miniz.c" "%HERE%build\webp.lib" ^
  /Fo"%HERE%build\shelf_sample\\" /Fe"%HERE%build\shelf_sample.exe" ^
  /link /MANIFEST:EMBED /MANIFESTINPUT:"%HERE%utf8.manifest" || exit /b 1
rem shelf_prep_test.exe: the bookshelf's pages drawn ahead (docs/shelf-ja.md 8.)
rem against the pages drawn at once; covers from make_free_cbz.py (image\sample\free\).
if not exist "%HERE%build\shelf_prep" mkdir "%HERE%build\shelf_prep"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /D__LINUX__ /D_USE_MATH_DEFINES /DPNG_MAX_BUFFERED_PIXELS=32802 /DREADER_DATA_DIR="\"shelf_data\"" ^
  /FI"%HERE%stubs\host_compat.h" /FI"%HERE%stubs\posix_compat.h" ^
  /I"%HERE%stubs" /I"%C%\page_image" /I"%C%\simd" /I"%C%\progressive_jpeg" /I"%C%\jpegdec\src" /I"%C%\pngdec\src" ^
  /I"%C%\miniz\include" /I"%C%\libwebp" /I"%W%" /I"%ROOT%\main\viewer" /I"%ROOT%\main\shelf" ^
  /I"%F%" /I"%ROOT%\main\ui" ^
  "%HERE%shelf_prep_test.cpp" "%ROOT%\main\shelf\shelf_view.cc" "%ROOT%\main\shelf\library.cc" ^
  "%ROOT%\main\shelf\thumbs.cc" "%ROOT%\main\shelf\last_book.cc" "%ROOT%\main\shelf\recent_books.cc" "%ROOT%\main\shelf\folder_cover.cc" ^
  "%ROOT%\main\ui\canvas.cc" "%ROOT%\main\ui\battery_icon.cc" "%ROOT%\main\ui\screen_icons.cc" %UF% ^
  "%ROOT%\main\viewer\cbz_book.cc" ^
  "%C%\page_image\PageImage.cpp" "%C%\simd\simd.c" "%C%\page_image\PageImageWebp.cpp" ^
  "%C%\progressive_jpeg\ProgressiveJpeg.cpp" ^
  "%C%\jpegdec\src\JPEGDEC.cpp" ^
  "%C%\pngdec\src\PNGdec.cpp" "%C%\pngdec\src\adler32.c" "%C%\pngdec\src\crc32.c" "%C%\pngdec\src\infback.c" ^
  "%C%\pngdec\src\inffast.c" "%C%\pngdec\src\inflate.c" "%C%\pngdec\src\inftrees.c" "%C%\pngdec\src\zutil.c" ^
  "%C%\miniz\miniz.c" "%HERE%build\webp.lib" ^
  /Fo"%HERE%build\shelf_prep\\" /Fe"%HERE%build\shelf_prep_test.exe" ^
  /link /MANIFEST:EMBED /MANIFESTINPUT:"%HERE%utf8.manifest" || exit /b 1
rem settings_sample.exe: main\ui\settings_screen drawn on the canvas (pictures of the
rem tabs, the quality page and the pop-ups, and layout / tap checks).
if not exist "%HERE%build\settings_sample" mkdir "%HERE%build\settings_sample"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /I"%HERE%stubs" /I"%F%" /I"%ROOT%\main\ui" /I"%ROOT%\main\app" /I"%ROOT%\main\viewer" ^
  "%HERE%settings_sample.cpp" "%ROOT%\main\ui\settings_screen.cc" "%ROOT%\main\ui\canvas.cc" ^
  "%ROOT%\main\app\device_settings.cc" "%ROOT%\main\app\clock_fields.cc" "%ROOT%\main\viewer\reading_settings.cc" %UF% ^
  /Fo"%HERE%build\settings_sample\\" /Fe"%HERE%build\settings_sample.exe" || exit /b 1
rem reader_ui_sample.exe: main\ui\{quality_panel,page_slider,light_panel,status_bar}
rem over a stand-in page (pictures, enlarged details, and layout / tap checks).
if not exist "%HERE%build\reader_ui_sample" mkdir "%HERE%build\reader_ui_sample"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /I"%HERE%stubs" /I"%F%" /I"%ROOT%\main\ui" /I"%ROOT%\main\viewer" /I"%ROOT%\main\app" ^
  "%HERE%reader_ui_sample.cpp" "%ROOT%\main\ui\quality_panel.cc" "%ROOT%\main\ui\page_slider.cc" ^
  "%ROOT%\main\ui\light_panel.cc" "%ROOT%\main\ui\status_bar.cc" "%ROOT%\main\ui\battery_icon.cc" "%ROOT%\main\ui\sleep_badge.cc" ^
  "%ROOT%\main\ui\canvas.cc" "%ROOT%\main\viewer\reading_settings.cc" %UF% ^
  /Fo"%HERE%build\reader_ui_sample\\" /Fe"%HERE%build\reader_ui_sample.exe" || exit /b 1
rem epub_ui_test.exe: the EPUB reader's UI layout (main\ui\{text_panel,toc_list}, the
rem slider's button, the status bar's chapter; stage E3), with PGMs when given a folder.
if not exist "%HERE%build\epub_ui" mkdir "%HERE%build\epub_ui"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /I"%HERE%stubs" /I"%F%" /I"%ROOT%\main\ui" /I"%ROOT%\main\viewer" /I"%C%\epub" /I"%C%\text_font" ^
  "%HERE%epub_ui_test.cpp" "%ROOT%\main\ui\text_panel.cc" "%ROOT%\main\ui\toc_list.cc" ^
  "%ROOT%\main\ui\page_slider.cc" "%ROOT%\main\ui\status_bar.cc" "%ROOT%\main\ui\battery_icon.cc" ^
  "%ROOT%\main\ui\canvas.cc" "%C%\epub\text_settings.cc" "%C%\text_font\font_catalog.cc" %UF% ^
  /Fo"%HERE%build\epub_ui\\" /Fe"%HERE%build\epub_ui_test.exe" || exit /b 1
rem usb_screen_sample.exe: main\ui\usb_screen in each state and main\app\usb_exit_hint
rem (the way out from the key settings), with checks.
if not exist "%HERE%build\usb_screen" mkdir "%HERE%build\usb_screen"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /I"%HERE%stubs" /I"%F%" /I"%ROOT%\main\ui" /I"%ROOT%\main\app" ^
  "%HERE%usb_screen_sample.cpp" "%ROOT%\main\ui\usb_screen.cc" "%ROOT%\main\ui\battery_icon.cc" ^
  "%ROOT%\main\ui\canvas.cc" "%ROOT%\main\app\usb_exit_hint.cc" "%ROOT%\main\app\device_settings.cc" %UF% ^
  /Fo"%HERE%build\usb_screen\\" /Fe"%HERE%build\usb_screen_sample.exe" || exit /b 1
rem sleep_screen_sample.exe: looks for the sleep and power-off screens (the mark over
rem a cover, the picture screens; docs/ui-ja.md), with checks.
rem sleep_look_png.py runs it and makes the PNGs in image\ui-sample\.
if not exist "%HERE%build\sleep_screen" mkdir "%HERE%build\sleep_screen"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /bigobj /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /I"%HERE%stubs" /I"%F%" /I"%ROOT%\main\ui" ^
  "%HERE%sleep_screen_sample.cpp" "%ROOT%\main\ui\sleep_badge.cc" "%ROOT%\main\ui\logo_screen.cc" ^
  "%ROOT%\main\ui\canvas.cc" %UF% ^
  /Fo"%HERE%build\sleep_screen\\" /Fe"%HERE%build\sleep_screen_sample.exe" || exit /b 1
rem home_sample.exe: looks for the home screen, the books read lately
rem (docs/home-ja.md), with layout checks. home_look_png.py
rem runs it and makes the PNGs in image\ui-sample\.
if not exist "%HERE%build\home" mkdir "%HERE%build\home"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /D__LINUX__ /D_USE_MATH_DEFINES /DPNG_MAX_BUFFERED_PIXELS=32802 /DREADER_DATA_DIR="\"home_data\"" ^
  /FI"%HERE%stubs\host_compat.h" /FI"%HERE%stubs\posix_compat.h" ^
  /I"%HERE%stubs" /I"%C%\page_image" /I"%C%\simd" /I"%C%\progressive_jpeg" /I"%C%\jpegdec\src" /I"%C%\pngdec\src" ^
  /I"%C%\miniz\include" /I"%C%\libwebp" /I"%W%" /I"%ROOT%\main\viewer" /I"%ROOT%\main\shelf" ^
  /I"%F%" /I"%ROOT%\main\ui" ^
  "%HERE%home_sample.cpp" "%ROOT%\main\shelf\home_view.cc" "%ROOT%\main\shelf\thumbs.cc" "%ROOT%\main\shelf\library.cc" ^
  "%ROOT%\main\shelf\packed_scale.cc" "%ROOT%\main\ui\text_cover.cc" ^
  "%ROOT%\main\ui\canvas.cc" "%ROOT%\main\ui\battery_icon.cc" %UF% ^
  "%ROOT%\main\viewer\cbz_book.cc" ^
  "%C%\page_image\PageImage.cpp" "%C%\simd\simd.c" "%C%\page_image\PageImageWebp.cpp" ^
  "%C%\progressive_jpeg\ProgressiveJpeg.cpp" ^
  "%C%\jpegdec\src\JPEGDEC.cpp" ^
  "%C%\pngdec\src\PNGdec.cpp" "%C%\pngdec\src\adler32.c" "%C%\pngdec\src\crc32.c" "%C%\pngdec\src\infback.c" ^
  "%C%\pngdec\src\inffast.c" "%C%\pngdec\src\inflate.c" "%C%\pngdec\src\inftrees.c" "%C%\pngdec\src\zutil.c" ^
  "%C%\miniz\miniz.c" "%HERE%build\webp.lib" ^
  /Fo"%HERE%build\home\\" /Fe"%HERE%build\home_sample.exe" ^
  /link /MANIFEST:EMBED /MANIFESTINPUT:"%HERE%utf8.manifest" || exit /b 1
rem progress_path_test.exe: where the reading places are kept (main\viewer\progress_path,
rem docs/storage-ja.md 2.3).
if not exist "%HERE%build\progress_path" mkdir "%HERE%build\progress_path"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /FI"%HERE%stubs\posix_compat.h" /I"%HERE%stubs" /I"%ROOT%\main\viewer" ^
  "%HERE%progress_path_test.cpp" "%ROOT%\main\viewer\progress_path.cc" ^
  /Fo"%HERE%build\progress_path\\" /Fe"%HERE%build\progress_path_test.exe" || exit /b 1
rem diag_test.exe WORKDIR: the diagnostic records' parts (main\app\diag_core, diag_ring;
rem docs/storage-ja.md): power-up counts and their file, a failed power-up's line,
rem the size limit, the log ring and which lines start a record.
if not exist "%HERE%build\diag" mkdir "%HERE%build\diag"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%\main\app" ^
  "%HERE%diag_test.cpp" "%ROOT%\main\app\diag_core.cc" "%ROOT%\main\app\diag_ring.cc" ^
  /Fo"%HERE%build\diag\\" /Fe"%HERE%build\diag_test.exe" || exit /b 1
rem key_events_test.exe: key presses kept while the main loop is blocked (main\app\key_events.h):
rem one pending press per key, a late release of a long press, the key never left down.
if not exist "%HERE%build\key_events" mkdir "%HERE%build\key_events"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /I"%ROOT%\main\app" ^
  "%HERE%key_events_test.cpp" ^
  /Fo"%HERE%build\key_events\\" /Fe"%HERE%build\key_events_test.exe" || exit /b 1
rem key_sound_test.exe [DIR]: the operation sounds (main\app\key_sound; docs/development-ja.md):
rem lengths, peaks, starts and ends at 0, no clipping, distinct pitches. DIR: also WAV files to listen to.
if not exist "%HERE%build\key_sound" mkdir "%HERE%build\key_sound"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /I"%ROOT%\main\app" ^
  "%HERE%key_sound_test.cpp" "%ROOT%\main\app\key_sound.cc" ^
  /Fo"%HERE%build\key_sound\\" /Fe"%HERE%build\key_sound_test.exe" || exit /b 1
rem home_prep_test.exe: the home screen's pages drawn ahead (docs/home-ja.md)
rem against the pages drawn at once; pictures from loaders in memory.
if not exist "%HERE%build\home_prep" mkdir "%HERE%build\home_prep"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /D__LINUX__ /D_USE_MATH_DEFINES /DPNG_MAX_BUFFERED_PIXELS=32802 /DREADER_DATA_DIR="\"home_data\"" ^
  /FI"%HERE%stubs\host_compat.h" /FI"%HERE%stubs\posix_compat.h" ^
  /I"%HERE%stubs" /I"%C%\page_image" /I"%C%\simd" /I"%C%\progressive_jpeg" /I"%C%\jpegdec\src" /I"%C%\pngdec\src" ^
  /I"%C%\miniz\include" /I"%C%\libwebp" /I"%W%" /I"%ROOT%\main\viewer" /I"%ROOT%\main\shelf" ^
  /I"%F%" /I"%ROOT%\main\ui" ^
  "%HERE%home_prep_test.cpp" "%ROOT%\main\shelf\home_view.cc" "%ROOT%\main\shelf\thumbs.cc" "%ROOT%\main\shelf\library.cc" ^
  "%ROOT%\main\shelf\packed_scale.cc" "%ROOT%\main\ui\text_cover.cc" ^
  "%ROOT%\main\ui\canvas.cc" "%ROOT%\main\ui\battery_icon.cc" %UF% ^
  "%ROOT%\main\viewer\cbz_book.cc" ^
  "%C%\page_image\PageImage.cpp" "%C%\simd\simd.c" "%C%\page_image\PageImageWebp.cpp" ^
  "%C%\progressive_jpeg\ProgressiveJpeg.cpp" ^
  "%C%\jpegdec\src\JPEGDEC.cpp" ^
  "%C%\pngdec\src\PNGdec.cpp" "%C%\pngdec\src\adler32.c" "%C%\pngdec\src\crc32.c" "%C%\pngdec\src\infback.c" ^
  "%C%\pngdec\src\inffast.c" "%C%\pngdec\src\inflate.c" "%C%\pngdec\src\inftrees.c" "%C%\pngdec\src\zutil.c" ^
  "%C%\miniz\miniz.c" "%HERE%build\webp.lib" ^
  /Fo"%HERE%build\home_prep\\" /Fe"%HERE%build\home_prep_test.exe" ^
  /link /MANIFEST:EMBED /MANIFESTINPUT:"%HERE%utf8.manifest" || exit /b 1
rem epub_shelf_test.exe: stage E4 (docs/epub-ja.md): the EPUB bookshelf's index,
rem the places read with the share, the role HOME's order, the history's two kinds, the
rem EPUB bookshelf's list, the home screen with EPUBs, the text cover; PGMs with an OUT_DIR.
if not exist "%HERE%build\epub_shelf" mkdir "%HERE%build\epub_shelf"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /DREADER_DATA_DIR="\"epub_shelf_data\"" ^
  /FI"%HERE%stubs\host_compat.h" /FI"%HERE%stubs\posix_compat.h" ^
  /I"%HERE%stubs" /I"%F%" /I"%ROOT%\main\ui" /I"%ROOT%\main\shelf" /I"%ROOT%\main\viewer" /I"%ROOT%\main\app" ^
  /I"%C%\epub" /I"%C%\page_image" /I"%C%\simd" /D__LINUX__ ^
  "%HERE%epub_shelf_test.cpp" "%ROOT%\main\shelf\epub_shelf_view.cc" "%ROOT%\main\shelf\epub_index.cc" ^
  "%ROOT%\main\shelf\library.cc" "%ROOT%\main\shelf\recent_books.cc" "%ROOT%\main\shelf\home_view.cc" ^
  "%ROOT%\main\shelf\packed_scale.cc" "%ROOT%\main\ui\text_cover.cc" "%ROOT%\main\ui\screen_icons.cc" ^
  "%ROOT%\main\ui\canvas.cc" "%ROOT%\main\ui\battery_icon.cc" "%ROOT%\main\ui\gesture.cc" ^
  "%C%\epub\position.cc" %UF% ^
  /Fo"%HERE%build\epub_shelf\\" /Fe"%HERE%build\epub_shelf_test.exe" ^
  /link /MANIFEST:EMBED /MANIFESTINPUT:"%HERE%utf8.manifest" || exit /b 1
rem EPUB (stage E0): components\{epub,expat,text_font} and FreeType; see build_epub.cmd.
call "%HERE%build_epub.cmd" || exit /b 1
rem text_cover_sample.exe: candidate frames for the text cover (main\ui\text_cover),
rem as PGM sheets: build\text_cover_sample.exe build\text_cover\cover
if not exist "%HERE%build\text_cover" mkdir "%HERE%build\text_cover"
cl /nologo /O2 /EHsc /std:c++17 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /I"%HERE%stubs" /I"%F%" /I"%ROOT%\main\ui" ^
  "%HERE%text_cover_sample.cpp" "%ROOT%\main\ui\text_cover.cc" "%ROOT%\main\ui\canvas.cc" %UF% ^
  /Fo"%HERE%build\text_cover\\" /Fe"%HERE%build\text_cover_sample.exe" || exit /b 1
