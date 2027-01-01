#include "../src/archive.hpp"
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
val processZip(val job) {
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
  auto rows = val::array();
  for (auto &r : index->rows) {
    auto item = val::object();
    item.set("id", double(r.id));
    item.set("time", double(r.captured_ms));
    item.set("origin",
             std::string(std::array{"initial", "local", "external",
                                    "restore"}[unsigned(r.info.origin)]));
    item.set("size", double(r.content.size));
    item.set("compressed", double(r.encoded_size));
    rows.call<void>("push", item);
  }
  return rows;
}
} // namespace
EMSCRIPTEN_BINDINGS(portable) {
  emscripten::function("processZip", &processZip);
}
