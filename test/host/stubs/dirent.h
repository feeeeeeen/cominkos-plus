// Host stand-in for POSIX dirent.h on MSVC (opendir / readdir / closedir
// over _findfirst), enough for main/shelf and main/viewer.
#pragma once
#include <io.h>
#include <cstdlib>
#include <cstring>
#include <string>

#define DT_UNKNOWN 0
#define DT_REG 8
#define DT_DIR 4

struct dirent {
  unsigned char d_type;
  char d_name[260];
};

struct DIR {
  intptr_t handle = -1;
  _finddata_t data{};
  bool first = true;
  dirent entry{};
};

inline DIR* opendir(const char* path) {
  DIR* d = new DIR;
  const std::string pattern = std::string(path) + "/*";
  d->handle = _findfirst(pattern.c_str(), &d->data);
  if (d->handle == -1) {
    delete d;
    return nullptr;
  }
  return d;
}

inline dirent* readdir(DIR* d) {
  for (;;) {
    if (!d->first && _findnext(d->handle, &d->data) != 0) return nullptr;
    d->first = false;
    if (std::strcmp(d->data.name, ".") == 0 || std::strcmp(d->data.name, "..") == 0) continue;
    std::strncpy(d->entry.d_name, d->data.name, sizeof(d->entry.d_name) - 1);
    d->entry.d_type = (d->data.attrib & _A_SUBDIR) ? DT_DIR : DT_REG;
    return &d->entry;
  }
}

inline int closedir(DIR* d) {
  if (d->handle != -1) _findclose(d->handle);
  delete d;
  return 0;
}
