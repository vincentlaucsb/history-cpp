#pragma once
#include <filesystem>
#include <history/tracking.hpp>
namespace history {
Result<Observation> observe_file(const std::filesystem::path &);
Task<Resolution> open_file(Store, std::filesystem::path, Options = {});
} // namespace history
