#include <async/awaitable_get.h>
#include <chrono>
#include <filesystem>
#include <history/sqlite.hpp>
#include <history/zstd.hpp>
#include <iostream>
#include <random>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>

#include <psapi.h>
#else
#include <sys/resource.h>
#endif
using namespace history;
using async::awaitable_get;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;
double elapsed(Clock::time_point t) {
  return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}
struct Timed : Storage {
  Store db;
  double io = 0;
  Task<Object> read(std::string key) override {
    auto t = Clock::now();
    auto result = db->read(std::move(key));
    io += elapsed(t);
    return result;
  }
  Task<void> apply(Batch batch, Cancel c) override {
    auto t = Clock::now();
    auto result = db->apply(std::move(batch), c);
    io += elapsed(t);
    return result;
  }
};
Bytes generate(int size, int index, std::string mode) {
  Bytes b;
  b.reserve(size + size / 5);
  std::mt19937 rng(1234 + index);
  if (mode == "binary") {
    b.resize(size);
    for (auto &c : b)
      c = char(rng());
    return b;
  }
  for (int i = 0; i < size / 20; i++) {
    if (mode == "drop" && i < index)
      continue;
    b += std::to_string(10000000 + i) + ",";
    b += std::to_string(1000000000 +
                        (mode == "rewrite" ? rng() % 1000000000 : i));
    b += '\n';
    if (mode == "insert" && i % 10 == 0 && index)
      b += std::to_string(index) + ",185\n";
  }
  if (mode == "cell")
    b[18] = char('0' + index % 10);
  if (mode == "width")
    b.insert(18, index, '0');
  if (mode == "append")
    for (int i = 0; i < index; i++)
      b += "1,185\n";
  return b;
}
int main(int argc, char **argv) {
  if (argc != 5)
    return 2;
  int size = std::stoi(argv[1]) * 1000000, n = std::stoi(argv[2]);
  std::string mode = argv[3], kind = argv[4];
  auto codec =
      kind == "plain" ? Compression{} : zstd(kind != "frame", kind == "ldm");
  auto store = std::make_shared<Timed>();
  const std::string path = "measure.db";
  if (fs::exists(path))
    return 3;
  store->db = sqlite_store(path).value();
  Document d(store, "data", codec);
  double commit = 0, restore = 0;
  Revisions all;
  Id total = 0;
  for (int i = 0; i < n; i++) {
    auto b = generate(size, i, mode);
    auto t = Clock::now();
    auto r = awaitable_get(d.commit(std::move(b))).value();
    commit += elapsed(t);
    total += r.encoded_size;
    all.push_back(r);
  }
  auto verify = [&](int begin) {
    for (int i = begin; i < n; ++i) {
      auto t = Clock::now();
      auto b = awaitable_get(d.restore(all[i].id)).value();
      restore += elapsed(t);
      if (b != generate(size, i, mode))
        throw std::runtime_error("round trip failed");
    }
  };
  verify(0);
  auto t = Clock::now();
  awaitable_get(d.retain_last(n - 1)).value();
  auto prune = elapsed(t);
  auto bytes = [](auto name) {
    return fs::exists(name) ? fs::file_size(name) : 0;
  };
  auto db = bytes(path), wal = bytes(path + "-wal") + bytes(path + "-shm");
  store->db.reset();
  store->db = sqlite_store(path, false).value();
  verify(1);
#ifdef _WIN32
  PROCESS_MEMORY_COUNTERS counters{};
  GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters));
  auto rss = counters.PeakWorkingSetSize;
#else
  rusage usage{};
  getrusage(RUSAGE_SELF, &usage);
  auto rss = usage.ru_maxrss;
#ifndef __APPLE__
  rss *= 1024;
#endif
#endif
  std::cout << commit / n << " " << restore / (2 * n - 1) << " " << prune << " "
            << store->io << " " << total << " " << db << " " << wal << " "
            << rss << std::endl;
}

