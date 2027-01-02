#include <history/history.hpp>
#include <async/awaitable_get.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <type_traits>
using namespace history;
static_assert(std::is_same_v<decltype(Context::ZipStorage()), Context>);
static_assert(std::is_same_v<decltype(Context::SqliteStorage()), Context>);
static_assert(!std::is_default_constructible_v<Context>);
static_assert(std::is_same_v<decltype(std::declval<File>().restore(1)), Task<Bytes>>);
static_assert(std::is_same_v<decltype(std::declval<File>().restore(1,true)), Task<Outcome>>);
Task<void> examples(Bytes contents, Id id) {
{
auto ctx = history::Context::ZipStorage();
co_await ctx.save("workouts.csv", contents);
}
{
auto ctx = history::Context::SqliteStorage();
co_await ctx.save("workouts.csv", contents);
}
{
auto ctx = history::Context::ZipStorage({
    .retention = history::keep_last(100)
});
}
{
auto ctx = history::Context::ZipStorage({
    .directory = ".history",
    .retention = history::keep_last(30),
    .track_renames = false
});
}
{
auto ctx = history::Context::SqliteStorage({
    .database = "history.db",
    .codec = history::zstd(),
    .retention = history::keep_last(100)
});
}
{
auto ctx = history::Context::SqliteStorage();
auto document = co_await ctx.open("workouts.csv");
if (!document) co_return std::unexpected(document.error());
auto result = co_await document->save(contents);
if (!result) co_return std::unexpected(result.error());
auto revisions = co_await document->list();
auto previous = co_await document->restore(id);
if (!revisions || !previous || *previous != contents) co_return std::unexpected(Error::corrupt);
}
auto ctx = Context::SqliteStorage({.database="history.db", .codec=zstd(), .retention=keep_last(100)});
if (!(co_await ctx.save("expenses.csv", contents))) co_return std::unexpected(Error::storage);
if (!(co_await ctx.update("expenses.csv", [](auto const&){return Bytes("updated");}))) co_return std::unexpected(Error::storage);
co_return Result<void>{};
}
int main(int argc, char** argv){
  if(argc==3){
    auto ctx=history::Context::SqliteStorage();
    std::string path = argv[2];
    if(std::string(argv[1])=="write") return async::awaitable_get(ctx.save(path,path))?0:4;
    auto doc=async::awaitable_get(ctx.open(path)).value();
    auto rows=async::awaitable_get(doc.list()).value();
    return rows.size()!=1 || async::awaitable_get(doc.read(rows[0].id)).value()!=path;
  }
  namespace fs=std::filesystem;
  fs::create_directories("fixture");
  fs::current_path("fixture");
  if(fs::exists("zip.csv")) {
    bool zip = true;
    for(auto ctx : {Context::ZipStorage(),Context::SqliteStorage({.track_replacements=true})}) {
      auto doc=async::awaitable_get(ctx.open(zip?"zip.csv":"sqlite.csv")).value();
      zip = false;
      auto list=async::awaitable_get(doc.list()).value();
      if(list.size()!=2 || async::awaitable_get(doc.restore(list.front().id)).value()!=Bytes("x\0\xff",3)) return 2;
      if(!async::awaitable_get(doc.save("cpp"))) return 3;
    }
    return 0;
  }
  auto result=async::awaitable_get(examples("1850",2));
  if (!result){std::cerr<<int(result.error());return 1;}
  std::string s;
  std::ifstream("workouts.csv")>>s;
  return s!="1850";
}
