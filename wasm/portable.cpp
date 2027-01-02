#ifdef HISTORY_CATALOG
#include <async/awaitable_get.h>
#include <fstream>
#include <history/sqlite.hpp>
#include <history/tracking.hpp>
#else
#include "../src/archive.hpp"
#endif
#include <emscripten/bind.h>
using emscripten::val;
using namespace history;
namespace {
Bytes bytes(val v) {
  Bytes b(v["length"].as<unsigned>(), 0);
  val(emscripten::typed_memory_view(
          b.size(), reinterpret_cast<unsigned char *>(b.data())))
      .call<void>("set", v);
  return b;
}
val output(Result<Bytes> b) {
  if (!b)
    return val(int(b.error()));
  return val::global("Uint8Array")
      .new_(val(emscripten::typed_memory_view(
          b->size(), reinterpret_cast<const unsigned char *>(b->data()))));
}
val describe(const Revisions &revisions) {
  auto rows = val::array();
  for (auto &r : revisions) {
    auto item = val::object();
    item.set("id", double(r.id));
    item.set("time", double(r.captured_ms));
    item.set("origin",
             std::string(std::array{"initial", "local", "external", "restore",
                                    "pending"}[unsigned(r.info.origin)]));
    item.set("size", double(r.content.size));
    item.set("compressed", double(r.encoded_size));
    rows.call<void>("push", item);
  }
  return rows;
}
#ifdef HISTORY_CATALOG
template <class T> T checked(Result<T> r) {
  if (!r)
    throw r.error();
  return std::move(r).value();
}
template <class T> T wait(Task<T> t) {
  return checked(async::awaitable_get(std::move(t)));
}
// Process one self-contained SQLite image. Close the connection and journal
// before returning a new generation for conditional publication by the host.
val execute(val job) {
  try {
    auto image = bytes(job["image"]);
    auto op = job["op"].as<std::string>();
    auto path = job["path"].as<std::string>();
    if (image.empty() && op != "append")
      throw Error::corrupt;
    const char *file = "/catalog.db";
    {
      std::ofstream out(file, std::ios::binary | std::ios::trunc);
      out.write(image.data(), image.size());
      out.close();
      if (!out)
        throw Error::storage;
    }
    {
      auto store = checked(sqlite_store(file, image.empty()));
      auto codec = zstd();
      std::optional<Document> doc;
      for (auto &h : wait(histories(store))) {
        if (h.path == path)
          doc.emplace(store, h.id, codec);
      }
      if (op == "candidate") {
        if (doc)
          return val::undefined();
        auto identity = job["identity"].as<std::string>();
        std::string match;
        for (auto &h : wait(histories(store))) {
          if (h.path.empty() || h.revisions.empty())
            continue;
          auto key = wait(store->read("node-id/" + h.id));
          if (key.value != identity)
            continue;
          if (!match.empty() ||
              h.revisions.back().info.origin == Origin::pending)
            throw Error::review;
          if (wait(Document(store, h.id, codec)
                       .restore(h.revisions.back().id)) != bytes(job["input"]))
            throw Error::review;
          match = h.path;
        }
        return val(match);
      }
      if (op == "move") {
        if (doc)
          throw Error::conflict;
        auto previous = job["previous"].as<std::string>();
        bool found = false;
        for (auto &h : wait(histories(store)))
          if (h.path == previous) {
            Observation target;
            target.path = path;
            wait(relink(store, h.id, previous, target));
            found = true;
            break;
          }
        if (!found)
          throw Error::missing_object;
      } else if (op == "identify") {
        if (!doc)
          throw Error::missing_object;
        auto key = "node-id/" + doc->id();
        auto old = wait(store->read(key));
        wait(store->apply(
            {old.token, {{key, job["identity"].as<std::string>()}}, {}}, {}));
      } else if (op == "read") {
        if (!doc)
          throw Error::missing_object;
        return output(
            async::awaitable_get(doc->restore(Id(job["id"].as<double>()))));
      } else if (op != "append") {
        auto rows = doc ? wait(doc->list()) : Revisions{};
        if (op == "verify")
          for (auto &r : rows)
            wait(doc->restore(r.id));
        return describe(rows);
      } else {
        Observation o;
        o.path = path;
        o.bytes = bytes(job["input"]);
        if (!doc)
          doc = wait(resolve(store, o, {}, {codec, Follow::off})).document;
        if (!doc)
          throw Error::review;
        auto rev =
            wait(doc->commit(o.bytes, {Origin(job["origin"].as<unsigned>())}));
        wait(known_save(store, doc->id(), std::move(o), rev.id));
        wait(doc->retain_last(job["keep"].as<unsigned>()));
      }
    }
    std::ifstream input(file, std::ios::binary);
    Bytes result{std::istreambuf_iterator<char>(input),
                 std::istreambuf_iterator<char>()};
    if (input.bad() || result.empty())
      throw Error::storage;
    return output(std::move(result));
  } catch (Error e) {
    return val(int(e));
  }
}
#else
val execute(val job) {
  auto image = bytes(job["image"]);
  auto op = job["op"].as<std::string>();
  if (op == "read")
    return output(portable::extract(image, Id(job["id"].as<double>())));
  if (op == "append")
    return output(portable::append(
        image, bytes(job["input"]), job["ext"].as<std::string>(),
        Origin(job["origin"].as<unsigned>()), job["keep"].as<unsigned>()));
  auto index = portable::inspect(image, op == "verify");
  if (!index)
    return val(int(index.error()));
  return describe(index->rows);
}
#endif
} // namespace
EMSCRIPTEN_BINDINGS(portable) { emscripten::function("execute", &execute); }
