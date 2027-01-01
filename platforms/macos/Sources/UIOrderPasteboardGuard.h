// Bounded main-thread guard that watches for delayed AppleInputSourcesInUIOrderPasteboard
// poisoning right after ProjectKey.app launches (e.g. installd's post-postinstall Touched bundle
// triggering imklaunchagent's 2s FSEvents rebuild, or a lock-free overwrite finishing after
// ProjectKeyRegister exits). Never calls private HIToolbox rebuild symbols inside App Sandbox.
#pragma once

#import <Carbon/Carbon.h>
#import <Foundation/Foundation.h>

#include "InputSourceRegistration.h"

namespace ProjectKey {

constexpr NSTimeInterval kStartupGuardWindowSec = 12.0;
constexpr NSTimeInterval kStartupGuardEventDebounceSec = 0.25;
constexpr NSTimeInterval kStartupGuardSelfNotifyIgnoreSec = 0.50;
constexpr NSTimeInterval kStartupGuardPostInstalledDelaySec = 0.05;
constexpr int kStartupGuardMaxRepairs = 4;
constexpr int kStartupGuardMaxInstalledNudges = 2;

}  // namespace ProjectKey

@interface PKUIOrderPasteboardGuardConfig : NSObject
@property(nonatomic, copy) NSString *bundleID;
@property(nonatomic, copy) NSString *pasteboardName;
@property(nonatomic, copy) NSString *enabledNotificationName;
@property(nonatomic, copy) NSString *installedNotificationName;
@property(nonatomic) NSTimeInterval windowDuration;
@property(nonatomic, copy) NSArray<NSNumber *> *checkDelays;
@property(nonatomic) NSTimeInterval eventDebounce;
@property(nonatomic) NSTimeInterval postInstalledDelay;
@property(nonatomic) NSTimeInterval selfNotifyIgnoreWindow;
@property(nonatomic) int maxRepairs;
@property(nonatomic) int maxInstalledNudges;
@property(nonatomic, copy) BOOL (^isEnabledCheck)(void);
@property(nonatomic, copy) void (^notifyInstalled)(void);
@property(nonatomic, copy) void (^notifyEnabled)(void);

+ (instancetype)defaultConfigForBundleID:(NSString *)bundleID;
@end

@implementation PKUIOrderPasteboardGuardConfig

+ (instancetype)defaultConfigForBundleID:(NSString *)bundleID {
  PKUIOrderPasteboardGuardConfig *config = [[PKUIOrderPasteboardGuardConfig alloc] init];
  NSString *copiedBundleID = [bundleID copy] ?: @"";
  config.bundleID = copiedBundleID;
  config.pasteboardName = (__bridge NSString *)ProjectKey::UIOrderPasteboardName();
  config.enabledNotificationName =
      (__bridge NSString *)kTISNotifyEnabledKeyboardInputSourcesChanged;
  config.installedNotificationName =
      (__bridge NSString *)ProjectKey::InstalledInputSourcesToolboxNotification();
  config.windowDuration = ProjectKey::kStartupGuardWindowSec;
  config.checkDelays = @[ @1.0, @3.0, @6.0, @10.0 ];
  config.eventDebounce = ProjectKey::kStartupGuardEventDebounceSec;
  config.postInstalledDelay = ProjectKey::kStartupGuardPostInstalledDelaySec;
  config.selfNotifyIgnoreWindow = ProjectKey::kStartupGuardSelfNotifyIgnoreSec;
  config.maxRepairs = ProjectKey::kStartupGuardMaxRepairs;
  config.maxInstalledNudges = ProjectKey::kStartupGuardMaxInstalledNudges;
  config.isEnabledCheck = ^BOOL {
    return ProjectKey::IsBundleInputSourceEnabled(copiedBundleID);
  };
  config.notifyInstalled = ^{
    ProjectKey::NotifyInstalledInputSourcesChanged();
  };
  config.notifyEnabled = ^{
    ProjectKey::NotifyEnabledInputSourcesChanged();
  };
  return config;
}

@end

@interface PKUIOrderPasteboardGuard : NSObject
@property(nonatomic, readonly) BOOL active;
@property(nonatomic, readonly) int repairCount;
@property(nonatomic, readonly) int installedNudgeCount;

- (instancetype)initWithConfig:(PKUIOrderPasteboardGuardConfig *)config;
- (void)start;
- (void)stop;
@end

