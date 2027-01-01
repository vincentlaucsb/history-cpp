#include "contract.hpp"
#include <filesystem>
#include <history/sqlite.hpp>
#include <iostream>
using namespace history;
using async::awaitable_get;
int main(int argc, char **argv) {
  const char *db = "restart.db";
  if (argc == 2) {
    auto s = sqlite_store(db, false).value();
    auto token = awaitable_get(s->read("catalog"))->token;
    awaitable_get(
        s->apply({token, {{"junk", Bytes(8000000, 'x')}}, {"catalog", "p2"}},
                 []() -> bool { std::_Exit(77); }));
    return 0;
  }
  std::cout << "SQLite " << sqlite_version() << std::endl;
  std::filesystem::remove("contract.db");
  contract::check(sqlite_store("contract.db").value(),
                  sqlite_store("contract.db").value());
  std::filesystem::remove(db);
  assert(sqlite_store(db, false).error() == Error::missing_store);
  Bytes large(50000000, '\0');
  for (size_t i = 0; i < large.size(); ++i)
    large[i] = char(i);
  Id first;
  {
    auto a = sqlite_store(db).value(), b = sqlite_store(db, false).value();
    Document d(a, "data");
    first = awaitable_get(d.commit(large))->id;
    assert(awaitable_get(d.commit("second")));
    int n = 0;
    auto failed = awaitable_get(d.retain_last(1, [&] {
      if (++n != 3)
        return false;
      assert(awaitable_get(Document(b, "data").restore(first)) == large);
      return true;
    }));
    assert(!failed && failed.error() == Error::cancelled);
    assert(awaitable_get(d.list())->size() == 2);
  }
  auto status = std::system(("\"" + Bytes(argv[0]) + "\" child").c_str());
  assert(status == 77 || status == 77 * 256);
  auto s = sqlite_store(db, false).value();
  assert(!awaitable_get(s->read("junk"))->value);
  assert(awaitable_get(Document(s, "data").restore(first)) == large);
}
