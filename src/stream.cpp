#include "internal.hpp"
#include "reader.hpp"
#include <algorithm>
#include <cstring>
#include <mutex>
#include <xxhash.h>

#ifdef HISTORY_METRICS
namespace history::metrics {
namespace {
Counts counts;
std::mutex lock;
} // namespace
Counts get() {
  std::lock_guard guard(lock);
  return counts;
}
void reset() {
  std::lock_guard guard(lock);
  counts = {};
}
void add(std::uint64_t Counts::*field, std::uint64_t n) {
  std::lock_guard guard(lock);
  counts.*field += n;
}
} // namespace history::metrics
#endif

namespace history {
namespace detail {
class Buffer final : public std::streambuf {
  static constexpr size_t back = 8;
  std::array<char, chunk + back> bytes;
  ReaderPtr source;
  std::unique_ptr<XXH3_state_t, decltype(&XXH3_freeState)> hash{
      XXH3_createState(), XXH3_freeState};
  Id remaining;
  std::optional<Fingerprint> expected;
  bool complete = false;

  size_t pull(char *out, size_t n) {
    if (complete || failure)
      return 0;
    try {
      n = size_t(std::min<Id>(n, remaining));
      size_t got = n ? source->read(out, n) : 0;
      if (got > n || (!got && n))
        throw Error::corrupt;
      if (XXH3_128bits_update(hash.get(), out, got) != XXH_OK)
        throw Error::storage;
      remaining -= got;
      if (!remaining) {
        char extra;
        if (source->read(&extra, 1))
          throw Error::corrupt;
        XXH128_canonical_t canonical;
        XXH128_canonicalFromHash(&canonical, XXH3_128bits_digest(hash.get()));
        Fingerprint actual{length};
        std::copy_n(canonical.digest, 16, actual.digest.begin());
        if (expected && actual != *expected)
          throw Error::corrupt;
        source->verified(actual);
        source.reset();
        metrics::add(&metrics::Counts::verifications);
        complete = true;
      }
      return got;
    } catch (Error e) {
      failure = e;
    } catch (...) {
      failure = Error::storage;
    }
    source.reset();
    owner->setstate(std::ios::badbit);
    return 0;
  }

