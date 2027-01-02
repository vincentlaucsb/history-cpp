#include <async/awaitable_get.h>
#include <chrono>
#include <csv.hpp>
#include <fstream>
#include <history/filesystem.hpp>
#include <history/metrics.hpp>
#include <history/sqlite.hpp>
#include <iostream>
#include <sstream>
#ifdef OLD_PIN
#include "archive.hpp"
#endif
#ifdef _WIN32
#include <psapi.h>
#include <windows.h>
#else
#include <sys/resource.h>
#endif
using namespace history;
using async::awaitable_get;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

auto peak() {
#ifdef _WIN32
  PROCESS_MEMORY_COUNTERS counters{};
  GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof counters);
  return counters.PeakWorkingSetSize;
#else
  rusage r{};
  getrusage(RUSAGE_SELF, &r);
#ifdef __APPLE__
  return r.ru_maxrss;
#else
  return r.ru_maxrss * 1024;
#endif
#endif
}
#ifdef OLD_PIN
void seed(bool zip, Compression codec, int rows) {
  fs::create_directories(".history");
  Bytes data = "weight,description\r\n";
  for (int i = 1; i < rows; ++i)
    data += "185,weighted squat\r\n";
  auto write = [&] { std::ofstream("large.csv", std::ios::binary) << data; };
  write();
  Bytes image;
  std::optional<Document> doc;
  if (!zip) {
    auto store = sqlite_store(".history/history.db").value();
    doc =
        awaitable_get(open_file(store, "large.csv", {codec})).value().document;
  }
  for (int i = 0; i < 30; ++i) {
    // Insert a 20-byte row near the beginning, evict the final one.
    data.resize(data.size() - 20);
    data.insert(20, std::to_string(100 + i) + ",weighted squat\r\n");
    if (zip)
      image = portable::append(image, data, ".csv", Origin::local, 30).value();
    else
      (void)awaitable_get(doc->commit(data)).value();
  }
  if (zip)
    std::ofstream(".history/large.csv.zip", std::ios::binary) << image;
  write();
}
#endif
int main(int argc, char **argv) {
  if (argc < 2)
    return 2;
  const std::string kind = argv[1];
  bool zip = kind == "zip";
  auto codec = zstd(kind == "ref");
#ifdef OLD_PIN
  if (argc == 3 && std::string_view(argv[2]) != "save") {
    if (fs::exists("large.csv") || fs::exists(".history"))
      return 2;
    seed(zip, codec, std::stoi(argv[2]));
    return 0;
  }
#endif
  auto ctx =
      zip ? Context::ZipStorage() : Context::SqliteStorage({.codec = codec});
  Clock::time_point start;
  auto begin = [&] {
    metrics::reset();
    start = Clock::now();
  };
  auto report = [&](const char *name) {
    auto ms =
        std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    auto m = metrics::get();
    std::cout << kind << ',' << name << ',' << ms << ',' << m.metadata_reads
              << ',' << m.source_bytes << ',' << m.archive_bytes << ','
              << m.blob_bytes << ',' << m.entries << ',' << m.decoded_bytes
              << ',' << m.verifications << ',' << m.base_bytes << ','
              << m.window_bytes << ',' << peak() << std::endl;
  };
  if (argc == 3 && std::string_view(argv[2]) == "save") {
    if (fs::exists("init.csv") || fs::exists("edit.csv") ||
        fs::exists(".history"))
      return 2;
    std::ofstream("init.csv", std::ios::binary) << "weight\n185\n";
    std::ofstream("edit.csv", std::ios::binary) << "weight\n186\n";
    begin();
    auto first = awaitable_get(ctx.open("init.csv")).value();
    report("fresh");
#ifndef OLD_PIN
    if (metrics::get().source_bytes ||
        !awaitable_get(first.list()).value().empty())
      return 9;
#endif
    begin();
    (void)awaitable_get(ctx.save("edit.csv", "weight\n187\n")).value();
    report("save");
    auto check = awaitable_get(ctx.open("edit.csv")).value();
    auto edits = awaitable_get(check.list()).value();
    return edits.size() == 2 &&
                   awaitable_get(check.read(edits[0].id)).value() ==
                       "weight\n186\n"
               ? 0
               : 10;
  }
  begin();
  auto file = awaitable_get(ctx.open("large.csv")).value();
  report("open");
  begin();
  auto revisions = awaitable_get(file.list()).value();
  report("list");
  if (revisions.size() != 30)
    return 3;
  auto id = revisions.at(13).id;
  auto open = [&] {
#ifdef OLD_PIN
    return std::istringstream(awaitable_get(file.read(id)).value());
#else
    return awaitable_get(file.stream(id)).value();
#endif
  };
  begin();
  {
    auto input = open();
    report("setup");
    if (input.get() != 'w')
      return 4;
    report("byte");
    begin();
  }
  report("cancel");
  begin();
  {
    auto input = open();
    csv::CSVReader csv(
        input,
        csv::CSVFormat::guess_csv().threading(false).chunk_size(512 * 1024));
    report("parser");
    csv::CSVRow row;
    for (int i = 0; i < 200; ++i)
      if (!csv.read_row(row) || (i == 0 && row[0].get<int>() != 113))
        return 5;
    report("page");
#ifndef OLD_PIN
    auto m = metrics::get();
    if (revisions.at(13).content.size > 1000000 &&
        (input.validated() || m.decoded_bytes > m.base_bytes + 1024 * 1024 ||
         m.entries != (kind == "ref" ? 2 : 1)))
      return 6;
#endif
  }
  begin();
  {
    auto input = open();
    char block[65536];
    std::uint64_t size = 0;
    while (input.read(block, sizeof block) || input.gcount())
      size += input.gcount();
    if (size != revisions.at(13).content.size)
      return 7;
#ifndef OLD_PIN
    if (!input.validated() || input.error())
      return 8;
#endif
    report("full");
  }
}
