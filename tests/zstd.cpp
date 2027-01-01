#include <async/awaitable_get.h>
#include <cassert>
#include <history/zstd.hpp>
using namespace history;
using async::awaitable_get;
int main() {
  auto s = memory_store();
  Document d(s, "x", zstd());
  Bytes bytes(100000, 'a');
  Revisions all;
  for (int i = 0; i < 6; i++) {
    bytes[0] = char(i);
    auto r = awaitable_get(d.commit(bytes)).value();
    assert(r.reference == (i ? all.front().id : 0));
    all.push_back(r);
  }
  assert(!awaitable_get(Document(s, "x").restore(all.front().id)));
  int count = 0;
  assert(!awaitable_get(d.retain_last(4, [&] { return ++count == 5; })));
  assert(awaitable_get(d.list())->size() == 6);
  assert(awaitable_get(d.retain_last(4)));
  auto kept = awaitable_get(d.list()).value();
  for (int i = 0; i < 4; i++) {
    bytes[0] = char(i + 2);
    assert(kept[i].id == all[i + 2].id &&
           kept[i].reference == (i ? kept[0].id : 0));
    assert(awaitable_get(d.restore(kept[i].id)) == bytes);
  }
  auto key = "p" + std::to_string(kept.front().payload);
  auto o = awaitable_get(s->read(key)).value();
  o.value->back() ^= 1;
  assert(awaitable_get(s->apply({o.token, {{key, *o.value}}})));
  assert(awaitable_get(d.restore(kept.back().id)).error() == Error::corrupt);
  o.value->pop_back();
  assert(awaitable_get(s->apply({o.token + 1, {{key, *o.value}}})));
  assert(!awaitable_get(d.restore(kept.front().id)));
  assert(awaitable_get(d.retain_last(0)));
}
