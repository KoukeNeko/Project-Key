#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#import <IOKit/hidsystem/IOHIDLib.h>
#import <IOKit/hidsystem/IOHIDParameter.h>
#import <InputMethodKit/InputMethodKit.h>
#import <os/log.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>

#import "CandidatePanel.h"
#import "SettingsWindow.h"
#ifdef PROJECTKEY_ADVANCED_MODEL
#include "Microphone.h"
#include "SpeechModel.h"
#endif
#include "Controller.h"
#include "DiagLog.h"
#include "InputMenu.h"
#include "Models.h"
#include "Update.h"

using ProjectKey::Key;

@interface PKInputController : IMKInputController
- (void)clickCandidateRow:(NSInteger)row index:(NSInteger)index;  // row -1: the chevron
- (BOOL)scrollCandidates:(NSInteger)rows;
- (BOOL)dictate:(ProjectKey::DictationStep)step;
- (BOOL)willInterceptTabWithShift:(BOOL)shift;
- (BOOL)handleInterceptedTabWithShift:(BOOL)shift;
@end

// Dictation and TabEventTap track whichever IMK controller currently holds focus.
static __weak PKInputController *gFocused, *gDictating;
static NSTimer *gDictationTimer;

namespace {

NSString *String(const std::string &s) {
  return [[NSString alloc] initWithBytes:s.data() length:s.size() encoding:NSUTF8StringEncoding] ?: @"";
}

NSString *OptionalString(const std::string &s) {
  return s.empty() ? nil : String(s);
}

PKPanelContent *Content(const ProjectKey::PanelContent &panel) {
  PKPanelContent *content = [[PKPanelContent alloc] init];
  NSMutableArray<NSString *> *segments = [NSMutableArray array];
  NSMutableIndexSet *doubtful = [NSMutableIndexSet indexSet];
  for (size_t i = 0; i < panel.segments.size(); i++) {
    [segments addObject:String(panel.segments[i])];
    if (i < panel.doubtful.size() && panel.doubtful[i]) [doubtful addIndex:i];
  }
  content.segments = segments;
  content.doubtful = doubtful;
  content.activeSegment = panel.activeSegment;
  content.pendingReading = String(panel.pendingReading);
  content.caret = panel.caret;
  content.showsProof = panel.showsProof;
  content.spelling = OptionalString(panel.spelling);
  content.keyHint = OptionalString(panel.keyHint);
  content.replacedText = OptionalString(panel.replacedText);
  if (!panel.rows.empty()) {
    NSMutableArray<NSArray<NSString *> *> *rows = [NSMutableArray array];
    for (const auto &row : panel.rows) {
      NSMutableArray<NSString *> *cells = [NSMutableArray array];
      for (const std::string &cell : row) [cells addObject:String(cell)];
      [rows addObject:cells];
    }
    content.rows = rows;
  }
  content.columns = panel.columns;
  content.selectedRow = panel.selectedRow;
  content.selection = panel.selection;
  content.pageLabel = OptionalString(panel.pageLabel);
  content.expanded = panel.expanded;
  content.gridAligned = panel.gridAligned;
  content.excluding = panel.excluding;
  content.vertical = panel.vertical;
  return content;
}

// Settings in NSUserDefaults, under the names Settings::Name gives.
class DefaultsSettings : public ProjectKey::Settings {
 public:
  std::optional<int> stored(ProjectKey::Setting setting) const override {
    NSString *name = @(Name(setting));
    if (![NSUserDefaults.standardUserDefaults objectForKey:name]) return std::nullopt;
    return static_cast<int>([NSUserDefaults.standardUserDefaults integerForKey:name]);
  }
  void set(ProjectKey::Setting setting, int value) override {
    [NSUserDefaults.standardUserDefaults setInteger:value forKey:@(Name(setting))];
  }
};

// Newer models the settings window downloads, beside personal.txt.
NSURL *DownloadedModels() {
  return [PKSupportDirectory() URLByAppendingPathComponent:@"models" isDirectory:YES];
}

// A speech model the settings window downloads, beside the models: in SpeechFolder's folder (core/engine/Controller.h).
NSURL *DownloadedSpeech(NSString *folder) {
  return [PKSupportDirectory() URLByAppendingPathComponent:folder isDirectory:YES];
}

// The device-dependent flag of the right ⌥ alone (NX_DEVICERALTKEYMASK), which the left ⌥ leaves off.
constexpr NSEventModifierFlags kRightOptionDown = 0x40;

// Dictation (Setting::kDictation): the microphone records on the main thread while the right ⌥ is
// held, and the speech model (core/engine/SpeechModel.h) transcribes on a serial queue of its own,
// handing what was said back on the main thread. Built without llama.cpp, there is never a model,
// and the right ⌥ stays an ordinary modifier.
class Dictation {
 public:
  static Dictation &Shared() {
    static Dictation *dictation = new Dictation();
    return *dictation;
  }
  bool loaded() const { return sampleRate_ > 0; }  // main thread, as are the methods below
  // Still loading the model, after dictation was turned on or a download replaced it.
  bool loading() const { return served_ < requests_; }
  // Loads the newest download of the model Setting::kSpeechModel chooses while dictation is on, or drops the model.
  void reload() {
    bool on = on_;
    NSString *folder = @(ProjectKey::SpeechFolder(DefaultsSettings().get(ProjectKey::Setting::kSpeechModel)));
    unsigned request = ++requests_;
    sampleRate_ = 0;  // not loaded while the model is being replaced or dropped
    dispatch_async(queue_, ^{
      int rate = load(on, folder);
      dispatch_async(dispatch_get_main_queue(), ^{
        if (request == requests_) sampleRate_ = rate;  // a newer reload is under way otherwise
        served_ = request;
      });
    });
  }
  // As dictation (Setting::kDictation) is turned on or off: the model takes about 1 GB, so it is
  // loaded only while dictation is on.
  void turn(bool on) {
    if (on == on_) return;
    on_ = on;
    reload();
  }
  // NO when the microphone cannot be opened, or the user has not allowed it.
  bool record() {
#ifdef PROJECTKEY_ADVANCED_MODEL
    return loaded() && microphone_.start(sampleRate_);
#else
    return false;
#endif
  }
  float level() const {
#ifdef PROJECTKEY_ADVANCED_MODEL
    return microphone_.level();
#else
    return 0;
#endif
  }
  // Stops recording and transcribes what was recorded, biased toward words.
  void transcribe(std::vector<std::string> words, std::function<void(const std::string &)> answer) {
#ifdef PROJECTKEY_ADVANCED_MODEL
    auto job = std::make_shared<std::tuple<std::vector<float>, std::vector<std::string>, std::function<void(const std::string &)>>>(
        microphone_.stop(), std::move(words), std::move(answer));
    unsigned generation = generation_;
    dispatch_async(queue_, ^{
      std::string text = model_ ? model_->transcribe(std::get<0>(*job), std::get<1>(*job)) : "";
      dispatch_async(dispatch_get_main_queue(), ^{
        if (generation == generation_) std::get<2>(*job)(text);  // unless cancelled since
      });
    });
#endif
  }
  // Stops recording, or drops the answer of the transcription under way.
  void cancel() {
#ifdef PROJECTKEY_ADVANCED_MODEL
    microphone_.stop();
#endif
    generation_++;
  }

