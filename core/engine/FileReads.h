// Reads of a mapped file's records by a read of the file, for a model's lookups on Linux, where
// a record read through the mapping costs far more memory than the record: a page fault maps the
// whole block of the file cache the page is in (2 MB of it since Linux 6.18, 64 KB before), and
// the lookups of one key land all over a table of 100 MB. A read copies the record out and maps
// nothing. Elsewhere, and when a read fails, the record is read in the mapping.
#pragma once

#include <cstddef>

#ifdef __linux__
#include <fcntl.h>
#include <unistd.h>
#endif

namespace ProjectKey {

class FileReads {
 public:
  FileReads() = default;
  FileReads(const FileReads&) = delete;
  FileReads& operator=(const FileReads&) = delete;
#ifdef __linux__
  ~FileReads() { close(); }

  // `path` is the file mapped at `mapping`.
  void open(const char* path, const char* mapping) {
    close();
    mapping_ = mapping;
    fd_ = ::open(path, O_RDONLY | O_CLOEXEC);
  }
  void close() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
  }
  // The `size` bytes the mapping has at `mapped`: read into `buffer`, or else where they are mapped.
  const char* at(const char* mapped, size_t size, char* buffer) const {
    if (fd_ >= 0 && pread(fd_, buffer, size, mapped - mapping_) == static_cast<ssize_t>(size)) return buffer;
    return mapped;
  }

 private:
  int fd_ = -1;
  const char* mapping_ = nullptr;
#else
  void open(const char*, const char*) {}
  void close() {}
  const char* at(const char* mapped, size_t, char*) const { return mapped; }
#endif
};

}  // namespace ProjectKey
