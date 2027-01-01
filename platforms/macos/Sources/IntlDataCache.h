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
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace ProjectKey {

constexpr const char *kIntlDataCacheHeader = "com.apple.IntlDataCache.le";
constexpr const char *kIntlDataCacheIndex = "com.apple.IntlDataCache.le.kbdx";
constexpr const char *kKeyboardSettingsBundleID = "com.apple.Keyboard-Settings.extension";
constexpr size_t kMaxIntlDataCacheIndexBytes = 16 * 1024 * 1024;

struct IntlCacheInvalidationResult {
  size_t invalidated = 0;
  bool keyboardSettingsInvalidated = false;
};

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
    // Include the terminator already provided by c_str().
    if (contents.find(marker.c_str(), 0, marker.size() + 1) == std::string::npos) {
      return IntlCacheStatus::kStale;
    }
  }
  return IntlCacheStatus::kUpToDate;
}

inline bool HasValidMarker(const std::vector<std::string> &markers) {
  for (const std::string &marker : markers) {
    if (!marker.empty()) return true;
  }
  return false;
}

inline bool IsValidAppSubdirName(const char *bundleID) {
  return bundleID != nullptr && bundleID[0] != '\0' && std::strchr(bundleID, '/') == nullptr &&
         std::strcmp(bundleID, ".") != 0 && std::strcmp(bundleID, "..") != 0;
}

inline bool InvalidateStaleIntlCacheInDir(int dirFd, const char *subdirName,
                                          const std::vector<std::string> &markers) {
  int subFd = openat(dirFd, subdirName, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (subFd < 0) return false;

  auto headerKind = ClassifyIntlCacheEntry(subFd, kIntlDataCacheHeader);
  auto indexKind = ClassifyIntlCacheEntry(subFd, kIntlDataCacheIndex);
  bool skip = headerKind == IntlCacheEntryKind::kOther || indexKind == IntlCacheEntryKind::kOther;
  bool hasHeader = headerKind == IntlCacheEntryKind::kRegular;
  bool hasIndex = indexKind == IntlCacheEntryKind::kRegular;

  bool removed = false;
  if (!skip && (hasHeader || hasIndex)) {
    auto status = (hasHeader && hasIndex) ? CheckIntlDataCacheIndex(subFd, markers)
                                          : IntlCacheStatus::kStale;
    if (status == IntlCacheStatus::kStale) {
      if (hasHeader && unlinkat(subFd, kIntlDataCacheHeader, 0) == 0) removed = true;
      if (hasIndex && unlinkat(subFd, kIntlDataCacheIndex, 0) == 0) removed = true;
    }
  }
  close(subFd);
  return removed;
}

inline bool IsIntlCacheDirUpToDate(int dirFd, const std::vector<std::string> &markers) {
  return ClassifyIntlCacheEntry(dirFd, kIntlDataCacheHeader) == IntlCacheEntryKind::kRegular &&
         ClassifyIntlCacheEntry(dirFd, kIntlDataCacheIndex) == IntlCacheEntryKind::kRegular &&
         CheckIntlDataCacheIndex(dirFd, markers) == IntlCacheStatus::kUpToDate;
}

}  // namespace detail