 private:
  // The model's sample rate, 0 for none.
  int load(bool on, NSString *chosen) {
#ifdef PROJECTKEY_ADVANCED_MODEL
    model_.reset();
    if (!on) return 0;
    std::filesystem::path folder = DownloadedSpeech(chosen).fileSystemRepresentation;
    std::filesystem::path dir = ProjectKey::NewestDownload(folder);
    if (dir.empty()) return 0;
    auto model = std::make_unique<ProjectKey::SpeechModel>();
    int threads = std::clamp(static_cast<int>(NSProcessInfo.processInfo.activeProcessorCount) - 1, 1, 8);
    if (!model->load(dir.string(), threads)) {
      NSLog(@"Project Key: cannot load the speech model in %s", dir.c_str());
      return 0;
    }
    model_ = std::move(model);
    std::error_code error;
    // Only older downloads: a newer one may have finished while this loaded.
    for (const auto &entry : std::filesystem::directory_iterator(folder, error)) {
      if (entry.path().filename() < dir.filename() && entry.path().extension() != ".partial") std::filesystem::remove_all(entry.path(), error);
    }
    return model_->sampleRate();
#else
    return 0;
#endif
  }

  dispatch_queue_t queue_ = dispatch_queue_create("org.projectkey.inputmethod.speech", DISPATCH_QUEUE_SERIAL);
  int sampleRate_ = 0;
  bool on_ = false;  // main thread, as are the three below
  unsigned requests_ = 0, served_ = 0;  // loads asked for, and the one the model answers
  unsigned generation_ = 0;  // a cancel drops the answers asked for before it
#ifdef PROJECTKEY_ADVANCED_MODEL
  ProjectKey::Microphone microphone_;                  // main thread
  std::unique_ptr<ProjectKey::SpeechModel> model_;  // only the queue touches it
#endif
};

// Switches env to the newest models. The tests run from a bare executable without a bundle and
// must not pick up the user's downloads.
bool UseNewestModels(ProjectKey::Environment &env) {
  std::string downloaded = NSBundle.mainBundle.bundleIdentifier ? DownloadedModels().fileSystemRepresentation : "";
  return ProjectKey::UseNewestModels(env, NSBundle.mainBundle.resourcePath.fileSystemRepresentation, downloaded);
}

// The release the background check found newer than this one, offered in the input menu; nil for none.
NSString *gNewerRelease;

// Asks GitHub for the latest release, unless the user turned the check off (Setting::kCheckForUpdates).
// A failed check finds nothing: it is tried again with the next.
void CheckForUpdate(const ProjectKey::Settings &settings) {
  if (!settings.flag(ProjectKey::Setting::kCheckForUpdates)) return;
  NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:[NSURL URLWithString:@(ProjectKey::kLatestRelease)]];
  [request setValue:@"ProjectKey" forHTTPHeaderField:@"User-Agent"];  // GitHub rejects requests without one
  NSString *current = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @"";
  [[NSURLSession.sharedSession dataTaskWithRequest:request
                                 completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
    if (error || ![response isKindOfClass:NSHTTPURLResponse.class] || ((NSHTTPURLResponse *)response).statusCode != 200) return;
    std::optional<std::string> newer =
        ProjectKey::NewerRelease(std::string(static_cast<const char *>(data.bytes), data.length), current.UTF8String);
    NSString *found = newer ? String(*newer) : nil;
    dispatch_async(dispatch_get_main_queue(), ^{
      gNewerRelease = found;
    });
  }] resume];
}

// Turns the Caps Lock lock, and its light, on or off; false when the system does not let it.
bool SetCapsLock(bool on) {
  io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(kIOHIDSystemClass));
  if (!service) return false;
  io_connect_t connect;
  kern_return_t result = IOServiceOpen(service, mach_task_self(), kIOHIDParamConnectType, &connect);
  IOObjectRelease(service);
  if (result != KERN_SUCCESS) return false;
  bool current = false;
  result = IOHIDGetModifierLockState(connect, kIOHIDCapsLockState, &current);
  if (result == KERN_SUCCESS && current != on) result = IOHIDSetModifierLockState(connect, kIOHIDCapsLockState, on);
  IOServiceClose(connect);
  return result == KERN_SUCCESS;
}

bool gCapsLockShowsMode = false;  // the lock was last set to the mode, on for 英: a change that leaves it so is that echo

os_log_t TabLog() {
  static os_log_t log = os_log_create("org.projectkey.inputmethod.ProjectKey", "tab");
  return log;
}

// System-level CGEventTap for Tab: intercepts Tab before Electron/Chromium's
// RenderWidgetHostViewCocoa receives it (which otherwise forwards keydown(key="Tab", keyCode=229)
// even after IMK consumes Tab). Active only while PKTabInterceptKey is enabled and macOS
// Accessibility permission is granted; falls back cleanly to normal IMK otherwise.
class TabEventTap {
 public:
  enum class TapLocation { kNone, kHID, kSession };

  static TabEventTap &Shared() {
    static TabEventTap *tap = new TabEventTap();
    return *tap;
  }

  void sync() {
    if (!NSBundle.mainBundle.bundleIdentifier) return;  // tests never install a system tap
    bool want = [NSUserDefaults.standardUserDefaults boolForKey:PKTabInterceptKey];
    if (!want || !AXIsProcessTrusted()) {
      stop();
      return;
    }
    if (tap_) {
      bool wasEnabled = CGEventTapIsEnabled(tap_);
      CGEventTapEnable(tap_, true);
      if (!wasEnabled) {
        os_log(TabLog(), "tab tap re-enabled during sync location=%{public}s", TapLocationName(location_));
      }
      return;
    }
    start();
  }

  bool isActive() const { return tap_ != nullptr && CGEventTapIsEnabled(tap_); }

