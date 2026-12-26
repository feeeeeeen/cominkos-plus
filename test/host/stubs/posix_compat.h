// Force-included in the MSVC build of shelf_test only (build.cmd /FI): the
// POSIX file calls main/shelf uses.
#pragma once
#if defined(_MSC_VER)
#include <direct.h>
#include <sys/stat.h>
#include <sys/types.h>
#define mkdir(path, mode) _mkdir(path)
#endif
