#pragma once
#include <array>
#include <async/task.h>
#include <compare>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
namespace history {
using Bytes = std::string;
using DocumentId = std::string;
using Id = std::uint64_t;
enum class Error {
  missing_store,
  missing_object,
  missing_file,
  conflict,
  busy,
  format,
  codec,
  corrupt,
  storage,
  cancelled,
  unavailable,
  review,
  limit,
  incompatible,
  uncertain,
  declined
};
template <class T> using Result = std::expected<T, Error>;
template <class T> using Task = async::task<Result<T>>;
using Cancel = std::function<bool()>;
struct Object {
  Id token{};
  std::optional<Bytes> value;
};
struct Batch {
  Id expected{};
  std::map<std::string, Bytes> puts;
  std::vector<std::string> deletes;
};
struct Storage {
  virtual ~Storage() = default;
  virtual Task<Object> read(std::string key) = 0;
  virtual Task<void> apply(Batch, Cancel = {}) = 0;
};
using Store = std::shared_ptr<Storage>;
Store memory_store();
struct Fingerprint {
  Id size{};
  std::array<unsigned char, 16> digest{};
  unsigned version = 1;
  auto operator<=>(const Fingerprint &) const = default;
};
Fingerprint fingerprint(std::string_view);
struct Codec {
  virtual ~Codec() = default;
  virtual unsigned code() const = 0;
  virtual bool references() const = 0;
  virtual Result<Bytes> encode(std::string_view,
                               std::string_view base) const = 0;
  virtual Result<Bytes> decode(std::string_view, std::string_view base,
                               Id size) const = 0;
};
using Compression = std::shared_ptr<const Codec>;
enum class Origin { initial, local, external, restore, pending };
struct Info {
  Origin origin = Origin::local;
  std::optional<std::int64_t> mtime;
  std::string message;
};
struct Revision {
  Id id{}, sequence{};
  std::int64_t captured_ms{};
  Info info;
  Fingerprint content;
  Id reference{}, payload{}, encoded_size{};
  unsigned codec{};
};
using Revisions = std::vector<Revision>;
using Retention = std::function<bool(const Revisions &, size_t)>;
struct History {
  DocumentId id;
  std::string path;
  std::vector<std::string> previous;
  Revisions revisions;
};
Task<std::vector<History>> histories(Store);
class Document {
  Store store;
  DocumentId key;
  Compression codec;

public:
  Document(Store s, DocumentId k, Compression c = {})
      : store(std::move(s)), key(std::move(k)), codec(std::move(c)) {}
  const DocumentId &id() const { return key; }
  Task<Revision> commit(Bytes, Info = {}, Cancel = {}) const;
  Task<Revisions> list() const;
  Task<Bytes> restore(Id) const;
  Task<void> prune(Retention, Cancel = {}) const;
  Task<void> retain_last(size_t, Cancel = {}) const;
};
Task<Document> open_document(Store, DocumentId, Compression = {});
} // namespace history
namespace history {
Compression zstd(bool references = true, bool long_distance = false);
struct Backend {
  enum Kind { automatic, database, archive } kind = automatic;
  std::string location;
};
inline Backend zip(std::string root = {}) {
  return {Backend::archive, std::move(root)};
}
inline Backend sqlite(std::string db) {
  return {Backend::database, std::move(db)};
}
struct Keep {
  size_t count = 30;
};
inline Keep keep_last(size_t count) { return {count}; }
struct SaveOptions {
  Backend storage;
  Compression codec;
  Keep retention;
  bool track_renames = storage.kind != Backend::archive;
  bool deduplicate = true;
  bool track_replacements = false;
  bool strict = false;
};
struct Outcome {
  bool saved = false;
  std::optional<Error> attention;
};
struct Write {
  Cancel cancel;
  // Synchronous host replacement, under the native writer lock after
  // revalidation.
  std::function<Result<void>()> publish;
  Origin origin = Origin::local;
};
struct StagedFile {
  std::string path;
};
struct BoundState;
class File {
  std::shared_ptr<BoundState> state;

public:
  explicit File(std::shared_ptr<BoundState> s) : state(std::move(s)) {}
  Task<Outcome> save(Bytes, Write = {}) const;
  Task<Outcome> save(StagedFile, Write) const;
  Task<Revisions> list() const;
  Task<Bytes> read(Id) const;
  Task<Outcome> restore(Id, bool confirmed, Write = {}) const;
  const DocumentId &id() const;
  const std::optional<Bytes> &baseline() const;
};
using Transform =
    std::function<std::optional<Bytes>(const std::optional<Bytes> &)>;
Task<File> open(std::string path, SaveOptions = {});
Task<Outcome> save(std::string path, Bytes, SaveOptions = {});
enum class Candidate { live, backup, staged };
struct ArchiveCopy {
  Candidate source;
  Bytes bytes;
  bool valid;
};
class Context {
  SaveOptions options;

public:
  explicit Context(SaveOptions o = {}) : options(std::move(o)) {}
  Task<File> open(std::string path) const {
    return history::open(std::move(path), options);
  }
  Task<Outcome> save(std::string path, Bytes b) const {
    return history::save(std::move(path), std::move(b), options);
  }
  Task<std::vector<ArchiveCopy>> inspect_archives(std::string path) const;
  Task<Outcome> recover(std::string path, Candidate source,
                        bool confirmed) const;
  Task<Outcome> update(std::string path, Transform) const;
};
} // namespace history
