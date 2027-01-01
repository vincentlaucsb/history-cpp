#include <async/awaitable_get.h>
#include <async/task_completion_source.h>
#include <cassert>
#include <history/history.hpp>
using namespace history;
using async::awaitable_get;
struct Delayed : Storage {
  Store inner = memory_store();
  async::task_completion_source<void> gate;
  bool delay = false;
  Task<Object> read(std::string k) override {
    if (delay) {
      delay = false;
      co_await gate.task();
    }
    co_return co_await inner->read(k);
  }
  Task<void> apply(Batch b, Cancel c) override {
    return inner->apply(std::move(b), c);
  }
};
int main() {
  auto s = std::make_shared<Delayed>();
  auto doc = awaitable_get(open_document(s, "a")).value();
  assert(awaitable_get(doc.list())->empty());
  Bytes bytes("a\0\xff\"\r\n", 6);
  s->delay = true;
  auto pending = Document(s, "a").commit(Bytes(bytes));
  assert(awaitable_get(doc.list())->empty());
  s->gate.set_value();
  auto a = awaitable_get(pending).value();
  auto b = awaitable_get(doc.commit("")).value();
  assert(awaitable_get(doc.restore(a.id)) == bytes);
  assert(awaitable_get(doc.retain_last(1)));
  assert(awaitable_get(doc.restore(a.id)).error() == Error::missing_object);
  assert(awaitable_get(doc.restore(b.id)) == "");
  assert(awaitable_get(Document(s, "b").list())->empty());
  assert(awaitable_get(doc.retain_last(0)));
  assert(awaitable_get(doc.commit(""))->sequence == 3);
  assert(awaitable_get(doc.commit(""))->sequence == 4);
  assert(awaitable_get(open_document({}, "a")).error() == Error::missing_store);
  auto h = fingerprint("");
  assert(h.digest == (std::array<unsigned char, 16>{
                         0x99, 0xaa, 0x06, 0xd3, 0x01, 0x47, 0x98, 0xd8, 0x60,
                         0x01, 0xc3, 0x24, 0x46, 0x8d, 0x49, 0x7f}));
}