  int_type underflow() override {
    if (gptr() < egptr())
      return traits_type::to_int_type(*gptr());
    auto keep = std::min<size_t>(back, gptr() - eback());
    auto start = bytes.data() + back;
    std::memmove(start - keep, gptr() - keep, keep);
    setg(start - keep, start, start);
    auto n = pull(start, chunk);
    setg(start - keep, start, start + n);
    return n ? traits_type::to_int_type(*start) : traits_type::eof();
  }
  std::streamsize xsgetn(char *out, std::streamsize wanted) override {
    std::streamsize done = 0;
    while (done < wanted) {
      if (gptr() == egptr()) {
        if (wanted - done >= chunk && remaining >= back) {
          auto got = pull(out + done, chunk);
          if (!got)
            break;
          auto keep = std::min(got, back);
          auto end = bytes.data() + back;
          std::memcpy(end - keep, out + done + got - keep, keep);
          setg(end - keep, end, end);
          done += got;
          continue;
        }
        if (traits_type::eq_int_type(underflow(), traits_type::eof()))
          break;
      }
      auto n = std::min<std::streamsize>(wanted - done, egptr() - gptr());
      std::memcpy(out + done, gptr(), size_t(n));
      gbump(int(n));
      done += n;
    }
    return done;
  }

public:
  const Id length;
  InputStream *owner{};
  std::optional<Error> failure;
  Buffer(ReaderPtr src, Id n, std::optional<Fingerprint> f)
      : source(std::move(src)), remaining(n), expected(f), length(n) {
    if (!hash || XXH3_128bits_reset_withSeed(hash.get(), 0) != XXH_OK)
      throw Error::storage;
    auto start = bytes.data() + back;
    setg(start, start, start);
  }
  Bytes peek_bytes() {
    if (traits_type::eq_int_type(underflow(), traits_type::eof()))
      return {};
    return Bytes(gptr(), egptr());
  }
  bool validated() const { return complete && gptr() == egptr(); }
  static InputStream make(ReaderPtr src, Id n, std::optional<Fingerprint> f) {
    return InputStream(std::make_unique<Buffer>(std::move(src), n, f));
  }
};
InputStream stream(ReaderPtr src, Id size, std::optional<Fingerprint> f) {
  return Buffer::make(std::move(src), size, f);
}
Bytes drain(InputStream input) {
  auto size = static_cast<Buffer *>(input.rdbuf())->length;
  if (size > (512ull << 20))
    throw Error::limit;
  Bytes bytes(size_t(size), 0);
  input.read(bytes.data(), std::streamsize(size));
  if (!size)
    input.peek();
  if (auto error = input.error())
    throw *error;
  if (!input.validated())
    throw Error::corrupt;
  return bytes;
}

namespace {
struct Eager final : Source {
  Bytes bytes;
  size_t pos = 0;
  explicit Eager(Bytes b) : bytes(std::move(b)) {}
  size_t read(char *out, size_t n) override {
    n = bytes.copy(out, n, pos);
    pos += n;
    return n;
  }
};
Task<InputStream> historical(Store s, DocumentId key, Compression codec,
                             Id id) {
  try {
    auto catalog = co_await load(s);
    if (!catalog)
      co_return std::unexpected(catalog.error());
    auto &entry = catalog->docs[key];
    auto &rows = entry.revisions;
    auto r = std::ranges::find(rows, id, &Revision::id);
    if (r == rows.end())
      throw Error::missing_object;
    auto db = dynamic_cast<BlobStore *>(s.get());
    auto decoder = dynamic_cast<const StreamingCodec *>(codec.get());
    if (!db ||
        (!decoder && (r->codec || (r->reference && rows.front().codec)))) {
      auto b = co_await restore(s, codec, entry, catalog->token, id);
      if (!b)
        throw b.error();
      metrics::add(&metrics::Counts::fallback_bytes, b->size());
      co_return stream(std::make_unique<Eager>(std::move(*b)), r->content.size,
                       r->content);
    }
    auto open = [&](const Revision &row, Bytes base) {
      if (row.codec && row.codec != codec->code())
        throw Error::codec;
      auto source = db->open_blob(catalog->token, row);
      if (row.codec)
        source = decoder->decoder(std::move(source), std::move(base),
                                  row.content.size);
      metrics::add(&metrics::Counts::entries);
      return stream(std::move(source), row.content.size, row.content);
    };
    Bytes base;
    if (r->reference) {
      base = drain(open(rows.front(), {}));
      metrics::add(&metrics::Counts::base_bytes, base.size());
    }
    co_return open(*r, std::move(base));
  } catch (Error e) {
    co_return std::unexpected(e);
  } catch (...) {
    co_return std::unexpected(Error::storage);
  }
}
} // namespace
} // namespace detail

InputStream::InputStream(std::unique_ptr<detail::Buffer> p)
    : std::istream(p.get()), buffer(std::move(p)) {
  buffer->owner = this;
}
InputStream::~InputStream() = default;
InputStream::InputStream(InputStream &&other)
    : std::istream(std::move(other)), buffer(std::move(other.buffer)) {
  set_rdbuf(buffer.get());
  other.set_rdbuf(nullptr);
  if (buffer)
    buffer->owner = this;
}
InputStream &InputStream::operator=(InputStream &&other) {
  if (this != &other) {
    std::istream::operator=(std::move(other));
    buffer = std::move(other.buffer);
    set_rdbuf(buffer.get());
    other.set_rdbuf(nullptr);
    if (buffer)
      buffer->owner = this;
  }
  return *this;
}
Bytes InputStream::peek_bytes() {
  return buffer && good() ? buffer->peek_bytes() : Bytes{};
}
std::optional<Error> InputStream::error() const {
  return buffer ? buffer->failure : std::optional{Error::unavailable};
}
bool InputStream::validated() const { return buffer && buffer->validated(); }
Task<InputStream> Document::stream(Id id) const {
  return detail::historical(store, key, codec, id);
}
} // namespace history
