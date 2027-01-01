#pragma once
#include <async/awaitable_get.h>
#include <barrier>
#include <cassert>
#include <history/history.hpp>
#include <thread>
namespace contract {
using namespace history;
using async::awaitable_get;
inline void check(Store a, Store b) {
  auto get = [&](std::string k) { return awaitable_get(a->read(k)).value(); };
  assert(!get("a").value);
  Batch initial{0, {{"a", ""}, {"b", Bytes("b\0", 2)}}};
  std::barrier start(2);
  Result<void> first;
  std::jthread worker([&] {
    start.arrive_and_wait();
    first = awaitable_get(a->apply(initial));
  });
  start.arrive_and_wait();
  auto second = awaitable_get(b->apply(initial));
  worker.join();
  assert(bool(first) != bool(second));
  assert((first ? second : first).error() == Error::conflict);
  assert(get("a").value == "");
  assert(get("b").value == Bytes("b\0", 2));
  Batch update{1, {{"b", "updated"}}, {"a"}};
  assert(awaitable_get(b->apply(update, [] { return true; })).error() ==
         Error::cancelled);
  assert(get("a").value == "");
  assert(awaitable_get(a->apply(update)));
  assert(!get("a").value && get("b").value == "updated");
  assert(awaitable_get(b->apply(initial)).error() == Error::conflict);
  assert(!get("a").value && get("b").token == 2);
}
} // namespace contract
