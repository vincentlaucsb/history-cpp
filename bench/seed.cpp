#include <async/awaitable_get.h>
#include <chrono>
#include <fstream>
#include <history/filesystem.hpp>
#include <history/sqlite.hpp>
#include <history/zstd.hpp>
#include <iostream>
using namespace history;
using async::awaitable_get;
namespace fs = std::filesystem;
int main() {
  fs::create_directory("store");
  const char *db = "store/revisions.sqlite";
  if (fs::exists(db) || fs::exists("small.csv") || fs::exists("large.csv") ||
      fs::exists("moved.csv"))
    return 2;
  {
    auto store = sqlite_store(db).value();
    std::ofstream("small.csv", std::ios::binary) << "weight\n999\n";
    auto d = *awaitable_get(open_file(store, "small.csv", {zstd()}))->document;
    for (int i = 0; i < 1000; i++)
      awaitable_get(d.commit("weight\n" + std::to_string(i) + "\n")).value();
    Bytes b = "weight,description\r\n";
    for (int i = 1; i < 2500000; i++)
      b += "185,weighted squat\r\n";
    std::ofstream("large.csv", std::ios::binary) << b;
    auto big =
        *awaitable_get(open_file(store, "large.csv", {zstd()}))->document;
    for (int i = 0; i < 3; i++) {
      b[22] = char('3' + i);
      awaitable_get(big.commit(b)).value();
    }
  }
  fs::rename("large.csv", "moved.csv");
  auto start = std::chrono::steady_clock::now();
  auto r = awaitable_get(open_file(sqlite_store(db, false).value(), "moved.csv",
                                   {zstd()}))
               .value();
  if (r.decision != Decision::reconnected)
    return 3;
  std::cout << "Reopen and resolve move (ms) "
            << std::chrono::duration<double, std::milli>(
                   std::chrono::steady_clock::now() - start)
                   .count()
            << " bytes " << fs::file_size("moved.csv") << "\n";
}