@implementation PKUIOrderPasteboardGuard {
  PKUIOrderPasteboardGuardConfig *_config;
  NSMutableArray<NSTimer *> *_scheduledTimers;
  NSTimer *_debounceTimer;
  NSTimer *_shutdownTimer;
  BOOL _active;
  BOOL _pendingInstalledEvent;
  BOOL _hasPostedSelfNotify;
  NSTimeInterval _lastSelfNotifyTime;
  NSUInteger _cancelGeneration;
  int _repairCount;
  int _installedNudgeCount;
}

- (instancetype)initWithConfig:(PKUIOrderPasteboardGuardConfig *)config {
  self = [super init];
  if (self) {
    _config = config;
    _scheduledTimers = [NSMutableArray array];
  }
  return self;
}

- (void)dealloc {
  [self stop];
}

- (BOOL)active {
  return _active;
}

- (int)repairCount {
  return _repairCount;
}

- (int)installedNudgeCount {
  return _installedNudgeCount;
}

- (void)start {
  if (_active || !_config || !_config.bundleID.length || !_config.pasteboardName.length) return;
  _active = YES;
  _pendingInstalledEvent = NO;

  NSDistributedNotificationCenter *center = NSDistributedNotificationCenter.defaultCenter;
  if (_config.enabledNotificationName.length) {
    [center addObserver:self
                  selector:@selector(handleEnabledNotification:)
                      name:_config.enabledNotificationName
                    object:nil
        suspensionBehavior:NSNotificationSuspensionBehaviorDeliverImmediately];
  }
  if (_config.installedNotificationName.length) {
    [center addObserver:self
                  selector:@selector(handleInstalledNotification:)
                      name:_config.installedNotificationName
                    object:nil
        suspensionBehavior:NSNotificationSuspensionBehaviorDeliverImmediately];
  }

  __weak PKUIOrderPasteboardGuard *weakSelf = self;
  for (NSNumber *delayNumber in _config.checkDelays) {
    NSTimeInterval delay = delayNumber.doubleValue;
    if (delay < 0.0 || delay > _config.windowDuration) continue;
    NSTimer *timer = [NSTimer scheduledTimerWithTimeInterval:delay
                                                     repeats:NO
                                                       block:^(NSTimer *firedTimer) {
                                                         PKUIOrderPasteboardGuard *strongSelf =
                                                             weakSelf;
                                                         if (!strongSelf) return;
                                                         [strongSelf handleScheduledTimer:firedTimer];
                                                       }];
    [_scheduledTimers addObject:timer];
  }

  _shutdownTimer = [NSTimer scheduledTimerWithTimeInterval:MAX(0.0, _config.windowDuration)
                                                   repeats:NO
                                                     block:^(NSTimer *firedTimer) {
                                                       PKUIOrderPasteboardGuard *strongSelf =
                                                           weakSelf;
                                                       if (!strongSelf) return;
                                                       [strongSelf handleShutdownTimer:firedTimer];
                                                     }];
}

- (void)stopObserving {
  if (!_active) return;
  _active = NO;
  _pendingInstalledEvent = NO;

  [NSDistributedNotificationCenter.defaultCenter removeObserver:self];
  for (NSTimer *timer in _scheduledTimers) {
    [timer invalidate];
  }
  [_scheduledTimers removeAllObjects];
  [_debounceTimer invalidate];
  _debounceTimer = nil;
  [_shutdownTimer invalidate];
  _shutdownTimer = nil;
}

- (void)stop {
  ++_cancelGeneration;
  [self stopObserving];
}

- (NSTimeInterval)remainingSelfNotifyIgnoreTime {
  if (!_hasPostedSelfNotify || _config.selfNotifyIgnoreWindow <= 0.0) return 0.0;
  NSTimeInterval elapsed = NSProcessInfo.processInfo.systemUptime - _lastSelfNotifyTime;
  if (elapsed < 0.0 || elapsed >= _config.selfNotifyIgnoreWindow) return 0.0;
  return _config.selfNotifyIgnoreWindow - elapsed;
}

- (void)recordSelfNotification {
  _lastSelfNotifyTime = NSProcessInfo.processInfo.systemUptime;
  _hasPostedSelfNotify = YES;
  _pendingInstalledEvent = NO;
}

- (void)scheduleDebouncedCheckWithMinDelay:(NSTimeInterval)minDelay {
  [_debounceTimer invalidate];
  NSTimeInterval delay = MAX(MAX(0.0, minDelay), MAX(0.0, _config.eventDebounce));
  __weak PKUIOrderPasteboardGuard *weakSelf = self;
  _debounceTimer = [NSTimer scheduledTimerWithTimeInterval:delay
                                                   repeats:NO
                                                     block:^(NSTimer *firedTimer) {
                                                       PKUIOrderPasteboardGuard *strongSelf =
                                                           weakSelf;
                                                       if (!strongSelf) return;
                                                       [strongSelf handleDebounceTimer:firedTimer];
                                                     }];
}

