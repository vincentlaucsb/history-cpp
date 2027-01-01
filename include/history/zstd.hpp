#pragma once
#include <history/history.hpp>
namespace history {
Compression zstd(bool references = true, bool long_distance = false);
}
