#pragma once
#include <cstdint>

namespace history::metrics {
struct Counts {
  std::uint64_t metadata_reads{}, source_bytes{}, archive_bytes{}, blob_bytes{},
      entries{}, decoded_bytes{}, verifications{}, fallback_bytes{},
      base_bytes{}, window_bytes{}, rename_probes{};
};
#ifdef HISTORY_METRICS
Counts get();
void reset();
void add(std::uint64_t Counts::*, std::uint64_t value = 1);
#else
inline void add(std::uint64_t Counts::*, std::uint64_t = 1) {}
#endif
} // namespace history::metrics
