#include <async/awaitable_get.h>
#include <cassert>
#include <fstream>
#include <history/filesystem.hpp>
using namespace history;
using async::awaitable_get;
namespace fs = std::filesystem;
struct Counter : Storage {
  Store inner = memory_store();
  int reads = 0;
  Task<Object> read(std::string k) override {
    if (k != "catalog")
      reads++;
    return inner->read(k);
  }
  Task<void> apply(Batch b, Cancel cancel) override {
    return inner->apply(std::move(b), cancel);
  }
};
int main() {
  auto s = std::make_shared<Counter>();
  Observation a{"a", "vol/1", 1, false, "185"};
  auto probe = [&](std::string p) -> Task<Observation> {
    if (p == a.path)
      co_return a;
    co_return std::unexpected(Error::missing_file);
  };
  auto open = [&](Options opts = {}) {
    return awaitable_get(resolve(s, a, probe, opts)).value();
  };
  auto first = *open().document;
  auto rev = awaitable_get(first.commit(a.bytes)).value();
  assert(!s->reads);
  a.path = "b";
  a.bytes = "999";
  Options collision;
  collision.hash = [&](auto) { return rev.content; };
  assert(!open(collision).document && s->reads == 1);
  a.bytes = "185";
  a.identity = "vol/2";
  assert(!open().document && s->reads == 1);
  a.identity = "vol/1";
  assert(!open({{}, Follow::suggest}).document);
  auto moved = open();
  assert(moved.document->id() == first.id() && moved.previous == "a" &&
         s->reads == 2);
  assert(awaitable_get(first.commit("next")));
  assert(awaitable_get(undo(s, first.id(), "b")));
  assert(awaitable_get(first.list())->size() == 2);
  assert(awaitable_get(relink(s, first.id(), "a", a)));
  a.path = "a";
  assert(!open().document);
  auto other = *open({{}, Follow::separate}).document;
  assert(!awaitable_get(undo(s, first.id(), "b")));
  assert(awaitable_get(other.commit("next")));
  a.path = "c";
  a.bytes = "next";
  int old = s->reads;
  assert(open().candidates.size() == 2 && s->reads == old);
  auto mem = memory_store();
  fs::create_directories("folder");
  std::ofstream("empty.csv").close();
  auto d = *awaitable_get(open_file(mem, "empty.csv"))->document;
  assert(awaitable_get(d.commit("")));
  fs::rename("empty.csv", "folder/new.csv");
  assert(awaitable_get(open_file(mem, "folder/new.csv"))->document->id() ==
         d.id());
  fs::copy_file("folder/new.csv", "copy.csv",
                fs::copy_options::overwrite_existing);
  assert(awaitable_get(open_file(mem, "copy.csv"))->document->id() != d.id());
  fs::remove("copy.csv");
  fs::remove("folder/new.csv");
  assert(awaitable_get(open_file(mem, "empty.csv")).error() ==
         Error::missing_file);
  assert(awaitable_get(d.restore(awaitable_get(d.list())->front().id)) == "");
}