  void startObservers() {
    if (!NSBundle.mainBundle.bundleIdentifier) return;  // tests never install a system tap or observers
    static dispatch_once_t once;
    dispatch_once(&once, ^{
      NSDistributedNotificationCenter *center = NSDistributedNotificationCenter.defaultCenter;
      [center addObserverForName:PKSyncTabInterceptNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *) {
        TabEventTap::Shared().sync();
        TabEventTap::Shared().publishStatus();
      }];
      [center addObserverForName:PKQueryTabPermissionNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *) {
        TabEventTap::Shared().sync();
        TabEventTap::Shared().publishStatus();
      }];
      [center addObserverForName:PKRequestTabPermissionNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *) {
        PKRequestTabPermissions();
        TabEventTap::Shared().sync();
        TabEventTap::Shared().publishStatus();
      }];
    });
    sync();
  }

  // Invalidates pending async Tab dispatches and clears suppression state across focus/session changes.
  void bumpSession() {
    suppressedTabDown_ = false;
    suppressedTabTimestampSec_ = 0.0;
    sessionGeneration_++;
  }

  // Guards against executing Tab twice if a tap-suppressed keyDown still leaks into IMK.
  bool consumeLeakedTabIfDuplicate(NSTimeInterval eventTimestamp) {
    if (suppressedTabTimestampSec_ <= 0.0 || eventTimestamp <= 0.0) return false;
    if (std::fabs(eventTimestamp - suppressedTabTimestampSec_) > kSuppressedTabTimestampToleranceSec) return false;
    suppressedTabTimestampSec_ = 0.0;
    return true;
  }

  void publishStatus() const {
    NSDictionary *info = @{
      @"accessibility" : @(PKAccessibilityGranted()),
      @"active" : @(isActive()),
    };
    [NSDistributedNotificationCenter.defaultCenter postNotificationName:PKTabPermissionStatusNotification
                                                                 object:nil
                                                               userInfo:info
                                                     deliverImmediately:YES];
  }

 private:
  static constexpr CGEventFlags kIgnoredModifiers =
      kCGEventFlagMaskCommand | kCGEventFlagMaskControl | kCGEventFlagMaskAlternate;
  static constexpr int64_t kTabPassthroughTag = 0x504B544142504153LL;  // "PKTABPAS"
  static constexpr double kNanosecondsPerSecond = 1e9;
  static constexpr double kSuppressedTabTimestampToleranceSec = 0.015;

  static const char *TapLocationName(TapLocation location) {
    switch (location) {
      case TapLocation::kHID: return "HID";
      case TapLocation::kSession: return "Session";
      case TapLocation::kNone: return "None";
    }
    return "None";
  }

  CFMachPortRef createTap(CGEventMask mask) {
    // Prefer HID-level tap so WindowServer drops Tab before Electron/Chromium sees it;
    // fall back to Session-level if HID tap creation is denied.
    if (CFMachPortRef hidTap =
            CGEventTapCreate(kCGHIDEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, mask, &Callback, this)) {
      location_ = TapLocation::kHID;
      return hidTap;
    }
    if (CFMachPortRef sessionTap =
            CGEventTapCreate(kCGSessionEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, mask, &Callback, this)) {
      location_ = TapLocation::kSession;
      return sessionTap;
    }
    location_ = TapLocation::kNone;
    return nullptr;
  }

  void start() {
    CGEventMask mask = CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventKeyUp);
    tap_ = createTap(mask);
    if (!tap_) {
      os_log(TabLog(), "tab tap create failed");
      return;
    }
    source_ = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, tap_, 0);
    if (!source_) {
      CFRelease(tap_);
      tap_ = nullptr;
      location_ = TapLocation::kNone;
      os_log(TabLog(), "tab tap run loop source failed");
      return;
    }
    CFRunLoopAddSource(CFRunLoopGetMain(), source_, kCFRunLoopCommonModes);
    CGEventTapEnable(tap_, true);
    os_log(TabLog(), "tab tap started location=%{public}s", TapLocationName(location_));
  }

  void stop() {
    suppressedTabDown_ = false;
    suppressedTabTimestampSec_ = 0.0;
    location_ = TapLocation::kNone;
    if (source_) {
      CFRunLoopRemoveSource(CFRunLoopGetMain(), source_, kCFRunLoopCommonModes);
      CFRelease(source_);
      source_ = nullptr;
    }
    if (tap_) {
      CGEventTapEnable(tap_, false);
      CFMachPortInvalidate(tap_);
      CFRelease(tap_);
      tap_ = nullptr;
    }
  }

  void repostPassthroughTab(CGEventFlags flags) {
    suppressedTabTimestampSec_ = 0.0;
    for (bool keyDown : {true, false}) {
      CGEventRef synthetic = CGEventCreateKeyboardEvent(nullptr, kVK_Tab, keyDown);
      if (!synthetic) {
        os_log(TabLog(), "tab passthrough event create failed keyDown=%{public}d", keyDown ? 1 : 0);
        continue;
      }
      CGEventSetFlags(synthetic, flags);
      CGEventSetIntegerValueField(synthetic, kCGEventSourceUserData, kTabPassthroughTag);
      CGEventPost(kCGSessionEventTap, synthetic);
      CFRelease(synthetic);
    }
  }

  void dispatchInterceptedTab(PKInputController *focused, bool shift, CGEventFlags flags, uint64_t expectedGeneration) {
    __weak PKInputController *weakFocused = focused;
    dispatch_async(dispatch_get_main_queue(), ^{
      PKInputController *controller = weakFocused;
      if (!controller || this->sessionGeneration_ != expectedGeneration) {
        os_log(TabLog(), "tab async skipped stale=1 shift=%{public}d", shift ? 1 : 0);
        return;
      }
      BOOL handled = [controller handleInterceptedTabWithShift:shift];
      os_log(TabLog(), "tab async loc=%{public}s shift=%{public}d handled=%{public}d", TapLocationName(this->location_),
             shift ? 1 : 0, handled ? 1 : 0);
      if (!handled) this->repostPassthroughTab(flags);
    });
  }

  static CGEventRef Callback(CGEventTapProxy, CGEventType type, CGEventRef event, void *refcon) {
    return static_cast<TabEventTap *>(refcon)->handle(type, event);
  }

  // Strictly non-blocking: performs only in-memory checks and queues IMK/IOHID work asynchronously.
  CGEventRef handle(CGEventType type, CGEventRef event) {
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput) {
      if (tap_) CGEventTapEnable(tap_, true);
      bool byTimeout = (type == kCGEventTapDisabledByTimeout);
      TapLocation location = location_;
      dispatch_async(dispatch_get_main_queue(), ^{
        os_log(TabLog(), "tab tap disabled reason=%{public}s loc=%{public}s, re-enabled",
               byTimeout ? "timeout" : "user_input", TapLocationName(location));
      });
      return event;
    }
    if (CGEventGetIntegerValueField(event, kCGEventSourceUserData) == kTabPassthroughTag) return event;
    if (CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode) != kVK_Tab) return event;
    if (type == kCGEventKeyUp) {
      if (!suppressedTabDown_) return event;
      suppressedTabDown_ = false;
      return nullptr;
    }
    if (type != kCGEventKeyDown) return event;
    if (CGEventGetIntegerValueField(event, kCGKeyboardEventAutorepeat) != 0) {
      return suppressedTabDown_ ? nullptr : event;
    }
    CGEventFlags flags = CGEventGetFlags(event);
    if ((flags & kIgnoredModifiers) != 0) {
      suppressedTabDown_ = false;
      return event;
    }
    PKInputController *focused = gFocused;
    if (!focused) {
      suppressedTabDown_ = false;
      return event;
    }
    bool shift = (flags & kCGEventFlagMaskShift) != 0;
    if (![focused willInterceptTabWithShift:shift]) {
      suppressedTabDown_ = false;
      return event;
    }
    suppressedTabDown_ = true;
    suppressedTabTimestampSec_ = static_cast<double>(CGEventGetTimestamp(event)) / kNanosecondsPerSecond;
    dispatchInterceptedTab(focused, shift, flags, sessionGeneration_);
    return nullptr;
  }

  CFMachPortRef tap_ = nullptr;
  CFRunLoopSourceRef source_ = nullptr;
  TapLocation location_ = TapLocation::kNone;
  bool suppressedTabDown_ = false;
  uint64_t sessionGeneration_ = 0;
  double suppressedTabTimestampSec_ = 0.0;
};

