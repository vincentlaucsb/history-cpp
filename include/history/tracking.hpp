#pragma once
#include <history/history.hpp>
namespace history {
struct Observation {
  std::string path,
      identity; // normalized path, host-certified volume + file key
  std::int64_t mtime{};
  bool multiple_links = false;
  Bytes bytes;
  std::int64_t change_stamp{}; // stability within one observation only
  Id size{}; // file length for native observations, even without a payload
  bool operator==(const Observation &) const = default;
};
enum class Follow { automatic, suggest, off, separate };
enum class Decision { known, created, reconnected, review };
struct Resolution {
  std::optional<Document> document;
  Decision decision;
  std::vector<DocumentId> candidates;
  std::string evidence, previous;
};
using Observe = std::function<Task<Observation>(std::string)>;
struct Options {
  Compression codec;
  Follow follow = Follow::automatic;
  // The host treats replacement at the active path as an external observation.
  bool track_replacements = false;
  // Optional host index hint. Never replaces the full equality check.
  std::function<Fingerprint(std::string_view)> hash = fingerprint;
};
Task<Resolution> resolve(Store, Observation, Observe, Options = {});
Task<void> relink(Store, DocumentId, std::string expected_path,
                  Observation destination);
Task<void> undo(Store, DocumentId, std::string expected_path);
Task<void> known_save(Store, DocumentId, Observation, Id expected_head,
                      std::optional<Origin> finish_pending = {});
} // namespace history
