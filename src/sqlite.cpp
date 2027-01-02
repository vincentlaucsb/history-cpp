#include <SQLiteCpp/SQLiteCpp.h>
#include <history/sqlite.hpp>
#include <mutex>
namespace history {
namespace {
Error translate(const SQLite::Exception &e) {
  switch (e.getErrorCode() & 255) {
  case 5:
  case 6:
    return Error::busy;
  case 11:
  case 26:
    return Error::corrupt;
  default:
    return Error::storage;
  }
}
struct Sqlite final : Storage {
  std::mutex lock;
  SQLite::Database db;
  Sqlite(const std::string &path, bool create)
      : db(path, SQLite::OPEN_READWRITE | (create ? SQLite::OPEN_CREATE : 0),
           500) {
    // Reject a foreign database before changing its journal mode or schema.
    auto tables = db.execAndGet("SELECT count(*) FROM sqlite_master WHERE "
                                "type='table' AND name NOT LIKE 'sqlite_%'")
                      .getInt();
    if (tables && (tables != 2 ||
                   db.execAndGet("SELECT count(*) FROM sqlite_master WHERE "
                                 "type='table' AND name IN ('objects','state')")
                           .getInt() != 2))
      throw Error::incompatible;
#ifdef __EMSCRIPTEN__
    constexpr bool wal =
        false; // The worker publishes one closed database image.
#else
    const bool wal = SQLite::getLibVersionNumber() >= 3051003;
#endif
    if (wal) {
      if (db.execAndGet("PRAGMA journal_mode=WAL").getString() != "wal")
        throw Error::storage;
    } else if (db.execAndGet("PRAGMA journal_mode=DELETE").getString() !=
               "delete")
      throw Error::storage;
    db.exec("PRAGMA synchronous=FULL");
    if (create) {
      SQLite::Transaction tx(db, SQLite::TransactionBehavior::IMMEDIATE);
      db.exec("CREATE TABLE IF NOT EXISTS state(id INTEGER PRIMARY KEY "
              "CHECK(id=1),token INTEGER NOT NULL);"
              "CREATE TABLE IF NOT EXISTS objects(k TEXT PRIMARY KEY NOT "
              "NULL,v BLOB NOT NULL);"
              "INSERT OR IGNORE INTO state VALUES(1,0)");
      tx.commit();
    }
  }
  Result<Object> get(const std::string &key) {
    std::lock_guard guard(lock);
    SQLite::Statement q(
        db, "SELECT token,v FROM state LEFT JOIN objects ON k=? WHERE id=1");
    q.bind(1, key);
    if (!q.executeStep())
      return std::unexpected(Error::corrupt);
    Object o{Id(q.getColumn(0).getInt64())};
    auto v = q.getColumn(1);
    if (!v.isNull()) {
      if (!v.isBlob())
        return std::unexpected(Error::corrupt);
      o.value.emplace();
      if (v.getBytes())
        o.value->assign(static_cast<const char *>(v.getBlob()), v.getBytes());
    }
    return o;
  }
  Result<void> write(const Batch &b, const Cancel &stop) {
    std::lock_guard guard(lock);
    SQLite::Transaction tx(db, SQLite::TransactionBehavior::IMMEDIATE);
    SQLite::Statement cas(
        db, "UPDATE state SET token=token+1 WHERE id=1 AND token=?");
    cas.bind(1, static_cast<std::int64_t>(b.expected));
    if (cas.exec() != 1)
      return std::unexpected(Error::conflict);
    SQLite::Statement del(db, "DELETE FROM objects WHERE k=?");
    for (auto &k : b.deletes) {
      del.bind(1, k);
      del.exec();
      del.reset();
    }
    SQLite::Statement put(db, "INSERT OR REPLACE INTO objects VALUES(?,?)");
    for (auto &[k, v] : b.puts) {
      if (v.size() > INT_MAX)
        return std::unexpected(Error::limit);
      put.bind(1, k);
      put.bindNoCopy(2, static_cast<const void *>(v.c_str()), int(v.size()));
      if (put.exec() != 1)
        return std::unexpected(Error::storage);
      put.reset();
    }
    if (stop && stop())
      return std::unexpected(Error::cancelled);
    tx.commit();
    return {};
  }
  Task<Object> read(std::string k) override {
    try {
      co_return get(k);
    } catch (const SQLite::Exception &e) {
      co_return std::unexpected(translate(e));
    }
  }
  Task<void> apply(Batch b, Cancel c) override {
    try {
      co_return write(b, c);
    } catch (const SQLite::Exception &e) {
      co_return std::unexpected(translate(e));
    }
  }
};
} // namespace
Result<Store> sqlite_store(std::string path, bool create) {
  try {
    return std::make_shared<Sqlite>(path, create);
  } catch (Error e) {
    return std::unexpected(e);
  } catch (const SQLite::Exception &e) {
    return std::unexpected(!create && e.getErrorCode() == 14
                               ? Error::missing_store
                               : translate(e));
  }
}
std::string sqlite_version() { return SQLite::getLibVersion(); }
} // namespace history