// The models, settings and 中/英 switch every input session shares.
ProjectKey::Environment &SharedEnvironment() {
  static ProjectKey::Environment *environment = [] {
    [PKSettingsWindow registerDefaults];
    auto *env = new ProjectKey::Environment();
    if (!UseNewestModels(*env)) NSLog(@"Project Key: cannot load data.txt");
    env->userModel = ProjectKey::NewUserModel();
    // What the user typed, learned on this Mac only. Only the installed input method learns:
    // the tests run from a bare executable without a bundle and must not touch the user's file.
    if (NSBundle.mainBundle.bundleIdentifier) {
      NSURL *support = PKSupportDirectory();
      env->personalPath = [support URLByAppendingPathComponent:@"personal.txt"].fileSystemRepresentation;
      env->userChoicesPath = [support URLByAppendingPathComponent:@"choices.txt"].fileSystemRepresentation;
      env->userPhrasesPath = [support URLByAppendingPathComponent:@"phrases.txt"].fileSystemRepresentation;
      env->personal = std::make_shared<ProjectKey::PersonalModel>();
      env->personal->load(env->personalPath);
      env->userChoices = std::make_shared<ProjectKey::UserChoices>();
      env->userChoices->load(env->userChoicesPath);
      // From the settings app. Any app can post these, sandboxed ones too, so the choices are
      // cleared only once personal.txt is gone: removing it takes the user's own file access.
      NSDistributedNotificationCenter *center = NSDistributedNotificationCenter.defaultCenter;
      [center addObserverForName:PKClearChoicesNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *) {
        if (![NSFileManager.defaultManager fileExistsAtPath:String(env->personalPath)]) ProjectKey::ClearChoices(*env);
      }];
      [center addObserverForName:PKReloadModelsNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *) {
        if (!UseNewestModels(*env)) NSLog(@"Project Key: cannot load the downloaded models");
        ProjectKey::DiagLog::Shared().record(ProjectKey::DiagEvent::kReloadModels);
        Dictation::Shared().reload();
      }];
      TabEventTap::Shared().startObservers();
    }
    static DefaultsSettings settings;
    env->settings = &settings;
    // Only the installed input method checks for updates and keeps Qwen3-ASR; the tests run without a bundle.
    if (NSBundle.mainBundle.bundleIdentifier) {
      ProjectKey::KeepQwen3ASR(settings, [](int model) {
        return !ProjectKey::NewestDownload(DownloadedSpeech(@(ProjectKey::SpeechFolder(model))).fileSystemRepresentation).empty();
      });
      CheckForUpdate(settings);
      NSTimeInterval interval = std::chrono::duration<double>(ProjectKey::kUpdateCheckInterval).count();
      [NSTimer scheduledTimerWithTimeInterval:interval repeats:YES block:^(NSTimer *) { CheckForUpdate(settings); }];
    }
    env->isEnglish = [](const std::string &text) {
      NSRange misspelled = [NSSpellChecker.sharedSpellChecker checkSpellingOfString:String(text)
                                                                         startingAt:0
                                                                           language:@"en"
                                                                               wrap:NO
                                                             inSpellDocumentWithTag:0
                                                                          wordCount:NULL];
      return misspelled.location == NSNotFound;
    };
    env->columnsSpannedBy = [](const std::string &candidate) {
      return static_cast<int>([PKCandidatePanel columnsSpannedBy:String(candidate)]);
    };
    env->tabKeycap = "⇥";
    env->deleteKeycap = "⇧⌫";  // as well as ⌦, which a laptop only has as fn Delete
    env->backspaceKeycap = "⌫";
    env->shiftTabKeycap = "⇧⇥";
    env->appTypesUnhandledKeys = true;
    env->hintWindow = true;
    return env;
  }();
  return *environment;
}

// With Caps Lock the 中/英 switch, its light shows 英, as the system's own switch lights it for ABC,
// and goes out when the input method is left, or the next one would type capitals. The tests,
// run without a bundle, leave the keyboard alone.
void SyncCapsLock(bool leaving) {
  const ProjectKey::Environment &env = SharedEnvironment();
  gCapsLockShowsMode = false;
  if (!NSBundle.mainBundle.bundleIdentifier || !ProjectKey::SwitchesMode(*env.settings, ProjectKey::Setting::kCapsLockToggle)) return;
  gCapsLockShowsMode = SetCapsLock(!leaving && ProjectKey::EnglishModeActive(env)) && !leaving;
}

constexpr NSUInteger kContextLookbackLength = 64;
constexpr CGFloat kDefaultLineHeightRatio = 1.2;
constexpr NSRange kNoReplacementRange = {NSNotFound, NSNotFound};

// Safe IMKTextInput IPC helpers: a faulty or out-of-sync client proxy must never throw an uncaught
// NSException out of handleEvent:client:, which causes IMKServer to abort and drop keyDown events.
NSString *SafeBundleIdentifier(id client) {
  if (!client || ![client respondsToSelector:@selector(bundleIdentifier)]) return nil;
  @try {
    id value = [client bundleIdentifier];
    return [value isKindOfClass:NSString.class] ? (NSString *)value : nil;
  } @catch (NSException *exception) {
    NSLog(@"Project Key: bundleIdentifier failed: %@", exception);
    return nil;
  }
}

NSRange SafeSelectedRange(id client) {
  if (!client) return NSMakeRange(NSNotFound, 0);
  @try {
    return [client selectedRange];
  } @catch (NSException *exception) {
    NSLog(@"Project Key: selectedRange failed: %@", exception);
    return NSMakeRange(NSNotFound, 0);
  }
}

NSString *SafeSubstringBeforeCaret(id client, NSUInteger location) {
  if (!client || location == NSNotFound || location == 0) return nil;
  NSUInteger start = location > kContextLookbackLength ? location - kContextLookbackLength : 0;
  @try {
    id raw = [client attributedSubstringFromRange:NSMakeRange(start, location - start)];
    NSString *text = [raw isKindOfClass:NSAttributedString.class] ? [(NSAttributedString *)raw string]
                     : [raw isKindOfClass:NSString.class]         ? (NSString *)raw
                                                                  : nil;
    // The range may start inside a surrogate pair, which has no UTF-8 form.
    if (text.length && CFStringIsSurrogateLowCharacter([text characterAtIndex:0])) text = [text substringFromIndex:1];
    return text;
  } @catch (NSException *exception) {
    NSLog(@"Project Key: attributedSubstringFromRange failed: %@", exception);
    return nil;
  }
}

NSRect SafeLineRect(id client, NSUInteger index = 0, CGFloat *textSize = nullptr, BOOL *failed = nullptr) {
  NSRect rect = NSZeroRect;
  id font = nil;
  if (failed) *failed = NO;
  if (client) {
    @try {
      id attributes = [client attributesForCharacterIndex:index lineHeightRectangle:&rect];
      if ([attributes isKindOfClass:NSDictionary.class]) font = attributes[NSFontAttributeName];
    } @catch (NSException *exception) {
      NSLog(@"Project Key: attributesForCharacterIndex failed: %@", exception);
      rect = NSZeroRect;
      if (failed) *failed = YES;
    }
  }
  if (textSize) {
    // shortcut: 1.2 is a typical line height for a font size; refine if apps without fonts look off.
    *textSize = [font isKindOfClass:NSFont.class] ? [(NSFont *)font pointSize] : NSHeight(rect) / kDefaultLineHeightRatio;
  }
  return rect;
}

NSRange ClampedRange(NSUInteger start, NSUInteger length, NSUInteger limit) {
  if (start >= limit) return NSMakeRange(limit, 0);
  return NSMakeRange(start, std::min(length, limit - start));
}

// Carries out what the shared Controller does on the IMK client of the current event.
class ClientAdapter : public ProjectKey::Client {
 public:
  explicit ClientAdapter(PKInputController *controller) : controller_(controller) {}
  id client;
  NSString *bundleId;
  bool hasBundleId = false;

