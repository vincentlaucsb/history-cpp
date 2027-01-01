#include <history/history.hpp>
#include <async/awaitable_get.h>
#include <filesystem>
#include <fstream>
#include <iostream>
history::Task<void> examples(history::Bytes contents){
{
auto doc = co_await history::open("workouts.csv");
if (!doc) co_return std::unexpected(doc.error());
auto result = co_await doc->save(contents);
if (!result) co_return std::unexpected(result.error());

}
{
auto result = co_await history::save("workouts.csv", contents);
if (!result) co_return std::unexpected(result.error());

}
{
auto doc = co_await history::open("workouts.csv", {
    .storage = history::zip(),
    .retention = history::keep_last(30),
    .track_renames = false,
    .deduplicate = true
});
if (!doc) co_return std::unexpected(doc.error());
auto result = co_await doc->save(contents);
if (!result) co_return std::unexpected(result.error());

}
{
history::Context context({
    .storage = history::sqlite("history.db"),
    .codec = history::zstd(),
    .retention = history::keep_last(100)
});
auto doc = co_await context.open("expenses.csv");
if (!doc) co_return std::unexpected(doc.error());
auto result = co_await doc->save(contents);
if (!result) co_return std::unexpected(result.error());
if (!(co_await context.save("expenses.csv", contents))) co_return std::unexpected(history::Error::storage);
if (!(co_await context.update("expenses.csv", [](const auto&) { return history::Bytes("updated"); }))) co_return std::unexpected(history::Error::storage);
}
co_return history::Result<void>{};
}
int main(){
  namespace fs=std::filesystem;
  fs::create_directories("fixture");
  fs::current_path("fixture");
  std::ofstream("workouts.csv")<<"185";
  auto result=async::awaitable_get(examples("1850"));
  if (!result){std::cerr<<int(result.error());return 1;}
  std::string s;
  std::ifstream("workouts.csv")>>s;
  return s!="1850";
}
