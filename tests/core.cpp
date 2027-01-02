#include "contract.hpp"
#include <async/task_completion_source.h>
#include <cassert>
#include <history/history.hpp>
#include <history/metrics.hpp>
using namespace history;
using async::awaitable_get;
#ifndef __EMSCRIPTEN__
static_assert(std::is_base_of_v<std::istream, InputStream>);
static_assert(std::is_move_constructible_v<InputStream> &&
              std::is_move_assignable_v<InputStream>);
static_assert(!std::is_copy_constructible_v<InputStream> &&
              !std::is_copy_assignable_v<InputStream>);
static_assert(
    std::is_same_v<decltype(std::declval<const File &>().read()), Task<Bytes>>);
static_assert(std::is_same_v<decltype(std::declval<const File &>().read(1)),
                             Task<Bytes>>);
static_assert(std::is_same_v<decltype(std::declval<const File &>().stream()),
                             Task<InputStream>>);
static_assert(std::is_same_v<decltype(std::declval<const File &>().stream(1)),
                             Task<InputStream>>);
#endif
struct Delayed : Storage {
  Store inner = memory_store();
  async::task_completion_source<void> gate;
  bool delay = false;
  bool payload = false, fail = false;
  Task<Object> read(std::string k) override {
    if (delay && (!payload || k != "catalog")) {
      delay = false;
      co_await gate.task();
    }
    co_return co_await inner->read(k);
  }
  Task<void> apply(Batch b, Cancel c) override {
    if (fail)
      co_return std::unexpected(Error::storage);
    co_return co_await inner->apply(std::move(b), c);
  }
};
int main() {
  auto mem = memory_store();
  contract::check(mem, mem);
  auto race = std::make_shared<Delayed>();
  Document r(race, "r");
  auto v = awaitable_get(r.commit("first")).value();
  race->payload = race->delay = true;
  auto reading = r.restore(v.id);
  race->fail = true;
  assert(awaitable_get(r.retain_last(0)).error() == Error::storage);
  race->fail = false;
  assert(awaitable_get(r.restore(v.id)) == "first");
  assert(awaitable_get(r.commit("next")));
  race->gate.set_value();
  assert(awaitable_get(reading).error() == Error::conflict);
  assert(awaitable_get(
      race->inner->apply({2, {}, {"p" + std::to_string(v.payload)}})));
  assert(awaitable_get(r.restore(v.id)).error() == Error::corrupt);
  assert(awaitable_get(race->inner->apply({3, {{"catalog", "HST2"}}})));
  assert(awaitable_get(r.commit("x")).error() == Error::format);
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
#ifndef __EMSCRIPTEN__
  auto deferred = std::make_shared<Delayed>();
  deferred->inner = s->inner;
  deferred->delay = deferred->payload = true;
#ifdef HISTORY_METRICS
  metrics::reset();
#endif
  auto task = Document(deferred, "a").stream(a.id);
  deferred->gate.set_value();
  auto input = awaitable_get(std::move(task)).value();
#ifdef HISTORY_METRICS
  assert(metrics::get().fallback_bytes == bytes.size());
#endif
  assert(input.get() == 'a' && input.peek() == 0 && !input.validated());
  auto empty = awaitable_get(doc.stream(b.id)).value();
  assert(empty.get() == EOF && empty.validated() && !empty.error());
  empty = std::move(input);
  InputStream moved(std::move(empty));
  assert(Bytes(std::istreambuf_iterator<char>(moved), {}) == bytes.substr(1));
  assert(moved.validated() && !moved.error());
#endif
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