  void setClient(id nextClient) {
    client = nextClient;
    bundleId = nil;
    hasBundleId = false;
    if (!nextClient) clearMarked();
  }

  void clearMarked() {
    markedLength_ = 0;
    markedTargetIndex_ = 0;
  }

  void cacheBundleId(NSString *resolved) {
    bundleId = resolved;
    hasBundleId = true;
  }

  void insertText(const std::string &text) override {
    clearMarked();
    if (!client) return;
    @try {
      if (text.empty()) {
        // Ending a pending-reading-only composition with setMarkedText:@"" avoids leaving stale
        // marked-text state in AppKit/SwiftUI/launcher fields that mishandle empty insertText:.
        [client setMarkedText:@"" selectionRange:NSMakeRange(0, 0) replacementRange:kNoReplacementRange];
        return;
      }
      [client insertText:String(text) replacementRange:kNoReplacementRange];
    } @catch (NSException *exception) {
      NSLog(@"Project Key: insertText failed: %@", exception);
    }
  }

  void setComposition(const ProjectKey::Composition &composition) override {
    if (!client) return;
    NSString *text = String(composition.text);
    // The marked text takes the place of English Tab converted; apps
    // honor a replacement range there more widely than an empty insertText.
    NSRange replacing = kNoReplacementRange;
    if (composition.replaceBefore) {
      NSRange selection = SafeSelectedRange(client);
      if (selection.location != NSNotFound && selection.location >= composition.replaceBefore) {
        replacing = NSMakeRange(selection.location - composition.replaceBefore, composition.replaceBefore);
      }
    }
    @try {
      if (!text.length) {
        clearMarked();
        [client setMarkedText:@"" selectionRange:NSMakeRange(0, 0) replacementRange:replacing];
        return;
      }
      NSRange all = NSMakeRange(0, text.length);
      NSMutableAttributedString *marked = [[NSMutableAttributedString alloc] initWithString:text];
      NSDictionary *convertedAttrs = [controller_ markForStyle:kTSMHiliteConvertedText atRange:all];
      if (convertedAttrs) [marked setAttributes:convertedAttrs range:all];
      NSRange active = NSMakeRange(NSNotFound, 0);
      if (composition.activeLength) {
        active = ClampedRange(composition.activeStart, composition.activeLength, text.length);
        if (active.length) {
          NSDictionary *selectedAttrs = [controller_ markForStyle:kTSMHiliteSelectedConvertedText atRange:active];
          if (selectedAttrs) [marked setAttributes:selectedAttrs range:active];
        }
      }
      NSUInteger caret = std::min<NSUInteger>(composition.caret, text.length);
      [client setMarkedText:marked selectionRange:NSMakeRange(caret, 0) replacementRange:replacing];
      markedLength_ = text.length;
      NSUInteger target = active.length ? active.location : (caret > 0 ? caret - 1 : 0);
      if (target >= text.length) target = text.length - 1;
      if (target > 0 && CFStringIsSurrogateLowCharacter([text characterAtIndex:target])) target--;
      markedTargetIndex_ = target;
    } @catch (NSException *exception) {
      NSLog(@"Project Key: setMarkedText failed: %@", exception);
    }
  }

  void showPanel(const ProjectKey::PanelContent &panel) override {
    // The English-to-Zhuyin offer, where it could not be carried out.
    if (!panel.keyHint.empty() && ProjectKey::EnglishModeActive(SharedEnvironment()) && !replacesBeforeCaret()) {
      hidePanel();
      return;
    }
    __weak PKInputController *owner = controller_;  // the shared window answers to whichever context shows it
    PKCandidatePanel.shared.clicked = ^(NSInteger row, NSInteger index) {
      [owner clickCandidateRow:row index:index];
    };
    PKCandidatePanel.shared.scrolled = ^BOOL(NSInteger rows) {
      return [owner scrollCandidates:rows];
    };
    CGFloat textSize;
    NSRect line = lineRect(&textSize);
    if (!panel.vertical || !panel.showsProof) {
      PKPanelContent *content = Content(panel);
      content.textSize = textSize;
      [PKCandidatePanel.proof hide];
      [PKCandidatePanel.shared show:content below:line];
      return;
    }
    // 直式: the proof row in a window of its own, the column beyond it.
    ProjectKey::PanelContent sentence = panel, column = panel;
    sentence.rows.clear();
    sentence.pageLabel.clear();
    column.showsProof = false;
    PKPanelContent *proof = Content(sentence), *rows = panel.rows.empty() ? nil : Content(column);
    proof.textSize = rows.textSize = textSize;
    [PKCandidatePanel.shared show:rows proof:proof below:line];
  }

  void hidePanel() override {
    [PKCandidatePanel.shared hide];
    [PKCandidatePanel.proof hide];
  }

  void showHint(const ProjectKey::PanelContent &hint) override {
    PKPanelContent *content = Content(hint);
    // Beside the window furthest from the text: 直式's proof window when it shows no column.
    PKCandidatePanel *far = PKCandidatePanel.shared.visible || !PKCandidatePanel.proof.visible ? PKCandidatePanel.shared : PKCandidatePanel.proof;
    content.textSize = far.content.textSize;
    [PKCandidatePanel.hint show:content beside:far];
  }
  void hideHint() override { [PKCandidatePanel.hint hide]; }

  void showIndicator(const std::string &label) override {
    [PKModeIndicator.shared show:String(label) below:lineRect()];
    SyncCapsLock(/*leaving=*/false);
  }

  void showDictation(const ProjectKey::DictationView &view) override {
    if (view.state == ProjectKey::DictationView::kHidden) return [PKModeIndicator.shared hideDictation];
    NSMutableArray<NSNumber *> *levels = [NSMutableArray array];
    for (float bar : view.bars) [levels addObject:@(bar)];
    [PKModeIndicator.shared showDictationLevels:levels label:String(view.label) below:lineRect()];
  }

  bool dictate(ProjectKey::DictationStep step) override { return [controller_ dictate:step]; }

  void beep() override { NSBeep(); }

  // Terminals show the shell's line but cannot take back what they already sent
  // to it, so English there cannot give way to a composition.
  // shortcut: a fixed list of terminals; add others as they turn up.
  bool replacesBeforeCaret() const {
    if (!client) return false;
    static NSSet<NSString *> *terminals = [NSSet setWithArray:@[
      @"com.apple.Terminal", @"com.googlecode.iterm2", @"com.mitchellh.ghostty", @"net.kovidgoyal.kitty",
      @"org.alacritty", @"com.github.wez.wezterm", @"dev.warp.Warp-Stable"
    ]];
    NSString *identifier = hasBundleId ? bundleId : SafeBundleIdentifier(client);
    return !identifier || ![terminals containsObject:identifier];
  }

  bool knowsTextBeforeCaret() const override {
    return replacesBeforeCaret() && SafeSelectedRange(client).location != NSNotFound;
  }

  std::string textBeforeCaret() override {
    if (!replacesBeforeCaret()) return "";
    NSRange selection = SafeSelectedRange(client);
    NSString *text = SafeSubstringBeforeCaret(client, selection.location);
    return text.UTF8String ?: "";
  }

