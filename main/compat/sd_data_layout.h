/**
 * @file sd_data_layout.h
 * @brief Skeleton stand-in for the vendor storage/sd_data_layout.h.
 *
 * The vendor firmware creates its /metalio/e-ink/... folders after a mount.
 * The skeleton does not create anything on the card.
 */

#pragma once

namespace sd_data {
inline void Prepare() {}
} // namespace sd_data

inline bool SdEnsureAppLayout() { return true; }
