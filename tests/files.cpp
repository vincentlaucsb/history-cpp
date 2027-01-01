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
  bool fail = false;
  Task<Object> read(std::string k) override {
    if (k != "catalog")
      reads++;
    return inner->read(k);
  }
  Task<void> apply(Batch b, Cancel cancel) override {
    if (fail)
      co_return std::unexpected(Error::storage);
    co_return co_await inner->apply(std::move(b), cancel);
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
  auto unavailable = [](std::string) -> Task<Observation> {
    co_return std::unexpected(Error::unavailable);
  };
  assert(!awaitable_get(resolve(s, a, unavailable))->document);
  a.identity.clear();
  assert(!open().document);
  a.identity = "vol/1";
  a.multiple_links = true;
  assert(!open().document);
  a.multiple_links = false;
  assert(s->reads == 1);
  auto raced = [&](std::string p) -> Task<Observation> {
    if (p == a.path) {
      auto changed = a;
      changed.bytes = "111";
      co_return changed;
    }
    co_return std::unexpected(Error::missing_file);
  };
  assert(awaitable_get(resolve(s, a, raced)).error() == Error::conflict);
  s->fail = true;
  assert(awaitable_get(resolve(s, a, probe)).error() == Error::storage);
  assert(awaitable_get(histories(s))->front().path == "a");
  s->fail = false;
  auto moved = open();
  assert(moved.document->id() == first.id() && moved.previous == "a" &&
         s->reads == 4);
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
  fs::create_hard_link("folder/new.csv", "link.csv");
  assert(!awaitable_get(open_file(mem, "link.csv"))->document);
  fs::remove("link.csv");
  fs::remove("folder/new.csv");
  assert(awaitable_get(open_file(mem, "empty.csv")).error() ==
         Error::missing_file);
  assert(awaitable_get(d.restore(awaitable_get(d.list())->front().id)) == "");
}
