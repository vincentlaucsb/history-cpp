#include "archive.hpp"
#include <async/awaitable_get.h>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <history/filesystem.hpp>
#include <history/sqlite.hpp>
#include <mutex>
#include <random>
#include <thread>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif
namespace history {
namespace fs = std::filesystem;
using namespace portable;
struct BoundState {
  detail::Settings options;
  fs::path path, archive;
  std::optional<Bytes> bytes;
  std::optional<Observation> token;
  Store store;
  std::optional<Document> doc;
  DocumentId id;
  Bytes image, staged;
  bool backup = false;
};
namespace {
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
std::optional<Observation> observe(const fs::path &path) {
  auto r = observe_file(path);
  if (!r && r.error() == Error::missing_file)
    return {};
  return checked(std::move(r));
}
std::optional<Bytes> contents(const fs::path &p) {
  auto o = observe(p);
  if (!o)
    return {};
  return std::move(o->bytes);
}
void replace(const fs::path &path, const Bytes &bytes,
             const std::optional<Bytes> &expected) {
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
  if (std::fclose(out) || count != bytes.size() || contents(tmp) != bytes)
    throw Error::storage;
  if (contents(path) != expected)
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
void refresh(BoundState &s) {
  s.token = observe(s.path);
  s.bytes.reset();
  if (s.token) {
    s.bytes = std::move(s.token->bytes);
    s.token->bytes.clear();
  }
}
bool unchanged(const BoundState &s) {
  auto o = observe(s.path);
  if (!o)
    return !s.token;
  if (!s.bytes || o->bytes != *s.bytes)
    return false;
  o->bytes.clear();
  return o == s.token;
}
#ifdef HISTORY_HAS_ZIP
std::optional<Bytes> prior(const BoundState &s) {
  if (s.image.empty())
    return {};
  return s.image;
}
fs::path suffix(fs::path p, const char *tail) {
  p += tail;
  return p;
}
void stage(BoundState &s, const Bytes &b, Origin origin) {
  if (s.backup)
    throw Error::review;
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
void install(BoundState &s) {
  auto temp = suffix(s.archive, ".next");
  auto next = contents(temp);
  if (!next || *next != s.staged)
    throw Error::conflict;
  checked(inspect(*next, true));
  if (contents(s.archive) != prior(s))
    throw Error::conflict;
  fs::rename(temp, s.archive);
  if (contents(s.archive) != next)
    throw Error::uncertain;
  s.image = std::move(*next);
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
void load_zip(BoundState &s) {
  locate(s);
  Writer writer(s.archive);
  auto live = contents(s.archive);
  auto legacy = s.archive.parent_path() / s.path.filename();
  legacy.replace_extension(".zip");
  if (!live && legacy != s.archive && fs::exists(legacy))
    throw Error::review;
  if (live && inspect(*live, true))
    s.image = std::move(*live);
  else if (auto bak = contents(suffix(s.archive, ".bak"))) {
    checked(inspect(*bak, true));
    s.image = std::move(*bak);
    s.backup = true;
  } else if (live)
    throw Error::corrupt;
  if (contents(suffix(s.archive, ".next")))
    s.backup = true;
  if (s.bytes && !s.backup) {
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
    auto match = wait(
        open_file(s.store, s.path,
                  {s.options.codec,
                   s.options.track_renames ? Follow::automatic : Follow::off,
                   s.options.track_replacements}));
    if (!match.document)
      throw Error::review;
    s.doc = std::move(match.document);
  } else {
    auto missing = s.path;
#ifdef _WIN32
    // Match the on-disk parent spelling returned by observe_file after
    // creation, including when TEMP uses a short name or different case.
    missing = fs::weakly_canonical(s.path.parent_path()) / s.path.filename();
#endif
    auto key = utf(missing);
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
  if (!s.bytes)
    return;
  auto rows = wait(s.doc->list());
  if (!unchanged(s))
    throw Error::conflict;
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
#else
  throw Error::incompatible;
#endif
}
File bind(std::string path, detail::Settings opts) {
  if (path.empty() || !opts.retention.count || opts.strict)
    throw Error::incompatible;
  auto s = std::make_shared<BoundState>();
  s->options = opts;
  s->path = fs::absolute(fs::u8path(path)).lexically_normal();
  refresh(*s);
  if (opts.directory) {
#ifdef HISTORY_HAS_ZIP
    if (opts.codec || opts.track_renames || opts.retention.count > 4096)
      throw Error::incompatible;
    load_zip(*s);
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
    bytes.remove_prefix(size);
  }
  return stream.peek() == std::char_traits<char>::eof() && !stream.bad();
}
Outcome publish(BoundState &s, Bytes b, Write w,
                const fs::path *staged = nullptr) {
  if (w.cancel && w.cancel())
    throw Error::cancelled;
  if (!unchanged(s)) {
    try {
      bind(utf(s.path), s.options);
    } catch (...) {
    }
    throw Error::conflict;
  }
  if (s.backup)
    throw Error::review;
  if (s.options.strict)
    throw Error::incompatible;
  if (s.options.deduplicate && s.bytes == b)
    return {};
  Writer writer(s.archive);
  if (!unchanged(s))
    throw Error::conflict;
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
    if (staged && !matches(*staged, b))
      throw Error::conflict;
#ifdef HISTORY_HAS_ZIP
    if (!s.doc && (contents(s.archive) != prior(s) ||
                   contents(suffix(s.archive, ".next")) != s.staged))
      throw Error::conflict;
#endif
    attempted = true;
    if (w.publish)
      checked(w.publish());
    else
      replace(s.path, b, s.bytes);
  } catch (...) {
    auto err = std::current_exception();
    std::optional<Bytes> disk;
    try {
      disk = contents(s.path);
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
    auto b = transform(d.baseline());
    if (!b)
      throw Error::declined;
    return wait(d.save(std::move(*b)));
  });
}
const DocumentId &File::id() const { return state->id; }
const std::optional<Bytes> &File::baseline() const { return state->bytes; }
Task<Outcome> File::save(Bytes b, Write w) const {
  return guarded([&] { return publish(*state, std::move(b), std::move(w)); });
}
Task<Outcome> File::save(StagedFile file, Write w) const {
  return guarded([&] {
    auto path = fs::u8path(file.path);
    if (!w.publish || path == state->path)
      throw Error::incompatible;
    auto bytes = contents(path);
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
    if (!state->image.empty())
      return checked(inspect(state->image)).rows;
#endif
    return Revisions{};
  });
}
Task<Bytes> File::read(Id id) const {
  return guarded([&] {
    if (state->doc)
      return wait(state->doc->restore(id));
#ifdef HISTORY_HAS_ZIP
    return checked(extract(state->image, id));
#else
    throw Error::missing_object;
#endif
  });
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
