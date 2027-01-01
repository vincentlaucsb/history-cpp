#include <async/task_completion_source.h>
#include <emscripten/bind.h>
#include <emscripten/heap.h>
#include <history/zstd.hpp>
using emscripten::val;
using namespace history;
namespace {
// val's awaiter requires val::promise_type. Complete a cpp-async task at this
// one boundary.
val bridge(val promise,
           std::shared_ptr<async::task_completion_source<val>> completion) {
  auto result = co_await promise;
  completion->set_value(std::move(result));
  co_return val::undefined();
}
async::task<val> invoke(val host, val args) {
  auto completion = std::make_shared<async::task_completion_source<val>>();
  auto task = completion->task();
  bridge(host(args), completion);
  return task;
}
val copy(std::string_view b) {
  return val::global("Uint8Array")
      .new_(val(emscripten::typed_memory_view(
          b.size(), reinterpret_cast<const unsigned char *>(b.data()))));
}
Bytes bytes(val array) {
  Bytes b(array["length"].as<unsigned>(), 0);
  val(emscripten::typed_memory_view(
          b.size(), reinterpret_cast<unsigned char *>(b.data())))
      .call<void>("set", array);
  return b;
}
struct Host : Storage {
  val host;
  explicit Host(val fn) : host(fn) {}
  Task<Object> read(std::string key) override {
    val args = val::object();
    args.set("key", key);
    auto result = co_await invoke(host, args);
    if (!result["ok"].as<bool>())
      co_return std::unexpected(Error::storage);
    Object o{std::stoull(result["token"].as<std::string>())};
    if (!result["value"].isUndefined())
      o.value = bytes(result["value"]);
    co_return o;
  }
  Task<void> apply(Batch b, Cancel stop) override {
    if (stop && stop())
      co_return std::unexpected(Error::cancelled);
    val args = val::object(), puts = val::object(), deletes = val::array();
    for (auto &[k, v] : b.puts)
      puts.set(k, copy(v));
    for (auto &k : b.deletes)
      deletes.call<void>("push", k);
    args.set("expected", std::to_string(b.expected));
    args.set("puts", puts);
    args.set("deletes", deletes);
    auto result = co_await invoke(host, args);
    if (!result["ok"].as<bool>())
      co_return std::unexpected(result["conflict"].isTrue() ? Error::conflict
                                                            : Error::storage);
    co_return Result<void>{};
  }
};
val error(Error e) {
  auto r = val::object();
  r.set("error", int(e));
  return r;
}
val run(val host, std::string op, val arg) {
  Bytes input = op == "commit" ? bytes(arg) : Bytes{};
  auto s = std::make_shared<Host>(host);
  auto opened = co_await open_document(s, "workouts", zstd());
  if (!opened)
    co_return error(opened.error());
  if (op == "commit") {
    auto r = co_await opened->commit(std::move(input));
    if (!r)
      co_return error(r.error());
    co_return val(std::to_string(r->id));
  }
  if (op == "restore") {
    auto r = co_await opened->restore(std::stoull(arg.as<std::string>()));
    if (!r)
      co_return error(r.error());
    co_return copy(*r);
  }
  if (op == "prune" || op == "cancel") {
    auto r = co_await opened->retain_last(arg.as<unsigned>(),
                                          [&] { return op == "cancel"; });
    if (!r)
      co_return error(r.error());
    co_return val(true);
  }
  auto list = co_await opened->list();
  if (!list)
    co_return error(list.error());
  auto ids = val::array();
  for (auto &r : *list)
    ids.call<void>("push", std::to_string(r.id));
  co_return ids;
}
} // namespace
EMSCRIPTEN_BINDINGS(history_api) {
  emscripten::function("run", &run);
  emscripten::function(
      "heap", +[]() { return unsigned(emscripten_get_heap_size()); });
  emscripten::function(
      "vectorHash", +[]() {
        auto f = fingerprint("");
        return copy(std::string_view(
            reinterpret_cast<const char *>(f.digest.data()), 16));
      });
}
