// Host stand-in for POSIX strings.h on MSVC.
#pragma once
#include <string.h>
#define strcasecmp _stricmp
