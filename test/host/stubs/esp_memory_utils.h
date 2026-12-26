// Host stand-in for ESP-IDF esp_memory_utils.h: nothing is internal RAM.
#pragma once
inline bool esp_ptr_internal(const void*) { return false; }
