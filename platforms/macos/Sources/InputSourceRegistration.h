// Shared TIS registration and per-app sandboxed HIToolbox cache invalidation for ProjectKey.app.
#pragma once

#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#import <Foundation/Foundation.h>

#include <dlfcn.h>
#include <errno.h>
#include <os/log.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

#include <chrono>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "IntlDataCache.h"

namespace ProjectKey {

constexpr int kKeyboardSettingsGracePolls = 5;
constexpr int kKeyboardSettingsSigtermPolls = 10;
constexpr int kKeyboardSettingsForcePolls = 5;
constexpr NSTimeInterval kKeyboardSettingsTerminatePollIntervalSec = 0.1;
constexpr int kGlobalCacheVerifyAttempts = 3;
constexpr int kGlobalCacheRetryDelayMs = 150;
constexpr int kPostInstalledNotifyDelayMs = 50;
constexpr int kUIOrderRepairVerifyAttempts = 2;
constexpr int kUIOrderRepairVerifyDelayMs = 100;

// HIToolbox stores the menu-bar UI order of enabled input sources in an in-memory pasteboard inside
// /usr/libexec/pboard. During a pkg upgrade, installd's atomic shove briefly removes the old bundle
// before moving the new one in; if imklaunchagent rebuilds IntlDataCache during that window, it
// calls TSMDisableInputSource without com.apple.private.security.storage.inputsources, leaving disk
// prefs intact while overwriting this pasteboard without Project Key.
inline CFStringRef UIOrderPasteboardName() { return CFSTR("AppleInputSourcesInUIOrderPasteboard"); }
inline CFStringRef UIOrderPasteboardFlavor() { return CFSTR("AppleInputSourcesInUIOrderFlavor"); }
inline CFStringRef InstalledInputSourcesToolboxNotification() {
  return CFSTR("AppleInstalledInputSourcesChangedNotification");
}
inline CFStringRef EnabledInputSourcesToolboxNotification() {
  return CFSTR("AppleEnabledInputSourcesChangedNotification");
}
inline NSString *UIOrderEntryBundleIDKey() { return @"Bundle ID"; }

inline os_log_t RegistrationLog() {
  static os_log_t log = os_log_create("org.projectkey.inputmethod.ProjectKey", "registration");
  return log;
}

struct UIOrderRepairReport {
  bool isEnabled = false;
  bool beforeHasValidArray = false;
  bool beforePresent = false;
  bool invalidated = false;
  bool rebuiltInProcess = false;
  bool afterHasValidArray = false;
  bool afterPresent = false;
};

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

inline void SleepMilliseconds(int milliseconds) {
  if (milliseconds <= 0) return;
  std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

}  // namespace detail

// Checks whether the parent input method bundle is enabled in TIS preferences. Only the parent
// input method ID reflects user enablement; its Bopomofo mode reports enabled before being added.
inline bool IsBundleInputSourceEnabled(NSString *bundleID) {
  if (!bundleID.length) return false;
  NSDictionary *filter = @{(__bridge NSString *)kTISPropertyInputSourceID : bundleID};
  CFArrayRef list = TISCreateInputSourceList((__bridge CFDictionaryRef)filter, true);
  if (!list) return false;
  bool enabled = false;
  CFIndex count = CFArrayGetCount(list);
  for (CFIndex i = 0; i < count; ++i) {
    TISInputSourceRef source = (TISInputSourceRef)CFArrayGetValueAtIndex(list, i);
    CFBooleanRef flag =
        (CFBooleanRef)TISGetInputSourceProperty(source, kTISPropertyInputSourceIsEnabled);
    if (flag && CFBooleanGetValue(flag)) {
      enabled = true;
      break;
    }
  }
  CFRelease(list);
  return enabled;
}

// Returns true when bundleURL resolves inside ~/Library/Input Methods or /Library/Input Methods,
// the only locations HIToolbox indexes into the global IntlDataCache.
inline bool IsBundleInInputMethodsDirectory(NSURL *bundleURL) {
  if (!bundleURL) return false;
  NSString *resolvedBundle = bundleURL.URLByResolvingSymlinksInPath.URLByStandardizingPath.path;
  if (!resolvedBundle.length) return false;

  NSString *home = NSHomeDirectory();
  NSMutableArray<NSString *> *roots = [NSMutableArray array];
  if (home.length) {
    NSURL *userDir =
        [NSURL fileURLWithPath:[home stringByAppendingPathComponent:@"Library/Input Methods"]
                   isDirectory:YES];
    NSString *resolvedUser = userDir.URLByResolvingSymlinksInPath.URLByStandardizingPath.path;
    if (resolvedUser.length) [roots addObject:resolvedUser];
  }
  NSURL *systemDir = [NSURL fileURLWithPath:@"/Library/Input Methods" isDirectory:YES];
  NSString *resolvedSystem = systemDir.URLByResolvingSymlinksInPath.URLByStandardizingPath.path;
  if (resolvedSystem.length) [roots addObject:resolvedSystem];

  for (NSString *root in roots) {
    NSString *prefix = [root hasSuffix:@"/"] ? root : [root stringByAppendingString:@"/"];
    if ([resolvedBundle hasPrefix:prefix]) return true;
  }
  return false;
}

// Rebuilds AppleInputSourcesInUIOrderPasteboard from this unsandboxed process's fresh
// IntlDataCache and disk prefs so agents holding a stale cache cannot re-poison a cleared
// pasteboard. Never runs inside App Sandbox, where inaccessible peer bundles could be stripped.
inline bool RebuildUIOrderPasteboardInProcess() {
  if (getenv("APP_SANDBOX_CONTAINER_ID") != nullptr) return false;

  using CopyUIOrderFn = CFArrayRef (*)(void);
  void *symbol = dlsym(RTLD_DEFAULT, "_TSMCopySelectableInputSourcesInUIOrder");
  if (!symbol) return false;

  CopyUIOrderFn copyUIOrder = reinterpret_cast<CopyUIOrderFn>(symbol);
  CFArrayRef sources = copyUIOrder();
  if (!sources) return false;
  CFRelease(sources);
  return true;
}

inline bool UIOrderPasteboardArrayContainsBundleID(NSArray *entries, NSString *bundleID) {
  if (![entries isKindOfClass:NSArray.class] || !bundleID.length) return false;
  NSString *bundleKey = UIOrderEntryBundleIDKey();
  for (id item in entries) {
    if (![item isKindOfClass:NSDictionary.class]) continue;
    id entryBundleID = [(NSDictionary *)item objectForKey:bundleKey];
    if ([entryBundleID isKindOfClass:NSString.class] &&
        [(NSString *)entryBundleID isEqualToString:bundleID]) {
      return true;
    }
  }
  return false;
}

// Reads a HIToolbox UI-order pasteboard and checks whether its array includes bundleID. Sets
// hasValidArray to true only when the flavor deserializes to a CFArray (i.e. not cleared/sentinel).
inline bool UIOrderPasteboardContainsBundleID(CFStringRef pasteboardName, NSString *bundleID,
                                              bool *hasValidArray) {
  if (hasValidArray) *hasValidArray = false;
  if (!pasteboardName || !bundleID.length) return false;

  PasteboardRef pasteboard = nullptr;
  if (PasteboardCreate(pasteboardName, &pasteboard) != noErr || !pasteboard) return false;

  PasteboardSynchronize(pasteboard);
  ItemCount itemCount = 0;
  if (PasteboardGetItemCount(pasteboard, &itemCount) != noErr) {
    CFRelease(pasteboard);
    return false;
  }

  bool found = false;
  CFStringRef flavor = UIOrderPasteboardFlavor();
  for (ItemCount i = 1; i <= itemCount; ++i) {
    PasteboardItemID itemID = nullptr;
    if (PasteboardGetItemIdentifier(pasteboard, static_cast<CFIndex>(i), &itemID) != noErr) {
      continue;
    }
    CFDataRef rawData = nullptr;
    if (PasteboardCopyItemFlavorData(pasteboard, itemID, flavor, &rawData) != noErr || !rawData) {
      continue;
    }
    id plist = [NSPropertyListSerialization propertyListWithData:(__bridge NSData *)rawData
                                                         options:NSPropertyListImmutable
                                                          format:nullptr
                                                           error:nullptr];
    CFRelease(rawData);
    if ([plist isKindOfClass:NSArray.class]) {
      if (hasValidArray) *hasValidArray = true;
      found = UIOrderPasteboardArrayContainsBundleID((NSArray *)plist, bundleID);
      break;
    }
  }

  CFRelease(pasteboard);
  return found;
}

// Clears a HIToolbox UI-order pasteboard so the next reader
// (_TSMCopySelectableInputSourcesInUIOrder) receives a missing-flavor error and rebuilds the
// pasteboard via UpdatePBInputSourcesInUIOrder from disk preferences and IntlDataCache.
inline bool InvalidateUIOrderPasteboard(CFStringRef pasteboardName) {
  if (!pasteboardName) return false;

  PasteboardRef pasteboard = nullptr;
  if (PasteboardCreate(pasteboardName, &pasteboard) != noErr || !pasteboard) return false;
  OSStatus status = PasteboardClear(pasteboard);
  CFRelease(pasteboard);
  return status == noErr;
}

// Notifies running HIToolbox clients to drop their cached IntlDataCache index ('isin') before
// reloading enabled sources, preventing stale-cache re-poisoning when the UI-order pasteboard is
// rebuilt.
inline void NotifyInstalledInputSourcesChanged() {
  CFNotificationCenterRef center = CFNotificationCenterGetDistributedCenter();
  if (!center) return;
  CFNotificationCenterPostNotification(center, InstalledInputSourcesToolboxNotification(), nullptr,
                                       nullptr, true);
}

// Notifies running HIToolbox clients (TextInputMenuAgent, imklaunchagent, TextInputSwitcher, apps)
// to drop their in-process enabled-source caches and refresh the input menu from disk preferences.
inline void NotifyEnabledInputSourcesChanged() {
  CFNotificationCenterRef center = CFNotificationCenterGetDistributedCenter();
  if (!center) return;
  CFNotificationCenterPostNotification(center, EnabledInputSourcesToolboxNotification(), nullptr,
                                       nullptr, true);
  CFNotificationCenterPostNotification(center, kTISNotifyEnabledKeyboardInputSourcesChanged,
                                       nullptr, nullptr, true);
}

// Repairs a poisoned UI-order pasteboard, optionally rebuilding it from this process's fresh
// cache before notifying clients ('isin' before 'isen'/'iekc'), and returns before/after state.
inline UIOrderRepairReport RepairUIOrderPasteboardDetailedIn(
    CFStringRef pasteboardName, NSString *bundleID, bool isEnabled,
    const std::function<bool()> &rebuildInProcess, const std::function<void()> &notifyInstalled,
    const std::function<void()> &notifyEnabled) {
  UIOrderRepairReport report;
  report.isEnabled = isEnabled;
  if (!isEnabled || !pasteboardName || !bundleID.length) return report;

  report.beforePresent =
      UIOrderPasteboardContainsBundleID(pasteboardName, bundleID, &report.beforeHasValidArray);
  if (report.beforeHasValidArray && !report.beforePresent) {
    report.invalidated = InvalidateUIOrderPasteboard(pasteboardName);
    if (!report.invalidated) {
      fprintf(stderr, "ProjectKeyRegister: failed to clear poisoned UI-order pasteboard.\n");
      os_log_error(RegistrationLog(), "failed to clear poisoned UI-order pasteboard");
    }
  }
  if ((!report.beforeHasValidArray || report.invalidated) && rebuildInProcess) {
    report.rebuiltInProcess = rebuildInProcess();
  }
  if (notifyInstalled) notifyInstalled();
  if (notifyEnabled) notifyEnabled();

  report.afterPresent =
      UIOrderPasteboardContainsBundleID(pasteboardName, bundleID, &report.afterHasValidArray);
  return report;
}

inline UIOrderRepairReport RepairUIOrderPasteboardDetailed(NSString *bundleID) {
  bool isEnabled = IsBundleInputSourceEnabled(bundleID);
  auto notifyInstalledThenPause = []() {
    NotifyInstalledInputSourcesChanged();
    detail::SleepMilliseconds(kPostInstalledNotifyDelayMs);
  };

  // Only invoke active in-process rebuild once: HIToolbox caches sInputSourcesInUIOrder until
  // 'isen' is processed on a run loop.
  UIOrderRepairReport report = RepairUIOrderPasteboardDetailedIn(
      UIOrderPasteboardName(), bundleID, isEnabled, RebuildUIOrderPasteboardInProcess,
      notifyInstalledThenPause, NotifyEnabledInputSourcesChanged);

  for (int attempt = 1; attempt < kUIOrderRepairVerifyAttempts; ++attempt) {
    if (!report.isEnabled || !report.afterHasValidArray || report.afterPresent) break;
    detail::SleepMilliseconds(kUIOrderRepairVerifyDelayMs);
    std::function<bool()> retryRebuild =
        report.rebuiltInProcess ? std::function<bool()>{} : RebuildUIOrderPasteboardInProcess;
    UIOrderRepairReport retry =
        RepairUIOrderPasteboardDetailedIn(UIOrderPasteboardName(), bundleID, isEnabled,
                                          retryRebuild, notifyInstalledThenPause,
                                          NotifyEnabledInputSourcesChanged);
    report.invalidated = report.invalidated || retry.invalidated;
    report.rebuiltInProcess = report.rebuiltInProcess || retry.rebuiltInProcess;
    report.afterHasValidArray = retry.afterHasValidArray;
    report.afterPresent = retry.afterPresent;
  }
  return report;
}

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

// Registers the bundle with TIS, invalidates stale per-app sandboxed HIToolbox caches that predate
// Project Key so sandboxed apps (including KeyboardSettings.appex and App Store apps) rebuild their
// index on next launch, and repairs AppleInputSourcesInUIOrderPasteboard if imklaunchagent stripped
// Project Key during an atomic upgrade shove (Issue #120). Must run outside App Sandbox to refresh
// global and peer caches under DARWIN_USER_CACHE_DIR.
inline OSStatus RegisterInputSourceAndRefreshCaches(NSBundle *fallbackBundle, NSURL *bundleURL) {
  OSStatus status = TISRegisterInputSource((__bridge CFURLRef)bundleURL);
  if (status != noErr) return status;

  NSBundle *target = [NSBundle bundleWithURL:bundleURL] ?: fallbackBundle;
  std::vector<std::string> markers = BuildIntlCacheMarkers(target, bundleURL);

  // TISRegisterInputSource unconditionally returns noErr in HIToolbox, so verify the global
  // cache index directly when installed under an Input Methods directory.
  bool inInputMethodsDir = IsBundleInInputMethodsDirectory(bundleURL);
  bool globalCacheUpToDate = !inInputMethodsDir || IsGlobalIntlCacheUpToDate(markers);
  for (int attempt = 1; inInputMethodsDir && !globalCacheUpToDate && attempt < kGlobalCacheVerifyAttempts;
       ++attempt) {
    detail::SleepMilliseconds(kGlobalCacheRetryDelayMs);
    (void)TISRegisterInputSource((__bridge CFURLRef)bundleURL);
    globalCacheUpToDate = IsGlobalIntlCacheUpToDate(markers);
  }
  if (inInputMethodsDir && !globalCacheUpToDate) {
    fprintf(stderr,
            "ProjectKeyRegister: global IntlDataCache still missing bundle markers after %d "
            "attempts.\n",
            kGlobalCacheVerifyAttempts);
    os_log_error(RegistrationLog(),
                 "global IntlDataCache missing bundle markers after %{public}d attempts",
                 kGlobalCacheVerifyAttempts);
  }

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

  UIOrderRepairReport repair = RepairUIOrderPasteboardDetailed(target.bundleIdentifier);
  os_log(RegistrationLog(),
         "register globalCache=%{public}d inInputMethods=%{public}d sandboxedCleared=%{public}zu "
         "enabled=%{public}d pbBefore=%{public}d/%{public}d cleared=%{public}d "
         "rebuilt=%{public}d pbAfter=%{public}d/%{public}d",
         globalCacheUpToDate ? 1 : 0, inInputMethodsDir ? 1 : 0, result.invalidated,
         repair.isEnabled ? 1 : 0, repair.beforeHasValidArray ? 1 : 0,
         repair.beforePresent ? 1 : 0, repair.invalidated ? 1 : 0, repair.rebuiltInProcess ? 1 : 0,
         repair.afterHasValidArray ? 1 : 0, repair.afterPresent ? 1 : 0);
  printf("ProjectKeyRegister: globalCache=%d sandboxedCleared=%zu enabled=%d pbBefore=%d/%d "
         "cleared=%d rebuilt=%d pbAfter=%d/%d\n",
         globalCacheUpToDate ? 1 : 0, result.invalidated, repair.isEnabled ? 1 : 0,
         repair.beforeHasValidArray ? 1 : 0, repair.beforePresent ? 1 : 0,
         repair.invalidated ? 1 : 0, repair.rebuiltInProcess ? 1 : 0,
         repair.afterHasValidArray ? 1 : 0, repair.afterPresent ? 1 : 0);
  fflush(stdout);
  return noErr;
}

}  // namespace ProjectKey
