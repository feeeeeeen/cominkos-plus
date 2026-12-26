/**
 * @file sd_log_writer.h
 * @brief Skeleton stand-in for the vendor storage/sd_log_writer.h.
 *
 * The vendor firmware mirrors its log to the SD card and pauses that around
 * mount changes. The skeleton does not log to SD.
 */

#pragma once

inline void SdLogWriter_OnSdMounted() {}
inline void SdLogWriter_OnSdUnmounting() {}
