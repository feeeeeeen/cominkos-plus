// Force-included in the MSVC host build only (build.cmd /FI): GCC built-ins
// and types the decoders use that MSVC lacks.
#pragma once
#if defined(_MSC_VER)
#include <stdlib.h>
#define __builtin_bswap16(x) _byteswap_ushort(x)
#define __builtin_bswap32(x) _byteswap_ulong(x)
typedef unsigned int uint;
#endif
