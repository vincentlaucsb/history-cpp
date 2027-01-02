#include <async/awaitable_get.h>
#include <csv.hpp>
#include <filesystem>
#include <history/history.hpp>
#include <history/metrics.hpp>
#include <nlohmann/json.hpp>
#include <stdexcept>

using namespace history;
using async::awaitable_get;
static_assert(std::derived_from<InputStream, std::istream>);
static_assert(std::movable<InputStream> && !std::copy_constructible<InputStream>);
static_assert(std::same_as<decltype(std::declval<const File&>().stream()), Task<InputStream>>);
static_assert(std::same_as<decltype(std::declval<const File&>().stream(1)), Task<InputStream>>);
static_assert(std::same_as<decltype(std::declval<const File&>().read()), Task<Bytes>>);
static_assert(std::same_as<decltype(std::declval<const File&>().read(1)), Task<Bytes>>);

void require(bool ok) {
  if (!ok) throw std::runtime_error("Unexpected stream contents");
}

Task<void> trades(Id id) {
  unsigned rows = 0;
  auto consume = [&](csv::CSVRow& row) {
    require(row[0].get<int>() == 185 && row[1].get<std::string>() == "a\n\"b\"");
    ++rows;
  };
{
auto ctx = history::Context::SqliteStorage();
history::Result<history::File> file = co_await ctx.open("trades.csv");
if (!file) co_return std::unexpected(file.error());

history::Result<history::Bytes> current = co_await file->read();
history::Result<history::Bytes> previous = co_await file->read(id);
if (!current || !previous)
  co_return std::unexpected(!current ? current.error() : previous.error());

history::Result<history::InputStream> input = co_await file->stream(id);
if (!input) co_return std::unexpected(input.error());
{
  csv::CSVReader reader(*input);
  for (auto& row : reader) {
    consume(row);
  }
}
if (auto error = input->error()) co_return std::unexpected(*error);
  require(input->validated() && rows == 1 && *previous != *current);
}
  co_return Result<void>{};
}

Task<void> current(const File* file) {
  auto input = co_await file->stream();
  if (!input) co_return std::unexpected(input.error());
  auto value = nlohmann::json::parse(*input);
  require(input->validated() && input->peek_bytes().empty() && !input->error() && value.at("quantity") == 42);
  co_return Result<void>{};
}

int main() {
  namespace fs = std::filesystem;
  // Keep this catalog separate from the cross-language exchange fixtures.
  fs::create_directories("read-tests");
  fs::current_path("read-tests");
  auto ctx = Context::SqliteStorage();
  require(bool(awaitable_get(ctx.save("trades.csv","weight,note\r\n185,\"a\n\"\"b\"\"\""))));
  auto file = awaitable_get(ctx.open("trades.csv")).value();
  auto id = awaitable_get(file.list()).value().back().id;
  require(bool(awaitable_get(file.save("weight,note\r\n190,c"))));
  require(bool(awaitable_get(trades(id))));
  require(awaitable_get(file.read()).value() == "weight,note\r\n190,c");
  for (auto store : {Context::ZipStorage(), Context::SqliteStorage({.codec=zstd(false)})}) {
    require(bool(awaitable_get(store.save("order.json", R"({"quantity":42})"))));
    auto order = awaitable_get(store.open("order.json")).value();
    require(bool(awaitable_get(current(&order))));
    Bytes data = "weight,note\r\n";
    for (int i = 0; i < 200000; ++i) data += "185,weighted squat\r\n";
    require(bool(awaitable_get(store.save("page.csv",data))));
    metrics::reset();
    auto page = awaitable_get(store.open("page.csv")).value();
    auto revisions = awaitable_get(page.list()).value();
    auto m = metrics::get();
    require(!m.source_bytes && !m.entries && !m.decoded_bytes && !m.blob_bytes);
    {
      auto input = awaitable_get(page.stream(revisions.back().id)).value();
      auto prefix = input.peek_bytes();
      require(prefix == data.substr(0,65536) && input.peek_bytes() == prefix);
      csv::CSVReader reader(input,csv::CSVFormat::guess_csv().threading(false).chunk_size(512*1024));
      csv::CSVRow row;
      for(int i=0;i<200;++i) require(reader.read_row(row) && row[0].get<int>()==185);
      require(!input.error() && !input.validated());
    }
    m = metrics::get();
    require(m.entries == 1 && m.decoded_bytes > 0 && m.decoded_bytes <= 1024*1024 && !m.verifications);
  }
}
