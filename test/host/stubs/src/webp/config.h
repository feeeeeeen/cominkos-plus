// Host build only (build.cmd /DHAVE_CONFIG_H): an empty libwebp config, so
// that cpu.h does not turn on the SSE2 / SSE4.1 / AVX2 paths for MSVC x64
// (their files are not in components/libwebp, as on the device).
#pragma once
