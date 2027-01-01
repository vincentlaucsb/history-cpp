#include "internal.hpp"
#include <algorithm>
#include <history/tracking.hpp>
namespace history {
namespace {
using namespace detail;
bool occupied(const Catalog &c, const std::string &path) {
  return std::ranges::any_of(
      c.docs, [&](auto &pair) { return pair.second.path == path; });
}
void bind_path(Entry &d, const Observation &o) {
  if (!d.path.empty() && d.path != o.path)
    d.previous.push_back(d.path);
  d.path = o.path;
  d.identity = o.identity;
}
Resolution ready(Store s, const Entry &d, Compression codec, Decision decision,
                 std::string why) {
  return {Document(s, d.id, codec),
          decision,
          {},
          std::move(why),
          d.previous.empty() ? "" : d.previous.back()};
}
} // namespace
Task<Resolution> resolve(Store store, Observation o, Observe observe,
                         Options opts) {
  if (o.path.empty())
    co_return std::unexpected(Error::missing_file);
  auto c = co_await load(store);
  if (!c)
    co_return std::unexpected(c.error());
  Resolution review{std::nullopt, Decision::review, {}, "unverified identity"};
  std::multimap<Fingerprint, Entry *> heads;
  for (auto &[k, d] : c->docs) {
    if (d.path.empty())
      continue;
    if (d.path == o.path) {
      if (opts.follow == Follow::separate) {
        d.previous.push_back(d.path);
        d.path.clear();
        d.identity.clear();
        continue;
      }
      if (!d.identity.empty() && d.identity != o.identity &&
          (!opts.track_replacements || o.identity.empty() || o.multiple_links ||
           std::ranges::any_of(c->docs, [&](auto &pair) {
             return pair.second.identity == o.identity;
           }))) {
        review.candidates.push_back(k);
        co_return review;
      }
      co_return ready(store, d, opts.codec, Decision::known, "bound path");
    }
    if (!d.revisions.empty())
      heads.emplace(d.revisions.back().content, &d);
  }
  if (opts.follow == Follow::automatic || opts.follow == Follow::suggest) {
    auto hash = opts.hash(o.bytes);
    auto [first, last] = heads.equal_range(hash);
    std::vector<Entry *> matches;
    for (auto it = first; it != last; it++)
      matches.push_back(it->second);
    for (auto &[k, d] : c->docs) {
      if (d.path.empty())
        continue;
      if ((!o.identity.empty() && d.identity == o.identity) ||
          std::ranges::find(d.previous, o.path) != d.previous.end()) {
        if (std::ranges::find(matches, &d) == matches.end())
          matches.push_back(&d);
      }
    }
    // A normalized observation at the new spelling can be a case-only rename.
    auto gone = [&](const Result<Observation> &prev) {
      if (!prev)
        return prev.error() == Error::missing_file;
      return prev->path == o.path && *prev == o;
    };
    bool verifiedMissing = false;
    for (auto d : matches) {
      if (!observe) {
        review.candidates.push_back(d->id);
        continue;
      }
      auto old = co_await observe(d->path);
      if (old && std::ranges::find(d->previous, o.path) == d->previous.end() &&
          !o.multiple_links && old->identity == d->identity &&
          old->identity != o.identity)
        continue;
      verifiedMissing = gone(old);
      review.candidates.push_back(d->id);
    }
    if (review.candidates.size() > 1 || o.multiple_links)
      co_return review;
    if (!review.candidates.empty()) {
      auto &d = c->docs.at(review.candidates.front());
      if (!verifiedMissing || !observe || o.identity.empty() ||
          o.identity != d.identity || d.revisions.empty() ||
          d.revisions.back().content != hash ||
          d.revisions.back().info.origin == Origin::pending)
        co_return review;
      auto missing = co_await observe(d.path);
      if (!gone(missing))
        co_return review;
      review.evidence = "same file ID and fingerprint, previous path missing";
      if (opts.follow == Follow::suggest)
        co_return review;
      auto bytes = co_await detail::restore(store, opts.codec, d, c->token,
                                            d.revisions.back().id);
      if (!bytes || *bytes != o.bytes) {
        review.evidence = "unable to verify bytes";
        co_return review;
      }
      auto again = co_await observe(o.path);
      missing = co_await observe(d.path);
      if (!again || *again != o || !gone(missing))
        co_return std::unexpected(Error::conflict);
      bind_path(d, o);
      auto result = ready(store, d, opts.codec, Decision::reconnected,
                          "same identity and exact bytes");
      auto saved = co_await publish(store, std::move(*c));
      if (!saved)
        co_return std::unexpected(saved.error());
      co_return result;
    }
  }
  DocumentId key;
  do {
    key = "file/" + std::to_string(c->next++);
  } while (c->docs.contains(key));
  auto &d = c->docs[key];
  d.id = key;
  bind_path(d, o);
  auto result = ready(store, d, opts.codec, Decision::created, "new binding");
  auto saved = co_await publish(store, std::move(*c));
  if (!saved)
    co_return std::unexpected(saved.error());
  co_return result;
}
Task<void> relink(Store s, DocumentId id, std::string path, Observation o) {
  auto c = co_await load(s);
  if (!c)
    co_return std::unexpected(c.error());
  if (!c->docs.contains(id))
    co_return std::unexpected(Error::missing_object);
  auto &d = c->docs.at(id);
  if (o.path.empty() || d.path != path ||
      (path != o.path && occupied(*c, o.path)))
    co_return std::unexpected(Error::conflict);
  bind_path(d, o);
  co_return co_await publish(s, std::move(*c));
}
Task<void> undo(Store s, DocumentId id, std::string path) {
  auto c = co_await load(s);
  if (!c)
    co_return std::unexpected(c.error());
  if (!c->docs.contains(id))
    co_return std::unexpected(Error::missing_object);
  auto &d = c->docs.at(id);
  if (d.previous.empty() || d.path != path || occupied(*c, d.previous.back()))
    co_return std::unexpected(Error::conflict);
  d.path = d.previous.back();
  d.previous.pop_back();
  d.identity.clear();
  co_return co_await publish(s, std::move(*c));
}
Task<void> known_save(Store s, DocumentId id, Observation o, Id head,
                      std::optional<Origin> finish) {
  auto c = co_await load(s);
  if (!c)
    co_return std::unexpected(c.error());
  if (!c->docs.contains(id))
    co_return std::unexpected(Error::missing_object);
  auto &d = c->docs.at(id);
  if (o.path != d.path || d.revisions.empty() ||
      d.revisions.back().id != head ||
      d.revisions.back().content != fingerprint(o.bytes))
    co_return std::unexpected(Error::conflict);
  auto &r = d.revisions.back();
  if (finish) {
    if (r.info.origin != Origin::pending)
      co_return std::unexpected(Error::conflict);
    r.info.origin = *finish;
    r.info.mtime = o.mtime;
  } else if (d.identity == o.identity)
    co_return Result<void>{};
  d.identity = o.identity;
  co_return co_await publish(s, std::move(*c));
}
} // namespace history
