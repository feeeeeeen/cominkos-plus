@echo off
rem EPUB stage E0 (docs/epub-ja.md): components\{epub,expat,text_font} on the PC.
rem Called at the end of build.cmd; can be run alone. Builds:
rem   build\epub\freetype.lib  FreeType 2.14.3 (FTL) from the vendor tree's managed
rem                            component, compiled in place (nothing copied; the
rem                            modules are test\host\freetype_config). Kept once built:
rem                            delete it to build again.
rem   build\epub_test.exe      the automatic checks (ALL OK)
rem   build\epub_sample.exe    pages of an EPUB as PGMs (epub_look_png.py makes the PNGs)
setlocal
set HERE=%~dp0
set ROOT=%HERE%..\..
set C=%ROOT%\components
set FT=%ROOT%\reference\Metalio-E-INK4-Plus\managed_components\espressif__freetype\freetype
set VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -property installationPath`) do set VS=%%i
where cl >nul 2>nul || call "%VS%\Common7\Tools\VsDevCmd.bat" -arch=x64 -no_logo >nul || exit /b 1
if not exist "%HERE%build\epub" mkdir "%HERE%build\epub"
if not exist "%HERE%build\epub\ft" mkdir "%HERE%build\epub\ft"
if not exist "%HERE%build\epub\freetype.lib" (
  if not exist "%FT%\src\base\ftbase.c" (
    echo FreeType sources not found: %FT%
    echo Build the vendor firmware in reference\Metalio-E-INK4-Plus once ^(test\host\README.md^) so its managed components are downloaded.
    exit /b 1
  )
  cl /nologo /c /O2 /W0 /utf-8 /DFT2_BUILD_LIBRARY /D_CRT_SECURE_NO_WARNINGS ^
    /I"%HERE%freetype_config" /I"%FT%\include" ^
    "%FT%\src\base\ftsystem.c" "%FT%\src\base\ftinit.c" "%FT%\src\base\ftdebug.c" "%FT%\src\base\ftbase.c" ^
    "%FT%\src\base\ftbitmap.c" "%FT%\src\base\ftglyph.c" "%FT%\src\base\ftbbox.c" "%FT%\src\base\ftmm.c" ^
    "%FT%\src\truetype\truetype.c" "%FT%\src\sfnt\sfnt.c" "%FT%\src\smooth\smooth.c" "%FT%\src\cff\cff.c" ^
    "%FT%\src\psaux\psaux.c" "%FT%\src\pshinter\pshinter.c" "%FT%\src\psnames\psnames.c" ^
    "%FT%\src\autofit\autofit.c" "%FT%\src\gzip\ftgzip.c" ^
    /Fo"%HERE%build\epub\ft\\" || exit /b 1
  lib /nologo /out:"%HERE%build\epub\freetype.lib" "%HERE%build\epub\ft\*.obj" || exit /b 1
)
rem expat (C) and the EPUB / font components (C++17, no exceptions as on the device).
cl /nologo /c /O2 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /DXML_POOR_ENTROPY=1 /DXML_STATIC /DXML_GE=0 /DXML_CONTEXT_BYTES=1024 /I"%C%\expat" ^
  "%C%\expat\xmlparse.c" "%C%\expat\xmlrole.c" "%C%\expat\xmltok.c" /Fo"%HERE%build\epub\\" || exit /b 1
cl /nologo /c /O2 /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /I"%C%\miniz\include" "%C%\miniz\miniz.c" ^
  /Fo"%HERE%build\epub\\" || exit /b 1
set EP=%C%\epub
set TF=%C%\text_font
set SRCS="%EP%\book.cc" "%EP%\chapter.cc" "%EP%\css.cc" "%EP%\frame.cc" "%EP%\page_draw.cc" "%EP%\paragraph.cc" "%EP%\position.cc" "%EP%\layout.cc" "%EP%\memory.cc" "%EP%\text_settings.cc" "%EP%\book_position.cc" ^
  "%EP%\text_font.cc" "%EP%\xml_walk.cc" "%TF%\vert_table.cc" "%TF%\ft_font.cc" "%TF%\font_catalog.cc"
set OBJS="%HERE%build\epub\xmlparse.obj" "%HERE%build\epub\xmlrole.obj" "%HERE%build\epub\xmltok.obj" ^
  "%HERE%build\epub\miniz.obj" "%HERE%build\epub\freetype.lib"
set CXX=cl /nologo /O2 /std:c++17 /W4 /wd4100 /wd4244 /wd4267 /wd4389 /wd4456 /wd4457 /utf-8 /D_CRT_SECURE_NO_WARNINGS ^
  /D_HAS_EXCEPTIONS=0 /DXML_STATIC /I"%EP%" /I"%TF%" /I"%C%\expat" /I"%C%\miniz\include" /I"%FT%\include"
%CXX% "%HERE%epub_test.cpp" %SRCS% %OBJS% /Fo"%HERE%build\epub\\" /Fe"%HERE%build\epub_test.exe" ^
  /link /MANIFEST:EMBED /MANIFESTINPUT:"%HERE%utf8.manifest" || exit /b 1
rem The sample decodes illustrations with components\page_image (PNG, JPEG, WebP), as the device would.
set W=%C%\libwebp\src
if not exist "%HERE%build\webp.lib" (
  echo build\webp.lib is made by build.cmd: run it once first.
  exit /b 1
)
if not exist "%HERE%build\epub\img" mkdir "%HERE%build\epub\img"
cl /nologo /c /O2 /EHsc /std:c++17 /W1 /utf-8 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS ^
  /D__LINUX__ /D_USE_MATH_DEFINES /DPNG_MAX_BUFFERED_PIXELS=32802 /FI"%HERE%stubs\host_compat.h" ^
  /I"%HERE%stubs" /I"%C%\page_image" /I"%C%\simd" /I"%C%\progressive_jpeg" /I"%C%\jpegdec\src" /I"%C%\pngdec\src" ^
  /I"%C%\miniz\include" /I"%C%\libwebp" /I"%W%" ^
  "%C%\page_image\PageImage.cpp" "%C%\simd\simd.c" "%C%\page_image\PageImageWebp.cpp" ^
  "%C%\progressive_jpeg\ProgressiveJpeg.cpp" "%C%\jpegdec\src\JPEGDEC.cpp" ^
  "%C%\pngdec\src\PNGdec.cpp" "%C%\pngdec\src\adler32.c" "%C%\pngdec\src\crc32.c" "%C%\pngdec\src\infback.c" ^
  "%C%\pngdec\src\inffast.c" "%C%\pngdec\src\inflate.c" "%C%\pngdec\src\inftrees.c" "%C%\pngdec\src\zutil.c" ^
  /Fo"%HERE%build\epub\img\\" || exit /b 1
%CXX% /I"%C%\page_image" /I"%HERE%stubs" "%HERE%epub_sample.cpp" %SRCS% %OBJS% "%HERE%build\epub\img\*.obj" ^
  "%HERE%build\webp.lib" /Fo"%HERE%build\epub\\" /Fe"%HERE%build\epub_sample.exe" ^
  /link /MANIFEST:EMBED /MANIFESTINPUT:"%HERE%utf8.manifest" || exit /b 1
