#include <async/awaitable_get.h>
#include <history/history.hpp>
#include <iostream>
using namespace history;
Task<Bytes> demo(Store storage, Bytes bytes) {
  auto opened = co_await open_document(storage, "workouts");
  if (!opened)
    co_return std::unexpected(opened.error());
  auto &doc = *opened;
  auto saved = co_await doc.commit(std::move(bytes));
  if (!saved)
    co_return std::unexpected(saved.error());
  auto original = co_await doc.restore(saved->id);
  if (!original)
    co_return std::unexpected(original.error());
  co_return std::move(*original);
}
int main() {
  auto result = async::awaitable_get(demo(memory_store(), "185"));
  if (!result) {
    std::cerr << "History error " << int(result.error());
    return 1;
  }
  std::cout << *result;
  return *result != "185";
}
