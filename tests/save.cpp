#include <async/awaitable_get.h>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <history/history.hpp>
#include <thread>
using namespace history;
using async::awaitable_get;
namespace fs = std::filesystem;
int main() {
  auto dir = fs::temp_directory_path() /
             ("save-" +
              std::to_string(
                  std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::create_directory(dir);
  auto run = [&] {
    auto parent = dir;
#if defined(_WIN32) && !defined(ZIP_CASE)
    auto name = dir.filename().string();
    name.front() = 'S';
    auto alias = dir.parent_path() / name;
    if (fs::exists(alias) && fs::equivalent(alias, dir))
      parent = alias;
#endif
    auto p = (parent / "a.csv").string();
#ifdef ZIP_CASE
    auto ctx = Context::ZipStorage({.retention = keep_last(3)});
#else
    auto ctx =
        Context::SqliteStorage({.database = (dir / "history.db").string(),
                                .codec = zstd(),
                                .retention = keep_last(3)});
#endif
    auto d = awaitable_get(ctx.open(p)).value();
    assert(!fs::exists(p));
    auto created = awaitable_get(d.save("")).value();
    assert(created.saved && !created.attention);
    assert(awaitable_get(ctx.open(p)).value().id() == d.id());
    assert(!awaitable_get(d.save(""))->saved);
    Bytes b("x\0\xff", 3);
    assert(awaitable_get(d.save(b))->saved);
    auto rev = awaitable_get(d.list())->back();
    auto t = fs::last_write_time(p);
    std::ofstream(p, std::ios::binary) << "abc";
    fs::last_write_time(p, t);
    assert(awaitable_get(d.save("185")).error() == Error::conflict);
    auto next = awaitable_get(ctx.open(p)).value();
    assert(next.baseline() == "abc");
    auto count = awaitable_get(next.list()).value().size();
    assert(awaitable_get(next.restore(rev.id)).value() == b);
    assert(awaitable_get(next.read(rev.id)).value() == b);
    assert(awaitable_get(next.list()).value().size() == count);
    assert(awaitable_get(ctx.open(p)).value().baseline() == "abc");
    assert(!awaitable_get(next.restore(rev.id, false)));
    auto restored = awaitable_get(next.restore(rev.id, true)).value();
    assert(restored.saved && !restored.attention);
    assert(awaitable_get(ctx.open(p)).value().baseline() == b);
    assert(awaitable_get(next.list())->size() == 3);
    assert(!awaitable_get(ctx.update(p, [](auto &) -> Bytes { throw 1; })));
    assert(!awaitable_get(next.save("cancel", {[] { return true; }})));
    int n = 0;
    assert(awaitable_get(ctx.update(p, [&](auto &) {
      n++;
      return Bytes("185");
    })));
    assert(n == 1);
    auto x = awaitable_get(ctx.open(p)).value(),
         y = awaitable_get(ctx.open(p)).value();
    bool one = false, two = false;
    std::thread a([&] { one = bool(awaitable_get(x.save("1850"))); }),
        c([&] { two = bool(awaitable_get(y.save("200"))); });
    a.join();
    c.join();
    assert(one != two);
    auto current = awaitable_get(ctx.open(p)).value();
    assert(awaitable_get(current.list())->size() == 3);
    assert(!awaitable_get(current.save("failed", {{}, []() -> Result<void> {
                                                    return std::unexpected(
                                                        Error::storage);
                                                  }})));
    auto late = awaitable_get(current.save("ack", {{}, [&]() -> Result<void> {
                                                     std::ofstream(p) << "ack";
                                                     return std::unexpected(
                                                         Error::uncertain);
                                                   }}));
    assert(late && late->saved);
    auto staged = dir / "staged.csv";
    std::ofstream(staged) << "proposed";
    int calls = 0;
    auto interrupted =
        awaitable_get(current.save(StagedFile{staged.string()},
                                   {.cancel =
                                        [&] {
                                          if (++calls == 2)
                                            std::ofstream(staged) << "altered";
                                          return false;
                                        },
                                    .publish = []() -> Result<void> {
                                      assert(false);
                                      return {};
                                    }}));
    assert(!interrupted && interrupted.error() == Error::conflict);
#ifdef ZIP_CASE
    auto archive = dir / ".history" / "a.csv.zip";
    fs::copy_file(archive, archive.string() + ".next");
    std::ofstream(archive) << "bad";
    auto copies = awaitable_get(ctx.inspect_archives(p)).value();
    assert(copies.size() == 3 && !copies[0].valid && copies[1].valid &&
           copies[2].valid);
    assert(!awaitable_get(ctx.open(p))->baseline()->empty());
    assert(!awaitable_get(ctx.recover(p, Candidate::backup, false)));
    assert(awaitable_get(ctx.recover(p, Candidate::backup, true))->saved);
    assert(awaitable_get(ctx.open(p))->baseline() == "ack");
#endif
  };
  run();
  auto matrix = [&] {
    auto base = dir / "layout";
    fs::create_directories(base / "Documents");
    fs::create_directories(base / "Projects");
    fs::current_path(base);
#ifdef ZIP_CASE
    auto ctx = Context::ZipStorage();
    auto custom = Context::ZipStorage({.directory = "versions"});
    auto central =
        Context::ZipStorage({.directory = (base / "absolute").string()});
#else
    auto ctx = Context::SqliteStorage();
    auto custom = Context::SqliteStorage({.database = "versions/catalog.db"});
    auto central = Context::SqliteStorage(
        {.database = (base / "absolute" / "db").string()});
#endif
    assert(!fs::exists("Documents/.history"));
    for (auto path : {"Documents/workouts.csv", "Documents/expenses.csv",
                      "Documents/expenses.json", "Projects/cabinet.csv",
                      "Projects/workouts.csv"}) {
      assert(awaitable_get(ctx.save(path, path)).value().saved);
      auto p = fs::path(path);
#ifdef ZIP_CASE
      auto name = p.filename().string() + ".zip";
#else
      auto name = "history.db";
#endif
      assert(fs::exists(p.parent_path() / ".history" / name));
    }
    auto a = awaitable_get(ctx.open("Documents/workouts.csv")).value();
    auto b = awaitable_get(ctx.open("Documents/expenses.csv")).value();
    assert(a.id() != b.id());
    fs::current_path("Projects");
    assert(awaitable_get(a.save("bound")).value().saved);
    assert(awaitable_get(ctx.open("workouts.csv")).value().baseline() ==
           "Projects/workouts.csv");
    assert(awaitable_get(custom.save("custom.csv", "old")).value().saved);
    assert(awaitable_get(central.save("any.csv", "central")).value().saved);
    assert(!awaitable_get(ctx.save(".history/bad", "no")));
#ifdef ZIP_CASE
    assert(fs::exists("versions/custom.csv.zip"));
    assert(fs::exists(base / "absolute" / "any.csv.zip"));
    fs::copy_file("versions/custom.csv.zip", "versions/custom.zip");
    fs::copy_file("versions/custom.zip", ".history/custom.csv.zip");
    assert(awaitable_get(ctx.open("custom.csv")).value().id() == "custom.csv");
    assert(awaitable_get(ctx.open("custom.csv")).value().baseline() == "old");
    assert(fs::exists("versions/custom.zip"));
    auto foreign = fs::path(".history/foreign.csv.zip");
#else
    assert(fs::exists(base / "versions" / "catalog.db"));
    assert(fs::exists(base / "absolute" / "db"));
    auto legacy = Context::SqliteStorage(
        {.database = (base / "versions" / "catalog.db").string()});
    assert(awaitable_get(legacy.open("custom.csv")).value().baseline() ==
           "old");
    assert(
        awaitable_get(central.save("../Documents/different.csv", "different"))
            .value()
            .saved);
    fs::create_directories("sub/.history");
    fs::current_path("sub");
    auto foreign = fs::path(".history/history.db");
#endif
    std::ofstream(foreign) << "unrelated";
    assert(!awaitable_get(ctx.save("foreign.csv", "no")));
    assert(!fs::exists("foreign.csv"));
    assert(fs::file_size(foreign) == 9);
  };
  auto before = fs::current_path();
  matrix();
  fs::current_path(before);
  fs::remove_all(dir);
}
