// Host stand-in for the POSIX calls main/viewer/page_store uses (store_test only).
#pragma once
#include <io.h>
#include <stdio.h>
inline int fsync(int fd) {
  return _commit(fd);
}
