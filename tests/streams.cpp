#include <async/awaitable_get.h>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <history/filesystem.hpp>
#include <history/metrics.hpp>
#include <history/sqlite.hpp>
#include <iostream>
#include <random>
#include <source_location>
#include <thread>

using namespace history;
namespace fs = std::filesystem;
using async::awaitable_get;
template <class T>
T get(Task<T> t,
      const std::source_location caller = std::source_location::current()) {
  auto result = awaitable_get(std::move(t));
  if (!result) {
    std::cerr << "Line " << caller.line() << " failed with Error "
              << int(result.error()) << std::endl;
    std::exit(1);
  }
  return std::move(result).value();
}
constexpr size_t chunk = 65536;
static Bytes fixture() {
  Bytes b(16 * chunk, '\0');
  std::mt19937 rng(15);
  for (auto &v : b)
    v = char(rng());
  b.replace(0, chunk - 1, chunk - 1, 'x');
  b.replace(chunk - 1, 9, "\xe2\x82\xac\r\nlast");
  return b;
}
static void check(InputStream input, const Bytes &b) {
  assert(input.peek() == 'x' && input.get() == 'x');
  assert(input.unget());
  input.seekg(10);
  assert(input.fail() && !input.error());
  input.clear();
  std::string line;
  assert(std::getline(input, line) && line == b.substr(0, chunk + 3));
  assert(input.peek() == 'l' && !input.validated());
  InputStream moved(std::move(input));
  moved.ignore(4);
  assert(moved.gcount() == 4);
  auto pos = chunk + 8;
  for (size_t n : {1, 512, 65535, 65536, 65537, 131072, 1048576}) {
    Bytes buf(n, 0);
    moved.read(buf.data(), std::streamsize(n));
    assert(moved.gcount() == std::streamsize(std::min(n, b.size() - pos)));
    buf.resize(size_t(moved.gcount()));
    assert(buf == b.substr(pos, n));
    pos += buf.size();
  }
  assert(pos == b.size() && moved.eof() && !moved.bad() && moved.validated() &&
         !moved.error());
}
static void write(const fs::path &path, const Bytes &b) {
  std::ofstream target(path, std::ios::binary);
  assert(target << b);
}
static void bound(const fs::path &root, Context ctx, bool zip) {
  fs::create_directories(root);
  auto created = get(ctx.open((root / "created.csv").string()));
  const auto &cache = created.baseline();
  assert(!cache);
  assert(get(created.save("first")).saved && cache == "first");
  const auto path = (root / "stream.csv").string();
  auto file = get(ctx.open(path));
  assert(awaitable_get(file.stream()).error() == Error::missing_file);
  assert(awaitable_get(file.read()).error() == Error::missing_file);
  assert(!file.baseline());
  auto bytes = fixture();
  write(path, bytes);
  assert(awaitable_get(file.read()).error() == Error::conflict);
#ifdef HISTORY_METRICS
  metrics::reset();
#endif
  file = get(ctx.open(path));
  assert(get(file.list()).empty());
#ifdef HISTORY_METRICS
  assert(!metrics::get().source_bytes && !metrics::get().entries);
#endif
  auto observed = observe_file(path).value();
  observed.bytes.front() ^= 1;
  assert(awaitable_get(file.capture(observed)).error() == Error::conflict);
  assert(get(file.list()).empty());
  observed.bytes.front() ^= 1;
  get(file.capture(observed));
  get(file.capture());
  auto rows = get(file.list());
  assert(rows.size() == 1 && rows.front().info.origin == Origin::initial);
  auto id = rows.front().id;
  assert(awaitable_get(file.stream(id + 1)).error() == Error::missing_object);
  assert(awaitable_get(file.read(id + 1)).error() == Error::missing_object);
#ifdef HISTORY_METRICS
  metrics::reset();
#endif
  auto reopened = get(ctx.open(path));
  assert(get(reopened.list()).size() == 1);
#ifdef HISTORY_METRICS
  auto m = metrics::get();
  assert(!m.source_bytes && !m.entries && !m.blob_bytes && !m.decoded_bytes &&
         m.archive_bytes <= chunk);
  metrics::reset();
#endif
  {
    auto early = get(reopened.stream(id));
    assert(early.get() == 'x' && !early.validated());
  }
#ifdef HISTORY_METRICS
  m = metrics::get();
  assert(!m.source_bytes && !m.verifications && !m.fallback_bytes);
  assert(m.entries == 1 && m.decoded_bytes == chunk);
  assert(m.archive_bytes <= 3 * chunk && m.blob_bytes <= 3 * chunk);
  metrics::reset();
#endif
  {
    auto early = get(file.stream());
    assert(early.peek() == 'x' && !early.validated());
  }
#ifdef HISTORY_METRICS
  m = metrics::get();
  assert(m.source_bytes == chunk && !m.entries && !m.archive_bytes &&
         !m.blob_bytes);
#endif
  assert(get(file.read()) == bytes && get(file.read(id)) == bytes);
  auto borrowed = get(get(ctx.open(path)).stream(id));
  std::thread worker([&] { check(std::move(borrowed), bytes); });
  check(get(file.stream()), bytes);
  worker.join();
  const auto &cached = file.baseline();
  assert(cached == bytes);
  auto historical = get(file.stream(id));
  auto current = get(file.stream());
  assert(current.get() == 'x' && historical.get() == 'x');
  assert(get(file.save("a\r\nb")).saved);
  assert(cached == "a\r\nb" && get(file.read()) == cached);
  Bytes out(bytes.size(), 0);
  current.read(out.data(), out.size());
  assert(current.bad() && current.error() == Error::conflict &&
         !current.validated());
  historical.read(out.data(), out.size());
  if (historical.error())
    assert(historical.bad() && historical.error() == Error::conflict &&
           !historical.validated());
  else
    assert(zip && historical.validated() &&
           out.substr(0, bytes.size() - 1) == bytes.substr(1));
  auto lines = get(file.stream());
  Bytes line;
  assert(std::getline(lines, line) && line == "a\r");
  assert(std::getline(lines, line) && line == "b" && lines.validated());
  write(path, "external");
  assert(awaitable_get(file.capture(observed)).error() == Error::conflict);
  assert(get(ctx.save(path, "")).saved);
  file = get(ctx.open(path));
  rows = get(file.list());
  assert(get(file.read(rows[rows.size() - 2].id)) == "external");
  auto empty = get(file.stream(rows.back().id));
  assert(empty.peek() == EOF && empty.validated() && !empty.error());
  assert(get(file.read()).empty() && file.baseline()->empty());
  fs::remove(path);
  auto missing = get(ctx.open(path));
  assert(awaitable_get(missing.read()).error() == Error::missing_file);
  assert(get(missing.read(id)) == bytes && !fs::exists(path));
  if (zip) {
    auto archive = root / ".history" / "stream.csv.zip";
    fs::copy_file(root / ".history" / "created.csv.zip", archive,
                  fs::copy_options::overwrite_existing);
    assert(awaitable_get(missing.stream(id)).error() == Error::conflict);
    assert(awaitable_get(missing.restore(id, true)).error() == Error::conflict);
    assert(awaitable_get(missing.save("stale")).error() == Error::conflict);
    assert(!fs::exists(path));
  }
  auto sparse = (root / "huge.csv").string();
  write(sparse, "sparse");
  fs::resize_file(sparse, (512ull << 20) + 1);
  auto large = get(ctx.open(sparse));
  auto prefix = get(large.stream());
  assert(prefix.get() == 's' && !prefix.validated());
  assert(awaitable_get(large.read()).error() == Error::limit);
  bool called = false;
  assert(awaitable_get(ctx.update(sparse, [&](auto &) {
           called = true;
           return Bytes{};
         })).error() == Error::limit);
  assert(!called);
  fs::resize_file(sparse, 0);
  prefix.ignore(2 * chunk);
  assert(prefix.error() == Error::conflict && !prefix.validated());
}
#ifdef ZIP_CASE
static void damaged_archive(const fs::path &root) {
  auto ctx = Context::ZipStorage();
  auto path = (root / "damaged.csv").string();
  auto bytes = fixture();
  get(ctx.save(path, bytes));
  auto archive = root / ".history" / "damaged.csv.zip";
  auto size = fs::file_size(archive);
  assert(size > 8 * chunk);
  // Preserve the directory and manifest, and change a byte well into the
  // incompressible body before opening the File.
  {
    std::fstream f(archive, std::ios::binary | std::ios::in | std::ios::out);
    std::streamoff offset = std::streamoff(size * 3 / 4);
    f.seekg(offset);
    auto b = f.get();
    assert(b != EOF);
    f.seekp(offset);
    assert(f.put(char(b ^ 1)));
  }
  auto file = get(ctx.open(path));
  auto id = get(file.list()).front().id;
  auto preview = get(file.stream(id));
  assert(preview.get() == 'x' && !preview.error() && !preview.validated());
  preview.ignore(std::streamsize(bytes.size()));
  assert(preview.error() == Error::corrupt && preview.bad() &&
         !preview.validated());
  assert(awaitable_get(file.read(id)).error() == Error::corrupt);
  assert(awaitable_get(file.save("replacement")).error() == Error::corrupt);
  assert(get(file.read()) == bytes && fs::file_size(archive) == size);
}
#else
static void database(const fs::path &root) {
  auto database = (root / "reference.db").string();
  auto store = sqlite_store(database).value();
  auto bytes = fixture();
  Document doc(store, "history", zstd());
  auto base = get(doc.commit(bytes));
  bytes.back() ^= 1;
  auto delta = get(doc.commit(bytes));
  assert(delta.reference == base.id);
  assert(awaitable_get(Document(store, "history").stream(delta.id)).error() ==
         Error::codec);
#ifdef HISTORY_METRICS
  metrics::reset();
#endif
  auto ref = get(doc.stream(delta.id));
  assert(ref.get() == 'x' && !ref.validated());
#ifdef HISTORY_METRICS
  auto m = metrics::get();
  assert(m.entries == 2 && m.decoded_bytes == bytes.size() + chunk);
  assert(m.base_bytes == bytes.size() && m.window_bytes &&
         m.verifications == 1 && !m.fallback_bytes);
#endif
  check(get(doc.stream(delta.id)), bytes);
  auto idle = get(doc.stream(base.id));
  assert(idle.get() == 'x');
  get(doc.retain_last(1));
  idle.ignore(bytes.size());
  assert(idle.error() == Error::conflict && idle.bad());
  assert(awaitable_get(doc.stream(base.id)).error() == Error::missing_object);
  auto r = get(doc.list()).front();
  auto key = "p" + std::to_string(r.payload);
  auto object = get(store->read(key));
  object.value->back() ^= 1;
  get(store->apply({object.token, {{key, *object.value}}}));
  auto corrupt = get(doc.stream(r.id));
  Bytes output(bytes.size(), 0);
  assert(corrupt.rdbuf()->sgetn(output.data(), output.size()) <
         std::streamsize(output.size()));
  assert(corrupt.bad() && corrupt.error() == Error::corrupt &&
         !corrupt.validated());

  auto path = (root / "detached.csv").string();
  write(path, "stable");
  auto ctx = Context::SqliteStorage({.database = database});
  auto boundFile = get(ctx.open(path));
  get(boundFile.capture());
  auto separated = get(open_file(store, path, {zstd(), Follow::separate}));
  assert(separated.document->id() != boundFile.id());
  assert(awaitable_get(boundFile.read()).error() == Error::conflict);
  assert(awaitable_get(boundFile.stream()).error() == Error::conflict);
  assert(awaitable_get(boundFile.save("stale")).error() == Error::conflict);
  assert(observe_file(path)->bytes == "stable" &&
         get(boundFile.list()).size() == 1);
}
#endif
int main() {
  auto root =
      fs::temp_directory_path() /
      ("stream-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
#ifdef ZIP_CASE
  bound(root, Context::ZipStorage(), true);
  damaged_archive(root);
#else
  bound(root, Context::SqliteStorage({.codec = zstd(false)}), false);
  database(root);
#endif
  fs::remove_all(root);
}
