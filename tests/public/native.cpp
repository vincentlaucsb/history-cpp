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
int main(){
  namespace fs=std::filesystem;
  fs::create_directories("fixture");
  fs::current_path("fixture");
  auto result=async::awaitable_get(examples("1850",1));
  if (!result){std::cerr<<int(result.error());return 1;}
  std::string s;
  std::ifstream("workouts.csv")>>s;
  return s!="1850";
}
