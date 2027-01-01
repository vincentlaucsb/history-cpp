#include <async/awaitable_get.h>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <history/zstd.hpp>
using namespace history;
using async::awaitable_get;
int main(int argc, char **argv) {
  assert(argc == 3);
  auto s = memory_store();
  Document doc(s, "workouts", zstd());
  std::filesystem::path dir(argv[2]);
  if (std::string(argv[1]) == "write") {
    auto rev = awaitable_get(doc.commit(Bytes("185\0\xff", 5))).value();
    for (auto k : {std::string("catalog"), "p" + std::to_string(rev.payload)})
      std::ofstream(dir / k, std::ios::binary)
          << *awaitable_get(s->read(k))->value;
  } else {
    Batch batch;
    for (auto &entry : std::filesystem::directory_iterator(dir)) {
      std::ifstream file(entry.path(), std::ios::binary);
      batch.puts[entry.path().filename().string()] = {
          std::istreambuf_iterator<char>(file), {}};
    }
    awaitable_get(s->apply(std::move(batch))).value();
    auto list = awaitable_get(doc.list()).value();
    assert(list.size() == 2 && list.back().reference == list.front().id);
    assert(awaitable_get(doc.restore(list.back().id)) ==
           Bytes("1850\0\xff", 6));
  }
}
