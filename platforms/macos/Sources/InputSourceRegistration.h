// Shared TIS registration and per-app sandboxed HIToolbox cache invalidation for ProjectKey.app.
#pragma once

#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#import <Foundation/Foundation.h>

#include <errno.h>
#include <signal.h>
#include <stdio.h>

#include <string>
#include <vector>

#include "IntlDataCache.h"

namespace ProjectKey {

constexpr int kKeyboardSettingsGracePolls = 5;
constexpr int kKeyboardSettingsSigtermPolls = 10;
constexpr int kKeyboardSettingsForcePolls = 5;
constexpr NSTimeInterval kKeyboardSettingsTerminatePollIntervalSec = 0.1;

namespace detail {

inline bool IsRunningAppAlive(NSRunningApplication *app) {
  if (app.isTerminated) return false;
  pid_t pid = app.processIdentifier;
  if (pid > 0 && kill(pid, 0) != 0 && errno == ESRCH) return false;
  return true;
}

inline bool WaitForAppsToTerminate(NSArray<NSRunningApplication *> *apps, int maxPolls) {
  NSRunLoop *runLoop = [NSRunLoop currentRunLoop];
  for (int poll = 0; poll < maxPolls; ++poll) {
    bool anyAlive = false;
    for (NSRunningApplication *app in apps) {
      if (IsRunningAppAlive(app)) {
        anyAlive = true;
        break;
      }
    }
    if (!anyAlive) return true;
    // Pump the run loop in default mode so NSRunningApplication.isTerminated updates promptly.
    [runLoop runMode:NSDefaultRunLoopMode
          beforeDate:[NSDate dateWithTimeIntervalSinceNow:kKeyboardSettingsTerminatePollIntervalSec]];
  }
  for (NSRunningApplication *app in apps) {
    if (IsRunningAppAlive(app)) return false;
  }
  return true;
}

}  // namespace detail

// Bundle ID, resolved bundle path, and visible input mode IDs that must appear in a sandboxed
// app's TIS cache index.
inline std::vector<std::string> BuildIntlCacheMarkers(NSBundle *bundle, NSURL *bundleURL) {
  std::vector<std::string> markers;
  if (NSString *bundleID = bundle.bundleIdentifier; bundleID.length) {
    markers.emplace_back(bundleID.UTF8String);
  }
  if (NSURL *resolved = bundleURL.URLByResolvingSymlinksInPath) {
    if (const char *fsPath = resolved.fileSystemRepresentation; fsPath && fsPath[0] != '\0') {
      std::string path(fsPath);
      while (path.size() > 1 && path.back() == '/') path.pop_back();
      markers.push_back(std::move(path));
    }
  }
  NSDictionary *modes = bundle.infoDictionary[@"ComponentInputModeDict"];
  if ([modes isKindOfClass:NSDictionary.class]) {
    NSArray *ordered = modes[@"tsVisibleInputModeOrderedArrayKey"];
    if ([ordered isKindOfClass:NSArray.class]) {
      for (id mode in ordered) {
        if ([mode isKindOfClass:NSString.class] && [(NSString *)mode length]) {
          markers.emplace_back([(NSString *)mode UTF8String]);
        }
      }
    }
  }
  return markers;
}

// Stops any running KeyboardSettings.appex so it reloads the cleared TIS cache on next use.
// Returns true if at least one running instance was found.
inline bool TerminateKeyboardSettingsExtension() {
  NSString *bundleID = [NSString stringWithUTF8String:kKeyboardSettingsBundleID];
  NSArray<NSRunningApplication *> *running =
      [NSRunningApplication runningApplicationsWithBundleIdentifier:bundleID];
  if (running.count == 0) return false;

  for (NSRunningApplication *app in running) {
    [app terminate];
  }
  if (!detail::WaitForAppsToTerminate(running, kKeyboardSettingsGracePolls)) {
    // ExtensionKit appex processes may return YES from -terminate while ignoring kAEQuitApplication;
    // escalate to SIGTERM and then forceTerminate for any instance still alive.
    for (NSRunningApplication *app in running) {
      if (detail::IsRunningAppAlive(app)) {
        pid_t pid = app.processIdentifier;
        if (pid > 0) kill(pid, SIGTERM);
      }
    }
    if (!detail::WaitForAppsToTerminate(running, kKeyboardSettingsSigtermPolls)) {
      for (NSRunningApplication *app in running) {
        if (detail::IsRunningAppAlive(app)) [app forceTerminate];
      }
      detail::WaitForAppsToTerminate(running, kKeyboardSettingsForcePolls);
    }
  }
  return true;
}

// Registers the bundle with TIS and invalidates stale per-app sandboxed HIToolbox caches that
// predate Project Key so sandboxed apps (including KeyboardSettings.appex and App Store apps)
// rebuild their index on next launch. Must run outside App Sandbox to refresh global and peer
// caches under DARWIN_USER_CACHE_DIR.
inline OSStatus RegisterInputSourceAndRefreshCaches(NSBundle *fallbackBundle, NSURL *bundleURL) {
  OSStatus status = TISRegisterInputSource((__bridge CFURLRef)bundleURL);
  if (status != noErr) return status;

  NSBundle *target = [NSBundle bundleWithURL:bundleURL] ?: fallbackBundle;
  std::vector<std::string> markers = BuildIntlCacheMarkers(target, bundleURL);
  IntlCacheInvalidationResult result = InvalidateStaleSandboxedIntlCachesDetailed(markers);

  // Restart KeyboardSettings.appex when its cache was stale or absent (e.g. first install or moved
  // bundle); normal upgrades where the cache already indexes Project Key leave it untouched.
  bool keyboardSettingsNeedsReload =
      result.keyboardSettingsInvalidated ||
      !IsSandboxedIntlCacheUpToDateForApp(kKeyboardSettingsBundleID, markers);
  if (keyboardSettingsNeedsReload && TerminateKeyboardSettingsExtension()) {
    InvalidateStaleSandboxedIntlCacheForApp(kKeyboardSettingsBundleID, markers);
  }
  if (HasStaleSandboxedIntlCacheForApp(kKeyboardSettingsBundleID, markers)) {
    fprintf(stderr,
            "ProjectKeyRegister: KeyboardSettings cache remains stale and could not be cleared.\n");
  }
  return noErr;
}

}  // namespace ProjectKey