 private:
  NSRect lineRect(CGFloat *textSize = nullptr) {
    BOOL failed = NO;
    NSRect start = SafeLineRect(client, 0, textSize, &failed);
    if (failed || !markedLength_ || markedTargetIndex_ == 0) return start;
    CGFloat targetSize = 0;
    NSRect target = SafeLineRect(client, markedTargetIndex_, textSize ? &targetSize : nullptr);
    if (NSHeight(target) <= 0 || (NSEqualPoints(target.origin, NSZeroPoint) && !NSEqualPoints(start.origin, NSZeroPoint))) return start;
    if (NSHeight(start) <= 0) {
      if (textSize) *textSize = targetSize;
      return target;
    }
    // Keep the panel anchored at the composition's start while it grows on one line;
    // once the caret or active segment wraps onto another line, follow it there.
    CGFloat tolerance = std::max<CGFloat>(1, std::min(NSHeight(start), NSHeight(target)) * 0.5);
    bool sameLine = std::fabs(NSMinY(start) - NSMinY(target)) <= tolerance && NSMinX(start) <= NSMinX(target) + 1;
    if (sameLine) return start;
    if (textSize) *textSize = targetSize;
    return target;
  }

  __weak PKInputController *controller_;
  NSUInteger markedLength_ = 0;
  NSUInteger markedTargetIndex_ = 0;
};

// The key event as the shared Controller sees it.
ProjectKey::KeyEvent KeyEventFrom(NSEvent *event) {
  NSEventModifierFlags flags = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
  ProjectKey::KeyEvent key;
  switch (event.keyCode) {
    case kVK_Space: key.key = Key::kSpace; break;
    case kVK_Return:
    case kVK_ANSI_KeypadEnter: key.key = Key::kReturn; break;
    case kVK_Tab: key.key = Key::kTab; break;
    case kVK_Delete: key.key = Key::kBackspace; break;
    case kVK_Escape: key.key = Key::kEscape; break;
    case kVK_LeftArrow: key.key = Key::kLeft; break;
    case kVK_RightArrow: key.key = Key::kRight; break;
    case kVK_UpArrow: key.key = Key::kUp; break;
    case kVK_DownArrow: key.key = Key::kDown; break;
    case kVK_Home: key.key = Key::kHome; break;
    case kVK_End: key.key = Key::kEnd; break;
    case kVK_PageUp: key.key = Key::kPageUp; break;
    case kVK_PageDown: key.key = Key::kPageDown; break;
    case kVK_ForwardDelete: key.key = Key::kForwardDelete; break;
    default: break;
  }
  key.shift = flags & NSEventModifierFlagShift;
  key.control = flags & NSEventModifierFlagControl;
  key.alt = flags & NSEventModifierFlagOption;
  key.win = flags & NSEventModifierFlagCommand;
  key.capsLock = flags & NSEventModifierFlagCapsLock;
  key.characters = event.characters.UTF8String ?: "";
  // A dead key brings no characters; the layout types them with the next key.
  key.dead = key.key == Key::kCharacter && key.characters.empty();
  static constexpr unsigned short kDigitKeys[] = {kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3, kVK_ANSI_4, kVK_ANSI_5,
                                                  kVK_ANSI_6, kVK_ANSI_7, kVK_ANSI_8, kVK_ANSI_9};
  for (int i = 0; i < 9; i++) {
    if (event.keyCode == kDigitKeys[i]) key.digitKey = static_cast<char>('1' + i);
  }
  key.isP = event.keyCode == kVK_ANSI_P;
  key.numpad = flags & NSEventModifierFlagNumericPad;  // arrows carry it too; handleComposing handles them before characters
  return key;
}

// Fail-closed privacy gate: pauses both reading and writing of personal models in Secure Input
// fields or password managers.
bool IsSensitiveContext(NSString *bundleId) {
  if (IsSecureEventInputEnabled()) return true;
  if (!bundleId.length) return true;  // fail closed: an app that cannot be told is not trusted with personal learning
  static NSSet<NSString *> *denylist = [NSSet setWithArray:@[
    @"com.1password.1password",
    @"com.agilebits.onepassword7",
    @"com.agilebits.onepassword-osx",
    @"com.bitwarden.desktop",
    @"org.keepassxc.keepassxc",
    @"com.apple.Passwords",
    @"com.apple.keychainaccess",
    @"com.lastpass.LastPass",
    @"com.dashlane.Dashlane",
  ]];
  if ([denylist containsObject:bundleId]) return true;
  return [bundleId hasPrefix:@"com.1password."] || [bundleId hasPrefix:@"com.agilebits.onepassword"];
}

// App-aware decoding profile: conversational weight boost for chat apps, formal otherwise.
ProjectKey::Composer::Profile ProfileForBundle(NSString *bundleId) {
  if (!bundleId.length) return ProjectKey::Composer::Profile::kDefault;
  static NSSet<NSString *> *chatApps = [NSSet setWithArray:@[
    @"com.hnc.Discord",
    @"jp.naver.line.mac",
    @"com.apple.MobileSMS",
    @"com.tinyspeck.slackmacgap",
    @"ru.keepcoder.Telegram",
    @"net.whatsapp.WhatsApp",
    @"com.facebook.archon.developerID",
    @"org.whispersystems.signal-desktop",
  ]];
  return [chatApps containsObject:bundleId] ? ProjectKey::Composer::Profile::kChat
                                            : ProjectKey::Composer::Profile::kFormal;
}

}  // namespace

// The engine's models, for the settings window.
@interface PKEngineModels : NSObject <PKModels>
@end

@implementation PKEngineModels

- (NSString *)version {
  return String(ProjectKey::ModelsVersion(ProjectKey::ModelsDirectory(NSBundle.mainBundle.resourcePath.fileSystemRepresentation,
                                                                     DownloadedModels().fileSystemRepresentation)));
}

- (BOOL)loaded {
  return SharedEnvironment().bigram && SharedEnvironment().chars;
}

- (NSURL *)downloads {
  return DownloadedModels();
}

- (BOOL)reload {
  return UseNewestModels(SharedEnvironment());
}

- (BOOL)advancedSupported {
#ifdef PROJECTKEY_ADVANCED_MODEL
  return YES;
#else
  return NO;
#endif
}

- (NSString *)speechVersionIn:(NSString *)folder {
  std::filesystem::path dir = ProjectKey::NewestDownload(DownloadedSpeech(folder).fileSystemRepresentation);
  return dir.empty() ? @"" : String(ProjectKey::ModelsVersion(dir));
}

- (NSURL *)speechDownloadsIn:(NSString *)folder {
  return DownloadedSpeech(folder);
}

- (void)reloadAdvanced {
  Dictation::Shared().reload();
}

@end

@implementation PKInputController {
  std::unique_ptr<ClientAdapter> _client;
  std::unique_ptr<ProjectKey::Controller> _controller;
  BOOL _hasServer;  // super's lifecycle methods dereference _private, which only initWithServer: initializes
}

- (instancetype)initWithServer:(IMKServer *)server delegate:(id)delegate client:(id)client {
  if ((self = [super initWithServer:server delegate:delegate client:client])) {
    _hasServer = server != nil;
    [self makeController];
  }
  return self;
}

// Without an IMK server or client; ControllerTest drives the controller this way.
- (instancetype)init {
  if ((self = [super init])) {
    _hasServer = NO;
    [self makeController];
  }
  return self;
}

