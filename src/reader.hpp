#pragma once
#include <history/history.hpp>
#include <history/metrics.hpp>

namespace history::detail {
constexpr size_t chunk = 64 * 1024;
struct Source {
  virtual ~Source() = default;
  // Read at most n bytes. Zero means clean EOF. Failures throw Error.
  virtual size_t read(char *out, size_t n) = 0;
  virtual void verified(Fingerprint) {}
};
using ReaderPtr = std::unique_ptr<Source>;
InputStream stream(ReaderPtr, Id size,
                   std::optional<Fingerprint> expected = {});
Bytes drain(InputStream);

// Optional native capabilities. The public Storage/Codec interfaces and their
// asynchronous fallback also work for third party implementations.
struct BlobStore {
  virtual ~BlobStore() = default;
  virtual ReaderPtr open_blob(Id token, const Revision &) = 0;
};
struct StreamingCodec {
  virtual ~StreamingCodec() = default;
  virtual ReaderPtr decoder(ReaderPtr, Bytes base, Id size) const = 0;
};
} // namespace history::detail
