// Invalidates stale per-app sandboxed HIToolbox TIS caches (com.apple.IntlDataCache.le{,.kbdx})
// under DARWIN_USER_CACHE_DIR when they do not yet index Project Key.
//
// TISRegisterInputSource refreshes the top-level user cache, while sandboxed apps keep isolated
// copies under <DARWIN_USER_CACHE_DIR>/<bundle-id>/ whose validation header does not track
// ~/Library/Input Methods mtime changes. Removing stale per-app cache pairs lets HIToolbox
// rebuild them cleanly the next time each app starts.
#pragma once

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace ProjectKey {

constexpr const char *kIntlDataCacheHeader = "com.apple.IntlDataCache.le";
constexpr const char *kIntlDataCacheIndex = "com.apple.IntlDataCache.le.kbdx";
constexpr size_t kMaxIntlDataCacheIndexBytes = 16 * 1024 * 1024;

inline std::filesystem::path DarwinUserCacheDirectory() {
  size_t length = confstr(_CS_DARWIN_USER_CACHE_DIR, nullptr, 0);
  if (length == 0) return {};
  std::string buffer(length, '\0');
  size_t written = confstr(_CS_DARWIN_USER_CACHE_DIR, buffer.data(), buffer.size());
  if (written == 0 || written > buffer.size()) return {};
  while (!buffer.empty() && buffer.back() == '\0') buffer.pop_back();
  return buffer.empty() ? std::filesystem::path{} : std::filesystem::path(buffer);
}

namespace detail {

enum class IntlCacheEntryKind { kRegular, kMissing, kOther };
enum class IntlCacheStatus { kUpToDate, kStale, kSkip };

inline IntlCacheEntryKind ClassifyIntlCacheEntry(int dirFd, const char *name) {
  struct stat st {};
  if (fstatat(dirFd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
    return errno == ENOENT ? IntlCacheEntryKind::kMissing : IntlCacheEntryKind::kOther;
  }
  return S_ISREG(st.st_mode) ? IntlCacheEntryKind::kRegular : IntlCacheEntryKind::kOther;
}

inline IntlCacheStatus CheckIntlDataCacheIndex(int dirFd, const std::vector<std::string> &markers) {
  int fd = openat(dirFd, kIntlDataCacheIndex, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  if (fd < 0) {
    return errno == ENOENT ? IntlCacheStatus::kStale : IntlCacheStatus::kSkip;
  }
  struct stat st {};
  if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
      static_cast<size_t>(st.st_size) > kMaxIntlDataCacheIndexBytes) {
    close(fd);
    return IntlCacheStatus::kSkip;
  }

  std::string contents(static_cast<size_t>(st.st_size), '\0');
  size_t offset = 0;
  while (offset < contents.size()) {
    ssize_t n = pread(fd, contents.data() + offset, contents.size() - offset,
                      static_cast<off_t>(offset));
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) {
      close(fd);
      return IntlCacheStatus::kSkip;
    }
    offset += static_cast<size_t>(n);
  }
  // Leave a cache being rebuilt alone if its size changed during the read.
  bool unchanged = fstat(fd, &st) == 0 && st.st_size == static_cast<off_t>(contents.size());
  close(fd);
  if (!unchanged) return IntlCacheStatus::kSkip;

  if (contents.empty()) return IntlCacheStatus::kStale;

  // Entries in com.apple.IntlDataCache.le.kbdx are NUL-terminated UTF-8 strings; require a
  // trailing NUL so prefixes (e.g. bundle ID vs mode ID, or .app vs .app.staging) do not match.
  for (const std::string &marker : markers) {
    if (marker.empty()) continue;
    std::string terminated;
    terminated.reserve(marker.size() + 1);
    terminated.append(marker);
    terminated.push_back('\0');
    if (contents.find(terminated) == std::string::npos) return IntlCacheStatus::kStale;
  }
  return IntlCacheStatus::kUpToDate;
}

}  // namespace detail

// Removes stale com.apple.IntlDataCache.le{,.kbdx} pairs in immediate subdirectories of cacheRoot
// that do not contain every non-empty NUL-terminated marker string. Returns the number of app
// caches invalidated. Never follows child symlinks and never touches the top-level global cache.
inline size_t InvalidateStaleSandboxedIntlCachesIn(const std::filesystem::path &cacheRoot,
                                                   const std::vector<std::string> &markers) {
  if (cacheRoot.empty()) return 0;
  bool hasMarker = false;
  for (const std::string &marker : markers) {
    if (!marker.empty()) {
      hasMarker = true;
      break;
    }
  }
  if (!hasMarker) return 0;

  int rootFd = open(cacheRoot.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (rootFd < 0) return 0;
  DIR *dir = fdopendir(rootFd);
  if (!dir) {
    close(rootFd);
    return 0;
  }

  int dirFd = dirfd(dir);
  if (dirFd < 0) {
    closedir(dir);
    return 0;
  }

  size_t invalidated = 0;
  while (struct dirent *entry = readdir(dir)) {
    const char *name = entry->d_name;
    if (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'))) continue;
    if (entry->d_type != DT_DIR && entry->d_type != DT_UNKNOWN) continue;

    int subFd = openat(dirFd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (subFd < 0) continue;

    auto headerKind = detail::ClassifyIntlCacheEntry(subFd, kIntlDataCacheHeader);
    auto indexKind = detail::ClassifyIntlCacheEntry(subFd, kIntlDataCacheIndex);
    bool skip = headerKind == detail::IntlCacheEntryKind::kOther || indexKind == detail::IntlCacheEntryKind::kOther;
    bool hasHeader = headerKind == detail::IntlCacheEntryKind::kRegular;
    bool hasIndex = indexKind == detail::IntlCacheEntryKind::kRegular;

    if (!skip && (hasHeader || hasIndex)) {
      auto status = (hasHeader && hasIndex) ? detail::CheckIntlDataCacheIndex(subFd, markers)
                                            : detail::IntlCacheStatus::kStale;
      if (status == detail::IntlCacheStatus::kStale) {
        bool removed = false;
        if (hasHeader && unlinkat(subFd, kIntlDataCacheHeader, 0) == 0) removed = true;
        if (hasIndex && unlinkat(subFd, kIntlDataCacheIndex, 0) == 0) removed = true;
        if (removed) ++invalidated;
      }
    }
    close(subFd);
  }

  closedir(dir);  // also closes rootFd
  return invalidated;
}

inline size_t InvalidateStaleSandboxedIntlCaches(const std::vector<std::string> &markers) {
  return InvalidateStaleSandboxedIntlCachesIn(DarwinUserCacheDirectory(), markers);
}

}  // namespace ProjectKey
