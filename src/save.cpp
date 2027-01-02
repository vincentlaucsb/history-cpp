#include "archive.hpp"
#include "internal.hpp"
#include "native.hpp"
#include <algorithm>
#include <async/awaitable_get.h>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <history/filesystem.hpp>
#include <history/sqlite.hpp>
#include <mutex>
#include <random>
#include <thread>
namespace history {
namespace fs = std::filesystem;
using namespace portable;
struct Baseline {
  std::mutex lock;
  std::optional<Fingerprint> strong;
  void verify(Fingerprint f) {
    std::lock_guard guard(lock);
    if (strong && *strong != f)
      throw Error::conflict;
    strong = f;
  }
};
struct Binding {
  detail::Settings options;
  fs::path path, archive;
  std::shared_ptr<Baseline> baseline = std::make_shared<Baseline>();
  std::optional<Observation> token;
  std::optional<Observation> zip_token;
  Store store;
  std::optional<Document> doc;
  DocumentId id;
  std::string binding;
};
struct BoundState : Binding {
  // baseline() returns a reference to this optional for the File's lifetime.
  std::optional<Bytes> cached;
  bool requested = false;
};
namespace {
// Only writes and explicit captures materialize a predecessor and ZIP image.
struct Transaction : Binding {
  BoundState &bound;
  explicit Transaction(BoundState &s) : Binding(s), bound(s) {}
  std::optional<Bytes> bytes;
  Bytes image, staged;
};
// Native stores complete inline on the caller's worker. No database lock spans
// publication.
std::recursive_mutex gate;
template <class T> T checked(Result<T> r) {
  if (!r)
    throw r.error();
  return std::move(r).value();
}
template <class T> T wait(Task<T> t) {
  return checked(async::awaitable_get(std::move(t)));
}
std::string utf(const fs::path &p) {
  auto u = p.u8string();
  return {u.begin(), u.end()};
}
std::optional<Observation>
observe(const fs::path &path, bool metadataOnly = false, bool archive = false) {
  auto r =
      metadataOnly ? detail::metadata(path) : detail::observe(path, archive);
  if (!r && r.error() == Error::missing_file)
    return {};
  return checked(std::move(r));
}
std::optional<Bytes> contents(const fs::path &p, bool archive = true) {
  auto o = observe(p, false, archive);
  if (!o)
    return {};
  return std::move(o->bytes);
}
void replace(const fs::path &path, const Bytes &bytes,
             const std::optional<Bytes> &expected, bool archive = true) {
  auto tmp = path;
  tmp += ".history-" + std::to_string(std::random_device{}()) + ".tmp";
#ifdef _WIN32
  std::FILE *out = nullptr;
  _wfopen_s(&out, tmp.c_str(), L"wbx");
#else
  auto out = std::fopen(tmp.c_str(), "wbx");
#endif
  if (!out)
    throw Error::storage;
  struct Remove {
    fs::path p;
    ~Remove() {
      std::error_code ec;
      fs::remove(p, ec);
    }
  } remove{tmp};
  auto count = std::fwrite(bytes.data(), 1, bytes.size(), out);
  if (std::fclose(out) || count != bytes.size() ||
      contents(tmp, archive) != bytes)
    throw Error::storage;
  if (contents(path, archive) != expected)
    throw Error::conflict;
  if (!expected) {
    std::error_code ec;
    fs::create_hard_link(tmp, path, ec);
    if (ec)
      throw(ec == std::errc::file_exists ? Error::conflict : Error::storage);
  } else {
#ifdef _WIN32
    if (!MoveFileExW(tmp.c_str(), path.c_str(),
                     MOVEFILE_WRITE_THROUGH | MOVEFILE_REPLACE_EXISTING))
      throw Error::storage;
#else
    fs::rename(tmp, path);
#endif
  }
}
// The same sibling directory is used by Node. Only cooperating writers take
// this lock. Never steal a lock after a timeout or an interrupted publication.
struct Writer {
  fs::path lock;
  explicit Writer(const fs::path &store) : lock(store) {
    fs::create_directories(store.parent_path());
    lock += ".lock";
    for (int i = 0; !fs::create_directory(lock); ++i) {
      if (i == 500)
        throw Error::busy;
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
  Writer(const Writer &) = delete;
  ~Writer() {
    std::error_code ec;
    fs::remove(lock, ec);
  }
};
void protect(const fs::path &path, const fs::path &store) {
  auto p = fs::weakly_canonical(path);
  auto target = fs::weakly_canonical(store);
  auto name = utf(path.filename());
  if (p == target || name.find(".history-") != std::string::npos ||
      (fs::exists(path) && fs::exists(store) && fs::equivalent(path, store)))
    throw Error::incompatible;
  for (const auto &part : p)
    if (part == ".history")
      throw Error::incompatible;
  if (fs::is_symlink(store.parent_path()) || fs::is_symlink(store) ||
      (fs::exists(store) && !fs::is_regular_file(store)))
    throw Error::incompatible;
}
struct Working final : detail::Source {
  fs::path path;
  Observation token;
  std::shared_ptr<Baseline> baseline;
  detail::NativeFile file;
  Id at = 0;
  explicit Working(const Binding &s)
      : path(s.path), token(*s.token), baseline(s.baseline), file(path) {
    if (file.size() != token.size || observe(path, true) != token)
      throw Error::conflict;
    file.check();
  }
  size_t read(char *out, size_t n) override {
    n = size_t(std::min<Id>(n, token.size - at));
    if (n) {
      file.read(at, out, n);
      metrics::add(&metrics::Counts::source_bytes, n);
      at += n;
    }
    file.check();
    return n;
  }
  void verified(Fingerprint f) override {
    if (observe(path, true) != token)
      throw Error::conflict;
    baseline->verify(f);
  }
};
void require_binding(const Binding &s) {
  if (s.doc) {
    auto catalog = wait(detail::load(s.store));
    auto row = catalog.docs.find(s.id);
    if (row == catalog.docs.end() || row->second.path != s.binding)
      throw Error::conflict;
  }
}
InputStream current(const Binding &s) {
  require_binding(s);
  if (observe(s.path, true) != s.token)
    throw Error::conflict;
  if (!s.token)
    throw Error::missing_file;
  return detail::stream(std::make_unique<Working>(s), s.token->size);
}
void refresh(Transaction &s) {
  s.token = observe(s.path);
  s.bytes.reset();
  if (s.token) {
    s.bytes = std::move(s.token->bytes);
    s.token->bytes = {};
  }
}
bool unchanged(const Transaction &s) {
  auto o = observe(s.path);
  if (!o)
    return !s.token;
  if (!s.bytes || o->bytes != *s.bytes)
    return false;
  o->bytes.clear();
  return o == s.token;
}
#ifdef HISTORY_HAS_ZIP
std::optional<Bytes> prior(const Transaction &s) {
  if (s.image.empty())
    return {};
  return s.image;
}
fs::path suffix(fs::path p, const char *tail) {
  p += tail;
  return p;
}
void check_generation(const Binding &s) {
  if (observe(s.archive, true) != s.zip_token)
    throw Error::conflict;
}
void stage(Transaction &s, const Bytes &b, Origin origin) {
  check_generation(s);
  if (contents(s.archive) != prior(s))
    throw Error::conflict;
  auto temp = suffix(s.archive, ".next");
  if (contents(temp))
    throw Error::review;
  auto image = checked(append(s.image, b, utf(s.path.extension()), origin,
                              s.options.retention.count));
  checked(inspect(image, true));
  replace(temp, image, {});
  if (contents(temp) != image)
    throw Error::storage;
  s.staged = std::move(image);
  if (!s.image.empty()) {
    auto bak = suffix(s.archive, ".bak");
    auto before = contents(bak);
    replace(bak, s.image, before);
    if (contents(bak) != s.image)
      throw Error::storage;
  }
}
void install(Transaction &s) {
  auto temp = suffix(s.archive, ".next");
  auto next = contents(temp);
  if (!next || *next != s.staged)
    throw Error::conflict;
  checked(inspect(*next, true));
  if (contents(s.archive) != prior(s))
    throw Error::conflict;
  check_generation(s);
  fs::rename(temp, s.archive);
  if (contents(s.archive) != next)
    throw Error::uncertain;
  s.image = std::move(*next);
  s.bound.zip_token = s.zip_token = checked(detail::metadata(s.archive));
  s.staged = {};
}
void locate(BoundState &s) {
  auto folder = fs::u8path(*s.options.directory);
  if (folder.empty())
    throw Error::incompatible;
  s.id = utf(s.path.filename());
  s.archive =
      (s.path.parent_path() / folder / s.path.filename()).lexically_normal();
  s.archive += ".zip";
  protect(s.path, s.archive);
  if (s.path.parent_path() == s.archive.parent_path() &&
      utf(s.path.filename()).find(".zip") != std::string::npos)
    throw Error::incompatible;
}
std::optional<fs::path> selected(const BoundState &s) {
  check_generation(s);
  if (s.zip_token)
    return s.archive;
  auto backup = suffix(s.archive, ".bak");
  if (fs::exists(backup))
    return backup;
  return {};
}
void check_zip(const Binding &s) {
  auto legacy = s.archive.parent_path() / s.path.filename();
  legacy.replace_extension(".zip");
  if (!fs::exists(s.archive) && legacy != s.archive && fs::exists(legacy))
    throw Error::review;
}
void capture_zip(Transaction &s) {
  check_zip(s);
  check_generation(s);
  if (fs::exists(suffix(s.archive, ".next")))
    throw Error::review;
  if (auto live = contents(s.archive)) {
    checked(inspect(*live, true));
    s.image = std::move(*live);
  } else if (fs::exists(suffix(s.archive, ".bak")))
    throw Error::review;
  if (s.bytes) {
    auto rows = s.image.empty() ? Revisions{} : checked(inspect(s.image)).rows;
    if (rows.empty() || checked(extract(s.image, rows.back().id)) != *s.bytes) {
      stage(s, *s.bytes, rows.empty() ? Origin::initial : Origin::external);
      install(s);
    }
  }
}
#endif
void load_database(BoundState &s) {
#ifdef HISTORY_HAS_SQLITE
  auto path = s.options.database.empty()
                  ? s.path.parent_path() / ".history" / "history.db"
                  : fs::u8path(s.options.database);
  protect(s.path, path);
  if (utf(s.path).starts_with(utf(path) + "-") ||
      utf(s.path).starts_with(utf(path) + "."))
    throw Error::incompatible;
  s.archive = path;
  Writer writer(path);
  if (fs::exists(path) && !fs::file_size(path))
    throw Error::incompatible;
  s.store = checked(sqlite_store(utf(path)));
#ifdef HISTORY_HAS_ZSTD
  if (!s.options.codec)
    s.options.codec = zstd();
#else
  if (!s.options.codec)
    throw Error::incompatible;
#endif
  if (s.token) {
    s.binding = s.token->path;
    // Never pass an unmaterialized file to the content matching heuristic.
    // Only a plausible rename needs the existing full proof procedure.
    bool proof = false;
    if (s.options.track_renames) {
      auto catalog = wait(detail::load(s.store));
      for (const auto &[key, d] : catalog.docs) {
        if (d.path.empty())
          continue;
        if (d.path == s.binding) {
          proof = false;
          break;
        }
        if ((!s.token->identity.empty() && d.identity == s.token->identity) ||
            std::ranges::find(d.previous, s.binding) != d.previous.end())
          proof = true;
        if (!d.revisions.empty() &&
            d.revisions.back().content.size == s.token->size) {
          auto old = detail::metadata(fs::u8path(d.path));
          if (!old || old->identity != d.identity)
            proof = true;
        }
      }
      if (s.token->multiple_links &&
          !std::ranges::any_of(catalog.docs, [&](const auto &pair) {
            return pair.second.path == s.binding;
          }))
        throw Error::review;
    }
    Options opts{s.options.codec, proof ? Follow::automatic : Follow::off,
                 s.options.track_replacements};
    if (proof)
      metrics::add(&metrics::Counts::rename_probes);
    auto match = proof ? wait(open_file(s.store, s.path, opts))
                       : wait(resolve(s.store, *s.token, {}, opts));
    s.doc = std::move(match.document);
  } else {
    auto missing = s.path;
#ifdef _WIN32
    // Match the on-disk parent spelling returned by observe_file after
    // creation, including when TEMP uses a short name or different case.
    missing = fs::weakly_canonical(s.path.parent_path()) / s.path.filename();
#endif
    auto key = s.binding = utf(missing);
    for (auto &h : wait(histories(s.store)))
      if (h.path == key)
        s.doc.emplace(s.store, h.id, s.options.codec);
    if (!s.doc) {
      Observation o;
      o.path = key;
      auto r = wait(resolve(s.store, o, {}, {s.options.codec, Follow::off}));
      s.doc = std::move(r.document);
    }
  }
  if (!s.doc)
    throw Error::review;
  s.id = s.doc->id();
#else
  throw Error::incompatible;
#endif
}
void capture_database(Transaction &s) {
  require_binding(s);
  if (!s.bytes)
    return;
  auto rows = wait(s.doc->list());
  auto head = rows.empty() ? 0 : rows.back().id;
  bool same = head && rows.back().content == fingerprint(*s.bytes) &&
              wait(s.doc->restore(head)) == *s.bytes;
  const bool pending = same && rows.back().info.origin == Origin::pending;
  if (!same)
    head = wait(s.doc->commit(*s.bytes, {rows.empty() ? Origin::initial
                                                      : Origin::external,
                                         s.token->mtime}))
               .id;
  auto o = *s.token;
  o.bytes = *s.bytes;
  wait(known_save(s.store, s.id, std::move(o), head,
                  pending ? std::optional{Origin::external} : std::nullopt));
  if (rows.size() >= s.options.retention.count)
    wait(s.doc->retain_last(s.options.retention.count));
}
void preserve(Transaction &s, const Observation *host = nullptr) {
  if (host) {
    auto token = *host;
    s.bytes = std::move(token.bytes);
    token.bytes = {};
    if (token != s.token || s.bytes->size() != token.size || !unchanged(s))
      throw Error::conflict;
    s.baseline->verify(fingerprint(*s.bytes));
  } else if (s.token)
    s.bytes = detail::drain(current(s));
  else if (observe(s.path, true))
    throw Error::conflict;
  if (s.doc)
    capture_database(s);
#ifdef HISTORY_HAS_ZIP
  else
    capture_zip(s);
#endif
}
File bind(std::string path, detail::Settings opts) {
  if (path.empty() || !opts.retention.count || opts.strict)
    throw Error::incompatible;
  auto s = std::make_shared<BoundState>();
  s->options = opts;
  s->path = fs::absolute(fs::u8path(path)).lexically_normal();
  s->token = observe(s->path, true);
  if (opts.directory) {
#ifdef HISTORY_HAS_ZIP
    if (opts.codec || opts.track_renames || opts.retention.count > 4096)
      throw Error::incompatible;
    locate(*s);
    check_zip(*s);
    s->zip_token = observe(s->archive, true);
#else
    throw Error::incompatible;
#endif
  } else
    load_database(*s);
  return File(s);
}
bool matches(const fs::path &path, std::string_view bytes) {
  std::ifstream stream(path, std::ios::binary);
  std::array<char, 65536> chunk;
  while (!bytes.empty()) {
    auto size = std::min(chunk.size(), bytes.size());
    if (!stream.read(chunk.data(), size) ||
        bytes.substr(0, size) != std::string_view(chunk.data(), size))
      return false;
    metrics::add(&metrics::Counts::source_bytes, size);
    bytes.remove_prefix(size);
  }
  return stream.peek() == std::char_traits<char>::eof() && !stream.bad();
}
Outcome publish(BoundState &bound, Bytes b, Write w,
                const fs::path *staged = nullptr) {
  if (w.cancel && w.cancel())
    throw Error::cancelled;
  Transaction s(bound);
  Writer writer(s.archive);
  preserve(s);
  if (s.options.deduplicate && s.bytes == b)
    return {};
  Id pending = 0;
  if (s.doc)
    pending = wait(s.doc->commit(b, {Origin::pending}, w.cancel)).id;
#ifdef HISTORY_HAS_ZIP
  else
    stage(s, b, w.origin);
#endif
  bool attempted = false;
  try {
    if (w.cancel && w.cancel())
      throw Error::cancelled;
    if (!unchanged(s))
      throw Error::conflict;
    require_binding(s);
    if (staged && !matches(*staged, b))
      throw Error::conflict;
#ifdef HISTORY_HAS_ZIP
    if (!s.doc)
      check_generation(s);
    if (!s.doc && (contents(s.archive) != prior(s) ||
                   contents(suffix(s.archive, ".next")) != s.staged))
      throw Error::conflict;
#endif
    attempted = true;
    if (w.publish)
      checked(w.publish());
    else
      replace(s.path, b, s.bytes, false);
  } catch (...) {
    auto err = std::current_exception();
    std::optional<Bytes> disk;
    try {
      disk = contents(s.path, false);
    } catch (...) {
      throw Error::uncertain;
    }
    if (!attempted || disk != b) {
#ifdef HISTORY_HAS_ZIP
      if (!s.doc && unchanged(s) &&
          contents(suffix(s.archive, ".next")) == s.staged)
        fs::remove(suffix(s.archive, ".next"));
#endif
      std::rethrow_exception(err);
    }
  }
  try {
    refresh(s);
  } catch (...) {
    throw Error::uncertain;
  }
  if (s.bytes != b)
    throw Error::uncertain;
  try {
    bound.token = s.token;
    bound.baseline = std::make_shared<Baseline>();
    bound.baseline->verify(fingerprint(b));
    if (bound.requested)
      bound.cached = b;
    if (s.doc) {
      auto observed = *s.token;
      observed.bytes = std::move(b);
      wait(known_save(s.store, s.id, std::move(observed), pending, w.origin));
      wait(s.doc->retain_last(s.options.retention.count));
    }
#ifdef HISTORY_HAS_ZIP
    else
      install(s);
#endif
    return {true, {}};
  } catch (Error e) {
    return {true, e};
  } catch (...) {
    return {true, Error::uncertain};
  }
}
template <class F> auto guarded(F fn) -> Task<decltype(fn())> {
  std::lock_guard lock(gate);
  try {
    if constexpr (std::is_void_v<decltype(fn())>) {
      fn();
      co_return Result<void>{};
    } else
      co_return fn();
  } catch (Error e) {
    co_return std::unexpected(e);
  } catch (...) {
    co_return std::unexpected(Error::storage);
  }
}
} // namespace
Context Context::ZipStorage(ZipOptions opts) {
  detail::Settings s;
  s.directory = std::move(opts.directory);
  s.retention = opts.retention;
  s.track_renames = opts.track_renames;
  s.deduplicate = opts.deduplicate;
  s.strict = opts.strict;
  return Context(std::move(s));
}
Context Context::SqliteStorage(SqliteOptions opts) {
  if (!opts.database.empty())
    opts.database =
        utf(fs::absolute(fs::u8path(opts.database)).lexically_normal());
  return Context({std::move(opts), std::nullopt});
}
Task<File> Context::open(std::string path) const {
  return guarded([&] { return bind(path, options); });
}
Task<Outcome> Context::save(std::string path, Bytes b) const {
  return guarded([&] { return wait(bind(path, options).save(std::move(b))); });
}
Task<std::vector<ArchiveCopy>>
Context::inspect_archives(std::string path) const {
  return guarded([&]() -> std::vector<ArchiveCopy> {
#ifdef HISTORY_HAS_ZIP
    if (!options.directory || path.empty())
      throw Error::incompatible;
    BoundState s;
    s.options = options;
    s.path = fs::absolute(fs::u8path(path)).lexically_normal();
    locate(s);
    std::vector<ArchiveCopy> result;
    for (auto [src, tail] :
         {std::pair{Candidate::live, ""}, std::pair{Candidate::backup, ".bak"},
          std::pair{Candidate::staged, ".next"}}) {
      if (auto b = contents(suffix(s.archive, tail))) {
        auto valid = bool(inspect(*b, true));
        result.push_back({src, std::move(*b), valid});
      }
    }
    return result;
#else
    throw Error::incompatible;
#endif
  });
}
Task<Outcome> Context::recover(std::string path, Candidate source,
                               bool confirmed) const {
  return guarded([&]() -> Outcome {
#ifdef HISTORY_HAS_ZIP
    if (!confirmed)
      throw Error::declined;
    if (!options.directory)
      throw Error::incompatible;
    BoundState s;
    s.options = options;
    s.path = fs::absolute(fs::u8path(path)).lexically_normal();
    locate(s);
    Writer writer(s.archive);
    auto copies = wait(inspect_archives(path));
    std::optional<Bytes> live;
    const Bytes *chosen = nullptr;
    for (auto &copy : copies) {
      if (copy.source == Candidate::live)
        live = copy.bytes;
      if (copy.source == source && copy.valid)
        chosen = &copy.bytes;
    }
    if (!chosen)
      throw Error::corrupt;
    auto review = suffix(s.archive, ".review-");
    review += std::to_string(std::random_device{}());
    if (live != *chosen) {
      if (live)
        replace(review, *live, {});
      replace(s.archive, *chosen, live);
    }
    if (contents(s.archive) != *chosen)
      throw Error::uncertain;
    try {
      auto next = suffix(s.archive, ".next");
      if (fs::exists(next))
        fs::rename(next, suffix(review, ".next"));
    } catch (...) {
      return {true, Error::storage};
    }
    return {true, {}};
#else
    throw Error::incompatible;
#endif
  });
}
Task<Outcome> Context::update(std::string path, Transform transform) const {
  return guarded([&] {
    auto d = bind(path, options);
    auto bytes = async::awaitable_get(d.read());
    if (!bytes && bytes.error() != Error::missing_file)
      throw bytes.error();
    std::optional<Bytes> old;
    if (bytes)
      old = std::move(*bytes);
    auto b = transform(old);
    if (!b)
      throw Error::declined;
    return wait(d.save(std::move(*b)));
  });
}
const DocumentId &File::id() const { return state->id; }
const std::optional<Bytes> &File::baseline() const {
  std::lock_guard lock(gate);
  auto &cache = state->cached;
  if (!cache && state->token)
    cache = detail::drain(current(*state));
  state->requested = true;
  return cache;
}
Task<void> File::capture() const {
  return guarded([&]() {
    Transaction s(*state);
    Writer writer(s.archive);
    preserve(s);
  });
}
Task<void> File::capture(const Observation &observation) const {
  return guarded([&]() {
    Transaction s(*state);
    Writer writer(s.archive);
    preserve(s, &observation);
  });
}
Task<Outcome> File::save(Bytes b, Write w) const {
  return guarded([&] { return publish(*state, std::move(b), std::move(w)); });
}
Task<Outcome> File::save(StagedFile file, Write w) const {
  return guarded([&] {
    auto path = fs::u8path(file.path);
    if (!w.publish || path == state->path)
      throw Error::incompatible;
    auto bytes = contents(path, false);
    if (!bytes)
      throw Error::missing_file;
    return publish(*state, std::move(*bytes), std::move(w), &path);
  });
}
Task<Revisions> File::list() const {
  return guarded([&] {
    if (state->doc)
      return wait(state->doc->list());
#ifdef HISTORY_HAS_ZIP
    if (auto p = selected(*state)) {
      auto rows = directory(*p).rows;
      check_generation(*state);
      return rows;
    }
#endif
    return Revisions{};
  });
}
Task<InputStream> File::stream() const {
  return guarded([&] { return current(*state); });
}
Task<Bytes> File::read() const {
  return guarded([&] { return detail::drain(current(*state)); });
}
Task<InputStream> File::stream(Id id) const {
  return guarded([&]() -> InputStream {
    if (state->doc)
      return wait(state->doc->stream(id));
#ifdef HISTORY_HAS_ZIP
    if (auto p = selected(*state)) {
      auto input = member(*p, id);
      check_generation(*state);
      return input;
    }
#endif
    throw Error::missing_object;
  });
}
Task<Bytes> File::read(Id id) const {
  return guarded([&] { return detail::drain(wait(stream(id))); });
}
Task<Outcome> File::restore(Id id, bool confirmed, Write w) const {
  return guarded([&] {
    if (!confirmed)
      throw Error::declined;
    w.origin = Origin::restore;
    return publish(*state, wait(read(id)), w);
  });
}
} // namespace history
