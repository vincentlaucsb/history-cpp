#include <fstream>
#include <history/filesystem.hpp>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <sys/stat.h>
#endif
namespace history {
namespace fs = std::filesystem;
namespace {
Result<Observation> metadata(const fs::path &p) {
  Observation o;
  std::error_code ec;
  auto path = fs::absolute(p, ec);
  if (ec)
    return std::unexpected(Error::unavailable);
  auto u = path.lexically_normal().u8string();
  o.path.assign(u.begin(), u.end());
#ifdef _WIN32
  auto h = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       nullptr, OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    auto e = GetLastError();
    bool gone = (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) &&
                fs::exists(path.root_path(), ec);
    return std::unexpected(gone ? Error::missing_file : Error::unavailable);
  }
  BY_HANDLE_FILE_INFORMATION m{};
  auto ok = GetFileInformationByHandle(h, &m);
  FILE_BASIC_INFO basic{};
  if (GetFileInformationByHandleEx(h, FileBasicInfo, &basic, sizeof(basic)))
    o.change_stamp = basic.ChangeTime.QuadPart;
  // Use the on-disk spelling. Never fold case on a case-sensitive directory.
  std::wstring resolved(32768, 0);
  auto length =
      GetFinalPathNameByHandleW(h, resolved.data(), DWORD(resolved.size()), 0);
  CloseHandle(h);
  if (length && length < resolved.size()) {
    resolved.resize(length);
    if (resolved.starts_with(LR"(\\?\)") && resolved.size() > 5 &&
        resolved[5] == L':') {
      auto spelling = fs::path(resolved.substr(4)).u8string();
      o.path.assign(spelling.begin(), spelling.end());
    }
  }
  if (!ok || (m.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
    return std::unexpected(Error::unavailable);
  if (m.nFileIndexLow || m.nFileIndexHigh)
    o.identity = std::to_string(m.dwVolumeSerialNumber) + "/" +
                 std::to_string(m.nFileIndexHigh) + "/" +
                 std::to_string(m.nFileIndexLow) + "/" +
                 std::to_string(m.ftCreationTime.dwHighDateTime) + "/" +
                 std::to_string(m.ftCreationTime.dwLowDateTime);
  o.multiple_links = m.nNumberOfLinks != 1;
#else
  struct stat st{};
  if (stat(path.c_str(), &st))
    return std::unexpected(errno == ENOENT ? Error::missing_file
                                           : Error::unavailable);
  if (!S_ISREG(st.st_mode))
    return std::unexpected(Error::unavailable);
  if (st.st_ino)
    o.identity = std::to_string(st.st_dev) + "/" + std::to_string(st.st_ino);
  o.multiple_links = st.st_nlink != 1;
#ifdef __APPLE__
  auto changed = st.st_ctimespec;
#else
  auto changed = st.st_ctim;
#endif
  o.change_stamp = std::int64_t(changed.tv_sec) * 1000000000 + changed.tv_nsec;
#endif
  o.mtime = fs::last_write_time(path, ec).time_since_epoch().count();
  if (ec)
    return std::unexpected(Error::unavailable);
  return o;
}
Task<Observation> native(std::string path) {
  co_return observe_file(fs::u8path(path));
}
} // namespace
Result<Observation> observe_file(const fs::path &path) {
  auto before = metadata(path);
  if (!before)
    return before;
  std::error_code ec;
  auto n = fs::file_size(path, ec);
  if (ec)
    return std::unexpected(Error::unavailable);
  if (n > 512ull << 20)
    return std::unexpected(Error::limit);
  std::ifstream f(path, std::ios::binary);
  if (!f)
    return std::unexpected(Error::unavailable);
  Bytes raw(size_t(n), 0);
  if (!f.read(raw.data(), n) || f.peek() != EOF || metadata(path) != before)
    return std::unexpected(Error::conflict);
  before->bytes = std::move(raw);
  return before;
}
Task<Resolution> open_file(Store s, fs::path path, Options opts) {
  auto o = observe_file(path);
  if (!o)
    co_return std::unexpected(o.error());
  co_return co_await resolve(s, std::move(*o), native, std::move(opts));
}
} // namespace history
