#include "internal.hpp"
#include <algorithm>
#include <chrono>
#include <history/metrics.hpp>
#include <mutex>
#include <set>
#include <xxhash.h>
namespace history {
Fingerprint fingerprint(std::string_view b) {
  XXH128_canonical_t canonical;
  XXH128_canonicalFromHash(&canonical,
                           XXH3_128bits_withSeed(b.data(), b.size(), 0));
  Fingerprint f{b.size()};
  std::copy_n(canonical.digest, 16, f.digest.begin());
  return f;
}
namespace detail {
struct Memory final : Storage {
  std::mutex mutex;
  Id token{};
  std::map<std::string, std::shared_ptr<const Bytes>> objects;
  Task<Object> read(std::string key) override {
    std::lock_guard lock(mutex);
    Object o{token};
    if (auto i = objects.find(key); i != objects.end())
      o.value = *i->second;
    co_return o;
  }
  Task<void> apply(Batch b, Cancel cancel) override {
    std::lock_guard lock(mutex);
    if (b.expected != token)
      co_return std::unexpected(Error::conflict);
    auto copy = objects;
    for (auto &k : b.deletes)
      copy.erase(k);
    for (auto &[k, v] : b.puts)
      copy[k] = std::make_shared<Bytes>(std::move(v));
    if (stopped(cancel))
      co_return std::unexpected(Error::cancelled);
    objects.swap(copy);
    ++token;
    co_return Result<void>{};
  }
};
constexpr Id max_size = 512ull << 20;
struct Writer {
  Bytes bytes;
  void n(Id i) {
    for (int j = 0; j < 8; j++, i >>= 8)
      bytes += char(i);
  }
  void s(std::string_view v) {
    n(v.size());
    bytes += v;
  }
  void hash(Fingerprint f) {
    bytes.append(reinterpret_cast<const char *>(f.digest.data()), 16);
  }
};
struct Reader {
  std::string_view bytes;
  std::string_view take(Id n) {
    if (n > bytes.size())
      throw Error::corrupt;
    auto v = bytes.substr(0, size_t(n));
    bytes.remove_prefix(size_t(n));
    return v;
  }
  Id n() {
    Id x = 0;
    int shift = 0;
    for (unsigned char c : take(8)) {
      x |= Id(c) << shift;
      shift += 8;
    }
    return x;
  }
  Bytes s() { return Bytes(take(n())); }
  Fingerprint hash() {
    Fingerprint f;
    auto b = take(16);
    std::copy(b.begin(), b.end(), f.digest.begin());
    return f;
  }
};
Bytes pack(const Catalog &c) {
  Writer w;
  w.bytes = "HST1";
  w.n(c.next);
  w.n(c.docs.size());
  for (auto &[k, d] : c.docs) {
    w.s(k);
    w.n(d.sequence);
    w.s(d.path);
    w.s(d.identity);
    w.n(d.previous.size());
    for (auto &p : d.previous)
      w.s(p);
    w.n(d.revisions.size());
    for (auto &r : d.revisions) {
      w.n(r.id);
      w.n(r.sequence);
      w.n(r.captured_ms);
      w.n(unsigned(r.info.origin));
      w.n(r.info.mtime.has_value());
      w.n(r.info.mtime.value_or(0));
      w.s(r.info.message);
      w.n(r.content.version);
      w.n(r.content.size);
      w.hash(r.content);
      w.n(r.reference);
      w.n(r.payload);
      w.n(r.encoded_size);
      w.n(r.codec);
    }
  }
  w.hash(fingerprint(w.bytes));
  return std::move(w.bytes);
}
Catalog unpack(std::string_view data) {
  if (!data.starts_with("HST1"))
    throw Error::format;
  if (data.size() < 36 ||
      fingerprint(data.substr(0, data.size() - 16)).digest !=
          Reader{data.substr(data.size() - 16)}.hash().digest)
    throw Error::corrupt;
  Reader in{data.substr(4, data.size() - 20)};
  Catalog c;
  c.next = in.n();
  if (!c.next)
    throw Error::corrupt;
  std::set<Id> ids;
  std::set<std::string> paths;
  for (Id i = in.n(); i; i--) {
    auto k = in.s();
    if (k.empty() || c.docs.contains(k))
      throw Error::corrupt;
    auto &d = c.docs[k];
    d.id = k;
    d.sequence = in.n();
    d.path = in.s();
    d.identity = in.s();
    if (!d.path.empty() && !paths.insert(d.path).second)
      throw Error::corrupt;
    for (Id j = in.n(); j; j--)
      d.previous.push_back(in.s());
    Id last = 0;
    for (Id j = in.n(); j; j--) {
      Revision r;
      r.id = in.n();
      r.sequence = in.n();
      r.captured_ms = in.n();
      auto origin = in.n(), has_time = in.n(), mtime = in.n();
      if (origin > unsigned(Origin::pending) || has_time > 1)
        throw Error::format;
      r.info.origin = Origin(origin);
      if (has_time)
        r.info.mtime = mtime;
      r.info.message = in.s();
      if (in.n() != 1)
        throw Error::format;
      r.content.size = in.n();
      r.content.digest = in.hash().digest;
      r.reference = in.n();
      r.payload = in.n();
      r.encoded_size = in.n();
      auto code = in.n();
      if (code > UINT32_MAX)
        throw Error::codec;
      r.codec = unsigned(code);
      if (!r.id || !r.payload || r.id >= c.next || r.payload >= c.next ||
          !ids.insert(r.id).second || !ids.insert(r.payload).second ||
          r.sequence <= last || r.sequence > d.sequence ||
          r.content.size > max_size || r.encoded_size > max_size * 2 ||
          (r.reference && (!r.codec || d.revisions.empty() ||
                           d.revisions.front().id != r.reference)))
        throw Error::corrupt;
      last = r.sequence;
      d.revisions.push_back(std::move(r));
    }
  }
  if (!in.bytes.empty())
    throw Error::corrupt;
  return c;
}
Task<Catalog> load(Store s) {
  if (!s)
    co_return std::unexpected(Error::missing_store);
  auto o = co_await s->read("catalog");
  if (!o)
    co_return std::unexpected(o.error());
  if (!o->value && o->token)
    co_return std::unexpected(Error::corrupt);
  try {
    auto c = o->value ? unpack(*o->value) : Catalog{};
    c.token = o->token;
    co_return c;
  } catch (Error e) {
    co_return std::unexpected(e);
  }
}
Task<void> publish(Store s, Catalog c, Batch b, Cancel cancel) {
  if (!c.next || c.next > INT64_MAX)
    co_return std::unexpected(Error::limit);
  b.expected = c.token;
  b.puts["catalog"] = pack(c);
  co_return co_await s->apply(std::move(b), std::move(cancel));
}
std::string object(Id id) { return "p" + std::to_string(id); }
Task<Bytes> decode(Store s, Compression codec, Id token, Revision r,
                   const Bytes &base) {
  if (r.codec && (!codec || r.codec != codec->code()))
    co_return std::unexpected(Error::codec);
  auto obj = co_await s->read(object(r.payload));
  if (!obj)
    co_return std::unexpected(obj.error());
  if (token != obj->token)
    co_return std::unexpected(Error::conflict);
  if (!obj->value || obj->value->size() != r.encoded_size)
    co_return std::unexpected(Error::corrupt);
  metrics::add(&metrics::Counts::entries);
  Result<Bytes> raw = r.codec ? codec->decode(*obj->value, base, r.content.size)
                              : Result<Bytes>(std::move(*obj->value));
  if (raw && fingerprint(*raw) != r.content)
    co_return std::unexpected(Error::corrupt);
  if (raw) {
    metrics::add(&metrics::Counts::decoded_bytes, raw->size());
    metrics::add(&metrics::Counts::verifications);
  }
  co_return raw;
}
Task<Bytes> restore(Store s, Compression codec, const Entry &d, Id token,
                    Id id) {
  auto i = std::ranges::find(d.revisions, id, &Revision::id);
  if (i == d.revisions.end())
    co_return std::unexpected(Error::missing_object);
  Bytes empty;
  Result<Bytes> base;
  if (i->reference) {
    base = co_await decode(s, codec, token, d.revisions.front(), empty);
    if (!base)
      co_return std::unexpected(base.error());
  }
  co_return co_await decode(s, codec, token, *i, *base);
}
Result<void> encode(Catalog &c, Batch &b, Revision &r, Compression codec,
                    Bytes bytes, Id ref, const Bytes &base) {
  auto data =
      codec ? codec->encode(bytes, base) : Result<Bytes>(std::move(bytes));
  if (!data)
    return std::unexpected(data.error());
  if (data->size() > 2 * max_size)
    return std::unexpected(Error::limit);
  r.codec = codec ? codec->code() : 0;
  r.payload = c.next++;
  r.encoded_size = data->size();
  r.reference = ref;
  b.puts.emplace(object(r.payload), std::move(*data));
  return {};
}
Task<Revision> append(Store s, DocumentId key, Compression codec, Bytes bytes,
                      Info info, Cancel cancel) {
  if (codec && !codec->code())
    co_return std::unexpected(Error::codec);
  if (bytes.size() > max_size || key.empty())
    co_return std::unexpected(Error::limit);
  auto c = co_await load(s);
  if (!c)
    co_return std::unexpected(c.error());
  auto &d = c->docs[key];
  d.id = key;
  Revision r{c->next++, ++d.sequence,
             std::chrono::duration_cast<std::chrono::milliseconds>(
                 std::chrono::system_clock::now().time_since_epoch())
                 .count(),
             std::move(info), fingerprint(bytes)};
  Id ref = 0;
  Result<Bytes> base;
  if (codec && codec->references() && !d.revisions.empty() &&
      d.revisions.front().content.size && bytes.size()) {
    ref = d.revisions.front().id;
    base = co_await restore(s, codec, d, c->token, ref);
    if (!base)
      co_return std::unexpected(base.error());
  }
  Batch b;
  auto ok = encode(*c, b, r, codec, std::move(bytes), ref, *base);
  if (!ok)
    co_return std::unexpected(ok.error());
  d.revisions.push_back(r);
  ok = co_await publish(s, std::move(*c), std::move(b), cancel);
  if (!ok)
    co_return std::unexpected(ok.error());
  co_return r;
}
Task<Revisions> list(Store s, DocumentId key) {
  auto c = co_await load(s);
  if (!c)
    co_return std::unexpected(c.error());
  co_return std::move(c->docs[key].revisions);
}
Task<Bytes> get(Store s, DocumentId key, Compression codec, Id id) {
  auto c = co_await load(s);
  if (!c)
    co_return std::unexpected(c.error());
  co_return co_await restore(s, codec, c->docs[key], c->token, id);
}
Task<void> prune(Store s, DocumentId key, Compression codec, Retention keep,
                 Cancel cancel) {
  auto c = co_await load(s);
  if (!c)
    co_return std::unexpected(c.error());
  auto &d = c->docs[key];
  auto &old = d.revisions;
  Batch batch;
  Revisions next;
  Bytes base;
  for (size_t i = 0; i < old.size(); ++i) {
    if (stopped(cancel))
      co_return std::unexpected(Error::cancelled);
    auto r = old[i];
    if (!keep(old, i)) {
      batch.deletes.push_back(object(r.payload));
      continue;
    }
    if (r.reference && (next.empty() || r.reference != next.front().id)) {
      auto bytes = co_await restore(s, codec, d, c->token, r.id);
      if (!bytes)
        co_return std::unexpected(bytes.error());
      batch.deletes.push_back(object(r.payload));
      auto ok = encode(*c, batch, r, codec, *bytes,
                       base.empty() ? 0 : next.front().id, base);
      if (!ok)
        co_return std::unexpected(ok.error());
      if (next.empty())
        base = std::move(*bytes);
    }
    next.push_back(std::move(r));
  }
  if (next.size() == old.size())
    co_return Result<void>{};
  old = std::move(next);
  co_return co_await publish(s, std::move(*c), std::move(batch), cancel);
}
} // namespace detail
Store memory_store() { return std::make_shared<detail::Memory>(); }
Task<Document> open_document(Store s, DocumentId k, Compression codec) {
  if (k.empty())
    co_return std::unexpected(Error::missing_object);
  auto c = co_await detail::load(s);
  if (!c)
    co_return std::unexpected(c.error());
  co_return Document(s, k, codec);
}
Task<std::vector<History>> histories(Store s) {
  auto c = co_await detail::load(s);
  if (!c)
    co_return std::unexpected(c.error());
  std::vector<History> result;
  for (auto &[k, d] : c->docs)
    result.push_back(std::move(d));
  co_return result;
}
// Forward by value before suspension so the handle itself can be temporary.
Task<Revision> Document::commit(Bytes b, Info i, Cancel stop) const {
  return detail::append(store, key, codec, std::move(b), std::move(i), stop);
}
Task<Revisions> Document::list() const { return detail::list(store, key); }
Task<Bytes> Document::restore(Id i) const {
  return detail::get(store, key, codec, i);
}
Task<void> Document::prune(Retention keep, Cancel stop) const {
  return detail::prune(store, key, codec, keep, stop);
}
Task<void> Document::retain_last(size_t n, Cancel stop) const {
  return prune([n](auto &v, size_t i) { return v.size() - i <= n; }, stop);
}
} // namespace history
