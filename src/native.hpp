#pragma once
#include "reader.hpp"
#include <filesystem>
#include <history/tracking.hpp>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace history::detail {
Result<Observation> metadata(const std::filesystem::path &);
Result<Observation> observe(const std::filesystem::path &, bool archive);
// POSIX pins the opened inode. Windows can refuse a rename over an open
// destination even with FILE_SHARE_DELETE. Release between calls and check
// the file identity and timestamps on the actual handle at every refill.
class NativeFile {
#ifdef _WIN32
  std::filesystem::path name;
  HANDLE file = INVALID_HANDLE_VALUE;
  void acquire(Error failure) {
    if (file != INVALID_HANDLE_VALUE)
      return;
    file = CreateFileW(name.c_str(), GENERIC_READ,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE)
      throw failure;
  }
#else
  int file;
#endif
  struct Stamp {
    Id length;
    std::int64_t modified, changed;
    Id identity{}, volume{};
    bool operator==(const Stamp &) const = default;
  };
  Stamp initial{};
  Stamp stamp() const {
#ifdef _WIN32
    FILE_BASIC_INFO times{};
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandleEx(file, FileBasicInfo, &times,
                                      sizeof(times)) ||
        !GetFileInformationByHandle(file, &info))
      throw Error::storage;
    return {Id(info.nFileSizeHigh) << 32 | info.nFileSizeLow,
            times.LastWriteTime.QuadPart, times.ChangeTime.QuadPart,
            Id(info.nFileIndexHigh) << 32 | info.nFileIndexLow,
            info.dwVolumeSerialNumber};
#else
    struct stat s{};
    if (fstat(file, &s) || !S_ISREG(s.st_mode))
      throw Error::storage;
    auto ns = [](timespec t) {
      return std::int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
    };
#ifdef __APPLE__
    return {Id(s.st_size), ns(s.st_mtimespec), ns(s.st_ctimespec)};
#else
    return {Id(s.st_size), ns(s.st_mtim), ns(s.st_ctim)};
#endif
#endif
  }
  void close_file() {
#ifdef _WIN32
    if (file != INVALID_HANDLE_VALUE)
      CloseHandle(file);
    file = INVALID_HANDLE_VALUE;
#else
    ::close(file);
#endif
  }

public:
  NativeFile(const NativeFile &) = delete;
  explicit NativeFile(const std::filesystem::path &path) {
#ifdef _WIN32
    name = path;
    acquire(Error::storage);
#else
    file = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (file < 0)
      throw Error::storage;
#endif
    try {
      initial = stamp();
    } catch (...) {
      close_file();
      throw;
    }
  }
  ~NativeFile() { close_file(); }
  Id size() const { return initial.length; }
  void check() {
#ifdef _WIN32
    if (file == INVALID_HANDLE_VALUE)
      return;
#endif
    if (stamp() != initial)
      throw Error::conflict;
#ifdef _WIN32
    close_file();
#endif
  }
  void read(Id offset, void *out, size_t n) {
    if (offset > size() || n > size() - offset)
      throw Error::corrupt;
#ifdef _WIN32
    if (file == INVALID_HANDLE_VALUE) {
      acquire(Error::conflict);
      if (stamp() != initial) {
        close_file();
        throw Error::conflict;
      }
    }
    LARGE_INTEGER at{};
    at.QuadPart = offset;
    DWORD got{};
    if (!SetFilePointerEx(file, at, nullptr, FILE_BEGIN) ||
        !ReadFile(file, out, DWORD(n), &got, nullptr))
      throw Error::storage;
    if (got != n)
      throw Error::conflict;
#else
    while (n) {
      auto got = pread(file, out, n, off_t(offset));
      if (got < 0 && errno == EINTR)
        continue;
      if (got <= 0)
        throw got == 0 ? Error::conflict : Error::storage;
      n -= got;
      offset += got;
      out = static_cast<char *>(out) + got;
    }
#endif
  }
};
} // namespace history::detail
