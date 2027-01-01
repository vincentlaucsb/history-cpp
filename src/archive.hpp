#pragma once
#include <history/history.hpp>
namespace history::portable {
struct Index {
  Id generation{};
  std::string extension;
  Revisions rows;
};
Result<Index> inspect(const Bytes &, bool verify = false);
Result<Bytes> extract(const Bytes &, Id);
Result<Bytes> append(const Bytes &, const Bytes &, std::string extension,
                     Origin, size_t keep);
} // namespace history::portable