- (void)handleEnabledNotification:(NSNotification *)note {
  (void)note;
  if (!_active) return;
  // Coalesce notifications arriving during the self-notify ignore window into a check once the
  // window ends so genuine external overwrites are never silently dropped.
  [self scheduleDebouncedCheckWithMinDelay:[self remainingSelfNotifyIgnoreTime]];
}

- (void)handleInstalledNotification:(NSNotification *)note {
  (void)note;
  if (!_active) return;
  NSTimeInterval ignoreRemaining = [self remainingSelfNotifyIgnoreTime];
  if (ignoreRemaining <= 0.0) {
    _pendingInstalledEvent = YES;
  }
  [self scheduleDebouncedCheckWithMinDelay:ignoreRemaining];
}

- (void)handleDebounceTimer:(NSTimer *)timer {
  (void)timer;
  [_debounceTimer invalidate];
  _debounceTimer = nil;
  if (!_active) return;
  BOOL fromInstalled = _pendingInstalledEvent;
  _pendingInstalledEvent = NO;
  [self runCheckWithInstalledEvent:fromInstalled];
}

- (void)handleScheduledTimer:(NSTimer *)timer {
  [_scheduledTimers removeObject:timer];
  if (!_active) return;
  [self runCheckWithInstalledEvent:NO];
}

- (void)handleShutdownTimer:(NSTimer *)timer {
  (void)timer;
  if (!_active) return;
  if (_debounceTimer) {
    [_debounceTimer invalidate];
    _debounceTimer = nil;
    BOOL fromInstalled = _pendingInstalledEvent;
    _pendingInstalledEvent = NO;
    [self runCheckWithInstalledEvent:fromInstalled];
  }
  // Stop accepting new checks, but allow any already-cleared repair to finish its companion
  // enabled notification; only an explicit -stop / -dealloc cancels in-flight notifications.
  [self stopObserving];
}

- (void)runCheckWithInstalledEvent:(BOOL)fromInstalledEvent {
  if (!_active || !_config) return;
  if (!_config.isEnabledCheck || !_config.isEnabledCheck()) {
    os_log_debug(ProjectKey::RegistrationLog(),
                 "startup guard skip: input source disabled installed=%{public}d",
                 fromInstalledEvent ? 1 : 0);
    return;
  }

  CFStringRef pasteboardName = (__bridge CFStringRef)_config.pasteboardName;
  bool hasValidArray = false;
  bool present =
      ProjectKey::UIOrderPasteboardContainsBundleID(pasteboardName, _config.bundleID, &hasValidArray);

  if (hasValidArray && !present) {
    if (_repairCount >= _config.maxRepairs) {
      os_log_error(ProjectKey::RegistrationLog(),
                   "startup guard repair cap reached count=%{public}d", _repairCount);
      return;
    }
    ++_repairCount;
    bool cleared = ProjectKey::InvalidateUIOrderPasteboard(pasteboardName);
    os_log(ProjectKey::RegistrationLog(),
           "startup guard repaired attempt=%{public}d cleared=%{public}d installed=%{public}d",
           _repairCount, cleared ? 1 : 0, fromInstalledEvent ? 1 : 0);
    if (!cleared) return;

    [self recordSelfNotification];
    if (_config.notifyInstalled) _config.notifyInstalled();

    NSUInteger expectedCancelGeneration = _cancelGeneration;
    __weak PKUIOrderPasteboardGuard *weakSelf = self;
    int64_t delayNs = static_cast<int64_t>(MAX(0.0, _config.postInstalledDelay) * NSEC_PER_SEC);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, delayNs), dispatch_get_main_queue(), ^{
      PKUIOrderPasteboardGuard *strongSelf = weakSelf;
      if (!strongSelf || strongSelf->_cancelGeneration != expectedCancelGeneration) {
        return;
      }
      [strongSelf recordSelfNotification];
      if (strongSelf->_config.notifyEnabled) strongSelf->_config.notifyEnabled();
    });
    return;
  }

  // TextInputMenuAgent ignores kTISNotifyInstalledInputSourcesChanged, so nudge it once a delayed
  // cache rebuild finishes while the pasteboard is already healthy.
  if (hasValidArray && present && fromInstalledEvent &&
      _installedNudgeCount < _config.maxInstalledNudges) {
    ++_installedNudgeCount;
    [self recordSelfNotification];
    os_log(ProjectKey::RegistrationLog(),
           "startup guard nudged after installed event count=%{public}d", _installedNudgeCount);
    if (_config.notifyEnabled) _config.notifyEnabled();
  }
}

@end