- (void)makeController {
  _client = std::make_unique<ClientAdapter>(self);
  _controller = std::make_unique<ProjectKey::Controller>(SharedEnvironment(), *_client);
  _controller->setDeferredRerank(true);
}

- (NSUInteger)recognizedEvents:(id)sender {
  return NSEventMaskKeyDown | NSEventMaskFlagsChanged;
}

- (NSString *)syncContextPolicy:(id)client {
  NSString *bundleId = SafeBundleIdentifier(client);
  _client->cacheBundleId(bundleId);
  bool sensitive = IsSensitiveContext(bundleId);
  bool wasEnabled = _controller->personalEnabled();
  _controller->setPersonalEnabled(!sensitive);
  std::string bundle = bundleId.UTF8String ?: "";
  if (wasEnabled && sensitive) {
    ProjectKey::DiagLog::Shared().record(ProjectKey::DiagEvent::kPrivacyPause, bundle);
  } else if (!wasEnabled && !sensitive) {
    ProjectKey::DiagLog::Shared().record(ProjectKey::DiagEvent::kPrivacyResume, bundle);
  }
  ProjectKey::Composer::Profile profile = ProfileForBundle(bundleId);
  if (profile != _controller->profile()) {
    _controller->setProfile(profile);
    ProjectKey::DiagLog::Shared().record(
        profile == ProjectKey::Composer::Profile::kChat ? ProjectKey::DiagEvent::kProfileChat
                                                        : ProjectKey::DiagEvent::kProfileFormal,
        bundle);
  }
  return bundleId;
}

- (void)hideAllPalettes {
  [PKCandidatePanel.shared hide];
  [PKCandidatePanel.proof hide];
  [PKCandidatePanel.hint hide];
}

- (void)activateServer:(id)sender {
  if (_hasServer) [super activateServer:sender];
  gFocused = self;
  TabEventTap::Shared().bumpSession();
  _client->setClient(sender);
  // Floating panels (e.g. Raycast, Spotlight) can dismiss and re-activate without firing
  // deactivateServer:; clear any leftover composition/choosing state so keys are never eaten.
  _client->clearMarked();
  _controller->reset();
  NSString *bundleId = [self syncContextPolicy:sender];
  ProjectKey::DiagLog::Shared().record(ProjectKey::DiagEvent::kActivate, bundleId.UTF8String ?: "");
  _controller->setApp(bundleId.UTF8String ?: "");
  _controller->showMode();
  // Dictation turned on or off in the settings since. The tests run without a bundle and must not load the user's model.
  if (NSBundle.mainBundle.bundleIdentifier) {
    Dictation::Shared().turn(SharedEnvironment().settings->flag(ProjectKey::Setting::kDictation));
    TabEventTap::Shared().sync();
  }
}

- (void)deactivateServer:(id)sender {
  if (gFocused == self) gFocused = nil;
  TabEventTap::Shared().bumpSession();
  _client->setClient(sender);
  [self syncContextPolicy:sender];  // what is committed now is learned only if this field is not sensitive
  _controller->deactivate();
  _client->setClient(nil);
  SyncCapsLock(/*leaving=*/true);
  ProjectKey::DiagLog::Shared().record(ProjectKey::DiagEvent::kDeactivate);
  if (_hasServer) [super deactivateServer:sender];
}

- (void)commitComposition:(id)sender {
  @try {
    if (NSBundle.mainBundle.bundleIdentifier && _controller->isComposing()) {
      os_log(TabLog(), "tab commitComposition composing=1");
    }
    _client->setClient(sender);
    [self syncContextPolicy:sender];
    _controller->deactivate();
  } @catch (NSException *exception) {
    NSLog(@"Project Key: commitComposition failed: %@", exception);
    _client->clearMarked();
    _controller->reset();
  }
}

- (void)hidePalettes {
  [self hideAllPalettes];
}

- (void)inputControllerWillClose {
  if (gFocused == self) gFocused = nil;
  TabEventTap::Shared().bumpSession();
  [self hideAllPalettes];
  _controller->reset();
  _client->setClient(nil);
  if (_hasServer) [super inputControllerWillClose];
}

// The input method menu (InputMenu.h): each command's action.
static SEL MenuAction(ProjectKey::MenuCommand command) {
  switch (command) {
    case ProjectKey::MenuCommand::kSimplified: return @selector(toggleSimplified:);
    case ProjectKey::MenuCommand::kFullWidth: return @selector(toggleFullWidth:);
    case ProjectKey::MenuCommand::kUpdate:  // the settings window's 關於 installs it
    case ProjectKey::MenuCommand::kSettings: return @selector(showSettings:);
    case ProjectKey::MenuCommand::kEditPhrases: return @selector(editUserPhrases:);
    case ProjectKey::MenuCommand::kEditExcluded: return @selector(editExcludedPhrases:);
    case ProjectKey::MenuCommand::kSeparator: return nil;
  }
  return nil;
}

- (NSMenu *)menu {
  NSMenu *menu = [[NSMenu alloc] init];
  const ProjectKey::Settings &settings = *SharedEnvironment().settings;
  std::string release = gNewerRelease && settings.flag(ProjectKey::Setting::kCheckForUpdates) ? gNewerRelease.UTF8String : "";
  for (const ProjectKey::MenuItem &item : ProjectKey::InputMenu(settings.flag(ProjectKey::Setting::kSimplified),
                                                                ProjectKey::WritesSimplified(settings), SharedEnvironment().fullWidth, release)) {
    if (item.command == ProjectKey::MenuCommand::kSeparator) {
      [menu addItem:NSMenuItem.separatorItem];
      continue;
    }
    NSMenuItem *added = [menu addItemWithTitle:@(item.title.c_str()) action:MenuAction(item.command) keyEquivalent:@""];
    added.state = item.checked ? NSControlStateValueOn : NSControlStateValueOff;
  }
  return menu;
}

- (void)toggleSimplified:(id)sender {
  _client->setClient([self client]);
  [self syncContextPolicy:_client->client];
  _controller->toggleSimplified();
}

- (void)toggleFullWidth:(id)sender {
  _client->setClient([self client]);
  [self syncContextPolicy:_client->client];
  _controller->toggleFullWidth();
}

- (void)editUserPhrases:(id)sender {
  PKEditUserPhrases();
}

- (void)editExcludedPhrases:(id)sender {
  PKEditExcludedPhrases();
}

- (void)showSettings:(id)sender {
  PKShowSettings();
}

- (void)clickCandidateRow:(NSInteger)row index:(NSInteger)index {
  [self syncContextPolicy:_client->client];
  if (row < 0) {
    _controller->toggleGrid();
  } else {
    _controller->clickCandidate(static_cast<int>(row), static_cast<int>(index));
  }
}

- (BOOL)scrollCandidates:(NSInteger)rows {
  [self syncContextPolicy:_client->client];
  return _controller->scrollCandidates(static_cast<int>(rows));
}

// Runs a controller action guarded against both Objective-C and C++ exceptions. On failure, resets
// transient controller state and returns NO so keystrokes still fall through to the client app.
- (BOOL)runProtected:(const char *)action block:(BOOL (^)(void))block {
  @try {
    try {
      return block();
    } catch (const std::exception &error) {
      NSLog(@"Project Key: %s failed: %s", action, error.what());
    } catch (...) {
      NSLog(@"Project Key: %s failed with unknown C++ exception", action);
    }
  } @catch (NSException *exception) {
    NSLog(@"Project Key: %s failed: %@", action, exception);
  }
  _client->clearMarked();
  _controller->reset();
  return NO;
}