// Returns true only when cacheRoot holds a complete regular global .le{,.kbdx} pair whose index
// already contains every non-empty NUL-terminated marker string. Read-only: never modifies or
// unlinks top-level cache files.
inline bool IsGlobalIntlCacheUpToDateIn(const std::filesystem::path &cacheRoot,
                                        const std::vector<std::string> &markers) {
  if (cacheRoot.empty() || !detail::HasValidMarker(markers)) return false;

  int rootFd = open(cacheRoot.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (rootFd < 0) return false;
  bool upToDate = detail::IsIntlCacheDirUpToDate(rootFd, markers);
  close(rootFd);
  return upToDate;
}

inline bool IsGlobalIntlCacheUpToDate(const std::vector<std::string> &markers) {
  return IsGlobalIntlCacheUpToDateIn(DarwinUserCacheDirectory(), markers);
}

// Returns true only when cacheRoot/bundleID holds a complete regular .le{,.kbdx} pair whose index
// already contains every non-empty NUL-terminated marker string.
inline bool IsSandboxedIntlCacheUpToDateForAppIn(const std::filesystem::path &cacheRoot,
                                                 const char *bundleID,
                                                 const std::vector<std::string> &markers) {
  if (cacheRoot.empty() || !detail::IsValidAppSubdirName(bundleID) ||
      !detail::HasValidMarker(markers)) {
    return false;
  }

  int rootFd = open(cacheRoot.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (rootFd < 0) return false;
  int subFd = openat(rootFd, bundleID, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  close(rootFd);
  if (subFd < 0) return false;

  bool upToDate = detail::IsIntlCacheDirUpToDate(subFd, markers);
  close(subFd);
  return upToDate;
}

inline bool IsSandboxedIntlCacheUpToDateForApp(const char *bundleID,
                                               const std::vector<std::string> &markers) {
  return IsSandboxedIntlCacheUpToDateForAppIn(DarwinUserCacheDirectory(), bundleID, markers);
}

// Returns true when cacheRoot/bundleID still holds a stale or unremovable cache entry (including
// symlinked or inaccessible app cache directories). Missing caches and up-to-date pairs return
// false.
inline bool HasStaleSandboxedIntlCacheForAppIn(const std::filesystem::path &cacheRoot,
                                               const char *bundleID,
                                               const std::vector<std::string> &markers) {
  if (cacheRoot.empty() || !detail::IsValidAppSubdirName(bundleID) ||
      !detail::HasValidMarker(markers)) {
    return false;
  }

  int rootFd = open(cacheRoot.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (rootFd < 0) return false;
  int subFd = openat(rootFd, bundleID, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  int openErr = errno;
  close(rootFd);
  if (subFd < 0) return openErr != ENOENT;

  auto headerKind = detail::ClassifyIntlCacheEntry(subFd, kIntlDataCacheHeader);
  auto indexKind = detail::ClassifyIntlCacheEntry(subFd, kIntlDataCacheIndex);
  bool clean =
      (headerKind == detail::IntlCacheEntryKind::kMissing &&
       indexKind == detail::IntlCacheEntryKind::kMissing) ||
      (headerKind == detail::IntlCacheEntryKind::kRegular &&
       indexKind == detail::IntlCacheEntryKind::kRegular &&
       detail::CheckIntlDataCacheIndex(subFd, markers) == detail::IntlCacheStatus::kUpToDate);
  close(subFd);
  return !clean;
}

inline bool HasStaleSandboxedIntlCacheForApp(const char *bundleID,
                                             const std::vector<std::string> &markers) {
  return HasStaleSandboxedIntlCacheForAppIn(DarwinUserCacheDirectory(), bundleID, markers);
}

// Removes a stale com.apple.IntlDataCache.le{,.kbdx} pair for a single sandboxed app directory
// directly under cacheRoot. Returns true if at least one file was unlinked.
inline bool InvalidateStaleSandboxedIntlCacheForAppIn(const std::filesystem::path &cacheRoot,
                                                      const char *bundleID,
                                                      const std::vector<std::string> &markers) {
  if (cacheRoot.empty() || !detail::IsValidAppSubdirName(bundleID) ||
      !detail::HasValidMarker(markers)) {
    return false;
  }

  int rootFd = open(cacheRoot.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (rootFd < 0) return false;
  bool removed = detail::InvalidateStaleIntlCacheInDir(rootFd, bundleID, markers);
  close(rootFd);
  return removed;
}

inline bool InvalidateStaleSandboxedIntlCacheForApp(const char *bundleID,
                                                    const std::vector<std::string> &markers) {
  return InvalidateStaleSandboxedIntlCacheForAppIn(DarwinUserCacheDirectory(), bundleID, markers);
}

// Removes stale com.apple.IntlDataCache.le{,.kbdx} pairs in immediate subdirectories of cacheRoot
// that do not contain every non-empty NUL-terminated marker string. Reports both the total number
// of app caches invalidated and whether KeyboardSettings.appex's cache was among them. Never
// follows child symlinks and never touches the top-level global cache.
inline IntlCacheInvalidationResult InvalidateStaleSandboxedIntlCachesDetailedIn(
    const std::filesystem::path &cacheRoot, const std::vector<std::string> &markers) {
  IntlCacheInvalidationResult result;
  if (cacheRoot.empty() || !detail::HasValidMarker(markers)) return result;

  int rootFd = open(cacheRoot.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (rootFd < 0) return result;
  DIR *dir = fdopendir(rootFd);
  if (!dir) {
    close(rootFd);
    return result;
  }

  int dirFd = dirfd(dir);
  if (dirFd < 0) {
    closedir(dir);
    return result;
  }

  while (struct dirent *entry = readdir(dir)) {
    const char *name = entry->d_name;
    if (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'))) continue;
    if (entry->d_type != DT_DIR && entry->d_type != DT_UNKNOWN) continue;

    if (detail::InvalidateStaleIntlCacheInDir(dirFd, name, markers)) {
      ++result.invalidated;
      if (std::strcmp(name, kKeyboardSettingsBundleID) == 0) {
        result.keyboardSettingsInvalidated = true;
      }
    }
  }

  closedir(dir);  // also closes rootFd
  return result;
}

inline IntlCacheInvalidationResult InvalidateStaleSandboxedIntlCachesDetailed(
    const std::vector<std::string> &markers) {
  return InvalidateStaleSandboxedIntlCachesDetailedIn(DarwinUserCacheDirectory(), markers);
}

inline size_t InvalidateStaleSandboxedIntlCachesIn(const std::filesystem::path &cacheRoot,
                                                   const std::vector<std::string> &markers) {
  return InvalidateStaleSandboxedIntlCachesDetailedIn(cacheRoot, markers).invalidated;
}

inline size_t InvalidateStaleSandboxedIntlCaches(const std::vector<std::string> &markers) {
  return InvalidateStaleSandboxedIntlCachesDetailed(markers).invalidated;
}

}  // namespace ProjectKey
