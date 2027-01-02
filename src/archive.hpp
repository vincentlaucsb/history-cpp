#pragma once
#include <history/history.hpp>
#ifndef __EMSCRIPTEN__
#include <filesystem>
#endif
namespace history::portable {
struct Index {
  Id generation{};
  std::string extension;
  Revisions rows;
};
Result<Index> inspect(const Bytes &, bool verify = false);
Result<Bytes> extract(const Bytes &, Id);
#ifndef __EMSCRIPTEN__
Index directory(const std::filesystem::path &);
InputStream member(const std::filesystem::path &, Id);
#endif
Result<Bytes> append(const Bytes &, const Bytes &, std::string extension,
                     Origin, size_t keep);
} // namespace history::portable