- (void)handleFlagsChanged:(NSEvent *)event {
  switch (event.keyCode) {
    case kVK_CapsLock: {
      // Each press changes the lock (on when pressed, off when released), and
      // the change arrives twice within milliseconds: switch once.
      static NSEventModifierFlags lastLock = 0;
      static NSTimeInterval lastAt = -1;
      NSEventModifierFlags lock = event.modifierFlags & NSEventModifierFlagCapsLock;
      BOOL repeat = lastAt >= 0 && lock == lastLock && event.timestamp - lastAt < 0.1;
      lastLock = lock;
      lastAt = event.timestamp;
      // A press leaves the lock unlike the mode its light shows; the lock set to the mode does not.
      BOOL echo = gCapsLockShowsMode && (lock != 0) == ProjectKey::EnglishModeActive(SharedEnvironment());
      if (!repeat && !echo) _controller->handleCapsLock();
      break;
    }
    case kVK_Shift:
    case kVK_RightShift:
      _controller->handleShift(event.modifierFlags & NSEventModifierFlagShift);
      break;
    case kVK_RightOption: {
#ifdef PROJECTKEY_ADVANCED_MODEL
      bool dictates = SharedEnvironment().settings->flag(ProjectKey::Setting::kDictation);
#else
      bool dictates = false;  // there is never a model: the right ⌥ stays an ordinary modifier
#endif
      bool down = (event.modifierFlags & kRightOptionDown) != 0;
      if (!dictates) {
        _controller->handleOtherModifier();
      } else if (Dictation::Shared().loaded()) {
        _controller->dictationKey(down);
      } else if (down) {
        _controller->dictationUnavailable(Dictation::Shared().loading());
      }
      break;
    }
    default:
      _controller->handleOtherModifier();
      break;
  }
}

- (BOOL)willInterceptTabWithShift:(BOOL)shift {
  return _client->client != nil && _controller->willHandleTab(shift);
}

- (BOOL)handleInterceptedTabWithShift:(BOOL)shift {
  if (!_client->client || !_controller->willHandleTab(shift)) return NO;
  return [self runProtected:"handleInterceptedTabWithShift"
                      block:^BOOL {
                        [self syncContextPolicy:self->_client->client];
                        ProjectKey::KeyEvent key;
                        key.key = Key::kTab;
                        key.shift = shift;
                        key.characters = "\t";
                        return self->_controller->handleKey(key);
                      }];
}

// The key's text is on its way to the app: the sentence model reads it after (Controller::refine).
- (void)refineAfterKey {
  if (!_controller->refinePending()) return;
  __weak PKInputController *owner = self;
  dispatch_async(dispatch_get_main_queue(), ^{
    PKInputController *target = owner;
    if (target && target->_client->client) target->_controller->refine();
  });
}
- (BOOL)handleEvent:(NSEvent *)event client:(id)client {
  if (!event) {
    // macOS IMK can pass a nil event (FB11472618); commit and fall through safely.
    [self commitComposition:client];
    return NO;
  }
  return [self runProtected:"handleEvent"
                      block:^BOOL {
                        if (client) gFocused = self;
                        self->_client->setClient(client);
                        [self syncContextPolicy:client];
                        if (event.type == NSEventTypeFlagsChanged) {
                          [self handleFlagsChanged:event];
                          return NO;
                        }
                        if (event.type != NSEventTypeKeyDown) return NO;
                        NSEventModifierFlags held =
                            event.modifierFlags &
                            (NSEventModifierFlagControl | NSEventModifierFlagOption | NSEventModifierFlagShift | NSEventModifierFlagCommand);
                        if (event.keyCode == kVK_ANSI_F && held == (NSEventModifierFlagControl | NSEventModifierFlagShift) &&
                            SharedEnvironment().settings->flag(ProjectKey::Setting::kSimplified) &&
                            SharedEnvironment().settings->flag(ProjectKey::Setting::kSimplifiedToggle)) {
                          self->_controller->toggleSimplified();
                          return YES;
                        }
                        if (event.keyCode == kVK_Tab) {
                          if (TabEventTap::Shared().consumeLeakedTabIfDuplicate(event.timestamp)) {
                            if (NSBundle.mainBundle.bundleIdentifier) {
                              os_log(TabLog(), "tab leaked into handleEvent deduped=1 ts=%{public}.6f", event.timestamp);
                            }
                            return YES;
                          }
                          BOOL handled = self->_controller->handleKey(KeyEventFrom(event));
                          if (NSBundle.mainBundle.bundleIdentifier) {
                            os_log(TabLog(),
                                   "tab handleEvent shift=%{public}d handled=%{public}d composing=%{public}d english=%{public}d",
                                   (event.modifierFlags & NSEventModifierFlagShift) != 0 ? 1 : 0, handled ? 1 : 0,
                                   self->_controller->isComposing() ? 1 : 0, self->_controller->englishMode() ? 1 : 0);
                          }
                          [self refineAfterKey];
                          return handled;
                        }
                        BOOL taken = self->_controller->handleKey(KeyEventFrom(event));
                        [self refineAfterKey];
                        return taken;
                      }];
}

// A step of dictation (Client::dictate). While recording, the context that has the focus (or else the
// one it started in) gets the microphone's level to draw, about 30 times a second, and what was said
// goes to it.
- (BOOL)dictate:(ProjectKey::DictationStep)step {
  Dictation &dictation = Dictation::Shared();
  switch (step) {
    case ProjectKey::DictationStep::kRecord:
      if (!dictation.record()) return NO;
      gDictating = self;
      [gDictationTimer invalidate];
      gDictationTimer = [NSTimer scheduledTimerWithTimeInterval:1.0 / 30
                                                        repeats:YES
                                                          block:^(NSTimer *) {
                                                            PKInputController *target = gFocused ?: gDictating;
                                                            if (target) target->_controller->dictationTick(Dictation::Shared().level());
                                                          }];
      return YES;
    case ProjectKey::DictationStep::kTranscribe:
      [gDictationTimer invalidate];
      gDictationTimer = nil;
      dictation.transcribe(ProjectKey::DictationWords(SharedEnvironment()), [](const std::string &text) {
        PKInputController *target = gFocused ?: gDictating;
        if (target) {
          [target syncContextPolicy:target->_client->client];
          target->_controller->insertDictation(text);
        } else {
          SharedEnvironment().dictation = {};  // no context of Project Key's to type it in
          [PKModeIndicator.shared hideDictation];
        }
      });
      return YES;
    case ProjectKey::DictationStep::kCancel:
      [gDictationTimer invalidate];
      gDictationTimer = nil;
      dictation.cancel();
      return YES;
  }
  return NO;
}

@end

id<PKModels> PKInputMethodModels(void) {
  return [[PKEngineModels alloc] init];
}

void PKStartTabInterceptService(void) {
  TabEventTap::Shared().startObservers();
}

BOOL PKTabEventTapActive(void) {
  return TabEventTap::Shared().isActive();
}

void PKShowSettings(void) {
  [PKSettingsWindow showWithClearChoices:^{
    ProjectKey::ClearChoices(SharedEnvironment());
  } models:PKInputMethodModels()];
}
