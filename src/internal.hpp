#pragma once
#include <history/history.hpp>
namespace history::detail {
struct Entry : History {
  Id sequence{};
  std::string identity;
};
struct Catalog {
  Id token{}, next = 1;
  std::map<DocumentId, Entry> docs;
};
Task<Catalog> load(Store);
Task<void> publish(Store, Catalog, Batch = {}, Cancel = {});
Task<Bytes> restore(Store, Compression, const Entry &, Id token, Id id);
inline bool stopped(const Cancel &c) { return c && c(); }
} // namespace history::detail
