#include "archive.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <miniz.h>
namespace history::portable {
namespace {
constexpr size_t limit = 128u << 20;
constexpr size_t max_rows = 4096;
constexpr auto manifest = "manifest.tsv";
constexpr std::string_view origins[] = {"initial", "local", "external",
                                        "restore"};
void require(bool ok) {
  if (!ok)
    throw Error::corrupt;
}
std::string extension(std::string s) {
  if (s.size() < 2 || s.size() > 12 || s[0] != '.' ||
      s.find_first_not_of(
          "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789",
          1) != Bytes::npos)
    return ".bin";
  return s;
}
std::string name(Id id, const Bytes &ext) {
  auto n = std::to_string(id);
  return "revisions/" + Bytes(n.size() < 6 ? 6 - n.size() : 0, '0') + n + ext;
}
Bytes digest(const Fingerprint &f) {
  Bytes s;
  for (auto c : f.digest) {
    s += "0123456789abcdef"[c >> 4];
    s += "0123456789abcdef"[c & 15];
  }
  return s;
}
struct Reader {
  mz_zip_archive zip{};
  ~Reader() {
    if (zip.m_pState)
      mz_zip_reader_end(&zip);
  }
  Bytes read(size_t i, size_t size) {
    require(size <= limit);
    Bytes raw(size, 0);
    require(
        mz_zip_reader_extract_to_mem(&zip, unsigned(i), raw.data(), size, 0));
    return raw;
  }
  mz_zip_archive_file_stat stat(size_t i, const std::string &expected) {
    mz_zip_archive_file_stat f{};
    require(mz_zip_reader_file_stat(&zip, unsigned(i), &f));
    require(expected == f.m_filename &&
            mz_zip_reader_get_filename(&zip, unsigned(i), nullptr, 0) ==
                expected.size() + 1);
    require(!f.m_is_directory && !f.m_is_encrypted && f.m_uncomp_size <= limit);
    return f;
  }
};
struct Writer {
  mz_zip_archive zip{};
  ~Writer() {
    if (zip.m_pState)
      mz_zip_writer_end(&zip);
  }
  void add(std::string key, const Bytes &bytes) {
    // Precompress to force method 8 even for zero to three bytes.
    size_t n{};
    std::unique_ptr<void, decltype(&mz_free)> buf(
        tdefl_compress_mem_to_heap(
            bytes.data(), bytes.size(), &n,
            tdefl_create_comp_flags_from_zip_params(6, -15, 0)),
        mz_free);
    if (!buf ||
        !mz_zip_writer_add_mem_ex(
            &zip, key.c_str(), buf.get(), n, nullptr, 0,
            MZ_ZIP_FLAG_COMPRESSED_DATA | 6, bytes.size(),
            mz_crc32(0, reinterpret_cast<const unsigned char *>(bytes.data()),
                     bytes.size())))
      throw Error::storage;
  }
  Bytes finish() {
    void *p = nullptr;
    size_t n = 0;
    if (!mz_zip_writer_finalize_heap_archive(&zip, &p, &n))
      throw Error::storage;
    std::unique_ptr<void, decltype(&mz_free)> buf(p, mz_free);
    if (!mz_zip_writer_end(&zip))
      throw Error::storage;
    if (n > limit)
      throw Error::limit;
    return Bytes(static_cast<char *>(p), n);
  }
};
struct Fields {
  std::string_view left;
  std::string_view next(char sep = '\t') {
    auto i = left.find(sep);
    require(i != left.npos);
    auto v = left.substr(0, i);
    left.remove_prefix(i + 1);
    return v;
  }
  Id number() {
    auto v = next();
    Id n = 0;
    auto r = std::from_chars(v.data(), v.data() + v.size(), n);
    require(r.ec == std::errc{} && r.ptr == v.data() + v.size());
    return n;
  }
};
constexpr auto columns = "id\tunix_ms\torigin\tbytes\tcrc32\txxh3_128";
Index parse(Reader &reader, const Bytes &data, bool verify) {
  require(!data.empty() && data.size() <= limit &&
          mz_zip_reader_init_mem(&reader.zip, data.data(), data.size(), 0));
  auto n = mz_zip_reader_get_num_files(&reader.zip);
  require(
      n >= 2 && n <= max_rows + 1 &&
      mz_zip_validate_archive(&reader.zip, MZ_ZIP_FLAG_VALIDATE_HEADERS_ONLY));
  auto meta = reader.stat(n - 1, manifest);
  require(meta.m_uncomp_size <= 1024 * 1024);
  auto text = reader.read(n - 1, size_t(meta.m_uncomp_size));
  Fields in{text};
  if (in.next() != "history.cpp/1")
    throw Error::format;
  Index index;
  index.generation = in.number();
  index.extension = in.next('\n');
  require(index.extension == extension(index.extension));
  require(in.next('\n') == columns);
  Id last = 0;
  for (unsigned i = 0; i < n - 1; ++i) {
    Revision r;
    r.id = r.sequence = in.number();
    require(r.id > last);
    last = r.id;
    r.captured_ms = in.number();
    require(r.captured_ms >= 0);
    auto origin = in.next();
    auto pos = std::ranges::find(origins, origin);
    require(pos != std::end(origins));
    r.info.origin = Origin(pos - origins);
    auto f = reader.stat(i, name(r.id, index.extension));
    r.content.size = in.number();
    r.encoded_size = f.m_comp_size;
    require(f.m_method == 8 && r.content.size == f.m_uncomp_size &&
            in.number() == f.m_crc32);
    auto hash = in.next('\n');
    require(hash.size() == 32);
    for (auto &b : r.content.digest) {
      unsigned val = 0;
      auto p = hash.data();
      auto result = std::from_chars(p, p + 2, val, 16);
      require(result.ec == std::errc{} && result.ptr == p + 2);
      b = static_cast<unsigned char>(val);
      hash.remove_prefix(2);
    }
    if (verify)
      require(fingerprint(reader.read(i, size_t(r.content.size))) == r.content);
    index.rows.push_back(r);
  }
  require(in.left.empty() && index.generation == last &&
          last < 9007199254740991ull);
  return index;
}
template <class Fn> auto attempt(Fn f) -> Result<decltype(f())> {
  try {
    return f();
  } catch (Error e) {
    return std::unexpected(e);
  } catch (...) {
    return std::unexpected(Error::storage);
  }
}
} // namespace
Result<Index> inspect(const Bytes &data, bool verify) {
  return attempt([&] {
    Reader reader;
    return parse(reader, data, verify);
  });
}
Result<Bytes> extract(const Bytes &data, Id id) {
  return attempt([&] {
    Reader reader;
    auto index = parse(reader, data, false);
    for (size_t i = 0; i < index.rows.size(); i++) {
      auto &r = index.rows[i];
      if (r.id != id)
        continue;
      auto bytes = reader.read(i, size_t(r.content.size));
      require(fingerprint(bytes) == r.content);
      return bytes;
    }
    throw Error::missing_object;
  });
}
Result<Bytes> append(const Bytes &data, const Bytes &bytes, std::string ext,
                     Origin origin, size_t keep) {
  return attempt([&] {
    if (!keep || keep > max_rows || bytes.size() > limit ||
        unsigned(origin) >= 4)
      throw Error::limit;
    Reader reader;
    Index old;
    ext = extension(ext);
    if (!data.empty()) {
      old = parse(reader, data, false);
      if (old.extension != ext)
        throw Error::conflict;
    }
    Writer writer;
    if (!mz_zip_writer_init_heap(&writer.zip, 0, 0))
      throw Error::storage;
    auto id = old.generation + 1;
    Bytes text = "history.cpp/1\t" + std::to_string(id) + "\t" + ext + "\n" +
                 columns + "\n";
    auto row = [&](const Revision &r, unsigned crc) {
      text += std::to_string(r.id) + "\t" + std::to_string(r.captured_ms) +
              "\t" + Bytes(origins[unsigned(r.info.origin)]) + "\t" +
              std::to_string(r.content.size) + "\t" + std::to_string(crc) +
              "\t" + digest(r.content) + "\n";
    };
    for (size_t i = old.rows.size() >= keep ? old.rows.size() - keep + 1 : 0;
         i < old.rows.size(); ++i) {
      auto &r = old.rows[i];
      require(mz_zip_writer_add_from_zip_reader(&writer.zip, &reader.zip,
                                                unsigned(i)));
      row(r, reader.stat(i, name(r.id, ext)).m_crc32);
    }
    Revision r;
    r.id = id;
    r.info.origin = origin;
    r.content = fingerprint(bytes);
    r.captured_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch())
                        .count();
    row(r, mz_crc32(0, reinterpret_cast<const unsigned char *>(bytes.data()),
                    bytes.size()));
    writer.add(name(id, ext), bytes);
    writer.add(manifest, text);
    return writer.finish();
  });
}
} // namespace history::portable
