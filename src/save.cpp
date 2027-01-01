#include "archive.hpp"
#include <async/awaitable_get.h>
#include <cstdlib>
#include <fstream>
#include <history/filesystem.hpp>
#include <history/sqlite.hpp>
#include <mutex>
#include <random>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif
namespace history {
namespace fs = std::filesystem;
using namespace portable;
struct BoundState {
  SaveOptions options;
  fs::path path, archive;
  std::optional<Bytes> bytes;
  std::optional<Observation> token;
  Store store;
  std::optional<Document> doc;
  DocumentId id;
  Bytes image;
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
  std::ofstream out(tmp, std::ios::binary | std::ios::noreplace);
  if (!out)
    throw Error::storage;
  struct Remove {
    fs::path p;
    ~Remove() {
      std::error_code ec;
      fs::remove(p, ec);
    }
  } remove{tmp};
  out.write(bytes.data(), bytes.size());
  out.close();
  if (!out || contents(tmp) != bytes)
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
fs::path database() {
  if (auto p = std::getenv("HISTORY_HOME"); p && *p)
    return fs::u8path(p) / "history.db";
#ifdef _WIN32
  if (auto p = std::getenv("LOCALAPPDATA"))
    return fs::path(p) / "history.cpp" / "history.db";
#else
  if (auto p = std::getenv("XDG_STATE_HOME"))
    return fs::path(p) / "history.cpp" / "history.db";
  if (auto p = std::getenv("HOME"))
    return fs::path(p) / ".local/state/history.cpp/history.db";
#endif
  throw Error::missing_store;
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
  if (!s.image.empty()) {
    auto bak = suffix(s.archive, ".bak");
    replace(bak, s.image, contents(bak));
    if (contents(bak) != s.image)
      throw Error::storage;
  }
}
void install(BoundState &s) {
  auto temp = suffix(s.archive, ".next");
  auto next = contents(temp);
  if (!next)
    throw Error::storage;
  checked(inspect(*next, true));
  if (contents(s.archive) != prior(s))
    throw Error::conflict;
  fs::rename(temp, s.archive);
  if (contents(s.archive) != next)
    throw Error::uncertain;
  s.image = std::move(*next);
}
void load_zip(BoundState &s) {
  auto root = s.options.storage.location.empty()
                  ? s.path.parent_path()
                  : fs::absolute(fs::u8path(s.options.storage.location));
  auto rel = s.path.lexically_relative(root);
  if (rel.empty() || *rel.begin() == "..")
    throw Error::incompatible;
  s.id = utf(rel);
  s.archive = root / ".history" / rel;
  s.archive.replace_extension(".zip");
  fs::create_directories(s.archive.parent_path());
  auto live = contents(s.archive);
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
  auto path = s.options.storage.location.empty()
                  ? database()
                  : fs::u8path(s.options.storage.location);
  if (path.has_parent_path())
    fs::create_directories(path.parent_path());
  s.store = checked(sqlite_store(utf(path)));
#ifdef HISTORY_HAS_ZSTD
  if (!s.options.codec)
    s.options.codec = zstd();
#else
  if (s.options.storage.kind == Backend::automatic)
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
    for (auto &h : wait(histories(s.store)))
      if (h.path == utf(s.path))
        s.doc.emplace(s.store, h.id, s.options.codec);
    if (!s.doc) {
      Observation o;
      o.path = utf(s.path);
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
  if (!same || rows.back().info.origin == Origin::pending)
    head = wait(s.doc->commit(*s.bytes, {rows.empty() ? Origin::initial
                                                      : Origin::external,
                                         s.token->mtime}))
               .id;
  auto o = *s.token;
  o.bytes = *s.bytes;
  wait(known_save(s.store, s.id, std::move(o), head));
  if (rows.size() >= s.options.retention.count)
    wait(s.doc->retain_last(s.options.retention.count));
#else
  throw Error::incompatible;
#endif
}
File bind(std::string path, SaveOptions opts) {
  if (path.empty() || !opts.retention.count)
    throw Error::incompatible;
  auto s = std::make_shared<BoundState>();
  s->options = opts;
  s->path = fs::absolute(fs::u8path(path)).lexically_normal();
  refresh(*s);
  if (opts.storage.kind == Backend::archive) {
#ifdef HISTORY_HAS_ZIP
    if (opts.codec)
      throw Error::incompatible;
    load_zip(*s);
#else
    throw Error::incompatible;
#endif
  } else
    load_database(*s);
  return File(s);
}
Outcome publish(BoundState &s, Bytes b, Write w) {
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
  Id pending = 0;
  if (s.doc)
    pending = wait(s.doc->commit(b, {Origin::pending}, w.cancel)).id;
#ifdef HISTORY_HAS_ZIP
  else
    stage(s, b, w.origin);
#endif
  try {
    if (w.cancel && w.cancel())
      throw Error::cancelled;
    if (!unchanged(s))
      throw Error::conflict;
    if (w.publish)
      checked(w.publish());
    else
      replace(s.path, b, s.bytes);
  } catch (...) {
    auto err = std::current_exception();
    if (contents(s.path) != b) {
#ifdef HISTORY_HAS_ZIP
      if (!s.doc && unchanged(s))
        fs::remove(suffix(s.archive, ".next"));
#endif
      std::rethrow_exception(err);
    }
  }
  try {
    refresh(s);
    if (s.bytes != b)
      throw Error::uncertain;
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
Task<File> open(std::string path, SaveOptions opts) {
  return guarded([&] { return bind(path, opts); });
}
Task<Outcome> save(std::string path, Bytes b, SaveOptions opts) {
  return guarded([&] { return wait(bind(path, opts).save(std::move(b))); });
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
