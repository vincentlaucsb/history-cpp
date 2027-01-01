#pragma once
#include <history/history.hpp>
namespace history {
// Serialized, inline execution. Call from a worker thread.
Result<Store> sqlite_store(std::string filename, bool create = true);
std::string sqlite_version();
} // namespace history
