#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#import <IOKit/hidsystem/IOHIDLib.h>
#import <IOKit/hidsystem/IOHIDParameter.h>
#import <InputMethodKit/InputMethodKit.h>
#import <os/log.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>

#import "CandidatePanel.h"
#import "Hotkey.h"
#import "OnScreenKeyboardPanel.h"
#import "SettingsWindow.h"
#include <crt_externs.h>
#include <fcntl.h>
#include <malloc/malloc.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef PROJECTKEY_ADVANCED_MODEL
#include "speech/DictationPreview.h"
#include "speech/Microphone.h"
#include "speech/SpeechProtocol.h"
#endif
#include "controller/Controller.h"
#include "controller/InPlaceReview.h"
#include "DiagLog.h"
#include "SecureInputRecovery.h"
#include "common/CaretTracker.h"
#include "common/InputMenu.h"
#include "common/InterfaceMessages.h"
#include "model/Models.h"

using ProjectKey::Key;

@interface PKInputController : IMKInputController
- (void)refreshPanelAnchor:(NSUInteger)revision;
- (void)retakeTypedKeys;
- (void)flushPendingDirectCommitForGeneration:(uint64_t)generation;
- (void)clickCandidateRow:(NSInteger)row index:(NSInteger)index;  // row -1: the chevron
- (void)clickSymbolKind:(NSInteger)kind index:(NSInteger)index;
- (BOOL)scrollCandidates:(NSInteger)rows;
- (BOOL)dictate:(ProjectKey::DictationStep)step;
- (BOOL)willInterceptTabWithShift:(BOOL)shift;
- (BOOL)handleInterceptedTabWithShift:(BOOL)shift;
- (BOOL)syncCapsLockUnlessComposing;
#ifdef PROJECTKEY_TEST
+ (void)setCapsLockClearHook:(BOOL (^)(void))hook;
+ (void)setCapsLockQueryHook:(BOOL (^)(void))hook;
+ (void)setSecureInputOverrideForTest:(int)overrideState;
+ (void)setEventCapsLockOverrideForTest:(int)overrideState;
#endif
- (void)toggleOnScreenKeyboard:(id)sender;
- (void)handleOnScreenKeyboardTap:(const ProjectKey::OskTapResult &)tap;
@end

// Dictation and TabEventTap track whichever IMK controller currently holds focus.
static __weak PKInputController *gFocused, *gDictating;
static NSTimer *gDictationTimer;
// A key tapped on the on-screen keyboard while another input source was selected: Project Key is
// selected for it, and the controller that activates next types it.
static std::optional<ProjectKey::OskTapResult> gPendingTap;
static NSTimeInterval gPendingTapAt;
static int gPendingTapLayout;  // the keyboard layout its key is in

namespace {

using Recovery = ProjectKey::SecureInputRecovery;

Recovery::Source CurrentInputSource() {
  TISInputSourceRef source = TISCopyCurrentKeyboardInputSource();
  if (!source) return Recovery::Source::Other;
  NSString *bundle = (__bridge NSString *)TISGetInputSourceProperty(source, kTISPropertyBundleID);
  NSString *identifier = (__bridge NSString *)TISGetInputSourceProperty(source, kTISPropertyInputSourceID);
  CFRelease(source);
  if ([bundle isEqualToString:PKInputMethodBundleID]) return Recovery::Source::ProjectKey;
  return [identifier isEqualToString:@"com.apple.keylayout.ABC"] ? Recovery::Source::ABC : Recovery::Source::Other;
}

void SelectInputMethod() {
  NSDictionary *filter = @{(__bridge NSString *)kTISPropertyBundleID : PKInputMethodBundleID};
  NSArray *sources = CFBridgingRelease(TISCreateInputSourceList((__bridge CFDictionaryRef)filter, false));
  for (id source in sources) {
    TISInputSourceRef ref = (__bridge TISInputSourceRef)source;
    CFBooleanRef selectable = (CFBooleanRef)TISGetInputSourceProperty(ref, kTISPropertyInputSourceIsSelectCapable);
    if (!selectable || !CFBooleanGetValue(selectable)) continue;
    OSStatus status = TISSelectInputSource(ref);
    if (status != noErr) {
      NSLog(@"Project Key: cannot select the input source: %d", (int)status);
      return;
    }
    // Selected from the sandbox, the source shows in the menu while the app in front goes on typing with the old one
    // until it next becomes active. So Project Key takes its place for a moment. A key panel alone does not do.
    NSRunningApplication *front = NSWorkspace.sharedWorkspace.frontmostApplication;
    [NSApp activateIgnoringOtherApps:YES];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ [front activateWithOptions:0]; });
    return;
  }
}

// Sandboxed senders can only post distributed notifications with nil userInfo.
void PostSettingsReply(NSString *name, NSDictionary *info) {
  NSData *data = [NSJSONSerialization dataWithJSONObject:info options:0 error:nil];
  if (!data) return;
  NSString *payload = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
  [NSDistributedNotificationCenter.defaultCenter postNotificationName:name object:payload userInfo:nil deliverImmediately:YES];
}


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
  content.labels = String(panel.labels);
  content.selection = panel.selection;
  content.pageLabel = OptionalString(panel.pageLabel);
  content.expanded = panel.expanded;
  content.gridAligned = panel.gridAligned;
  content.excluding = panel.excluding;
  content.vertical = panel.vertical;
  content.transient = panel.transient;
  if (panel.symbolKeyboard) {
    const auto &sk = *panel.symbolKeyboard;
    NSMutableArray<NSString *> *tabs = [NSMutableArray arrayWithCapacity:sk.tabs.size()];
    for (const std::string &tab : sk.tabs) [tabs addObject:String(tab)];
    content.symbolTabs = tabs;
    content.symbolActiveTab = sk.activeTab;
    NSMutableArray<NSString *> *keys = [NSMutableArray arrayWithCapacity:ProjectKey::kSymbolSlotCount];
    for (const std::string &sym : sk.symbols) [keys addObject:String(sym)];
    content.symbolKeys = keys;
    content.symbolSelectedSlot = sk.selectedSlot;
    content.symbolPinned = sk.pinned;
  }
  return content;
}

// Settings in NSUserDefaults, under the names Settings::Name gives.
ProjectKey::HotkeyBinding ReadHotkeyBinding(NSString *keyCodeKey, NSString *modifiersKey, uint16_t defaultKeyCode,
                                            NSEventModifierFlags defaultModifiers) {
  NSUserDefaults *defaults = PKDefaults();
  NSNumber *code = [defaults objectForKey:keyCodeKey];
  NSNumber *mods = [defaults objectForKey:modifiersKey];
  return {
      code ? static_cast<uint16_t>(code.unsignedShortValue) : defaultKeyCode,
      mods ? static_cast<NSEventModifierFlags>(mods.unsignedIntegerValue) : defaultModifiers,
  };
}

ProjectKey::HotkeyBinding DictationHotkey() {
  return ReadHotkeyBinding(PKDictationKeyCodeKey, PKDictationModifiersKey, kVK_RightOption, 0);
}

ProjectKey::HotkeyBinding SimplifiedHotkey() {
  return ReadHotkeyBinding(PKSimplifiedKeyCodeKey, PKSimplifiedModifiersKey, kVK_ANSI_F,
                           NSEventModifierFlagControl | NSEventModifierFlagShift);
}

ProjectKey::HotkeyBinding OcrHotkey() {
  return ReadHotkeyBinding(PKOcrKeyCodeKey, PKOcrModifiersKey, kVK_ANSI_2,
                           NSEventModifierFlagOption | NSEventModifierFlagShift);
}

void LaunchOcrHelper();
void InsertOcrTextIfFocused(NSString *text, PKInputController *origin, uint64_t generation);

std::atomic<uint64_t> gOcrGeneration{0};

bool ReadAllOcrFd(int fd, void *data, size_t bytes) {
  auto *p = static_cast<uint8_t *>(data);
  while (bytes > 0) {
    ssize_t n = read(fd, p, bytes);
    if (n < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    if (n == 0) return false;
    p += n;
    bytes -= static_cast<size_t>(n);
  }
  return true;
}

void LaunchOcrHelper() {
  if (![PKDefaults() boolForKey:PKOcrKey] || IsSecureEventInputEnabled()) return;
  NSURL *helperURL = [NSBundle.mainBundle.bundleURL URLByAppendingPathComponent:@"Contents/Helpers/ProjectKeyOCR"];
  if (!helperURL || access(helperURL.fileSystemRepresentation, X_OK) != 0) return;

  PKInputController *__weak origin = gFocused;
  uint64_t generation = ++gOcrGeneration;

  NSTask *task = [[NSTask alloc] init];
  task.executableURL = helperURL;
  NSPipe *outPipe = [NSPipe pipe];
  task.standardOutput = outPipe;
  NSError *error = nil;
  if (![task launchAndReturnError:&error]) return;

  NSFileHandle *reader = outPipe.fileHandleForReading;
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    int fd = reader.fileDescriptor;
    uint8_t hdr[4]{};
    while (ReadAllOcrFd(fd, hdr, sizeof(hdr))) {
      uint32_t len = static_cast<uint32_t>(hdr[0]) | (static_cast<uint32_t>(hdr[1]) << 8) |
                     (static_cast<uint32_t>(hdr[2]) << 16) | (static_cast<uint32_t>(hdr[3]) << 24);
      if (len == 0 || len > (1u << 20)) break;
      std::string payload(len, '\0');
      if (!ReadAllOcrFd(fd, payload.data(), len)) break;
      NSString *text = [[NSString alloc] initWithBytes:payload.data() length:len encoding:NSUTF8StringEncoding];
      if (text.length > 0) {
        dispatch_async(dispatch_get_main_queue(), ^{
          InsertOcrTextIfFocused(text, origin, generation);
        });
      }
    }
    [reader closeFile];
    [task waitUntilExit];
  });
}

// Global Carbon hotkey for custom OCR shortcut (works even when no text field is focused).
class OcrGlobalHotkey {
 public:
  static OcrGlobalHotkey &Shared() {
    static OcrGlobalHotkey *instance = new OcrGlobalHotkey();
    return *instance;
  }

  void sync(bool enabled) {
    paused_ = false;
    unregister();
    if (!enabled || !NSBundle.mainBundle.bundleIdentifier) return;
    ensureHandler();
    ProjectKey::HotkeyBinding binding = OcrHotkey();
    UInt32 carbonMods = 0;
    if (binding.modifiers & NSEventModifierFlagCommand) carbonMods |= cmdKey;
    if (binding.modifiers & NSEventModifierFlagOption) carbonMods |= optionKey;
    if (binding.modifiers & NSEventModifierFlagControl) carbonMods |= controlKey;
    if (binding.modifiers & NSEventModifierFlagShift) carbonMods |= shiftKey;
    EventHotKeyID keyId = {'PKOC', 1};
    RegisterEventHotKey(static_cast<UInt32>(binding.keyCode), carbonMods, keyId, GetApplicationEventTarget(), 0, &hotKeyRef_);
  }

  void pause() {
    paused_ = true;
    unregister();
  }

  bool isPaused() const { return paused_; }

 private:
  void ensureHandler() {
    if (handlerRef_) return;
    EventTypeSpec spec = {kEventClassKeyboard, kEventHotKeyPressed};
    InstallApplicationEventHandler(&HandleHotKey, 1, &spec, nullptr, &handlerRef_);
  }

  void unregister() {
    if (hotKeyRef_) {
      UnregisterEventHotKey(hotKeyRef_);
      hotKeyRef_ = nullptr;
    }
  }

  static OSStatus HandleHotKey(EventHandlerCallRef, EventRef event, void *) {
    EventHotKeyID keyId{};
    if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, nullptr, sizeof(keyId), nullptr, &keyId) == noErr &&
        keyId.signature == 'PKOC' && keyId.id == 1) {
      dispatch_async(dispatch_get_main_queue(), ^{
        LaunchOcrHelper();
      });
    }
    return noErr;
  }

  bool paused_ = false;
  EventHotKeyRef hotKeyRef_ = nullptr;
  EventHandlerRef handlerRef_ = nullptr;
};

ProjectKey::HotkeyBinding EmojiHotkey() {
  return ReadHotkeyBinding(PKEmojiKeyCodeKey, PKEmojiModifiersKey, kVK_ANSI_Grave, NSEventModifierFlagShift);
}

class DefaultsSettings : public ProjectKey::Settings {
 public:
  std::optional<int> stored(ProjectKey::Setting setting) const override {
    NSString *name = @(Name(setting));
    if (![PKDefaults() objectForKey:name]) return std::nullopt;
    int value = static_cast<int>([PKDefaults() integerForKey:name]);
    if (setting == ProjectKey::Setting::kEmojiList && value != 0 && !ProjectKey::IsDefaultEmojiHotkey(EmojiHotkey())) {
      return 0;  // custom EmojiKey: ~ types ～ as normal punctuation
    }
    return value;
  }
  void set(ProjectKey::Setting setting, int value) override {
    [PKDefaults() setInteger:value forKey:@(Name(setting))];
  }
  std::string customSelectionKeys() const override {
    NSString *keys = [PKDefaults() stringForKey:@(ProjectKey::kCustomSelectionKeys)];
    return keys ? keys.UTF8String : "";
  }
};

// A speech model the settings window downloads, beside the models: in SpeechFolder's folder (core/engine/controller/Controller.h).
NSURL *DownloadedSpeech(NSString *folder) {
  return [PKSupportDirectory() URLByAppendingPathComponent:folder isDirectory:YES];
}

#ifdef PROJECTKEY_ADVANCED_MODEL
constexpr bool kDictates = true;
#else
constexpr bool kDictates = false;
#endif

ProjectKey::Environment &SharedEnvironment();

void SyncOnScreenKeyboardLayout() {
  [PKOnScreenKeyboard.shared useLayout:ProjectKey::KeyboardLayoutInUse(SharedEnvironment())];
}

// Dictation (Setting::kDictation): the microphone records on the main thread while DictationKey is
// held, and the on-demand helper (Contents/Helpers/ProjectKeySpeech) transcribes on a serial queue
// of its own, handing what was said back on the main thread. Built without llama.cpp, there is
// never a helper, and the right ⌥ stays an ordinary modifier.
class Dictation {
 public:
  static Dictation &Shared() {
    static Dictation *dictation = new Dictation();
    return *dictation;
  }
  // What a recording started now listens with. The main thread, as are the methods below.
  ProjectKey::SpeechChoice choose() const { return ProjectKey::ChooseSpeechModel(SharedEnvironment(), downloaded_[0], downloaded_[1]); }
  // Finds the downloads again and stops the helper, which the next recording starts anew: for the newest
  // download, or none while dictation is off, so all model memory returns to the OS. The model of the mode
  // typed in now starts loading at once.
  void reload() {
    for (int model : {0, 1}) {
      downloaded_[model] = !ProjectKey::NewestDownload(DownloadedSpeech(@(ProjectKey::SpeechFolder(model))).fileSystemRepresentation).empty();
    }
#ifdef PROJECTKEY_ADVANCED_MODEL
    int warm = on_ ? choose().model : -1;
    dispatch_async(queue_, ^{
      stopHelper();
      failed_ = {};
      if (warm >= 0) load(warm);
    });
#endif
  }
  // As dictation (Setting::kDictation) is turned on or off: a model takes about 1 GB, so the
  // speech helper runs only while dictation is on, one model at a time.
  void turn(bool on) {
    if (on == on_) return;
    on_ = on;
    reload();
  }
  void sync(bool on) {
    on_ = on;
    reload();
  }
  // From the microphone the settings chose (PKMicrophoneKey), or the default; NO when it cannot be
  // opened, the user has not allowed it, or no model is downloaded for the mode. The model loads while it records.
  bool record() {
#ifdef PROJECTKEY_ADVANCED_MODEL
    NSString *name = [PKDefaults() stringForKey:PKMicrophoneKey];
    recording_ = choose();
    if (recording_.model < 0 || !microphone_.start(ProjectKey::kSpeechSampleRate, name ? name.UTF8String : "")) return false;
    preview_ = {};
    int model = recording_.model;
    if (on_) dispatch_async(queue_, ^{ load(model); });
    return true;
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
  // What was said; nullopt when no model could load to transcribe it.
  using Answer = std::function<void(const std::optional<std::string> &)>;
  // Stops recording and transcribes what was recorded.
  void transcribe(Answer answer) {
    generation_++;  // a preview under way is dropped
#ifdef PROJECTKEY_ADVANCED_MODEL
    ask(microphone_.stop(), std::move(answer));
#endif
  }
  // While recording: has what was said since the last answer transcribed, and answers with all that was said so far.
  // Nothing while an answer is awaited, or without anything new (DictationPreview).
  void preview(std::function<void(const std::string &)> answer) {
#ifdef PROJECTKEY_ADVANCED_MODEL
    std::vector<float> samples = preview_.next(microphone_);
    if (samples.empty()) return;
    ask(std::move(samples), [this, answer = std::move(answer)](const std::optional<std::string> &text) {
      answer(preview_.said(text.value_or("")));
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
#ifdef PROJECTKEY_ADVANCED_MODEL
  // Transcribes samples on the queue, biased toward the user's words.
  void ask(std::vector<float> recorded, Answer answer) {
    auto job = std::make_shared<std::tuple<std::vector<float>, std::vector<std::string>, Answer>>(
        std::move(recorded), ProjectKey::DictationWords(SharedEnvironment()), std::move(answer));
    unsigned generation = generation_;
    ProjectKey::SpeechChoice choice = recording_;
    bool on = on_;
    waiting_++;
    dispatch_async(queue_, ^{
      waiting_--;
      std::optional<std::string> text;
      const auto &samples = std::get<0>(*job);
      if (!on) {
        text.emplace();  // dictation turned off since it recorded: nothing heard, not a load failure
      } else if (choice.model >= 0 && (load(choice.model) || (choice.fallback >= 0 && load(choice.fallback)))) {
        text.emplace();
        if (!samples.empty() && !ProjectKey::SpeechIPC::Ask(toHelper_, fromHelper_, samples, std::get<1>(*job), *text, owed_,
                                                            [this] { return waiting_ > 0; })) {
          NSLog(@"Project Key: speech helper exited unexpectedly");
          stopHelper();  // this recording is lost, and the next starts another
          text->clear();
        }
      }
      dispatch_async(dispatch_get_main_queue(), ^{
        if (generation == generation_) std::get<2>(*job)(text);  // unless cancelled since
      });
    });
  }
  void stopHelper() {
    if (toHelper_ >= 0) {
      close(toHelper_);
      toHelper_ = -1;
    }
    if (fromHelper_ >= 0) {
      close(fromHelper_);
      fromHelper_ = -1;
    }
    helperModel_ = -1;
    owed_ = false;
    if (helperPid_ > 0) {
      pid_t pid = helperPid_;
      helperPid_ = -1;
      int status = 0;
      for (int i = 0; i < 20; i++) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid || r < 0) return;
        usleep(10000);
      }
      kill(pid, SIGTERM);
      for (int i = 0; i < 20; i++) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid || r < 0) return;
        usleep(10000);
      }
      kill(pid, SIGKILL);
      waitpid(pid, &status, 0);
    }
  }

  // Whether the helper runs the newest download of model, started in place of another's; a model that
  // failed to load is tried again only after reload. The queue only.
  bool load(int model) {
    if (helperModel_ == model) return true;
    if (failed_[model]) return false;
    stopHelper();
    failed_[model] = true;
    std::filesystem::path folder = DownloadedSpeech(@(ProjectKey::SpeechFolder(model))).fileSystemRepresentation;
    std::filesystem::path dir = ProjectKey::NewestDownload(folder);
    if (dir.empty()) return false;
    NSURL *helperURL = [NSBundle.mainBundle.bundleURL URLByAppendingPathComponent:@"Contents/Helpers/ProjectKeySpeech"];
    std::string helperPath = helperURL.fileSystemRepresentation ?: "";
    if (helperPath.empty() || access(helperPath.c_str(), X_OK) != 0) {
      NSLog(@"Project Key: missing speech helper at %s", helperPath.c_str());
      return false;
    }
    int inPipe[2] = {-1, -1};
    int outPipe[2] = {-1, -1};
    if (pipe(inPipe) != 0) return false;
    if (pipe(outPipe) != 0) {
      close(inPipe[0]);
      close(inPipe[1]);
      return false;
    }
    fcntl(inPipe[0], F_SETFD, FD_CLOEXEC);
    fcntl(inPipe[1], F_SETFD, FD_CLOEXEC);
    fcntl(outPipe[0], F_SETFD, FD_CLOEXEC);
    fcntl(outPipe[1], F_SETFD, FD_CLOEXEC);
#ifdef F_SETNOSIGPIPE
    fcntl(inPipe[1], F_SETNOSIGPIPE, 1);
#endif

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, inPipe[0], STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&actions, outPipe[1], STDOUT_FILENO);

    int threads = std::clamp(static_cast<int>(NSProcessInfo.processInfo.activeProcessorCount) - 1, 1, 8);
    std::string dirArg = dir.string();
    std::string threadsArg = std::to_string(threads);
    char *argv[] = {const_cast<char *>(helperPath.c_str()), const_cast<char *>(dirArg.c_str()),
                    const_cast<char *>(threadsArg.c_str()), nullptr};
    pid_t pid = -1;
    int rc = posix_spawn(&pid, helperPath.c_str(), &actions, nullptr, argv, *_NSGetEnviron());
    posix_spawn_file_actions_destroy(&actions);
    close(inPipe[0]);
    close(outPipe[1]);
    if (rc != 0) {
      close(inPipe[1]);
      close(outPipe[0]);
      NSLog(@"Project Key: cannot spawn %s (%d)", helperPath.c_str(), rc);
      return false;
    }

    helperPid_ = pid;
    toHelper_ = inPipe[1];
    fromHelper_ = outPipe[0];

    int32_t rate = 0;
    if (!ProjectKey::SpeechIPC::ReadI32(fromHelper_, rate) || rate != ProjectKey::kSpeechSampleRate) {
      NSLog(@"Project Key: cannot load the speech model in %s", dir.c_str());
      stopHelper();
      return false;
    }
    std::error_code error;
    // Only older YYYY-MM-DD downloads: never delete dotfiles or user files in the folder.
    for (const auto &entry : std::filesystem::directory_iterator(folder, error)) {
      std::string name = entry.path().filename().string();
      bool isDateDir = name.size() == 10 && name[4] == '-' && name[7] == '-' &&
                       std::all_of(name.begin(), name.end(), [](char c) { return c == '-' || (c >= '0' && c <= '9'); });
      if (isDateDir && name < dir.filename().string()) std::filesystem::remove_all(entry.path(), error);
    }
    failed_[model] = false;
    helperModel_ = model;
    return true;
  }
#endif

  dispatch_queue_t queue_ = dispatch_queue_create("org.projectkey.inputmethod.speech", DISPATCH_QUEUE_SERIAL);
  bool on_ = false;  // main thread, as are the two below
  bool downloaded_[2] = {};
  unsigned generation_ = 0;  // a cancel, or the end of the recording, drops the answers asked for before it
#ifdef PROJECTKEY_ADVANCED_MODEL
  ProjectKey::Microphone microphone_;  // main thread, as are the two below
  ProjectKey::SpeechChoice recording_;
  ProjectKey::DictationPreview preview_;
  std::atomic<int> waiting_{0};        // the asks on the queue that have not started
  pid_t helperPid_ = -1;               // only the queue touches the helper process and pipes, and the three below
  int toHelper_ = -1;
  int fromHelper_ = -1;
  int helperModel_ = -1;  // what helperPid_ runs
  bool owed_ = false;     // it has yet to answer an ask that gave way to the next (SpeechIPC::Ask)
  std::array<bool, 2> failed_{};
#endif
};

bool LoadBundledModels(ProjectKey::Environment &env) {
  const char *support = NSBundle.mainBundle.bundleIdentifier ? PKSupportDirectory().fileSystemRepresentation : "";
  return ProjectKey::UseNewestModels(env, NSBundle.mainBundle.resourcePath.fileSystemRepresentation, {}, support ?: "");
}

// The release the background check found newer than this one, offered in the input menu; nil for none.
NSString *gNewerRelease;

void CheckForUpdate() {
  if (![PKDefaults() boolForKey:PKCheckForUpdatesKey]) return;
  PKCheckRelease(^(NSString *version, NSString *, NSNumber *) {
    if (version) gNewerRelease = version.length ? version : nil;
  });
}

bool SystemCapsLockOn() {
  io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(kIOHIDSystemClass));
  if (!service) return false;
  io_connect_t connect;
  kern_return_t result = IOServiceOpen(service, mach_task_self(), kIOHIDParamConnectType, &connect);
  IOObjectRelease(service);
  if (result != KERN_SUCCESS) return false;
  bool current = false;
  result = IOHIDGetModifierLockState(connect, kIOHIDCapsLockState, &current);
  IOServiceClose(connect);
  return result == KERN_SUCCESS && current;
}

// Turns Caps Lock off if it is currently on; returns true only when it actually changed the lock from on to off.
bool ClearSystemCapsLock() {
  io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(kIOHIDSystemClass));
  if (!service) return false;
  io_connect_t connect;
  kern_return_t result = IOServiceOpen(service, mach_task_self(), kIOHIDParamConnectType, &connect);
  IOObjectRelease(service);
  if (result != KERN_SUCCESS) return false;
  bool current = false;
  result = IOHIDGetModifierLockState(connect, kIOHIDCapsLockState, &current);
  bool changed = false;
  if (result == KERN_SUCCESS && current) {
    result = IOHIDSetModifierLockState(connect, kIOHIDCapsLockState, false);
    changed = (result == KERN_SUCCESS);
  }
  IOServiceClose(connect);
  return changed;
}

#ifdef PROJECTKEY_TEST
BOOL (^gClearCapsLockHook)(void) = nil;  // IMKControllerTest installs a fake hardware lock
BOOL (^gQueryCapsLockHook)(void) = nil;  // IMKControllerTest queries the fake hardware lock
int gSecureInputOverrideForTest = -1;    // -1: real IsSecureEventInputEnabled(), 0: NO, 1: YES
int gEventCapsLockOverrideForTest = -1;  // -1: real [NSEvent modifierFlags], 0: NO, 1: YES
#endif
bool gCapsLockClearedToOff = false;      // we turned Caps Lock off: the incoming lock=0 flagsChanged is that echo
bool gCapsLockStale = false;             // left English mode and have not yet cleared a lock left on by Caps Lock

bool IsSecureInputActive() {
#ifdef PROJECTKEY_TEST
  if (gSecureInputOverrideForTest >= 0) return gSecureInputOverrideForTest != 0;
#endif
  return IsSecureEventInputEnabled();
}

bool IsCapsLockOn() {
#ifdef PROJECTKEY_TEST
  if (gQueryCapsLockHook) return gQueryCapsLockHook();
#endif
  if (!NSBundle.mainBundle.bundleIdentifier) return false;
  return SystemCapsLockOn();
}

bool EventCapsLockOn() {
#ifdef PROJECTKEY_TEST
  if (gEventCapsLockOverrideForTest >= 0) return gEventCapsLockOverrideForTest != 0;
#endif
  return ([NSEvent modifierFlags] & NSEventModifierFlagCapsLock) != 0;
}

bool ClearCapsLockIfOn() {
#ifdef PROJECTKEY_TEST
  if (gClearCapsLockHook) return gClearCapsLockHook();
#endif
  if (!NSBundle.mainBundle.bundleIdentifier) return false;
  return ClearSystemCapsLock();
}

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
    bool want = [PKDefaults() boolForKey:PKTabInterceptKey];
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
    PostSettingsReply(PKTabPermissionStatusNotification, info);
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

// The microphones this process records from (Microphone.h), for the settings app's 麥克風.
static void PublishMicrophones() {
  NSMutableArray<NSString *> *names = [NSMutableArray array];
#ifdef PROJECTKEY_ADVANCED_MODEL
  for (const std::string &name : ProjectKey::Microphone::Names()) [names addObject:@(name.c_str())];
#endif
  PostSettingsReply(PKMicrophonesNotification, @{@"names" : names});
}

// Composers keep the model pages they read between compositions (FileReads::kComposersKeepPages); they go
// back a while after the last key, and when the system runs short of memory.
constexpr int64_t kReleasePagesAfterIdle = ProjectKey::kIdleReleaseSeconds * NSEC_PER_SEC;
static dispatch_source_t gIdlePages, gMemoryPressure;

static void ReleasePagesWhenIdle() {
  dispatch_source_set_timer(gIdlePages, dispatch_time(DISPATCH_TIME_NOW, kReleasePagesAfterIdle), DISPATCH_TIME_FOREVER, 5 * NSEC_PER_SEC);
}

// Keep file paths detached while the login keychain is unavailable. The
// process-wide environment outlives the request, including a focus change.
void PrepareLearning(ProjectKey::Environment *env, BOOL interactive) {
  PKRequestStorage(interactive, ^(BOOL ready) {
    if (!ready) return;
    NSURL *support = PKSupportDirectory();
    ProjectKey::AttachLearning(*env, support.fileSystemRepresentation);
    env->userPhrasesPath = [support URLByAppendingPathComponent:@"phrases.txt"].fileSystemRepresentation;
    ProjectKey::ReloadUserPhrases(*env);
    ProjectKey::ReloadTextSnippets(*env);
  });
}

// The models, settings and 中/英 switch every input session shares.
ProjectKey::Environment &SharedEnvironment() {
  static ProjectKey::Environment *environment = [] {
    [PKSettingsWindow registerDefaults];
    auto *env = new ProjectKey::Environment();
    static DefaultsSettings settings;
    env->settings = &settings;
    if (!LoadBundledModels(*env)) NSLog(@"Project Key: cannot load data.txt");
    env->userModel = ProjectKey::NewUserModel();
    // What the user typed, learned on this Mac only. Only the installed input method learns:
    // the tests run from a bare executable without a bundle and must not touch the user's file.
    if (NSBundle.mainBundle.bundleIdentifier) {
      env->symbolTablePath = [PKSupportDirectory() URLByAppendingPathComponent:@(ProjectKey::kSymbolKeyboardFile)].fileSystemRepresentation;
      env->personal = std::make_shared<ProjectKey::PersonalModel>();
      env->userChoices = std::make_shared<ProjectKey::UserChoices>();
      PrepareLearning(env, NO);
      // From the settings app. Any app can post these, sandboxed ones too, so the choices are
      // cleared only once personal.txt is gone: removing it takes the user's own file access.
      // personalPath is empty until the keychain is available, but what is in memory must go too.
      // Drop any clear-all token left behind before this input method started.
      PKDiscardClearAllToken();
      NSDistributedNotificationCenter *center = NSDistributedNotificationCenter.defaultCenter;
      [center addObserverForName:PKClearChoicesNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *note) {
        NSURL *personal = [PKSupportDirectory() URLByAppendingPathComponent:@"personal.txt"];
        if (![NSFileManager.defaultManager fileExistsAtPath:personal.path]) {
          ProjectKey::ClearChoices(*env, PKConsumeClearAllToken(note.object));
        }
      }];
      // Any app can post this too, so it never asks for the keychain password.
      [center addObserverForName:PKStorageReadyNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *) {
        if (!env->personalPath.empty()) return;
        PKRetryStorage();
        PrepareLearning(env, NO);
      }];
      [center addObserverForName:PKReloadModelsNotification object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *) {
        ProjectKey::DiagLog::Shared().record(ProjectKey::DiagEvent::kReloadModels);
        if (!LoadBundledModels(*env)) NSLog(@"Project Key: cannot reload models");
        Dictation::Shared().sync(env->settings->flag(ProjectKey::Setting::kDictation));
      }];
      TabEventTap::Shared().startObservers();
    }
    // Only the installed input method updates what is saved; the tests run without a bundle.
    if (NSBundle.mainBundle.bundleIdentifier) {
      ProjectKey::KeepKeyboardLayout(settings);
      ProjectKey::KeepSpeechModel(settings, [](int model) {
        return !ProjectKey::NewestDownload(DownloadedSpeech(@(ProjectKey::SpeechFolder(model))).fileSystemRepresentation).empty();
      });
    }
    env->columnsSpannedBy = [](const std::string &candidate) {
      return static_cast<int>([PKCandidatePanel columnsSpannedBy:String(candidate)]);
    };
    env->tabKeycap = "⇥";
    env->deleteKeycap = "⇧⌫";  // as well as ⌦, which a laptop only has as fn Delete
    env->backspaceKeycap = "⌫";
    env->shiftTabKeycap = "⇧⇥";
    env->appTypesUnhandledKeys = true;
    env->hintWindow = true;
    gIdlePages = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
    dispatch_source_set_event_handler(gIdlePages, ^{ ProjectKey::ReleaseModelPages(*env); });
    dispatch_resume(gIdlePages);  // fires only once ReleasePagesWhenIdle sets it
    gMemoryPressure = dispatch_source_create(DISPATCH_SOURCE_TYPE_MEMORYPRESSURE, 0,
                                             DISPATCH_MEMORYPRESSURE_WARN | DISPATCH_MEMORYPRESSURE_CRITICAL, dispatch_get_main_queue());
    dispatch_source_set_event_handler(gMemoryPressure, ^{ ProjectKey::ReleaseModelPages(*env); });
    dispatch_resume(gMemoryPressure);
    // The sentence reranks run in the background (Controller::refine), each result shown on the main queue.
    // deliver() hands it to its own controller only while that controller lives and the rerank is its newest.
    std::weak_ptr<ProjectKey::RefineCoordinator> refines = env->refines;
    env->refines->setPost([refines] {
      dispatch_async(dispatch_get_main_queue(), ^{
        if (auto coordinator = refines.lock()) coordinator->deliver();
      });
    });
    return env;
  }();
  return *environment;
}

// Never turn Caps Lock on synthetically: doing so emits system-wide Caps Lock events on Shift/Tab/app
// switches (breaking Caps Lock hotkeys and Electron compositions). Only clear a lock left on by a
// physical Caps Lock press when leaving English mode or leaving Project Key, so the next input method
// or password field does not type capitals. Tests without a bundle leave the keyboard alone unless hooked.
void SyncCapsLock(bool leaving) {
  const ProjectKey::Environment &env = SharedEnvironment();
  gCapsLockStale = false;
  if (!ProjectKey::SwitchesMode(*env.settings, ProjectKey::Setting::kCapsLockToggle)) {
    gCapsLockClearedToOff = false;
    return;
  }
  if (!leaving && (IsSecureInputActive() || ProjectKey::EnglishModeActive(env))) return;
  if (ClearCapsLockIfOn()) {
    gCapsLockClearedToOff = true;
  }
}

constexpr NSUInteger kContextLookbackLength = 80;
constexpr CGFloat kDefaultLineHeightRatio = 1.2;
constexpr NSRange kNoReplacementRange = {NSNotFound, 0};
constexpr NSUInteger kChromiumMarkedAttributeCount = 4;
NSString *const kITerm2BundleIdentifier = @"com.googlecode.iterm2";
NSString *const kReplacementRangeAttributeName = @"NSTextInputReplacementRangeAttributeName";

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

// RenderWidgetHostViewCocoa (Chromium, Electron, CEF) exposes a fixed 4-attribute list for marked
// text, distinct from AppKit NSTextView (12 attributes), WebKit WKWebView (7 without
// ReplacementRange), and native terminals. Returns std::nullopt on XPC failure so the caller retries.
std::optional<bool> QueryChromiumMarkedAttributes(id client) {
  if (!client || ![client respondsToSelector:@selector(validAttributesForMarkedText)]) return false;
  @try {
    id raw = [client validAttributesForMarkedText];
    if (![raw isKindOfClass:NSArray.class]) return false;
    NSArray *attrs = (NSArray *)raw;
    if (attrs.count != kChromiumMarkedAttributeCount) return false;
    return [attrs containsObject:NSUnderlineStyleAttributeName] &&
           [attrs containsObject:NSUnderlineColorAttributeName] &&
           [attrs containsObject:NSMarkedClauseSegmentAttributeName] &&
           [attrs containsObject:kReplacementRangeAttributeName];
  } @catch (NSException *exception) {
    NSLog(@"Project Key: validAttributesForMarkedText failed: %@", exception);
    return std::nullopt;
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

NSString *SafeSubstring(id client, NSRange range) {
  @try {
    id raw = [client attributedSubstringFromRange:range];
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

NSString *SafeSubstringBeforeCaret(id client, NSUInteger location) {
  if (!client || location == NSNotFound || location == 0) return nil;
  NSUInteger start = location > kContextLookbackLength ? location - kContextLookbackLength : 0;
  return SafeSubstring(client, NSMakeRange(start, location - start));
}

// iTerm2's offsets are the screen's cells. A range from the blank end of one row into the next comes back
// with too many spaces and as much cut from its end, so read further back only while the end stays the same.
NSString *SafeTerminalTextBeforeCaret(id client, NSUInteger location) {
  if (!client || location == NSNotFound) return nil;
  NSString *text = nil;
  NSUInteger cells = 0, step = 1;
  auto extend = [&] {
    NSUInteger length = cells + step;
    if (length > std::min(location, kContextLookbackLength)) return false;
    NSString *longer = SafeSubstring(client, NSMakeRange(location - length, length));
    if (!longer || (text.length && ![longer hasSuffix:text])) return false;
    text = longer;
    cells = length;
    return true;
  };
  while (extend()) step *= 2;
  while (step /= 2) extend();
  return text;
}

// verticalText: the client writes vertically, where the rect spans the column instead of standing in it.
NSRect SafeLineRect(id client, NSUInteger index = 0, CGFloat *textSize = nullptr, BOOL *failed = nullptr,
                    BOOL *verticalText = nullptr) {
  NSRect rect = NSZeroRect;
  id font = nil;
  BOOL vertical = NO;
  if (failed) *failed = NO;
  if (client) {
    @try {
      id attributes = [client attributesForCharacterIndex:index lineHeightRectangle:&rect];
      if ([attributes isKindOfClass:NSDictionary.class]) {
        font = attributes[NSFontAttributeName];
        // 0 is vertical text, 1 or nothing horizontal.
        NSNumber *orientation = attributes[IMKTextOrientationName];
        vertical = [orientation isKindOfClass:NSNumber.class] && orientation.integerValue == 0;
      }
    } @catch (NSException *exception) {
      NSLog(@"Project Key: attributesForCharacterIndex failed: %@", exception);
      rect = NSZeroRect;
      if (failed) *failed = YES;
    }
  }
  if (textSize) {
    // shortcut: 1.2 is a typical line height for a font size; refine if apps without fonts look off.
    CGFloat line = vertical ? NSWidth(rect) : NSHeight(rect);
    *textSize = [font isKindOfClass:NSFont.class] ? [(NSFont *)font pointSize] : line / kDefaultLineHeightRatio;
  }
  if (verticalText) *verticalText = vertical;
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
  // Chromium keeps an interrupted first symbol as text it never lets IMK read back.
  // With the caret before that symbol, a pure focus change leaves the caret at 0,
  // while a page that rewrites the field moves it to the end.
  bool caretBeforeLoneSymbol = false;
  bool replaceAfterCaret = false;
  // Where the page left a lost composition as plain text, for the key that takes it back.
  NSRange lostMark = kNoReplacementRange;

  void setClient(id nextClient) {
    if (nextClient != client) {
      if (pendingDirectCommit_ && pendingDirectCommit_->client == client) flushPendingDirectCommit();
      clearMarked();
      client = nextClient;
      bundleId = nil;
      hasBundleId = false;
      isChromium_.reset();
    }
  }

  void clearMarked() {
    ++revision_;
    tracker_ = {};
    markedText_ = nil;
    markedLength_ = 0;
    retake_.reset();
    pendingDirectCommit_.reset();
    lastLine_ = sampledLine_ = NSZeroRect;
    verticalText_ = NO;
    orientationQueried_ = false;
    previousCharacter_ = 0;
    panelCaret_ = 0;
    deferredPanel_.reset();
    deferredHint_.reset();
    deferredRetried_ = false;
  }

  // Scopes key-down context for a single NSEventTypeKeyDown dispatch so deferred direct commits
  // know the raw keystroke and never leave stale state if an exception unwinds.
  class KeyDownScope {
   public:
    KeyDownScope(ClientAdapter &adapter, NSEvent *event) : adapter_(adapter) {
      adapter_.inKeyDown_ = true;
      adapter_.flushedInCurrentKeyDown_ = false;
      adapter_.keyDownCharacters_ = event.characters;
      adapter_.keyDownHadControl_ = (event.modifierFlags & NSEventModifierFlagControl) != 0;
    }
    ~KeyDownScope() {
      adapter_.inKeyDown_ = false;
      adapter_.flushedInCurrentKeyDown_ = false;
      adapter_.keyDownCharacters_ = nil;
      adapter_.keyDownHadControl_ = false;
    }
    KeyDownScope(const KeyDownScope &) = delete;
    KeyDownScope &operator=(const KeyDownScope &) = delete;

   private:
    ClientAdapter &adapter_;
  };

  bool hasPendingDirectCommit() const { return pendingDirectCommit_.has_value(); }

  bool flushPendingDirectCommit(std::optional<uint64_t> expectedGeneration = std::nullopt) {
    if (!pendingDirectCommit_) return false;
    if (expectedGeneration && pendingDirectCommit_->generation != *expectedGeneration) return false;
    PendingDirectCommit pending = *std::exchange(pendingDirectCommit_, std::nullopt);
    if (pending.client != client) return false;
    if (inKeyDown_) flushedInCurrentKeyDown_ = true;
    clearMarked();
    if (!pending.client || !pending.text.length) return false;
    @try {
      [pending.client insertText:pending.text replacementRange:kNoReplacementRange];
    } @catch (NSException *exception) {
      NSLog(@"Project Key: deferred insertText failed: %@", exception);
    }
    return true;
  }

  // An unreadable identifier is not kept, so the next event can recover from a transient XPC failure.
  void cacheBundleId(NSString *resolved) {
    bundleId = resolved.length ? resolved : nil;
    hasBundleId = bundleId != nil;
  }

  void insertText(const std::string &text) override {
    if (!client) {
      clearMarked();
      return;
    }
    NSString *nsText = String(text);
    // Coalesce a second insertText: in the same keyDown with an earlier deferred single char
    // (e.g. CJK spacing + character) into one synchronous >=2-char insertText:, which already
    // takes Chromium's VKEY_PROCESSKEY + ImeCommitText path.
    if (inKeyDown_ && pendingDirectCommit_ && pendingDirectCommit_->client == client && nsText.length) {
      NSString *combined = [pendingDirectCommit_->text stringByAppendingString:nsText];
      pendingDirectCommit_.reset();
      flushedInCurrentKeyDown_ = true;
      clearMarked();
      @try {
        [client insertText:combined replacementRange:lostMark];
      } @catch (NSException *exception) {
        NSLog(@"Project Key: insertText failed: %@", exception);
      }
      return;
    }
    if (nsText.length && shouldDeferDirectCommit(nsText)) {
      deferDirectCommit(nsText);
      return;
    }
    if (pendingDirectCommit_) flushPendingDirectCommit();
    clearMarked();
    @try {
      if (!nsText.length) {
        // Ending a pending-reading-only composition with setMarkedText:@"" avoids leaving stale
        // marked-text state in AppKit/SwiftUI/launcher fields that mishandle empty insertText:.
        [client setMarkedText:@"" selectionRange:NSMakeRange(0, 0) replacementRange:lostMark];
        return;
      }
      [client insertText:nsText replacementRange:lostMark];
    } @catch (NSException *exception) {
      NSLog(@"Project Key: insertText failed: %@", exception);
    }
  }

  void setComposition(const ProjectKey::Composition &composition) override {
    if (!client) return;
    if (pendingDirectCommit_) flushPendingDirectCommit();
    retake_.reset();
    NSString *text = String(composition.text);
    // The marked text replaces a converted word or an interrupted reading. Apps
    // honor a replacement range there more widely than an empty insertText.
    NSRange replacing = lostMark;
    if (composition.replaceBefore) {
      NSRange selection = SafeSelectedRange(client);
      if (replaceAfterCaret && selection.location != NSNotFound) {
        replacing = NSMakeRange(selection.location, composition.replaceBefore);
      } else if (selection.location != NSNotFound && selection.location >= composition.replaceBefore) {
        replacing = NSMakeRange(selection.location - composition.replaceBefore, composition.replaceBefore);
      }
    }
    @try {
      if (composition.replaceBefore && inITerm2Terminal()) {
        // iTerm2 ignores setMarkedText's replacement range, and insertText's in the alternate screen, but
        // sends inserted text to the terminal as it is. Only typed ASCII is replaced there: one DEL a unit.
        [client insertText:[@"" stringByPaddingToLength:composition.replaceBefore withString:@"\x7f" startingAtIndex:0]
            replacementRange:kNoReplacementRange];
        replacing = kNoReplacementRange;
      }
      const bool retakes = composition.replaceBefore && text.length && replacing.location != NSNotFound && inDiscord();
      if (retakes) retake_ = Retake{std::exchange(replacing, kNoReplacementRange)};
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
      if (caretBeforeLoneSymbol && composition.pendingZhuyin == 1 && text.length == 1 && !markedLength_) caret = 0;
      [client setMarkedText:marked selectionRange:NSMakeRange(caret, 0) replacementRange:replacing];
      if (retakes) {
        retake_->marked = marked;
        retake_->caret = caret;
        __weak PKInputController *owner = controller_;
        dispatch_async(dispatch_get_main_queue(), ^{ [owner retakeTypedKeys]; });
      }
      ++revision_;
      tracker_.edit(composition);
      markedText_ = text;
      markedLength_ = text.length;
      panelCaret_ = std::min<NSUInteger>(composition.panelCaret(), text.length);
      // Some clients only return geometry for a character, not the end position.
      previousCharacter_ = panelCaret_ ? [text rangeOfComposedCharacterSequenceAtIndex:panelCaret_ - 1].location : 0;
    } @catch (NSException *exception) {
      NSLog(@"Project Key: setMarkedText failed: %@", exception);
    }
  }

  // Discord's editor (Slate) deletes from its own caret, not the replacement range, and draws the typed keys
  // again beside the marked text. An empty marked text over one character is a Backspace to it. Chromium
  // keeps only the last marked text set during a key, and lets Tab move the focus without one: the
  // composition is marked during the key, and taken off, the keys deleted and it marked again after it.
  // shortcut: a Backspace for each UTF-16 unit, right for typed keys; go by character to replace other text.
  // Slate editors in browsers and other apps still keep the keys; widen inDiscord() as they turn up.
  void retakeTypedKeys() {
    if (!retake_ || !client) return;
    const Retake retake = *std::exchange(retake_, std::nullopt);
    @try {
      const NSRange none = NSMakeRange(0, 0);
      [client setMarkedText:@"" selectionRange:none replacementRange:kNoReplacementRange];
      for (NSUInteger end = NSMaxRange(retake.typed); end > retake.typed.location; --end) {
        [client setMarkedText:@"" selectionRange:none replacementRange:NSMakeRange(end - 1, 1)];
      }
      [client setMarkedText:retake.marked selectionRange:NSMakeRange(retake.caret, 0) replacementRange:kNoReplacementRange];
    } @catch (NSException *exception) {
      NSLog(@"Project Key: replacing the typed keys failed: %@", exception);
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
    PKCandidatePanel.shared.symbolClicked = ^(NSInteger kind, NSInteger index) {
      [owner clickSymbolKind:kind index:index];
    };
    PKCandidatePanel.shared.scrolled = ^BOOL(NSInteger rows) {
      return [owner scrollCandidates:rows];
    };
    if (PKOnScreenKeyboard.shared.visible) {
      if (panel.symbolKeyboard) {
        [PKOnScreenKeyboard.shared updatePanel:nil];
      } else {
        oskShown_ = panel;
        [PKOnScreenKeyboard.shared updatePanel:Content(panel)];
        [PKCandidatePanel.shared hide];
        [PKCandidatePanel.proof hide];
        return;
      }
    }
    CGFloat textSize = 0;
    // LINE can report a plausible but stale position for index zero during keyDown.
    // Both manual selection and the independent window’s placeholder need the post-layout position.
    const bool opening = markedLength_ && !PKCandidatePanel.shared.visible && !PKCandidatePanel.proof.visible;
    const bool placeholder = markedLength_ && panelCaret_ == 0 &&
                             SharedEnvironment().settings->flag(ProjectKey::Setting::kInputWindow);
    const bool waitForLayout = opening && panelCaret_ == 0 &&
                               (placeholder || !SharedEnvironment().settings->flag(ProjectKey::Setting::kTypingCandidates));
    // VS Code's terminal can move its hidden text field during every keyDown, and in Teams and LINE the
    // list jumped to the screen's corner at index zero (#163). Update the content immediately at the
    // last confirmed position.
    const bool choosing = markedLength_ && !opening && panelCaret_ == 0 && !panel.rows.empty() && panel.selectedRow >= 0;
    NSRect line;
    if (((placeholder && !opening) || choosing) && UsableLineRect(lastLine_)) {
      line = lastLine_;
      textSize = (PKCandidatePanel.proof.visible ? PKCandidatePanel.proof : PKCandidatePanel.shared).content.textSize;
    } else {
      line = waitForLayout ? NSZeroRect : lineRect(&textSize);
    }
    confirmLayout_ = waitForLayout || placeholder || choosing;
    // Electron/Qt apps (e.g. LINE) may finish laying out the marked text only after keyDown returns.
    // Coalesce rapid edits and never move another client's shared windows.
    NSUInteger revision = ++revision_;
    deferredRetried_ = false;
    if (markedLength_) {
      scheduleAnchorRefresh(revision);
    }
    if (opening && !UsableLineRect(line)) {
      deferredPanel_ = panel;
      return;
    }
    deferredPanel_.reset();
    presentPanel(panel, line, textSize);
    flushDeferredHint();
  }

  void refreshPanelAnchor(NSUInteger revision) {
    if (revision != revision_ || !client || !markedLength_) return;
    // The first post-keyDown sample can still belong to the old layout. Do not
    // feed it to the caret tracker or cache it as a fallback for the next sample.
    if (confirmLayout_ && !deferredRetried_) {
      NSRect previous = lastLine_;
      NSRect sample = queryLineRect(nullptr, true);
      if (revision != revision_ || controller_ != gFocused) return;
      lastLine_ = previous;
      deferredRetried_ = true;
      scheduleAnchorRefresh(revision);
      // A repeating key cancels the second check, so a sample the last key also got moves the panel now.
      const bool repeated = UsableLineRect(sample) && NSEqualRects(sample, sampledLine_);
      sampledLine_ = sample;
      if (deferredPanel_ || !repeated) return;
    } else {
      sampledLine_ = NSZeroRect;
    }
    if (deferredPanel_) {
      CGFloat textSize = 0;
      NSRect rect = lineRect(&textSize, true);
      if (revision != revision_ || controller_ != gFocused || !deferredPanel_) return;
      if (!UsableLineRect(rect) && !deferredRetried_) {
        deferredRetried_ = true;
        scheduleAnchorRefresh(revision);
        return;
      }
      auto panel = std::move(*deferredPanel_);
      deferredPanel_.reset();
      deferredRetried_ = false;
      presentPanel(panel, rect, textSize);
      flushDeferredHint();
      return;
    }
    PKCandidatePanel *grid = PKCandidatePanel.shared, *proof = PKCandidatePanel.proof;
    PKCandidatePanel *far = proof.visible ? proof : grid;
    if (!far.visible) return;
    NSRect rect = lineRect(nullptr, true);
    if (revision != revision_ || controller_ != gFocused || !far.visible || !UsableLineRect(rect) ||
        NSEqualRects(rect, far.anchorRect)) return;
    if (proof.visible) [grid show:grid.visible ? grid.content : nil proof:proof.content below:rect];
    else [grid show:grid.content below:rect];
    if (PKCandidatePanel.hint.visible) [PKCandidatePanel.hint show:PKCandidatePanel.hint.content beside:far];
  }

  void hidePanel() override {
    ++revision_;
    sampledLine_ = NSZeroRect;
    deferredPanel_.reset();
    deferredHint_.reset();
    deferredRetried_ = false;
    if (PKOnScreenKeyboard.shared.visible) {
      [PKOnScreenKeyboard.shared updatePanel:nil];
    }
    [PKCandidatePanel.shared hide];
    [PKCandidatePanel.proof hide];
  }

  void showHint(const ProjectKey::PanelContent &hint) override {
    if (PKOnScreenKeyboard.shared.visible) {
      if (!hint.transient) [PKOnScreenKeyboard.shared updatePanel:Content(ProjectKey::OskWithHint(oskShown_, hint))];
      else if (!hint.segments.empty()) showIndicator(hint.segments[0]);
      return;
    }
    if (deferredPanel_) {
      deferredHint_ = hint;
      return;
    }
    shownHint_ = hint;
    PKPanelContent *content = Content(hint);
    // Beside the window furthest from the text: the proof window whenever visible.
    PKCandidatePanel *far = PKCandidatePanel.proof.visible ? PKCandidatePanel.proof : PKCandidatePanel.shared;
    content.textSize = far.content.textSize;
    [PKCandidatePanel.hint show:content beside:far];
  }
  void hideHint() override {
    deferredHint_.reset();
    [PKCandidatePanel.hint hide];
  }

  // The on-screen keyboard was opened over `panel`, which moves into it with the hint beside it.
  void moveToKeyboard(const ProjectKey::PanelContent &panel) {
    oskShown_ = panel;
    const bool hinted = PKCandidatePanel.hint.visible && !shownHint_.transient;
    [PKOnScreenKeyboard.shared updatePanel:Content(hinted ? ProjectKey::OskWithHint(panel, shownHint_) : panel)];
    [PKCandidatePanel.shared hide];
    [PKCandidatePanel.proof hide];
    [PKCandidatePanel.hint hide];
  }

  void showIndicator(const std::string &label) override {
    NSRect line = lineRect();  // reads verticalText_
    [PKModeIndicator.shared show:String(label) below:line verticalText:verticalText_];
    // Only leaving English mode may need to clear a Caps Lock left on by a physical press;
    // wait until after the current action in case Tab is starting a composition in this mode.
    if (!ProjectKey::EnglishModeActive(SharedEnvironment())) {
      gCapsLockStale = true;
      __weak PKInputController *owner = controller_;
      dispatch_async(dispatch_get_main_queue(), ^{ [owner syncCapsLockUnlessComposing]; });
    }
  }

  void showDictation(const ProjectKey::DictationView &view) override {
    if (view.state == ProjectKey::DictationView::kHidden) return [PKModeIndicator.shared hideDictation];
    NSMutableArray<NSNumber *> *levels = [NSMutableArray array];
    for (float bar : view.bars) [levels addObject:@(bar)];
    NSRect line = lineRect();  // reads verticalText_
    [PKModeIndicator.shared showDictationLevels:levels label:String(view.label) below:line verticalText:verticalText_];
  }

  bool dictate(ProjectKey::DictationStep step) override { return [controller_ dictate:step]; }

  void beep() override { NSBeep(); }

  // Terminals show the shell's line but cannot take back what they already sent
  // to it, so English there cannot give way to a composition. iTerm2 can (setComposition).
  // shortcut: a fixed list of terminals; add others as they turn up.
  bool replacesBeforeCaret() const {
    if (!client) return false;
    static NSSet<NSString *> *terminals = [NSSet setWithArray:@[
      @"com.apple.Terminal", @"com.mitchellh.ghostty", @"net.kovidgoyal.kitty",
      @"org.alacritty", @"com.github.wez.wezterm", @"dev.warp.Warp-Stable"
    ]];
    NSString *identifier = clientBundleId();
    return !identifier || ![terminals containsObject:identifier];
  }

  // iTerm2 reports the screen, where a full-screen program can leave the caret away from its text: enough
  // to check typed keys against for Tab, not to space 中英 by or to reconvert 日.
  bool knowsTextBeforeCaret() const override {
    return replacesBeforeCaret() && ![clientBundleId() isEqualToString:kITerm2BundleIdentifier] &&
           SafeSelectedRange(client).location != NSNotFound;
  }

  bool hasSelection() const override { return SafeSelectedRange(client).length > 0; }

  std::string textBeforeCaret() override {
    if (!replacesBeforeCaret()) return "";
    NSRange selection = SafeSelectedRange(client);
    NSString *text = inITerm2Terminal() ? SafeTerminalTextBeforeCaret(client, selection.location)
                                        : SafeSubstringBeforeCaret(client, selection.location);
    return text.UTF8String ?: "";
  }

 private:
  NSString *clientBundleId() const { return hasBundleId ? bundleId : SafeBundleIdentifier(client); }

  bool isChromiumClient() {
    if (isChromium_.has_value()) return *isChromium_;
    std::optional<bool> resolved = QueryChromiumMarkedAttributes(client);
    if (resolved.has_value()) isChromium_ = *resolved;
    return resolved.value_or(false);
  }

  // Chromium's RenderWidgetHostViewCocoa only emits VKEY_PROCESSKEY (229) + ImeCommitText when
  // marked text is/was active or the inserted text has > 1 UTF-16 unit. A direct 1-char insertText:
  // with no marked text instead forwards the raw ASCII keyDown + kChar, letting xterm.js emit ASCII
  // and preventDefault() the kChar (#330). Staging marked text during keyDown and committing on the
  // next tick (or synchronously on the next event) keeps Chromium on the IME path.
  bool shouldDeferDirectCommit(NSString *nsText) {
    if (!inKeyDown_ || flushedInCurrentKeyDown_ || pendingDirectCommit_ || markedLength_ != 0) return false;
    if (lostMark.location != NSNotFound || nsText.length != 1) return false;
    if (!keyDownHadControl_ && keyDownCharacters_ && [nsText isEqualToString:keyDownCharacters_]) return false;
    return isChromiumClient();
  }

  void deferDirectCommit(NSString *nsText) {
    if (!client) return;
    const uint64_t generation = ++directCommitGeneration_;
    @try {
      [client setMarkedText:nsText selectionRange:NSMakeRange(nsText.length, 0) replacementRange:kNoReplacementRange];
    } @catch (NSException *exception) {
      NSLog(@"Project Key: deferred setMarkedText failed: %@", exception);
      @try {
        [client insertText:nsText replacementRange:kNoReplacementRange];
      } @catch (NSException *fallbackException) {
        NSLog(@"Project Key: insertText fallback failed: %@", fallbackException);
      }
      return;
    }
    ++revision_;
    markedText_ = nsText;
    markedLength_ = nsText.length;
    pendingDirectCommit_ = PendingDirectCommit{client, nsText, generation};
    __weak PKInputController *owner = controller_;
    dispatch_async(dispatch_get_main_queue(), ^{ [owner flushPendingDirectCommitForGeneration:generation]; });
  }

  bool inDiscord() const { return [clientBundleId() hasPrefix:@"com.hnc.Discord"]; }  // PTB and Canary too

  // iTerm2's text fields and composer are AppKit's or WebKit's, which mark clauses; its terminal view does not.
  bool inITerm2Terminal() const {
    if (![clientBundleId() isEqualToString:kITerm2BundleIdentifier]) return false;
    @try {
      return ![[client validAttributesForMarkedText] containsObject:NSMarkedClauseSegmentAttributeName];
    } @catch (NSException *exception) {
      NSLog(@"Project Key: validAttributesForMarkedText failed: %@", exception);
      return true;
    }
  }

  static bool UsableLineRect(NSRect r) {
    return NSHeight(r) > 0 && !NSEqualPoints(r.origin, NSZeroPoint);
  }

  void scheduleAnchorRefresh(NSUInteger revision) {
    __weak PKInputController *owner = controller_;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 24 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
      PKInputController *target = owner;
      if (target && target == gFocused) [target refreshPanelAnchor:revision];
    });
  }

  void presentPanel(const ProjectKey::PanelContent &panel, NSRect line, CGFloat textSize) {
    if (!panel.showsProof) {
      PKPanelContent *content = Content(panel);
      content.textSize = textSize;
      content.verticalText = verticalText_;
      [PKCandidatePanel.proof hide];
      [PKCandidatePanel.shared show:content below:line];
      return;
    }
    // Keep the proof window sized to its text in both candidate layouts.
    ProjectKey::PanelContent sentence = panel, column = panel;
    sentence.rows.clear();
    sentence.pageLabel.clear();
    sentence.symbolKeyboard.reset();
    column.showsProof = false;
    PKPanelContent *proof = Content(sentence), *rows = (panel.rows.empty() && !panel.symbolKeyboard) ? nil : Content(column);
    proof.textSize = rows.textSize = textSize;
    proof.verticalText = rows.verticalText = verticalText_;
    [PKCandidatePanel.shared show:rows proof:proof below:line];
  }

  void flushDeferredHint() {
    if (!deferredHint_) return;
    auto hint = std::move(*deferredHint_);
    deferredHint_.reset();
    showHint(hint);
  }

  NSRect lineRect(CGFloat *textSize = nullptr, bool afterLayout = false) {
    NSRect rect = queryLineRect(textSize, afterLayout);
    if (!markedLength_) return rect;
    // CaretTracker predicts a caret that moves right, so it takes no part in vertical writing.
    if (verticalText_) return UsableLineRect(rect) ? rect : lastLine_;
    auto point = tracker_.resolve({rect.origin.x, rect.origin.y, rect.size.height});
    if (!point.valid()) return lastLine_;
    rect.origin = NSMakePoint(point.x, point.y);
    rect.size.height = point.height;
    return rect;
  }

  // The column at the insertion point, at least a point high so that it counts as a line.
  NSRect queryColumnRect(CGFloat *textSize) {
    NSUInteger index = panelCaret_;
    BOOL failed = NO;
    NSRect rect = SafeLineRect(client, index, textSize, &failed);
    if (failed) return NSZeroRect;
    // Some clients have no geometry for the end position: a character before it stands in the column.
    for (int n = 0; n < 5 && index && NSWidth(rect) <= 0; ++n) {
      index = [markedText_ rangeOfComposedCharacterSequenceAtIndex:index - 1].location;
      rect = SafeLineRect(client, index, textSize, &failed);
      if (failed) return NSZeroRect;
    }
    // A zero origin is no position, which raising it to a point high would hide.
    if (NSWidth(rect) <= 0 || NSEqualPoints(rect.origin, NSZeroPoint)) return NSZeroRect;
    if (index < panelCaret_) rect.size.height = 0;  // the insertion point is under that character
    if (NSHeight(rect) <= 0) {
      rect.origin.y -= 1;
      rect.size.height = 1;
    }
    if (markedLength_ && UsableLineRect(rect)) lastLine_ = rect;
    return rect;
  }

  NSRect queryLineRect(CGFloat *textSize, bool afterLayout) {
    // Only the inline session's attributes tell the direction, and the arithmetic below is horizontal.
    // Cache the orientation for the current composition so rapid typing avoids an extra XPC round-trip per key.
    BOOL failed = NO;
    if (!markedLength_ || !orientationQueried_) {
      SafeLineRect(client, 0, nullptr, &failed, &verticalText_);
      if (failed) return NSZeroRect;
      if (markedLength_) orientationQueried_ = true;
    }
    if (verticalText_) return queryColumnRect(textSize);
    // firstRect takes document offsets, while attributesForCharacterIndex takes
    // offsets within the inline session. A zero-length range asks for the caret.
    if (markedLength_) {
      @try {
        if ([client respondsToSelector:@selector(markedRange)] &&
            [client respondsToSelector:@selector(firstRectForCharacterRange:actualRange:)]) {
          NSRange marked = [client markedRange];
          if (marked.location != NSNotFound && marked.length == markedLength_ &&
              marked.location <= NSUIntegerMax - markedLength_) {
            NSRange caret = NSMakeRange(marked.location + panelCaret_, 0);
            NSRange actual = caret;
            NSRect rect = [client firstRectForCharacterRange:caret actualRange:&actual];
            bool exact = NSEqualRanges(actual, caret) && UsableLineRect(rect);
            if (!exact) {
              if (panelCaret_) {
                // Some hosts expose only glyph bounds. Use the trailing edge of
                // the preceding grapheme, including its full UTF-16 sequence.
                NSRange previous = NSMakeRange(marked.location + previousCharacter_, panelCaret_ - previousCharacter_);
                actual = previous;
                rect = [client firstRectForCharacterRange:previous actualRange:&actual];
                exact = NSEqualRanges(actual, previous) && UsableLineRect(rect) && rect.size.width != 0;
                rect.origin.x += rect.size.width;
                rect.size.width = 0;
              } else if (markedText_.length) {
                // At the start of the composition, use the leading edge of the first grapheme.
                NSRange first = [markedText_ rangeOfComposedCharacterSequenceAtIndex:0];
                NSRange head = NSMakeRange(marked.location, first.length);
                actual = head;
                rect = [client firstRectForCharacterRange:head actualRange:&actual];
                exact = NSEqualRanges(actual, head) && UsableLineRect(rect);
                rect.size.width = 0;
              }
            }
            if (exact) {
              // Through IMK the rectangle sits one line too high: its bottom edge is the top of
              // the text, as TextEdit and Script Editor show against attributesForCharacterIndex.
              rect.origin.y -= NSHeight(rect);
              if (textSize) *textSize = NSHeight(rect) / kDefaultLineHeightRatio;
              lastLine_ = rect;
              return rect;
            }
          } else if (!afterLayout && marked.location != NSNotFound && NSHeight(lastLine_) > 0) {
            // The host still reports the previous composition. Keep its position
            // until the deferred query instead of jumping to the start of the line.
            if (textSize) *textSize = NSHeight(lastLine_) / kDefaultLineHeightRatio;
            return NSZeroRect;
          }
        }
      } @catch (NSException *exception) {
        // Some text clients implement only the inline character API.
      }
    }
    NSRect rect = SafeLineRect(client, panelCaret_, textSize, &failed);
    if (failed) return NSZeroRect;
    if (UsableLineRect(rect)) {
      if (markedLength_) lastLine_ = rect;
      return rect;
    }
    if (!panelCaret_) return rect;

    // IMK can cache only the prefix that was laid out before the key event.
    // In Electron even the pending Zhuyin syllable may have no rectangles.
    // Walk back at most one syllable plus the preceding character.
    NSUInteger index = panelCaret_;
    for (int n = 0; n < 5 && index; ++n) {
      index = [markedText_ rangeOfComposedCharacterSequenceAtIndex:index - 1].location;
      rect = SafeLineRect(client, index, textSize, &failed);
      if (failed) return NSZeroRect;
      if (!UsableLineRect(rect)) continue;
      CGFloat advance = NSHeight(rect);
      if (index) {
        NSUInteger before = [markedText_ rangeOfComposedCharacterSequenceAtIndex:index - 1].location;
        NSRect previous = SafeLineRect(client, before, nullptr, &failed);
        if (failed) return NSZeroRect;
        CGFloat step = NSMinX(rect) - NSMinX(previous);
        if (UsableLineRect(previous) && fabs(NSMinY(rect) - NSMinY(previous)) < NSHeight(rect) / 2 &&
            step > 0 && step < NSHeight(rect) * 2) advance = step;
      }
      // Normalize the fallback font to the measured advance of one full-width
      // character. This also preserves proportional widths for mixed text.
      NSString *tail = [markedText_ substringWithRange:NSMakeRange(index, panelCaret_ - index)];
      NSFont *font = [NSFont systemFontOfSize:advance];
      NSDictionary *attributes = @{NSFontAttributeName:font};
      CGFloat unit = [@"中" sizeWithAttributes:attributes].width;
      rect.origin.x += round([tail sizeWithAttributes:attributes].width * advance / MAX(1, unit));
      lastLine_ = rect;
      return rect;
    }
    return SafeLineRect(client, 0, textSize);
  }

  __weak PKInputController *controller_;
  ProjectKey::CaretTracker tracker_;
  // The typed keys a composition takes the place of, until retakeTypedKeys.
  struct Retake {
    NSRange typed;
    NSAttributedString *marked = nil;
    NSUInteger caret = 0;
  };
  struct PendingDirectCommit {
    id client = nil;
    NSString *text = nil;
    uint64_t generation = 0;
  };
  std::optional<Retake> retake_;
  std::optional<bool> isChromium_;
  bool inKeyDown_ = false;
  bool flushedInCurrentKeyDown_ = false;
  NSString *keyDownCharacters_ = nil;
  bool keyDownHadControl_ = false;
  std::optional<PendingDirectCommit> pendingDirectCommit_;
  uint64_t directCommitGeneration_ = 0;
  NSUInteger revision_ = 0;
  NSString *markedText_ = nil;
  NSUInteger markedLength_ = 0;
  NSRect lastLine_ = NSZeroRect;
  BOOL verticalText_ = NO;  // as the client last reported
  bool orientationQueried_ = false;  // cached for the current composition to skip redundant XPC
  NSRect sampledLine_ = NSZeroRect;  // the first check after a key, until the second one
  NSUInteger previousCharacter_ = 0;
  NSUInteger panelCaret_ = 0;
  std::optional<ProjectKey::PanelContent> deferredPanel_;
  std::optional<ProjectKey::PanelContent> deferredHint_;
  ProjectKey::PanelContent oskShown_;  // what the on-screen keyboard shows, for the hint that follows it
  ProjectKey::PanelContent shownHint_;  // what PKCandidatePanel.hint shows, for the on-screen keyboard to take over
  bool confirmLayout_ = false;
  bool deferredRetried_ = false;
};

// Resolves the spacing character for a genuine dead key (e.g. German Shift+´ -> `, ^ -> ^, ⌥N -> ~)
// without altering the system's dead-key state; returns empty if `keyCode` is not a dead key in the
// current layout (preserving synthetic empty events). Normalizes Unicode spacing circumflex/tilde
// (ˆ U+02C6, ˜ U+02DC) to ASCII ^ / ~. Sets *needsOptionTilde when Shift+Grave does not produce ~
// on the active layout (so US ⌥N stays a dead key for ñ while German ⌥N reaches ~).
std::string DeadKeyDisplayCharacter(uint16_t keyCode, NSEventModifierFlags flags, bool *needsOptionTilde = nullptr) {
  if (needsOptionTilde) *needsOptionTilde = false;
  TISInputSourceRef source = TISCopyCurrentKeyboardLayoutInputSource();
  if (!source) return {};
  CFDataRef layoutData = static_cast<CFDataRef>(TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData));
  if (!layoutData) {
    CFRelease(source);
    return {};
  }
  const auto *layout = reinterpret_cast<const UCKeyboardLayout *>(CFDataGetBytePtr(layoutData));
  UInt32 mods = 0;
  if (flags & NSEventModifierFlagShift) mods |= shiftKey;
  if (flags & NSEventModifierFlagOption) mods |= optionKey;
  if (flags & NSEventModifierFlagCapsLock) mods |= alphaLock;
  UInt32 modState = (mods >> 8) & 0xFF;
  UInt32 deadState = 0;
  UniChar chars[4]{};
  UniCharCount length = 0;
  OSStatus status = UCKeyTranslate(layout, keyCode, kUCKeyActionDown, modState, LMGetKbdType(), 0, &deadState, 4, &length, chars);
  if (status != noErr || deadState == 0) {
    CFRelease(source);
    return {};
  }
  UInt32 displayState = 0;
  length = 0;
  status = UCKeyTranslate(layout, keyCode, kUCKeyActionDisplay, modState, LMGetKbdType(),
                          kUCKeyTranslateNoDeadKeysMask, &displayState, 4, &length, chars);
  if (needsOptionTilde) {
    UInt32 graveDead = 0;
    UniChar graveChars[4]{};
    UniCharCount graveLen = 0;
    OSStatus gs = UCKeyTranslate(layout, kVK_ANSI_Grave, kUCKeyActionDisplay, (shiftKey >> 8) & 0xFF, LMGetKbdType(),
                                 kUCKeyTranslateNoDeadKeysMask, &graveDead, 4, &graveLen, graveChars);
    *needsOptionTilde = (gs != noErr || graveLen != 1 || graveChars[0] != '~');
  }
  CFRelease(source);
  if (status != noErr || length == 0) return {};
  if (length == 1) {
    if (chars[0] == 0x02C6) return "^";
    if (chars[0] == 0x02DC) return "~";
  }
  NSString *str = [[NSString alloc] initWithCharacters:chars length:length];
  return str.UTF8String ?: "";
}

// The key event as the shared Controller sees it.
ProjectKey::KeyEvent KeyEventFrom(NSEvent *event) {
  NSEventModifierFlags flags = event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
  ProjectKey::KeyEvent key;
  // Apple virtual key codes to physical Linux input codes, independent of the active layout.
  static constexpr uint8_t positions[128] = {
      30,31,32,33,35,34,44,45,46,47,86,48,16,17,18,19,
      21,20,2,3,4,5,7,6,13,10,8,12,9,11,27,24,
      22,26,23,25,28,38,36,40,37,39,43,51,53,49,50,52,
      15,57,41,14,0,1,0,0,0,0,0,0,0,0,0,0,
      0,83,0,55,0,78,0,0,0,0,0,98,96,0,74,0,
      0,0,82,79,80,81,75,76,77,71,0,72,73,124,89,0,
      63,64,65,61,66,67,0,87,0,0,0,0,0,68,0,88,
      0,0,110,102,104,111,62,107,60,109,59,105,106,108,103,0};
  key.repeat = event.isARepeat;
  if (event.keyCode < 128) key.physicalKey = positions[event.keyCode];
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
    case kVK_F6: key.key = Key::kF6; break;
    case kVK_F7: key.key = Key::kF7; break;
    case kVK_F8: key.key = Key::kF8; break;
    case kVK_F9: key.key = Key::kF9; break;
    case kVK_F10: key.key = Key::kF10; break;
    // By key code too: keys sent by Deskflow arrive without NSEventModifierFlagNumericPad.
    case kVK_ANSI_Keypad0:
    case kVK_ANSI_Keypad1:
    case kVK_ANSI_Keypad2:
    case kVK_ANSI_Keypad3:
    case kVK_ANSI_Keypad4:
    case kVK_ANSI_Keypad5:
    case kVK_ANSI_Keypad6:
    case kVK_ANSI_Keypad7:
    case kVK_ANSI_Keypad8:
    case kVK_ANSI_Keypad9:
    case kVK_ANSI_KeypadDecimal:
    case kVK_ANSI_KeypadMultiply:
    case kVK_ANSI_KeypadPlus:
    case kVK_ANSI_KeypadDivide:
    case kVK_ANSI_KeypadMinus:
    case kVK_ANSI_KeypadEquals: key.numpad = true; break;
    default: break;
  }
  key.shift = flags & NSEventModifierFlagShift;
  key.control = flags & NSEventModifierFlagControl;
  key.alt = flags & NSEventModifierFlagOption;
  key.win = flags & NSEventModifierFlagCommand;
  key.capsLock = flags & NSEventModifierFlagCapsLock;
  // With Control, the layout leaves Shift out (Ctrl+Shift+; is ;) and turns [ / ] into control bytes (0x1B / 0x1D).
  bool controlOnly = key.control && !key.alt && !key.win;
  NSString *characters = controlOnly ? [event charactersByApplyingModifiers:flags & (NSEventModifierFlagShift | NSEventModifierFlagCapsLock)]
                                     : event.characters;
  key.characters = characters.UTF8String ?: "";
  // A dead key brings no characters; resolve its spacing character (e.g. German `, ^, ⌥N ~) so the
  // engine can open the symbol/emoji table or type ^ in Chinese mode while English keeps dead keys.
  key.dead = key.key == Key::kCharacter && key.characters.empty();
  bool needsOptionTilde = false;
  if (key.dead && !key.control && !key.win && !key.numpad) {
    key.characters = DeadKeyDisplayCharacter(event.keyCode, flags, &needsOptionTilde);
  }
  if (flags & NSEventModifierFlagNumericPad) key.numpad = true;  // arrows carry it too; handleComposing handles them before characters
  // On non-US macOS layouts (e.g. German ⌥5/6/8/9/⇧7/N, French ⌥(), Option is the third-level
  // character layer for ASCII punctuation (\ [ ] { } | ~ @ # ^). Main-block US Option chords never
  // produce printable non-dead ASCII (0x21..0x7E), so clearing alt treats those characters as typed
  // text while keeping Option shortcuts, US dead keys (⌥` / ⌥N), numpad chords, and non-ASCII symbols
  // untouched; Option dead ~ is cleared only on layouts where Shift+Grave does not produce ~.
  if (key.key == Key::kCharacter && key.alt && !key.control && !key.win && !key.numpad &&
      key.characters.size() == 1 && static_cast<unsigned char>(key.characters[0]) >= 0x21 &&
      static_cast<unsigned char>(key.characters[0]) <= 0x7e &&
      (!key.dead || (needsOptionTilde && key.characters[0] == '~'))) {
    key.alt = false;
  }
  static constexpr unsigned short kDigitKeys[] = {kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3, kVK_ANSI_4, kVK_ANSI_5,
                                                  kVK_ANSI_6, kVK_ANSI_7, kVK_ANSI_8, kVK_ANSI_9};
  for (int i = 0; i < 9; i++) {
    if (event.keyCode == kDigitKeys[i]) key.digitKey = static_cast<char>('1' + i);
  }
  key.isP = event.keyCode == kVK_ANSI_P;
  if ([PKDefaults() boolForKey:PKEmojiListKey]) {
    ProjectKey::HotkeyBinding emoji = EmojiHotkey();
    if (!ProjectKey::IsDefaultEmojiHotkey(emoji) &&
        ProjectKey::MatchesShortcut(emoji, event.keyCode, event.modifierFlags)) {
      key.emojiList = true;
    }
  }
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

// Some search fields end the inline session on the first input event. Keep
// only one pending symbol, never the surrounding text or a retained IMK proxy.
struct BrowserReading {
  __weak id client;
  NSRect caret;
  NSTimeInterval started;
  std::string symbol;
  bool interrupted = false;
  bool reactivated = false;
  bool caretBefore = false;

  bool sameLine(NSRect rect) const {
    return fabs(NSMinY(rect) - NSMinY(caret)) <= 1 && fabs(NSHeight(rect) - NSHeight(caret)) <= 1;
  }

  // A page can add an icon beside the text once there is some, as Instagram's search does.
  // shortcut: three line heights cover the symbol, an icon and its gap; another field that
  // close on the same line would take over the reading.
  bool nearby(NSRect rect) const {
    return sameLine(rect) && fabs(NSMinX(rect) - NSMinX(caret)) <= 3 * NSHeight(rect);
  }
};

static bool BrowserClient(NSString *bundle) {
  return [bundle isEqualToString:@"com.apple.Safari"] || [bundle isEqualToString:@"com.google.Chrome"] ||
         [bundle isEqualToString:@"com.google.Chrome.beta"];
}

@implementation PKInputController {
  std::optional<BrowserReading> _reading;
  std::unique_ptr<ClientAdapter> _client;
  std::unique_ptr<ProjectKey::Controller> _controller;
  std::unique_ptr<ProjectKey::InPlaceReview> _review;  // the keys and clicks go through it
  BOOL _hasServer;  // super's lifecycle methods dereference _private, which only initWithServer: initializes
  BOOL _wasSecureInput;
  std::optional<ProjectKey::HotkeyBinding> _heldDictationBinding;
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
  _review = std::make_unique<ProjectKey::InPlaceReview>(*_controller, *_client, *SharedEnvironment().settings);
  if ([PKDefaults() boolForKey:@"RefinePrefix"]) _controller->requireSettledRefine(/*incremental=*/true);
}

- (NSUInteger)recognizedEvents:(id)sender {
  return NSEventMaskKeyDown | NSEventMaskKeyUp | NSEventMaskFlagsChanged;
}

- (NSString *)syncContextPolicy:(id)client {
  return [self syncContextPolicy:client refreshBundle:NO clearCapsLock:YES];
}

- (NSString *)syncContextPolicy:(id)client refreshBundle:(BOOL)refreshBundle {
  return [self syncContextPolicy:client refreshBundle:refreshBundle clearCapsLock:YES];
}

// An IMK client keeps its app for its lifetime, so its bundle identifier (a synchronous XPC call) is read
// once per client and on activation. Secure input is still checked on every call.
- (NSString *)syncContextPolicy:(id)client refreshBundle:(BOOL)refreshBundle clearCapsLock:(BOOL)clearCapsLock {
  NSString *bundleId;
  if (!refreshBundle && client == _client->client && _client->hasBundleId) {
    bundleId = _client->bundleId;
  } else {
    bundleId = SafeBundleIdentifier(client);
    if (client == _client->client) _client->cacheBundleId(bundleId);
  }
  bool secureInput = IsSecureInputActive();
  bool sensitive = secureInput || IsSensitiveContext(bundleId);
  bool wasEnabled = _controller->personalEnabled();
  _controller->setPersonalEnabled(!sensitive);
  _controller->setFieldKind(secureInput ? ProjectKey::FieldKind::kPassword : ProjectKey::FieldKind::kNormal);
  if (secureInput && !_wasSecureInput && clearCapsLock) SyncCapsLock(/*leaving=*/true);
  _wasSecureInput = secureInput;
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
  if (_reading) {
    if (_reading->interrupted && _reading->client == sender && !_reading->reactivated) {
      _reading->reactivated = true;
    } else {
      _reading.reset();
    }
  }
  _client->flushPendingDirectCommit();
  _client->setClient(sender);
  // Floating panels (e.g. Raycast, Spotlight) can dismiss and re-activate without firing
  // deactivateServer:; clear any leftover composition/choosing state so keys are never eaten.
  _client->clearMarked();
  _controller->reset();
  NSString *bundleId = [self syncContextPolicy:sender refreshBundle:YES];
  if (!_controller->personalEnabled()) _reading.reset();
  ProjectKey::DiagLog::Shared().record(ProjectKey::DiagEvent::kActivate, bundleId.UTF8String ?: "");
  _controller->setApp(bundleId.UTF8String ?: "");
  BOOL capsOn = EventCapsLockOn();
  // [NSEvent modifierFlags] lags behind IOHIDSetModifierLockState(..., false) until WindowServer delivers
  // the synthetic lock=0 event; check live HID state so we do not discard echo suppression in flight.
  if (capsOn && gCapsLockClearedToOff && !IsCapsLockOn()) capsOn = NO;
  if (capsOn) gCapsLockClearedToOff = false;
  _controller->setCapsLock(capsOn);
  _controller->showMode();
  SyncOnScreenKeyboardLayout();
  if (capsOn && !IsSecureInputActive() && !ProjectKey::EnglishModeActive(SharedEnvironment())) {
    SyncCapsLock(/*leaving=*/false);
  }
  // Dictation turned on or off in the settings since. The tests run without a bundle and must not load the user's model.
  if (NSBundle.mainBundle.bundleIdentifier) {
    Dictation::Shared().turn(SharedEnvironment().settings->flag(ProjectKey::Setting::kDictation));
    TabEventTap::Shared().sync();
  }
  if (gPendingTap) {
    // shortcut: a tap older than a second is dropped, as no field took Project Key for it. So is one in another
    // layout than this app's 繁簡 has (ModePerApp), whose key would type another symbol; the keyboard shows the new one.
    const NSTimeInterval tappedAt = gPendingTapAt;
    if (NSProcessInfo.processInfo.systemUptime - tappedAt < 1 &&
        gPendingTapLayout == ProjectKey::KeyboardLayoutInUse(SharedEnvironment())) {
      ProjectKey::OskTapResult tap = *gPendingTap;
      __weak PKInputController *weakSelf = self;
      dispatch_async(dispatch_get_main_queue(), ^{
        PKInputController *target = weakSelf;
        // Checked again: work queued ahead of this may have taken the rest of the second.
        if (target && target == gFocused && NSProcessInfo.processInfo.systemUptime - tappedAt < 1) [target handleOnScreenKeyboardTap:tap];
      });
    }
    gPendingTap.reset();
  }
}

- (void)deactivateServer:(id)sender {
  if (gFocused == self) gFocused = nil;
  TabEventTap::Shared().bumpSession();
  _client->setClient(sender);
  _client->flushPendingDirectCommit();
  [self syncContextPolicy:sender];  // what is committed now is learned only if this field is not sensitive
  if (_reading && (!_reading->interrupted || _reading->reactivated)) _reading.reset();
  _controller->deactivate();
  _client->setClient(nil);
  malloc_zone_pressure_relief(nullptr, 0);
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
    _client->flushPendingDirectCommit();
    if (_controller->dictationPreviewEnded()) return;
    [self syncContextPolicy:sender];
    if (_reading && _reading->client == sender && _controller->isTypingSyllable() &&
        _controller->personalEnabled() && NSProcessInfo.processInfo.systemUptime - _reading->started < 0.15) {
      _reading->interrupted = true;
      // A cancelled session may never receive another key.
      __weak PKInputController *owner = self;
      NSTimeInterval started = _reading->started;
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        PKInputController *target = owner;
        if (target && target->_reading && target->_reading->started == started) target->_reading.reset();
      });
    } else {
      _reading.reset();
    }
    _controller->deactivate();
    [self syncCapsLockUnlessComposing];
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
  _client->flushPendingDirectCommit();
  _controller->reset();
  _client->setClient(nil);
  malloc_zone_pressure_relief(nullptr, 0);
  if (_hasServer) [super inputControllerWillClose];
}

// The current mode, worded as the Windows language bar tooltip words it.
static NSString *MenuModeStatusTitle(const ProjectKey::Environment &env, int language) {
  const char *mode = ProjectKey::EnglishModeActive(env)    ? "英文"
                     : ProjectKey::JapaneseModeActive(env) ? "日文"
                     : ProjectKey::CangjieModeActive(env)
                         ? (env.settings->get(ProjectKey::Setting::kCangjie) == 2 ? "速成" : "倉頡")
                     : ProjectKey::WritesSimplified(env)   ? "簡體中文"
                                                           : "繁體中文";
  std::string title = Interface::Translate(mode, language);
  if (env.settings->flag(ProjectKey::Setting::kFullWidthToggle)) {
    title += std::string(" · ") + Interface::Translate(env.fullWidth ? "全形" : "半形", language);
  }
  return @(title.c_str());
}

// The input method menu (InputMenu.h): each command's action.
static SEL MenuAction(ProjectKey::MenuCommand command) {
  switch (command) {
    case ProjectKey::MenuCommand::kSimplified: return @selector(toggleSimplified:);
    case ProjectKey::MenuCommand::kFullWidth: return @selector(toggleFullWidth:);
    case ProjectKey::MenuCommand::kOnScreenKeyboard: return @selector(toggleOnScreenKeyboard:);
    case ProjectKey::MenuCommand::kUpdate:  // the settings window installs it
    case ProjectKey::MenuCommand::kSettings: return @selector(showSettings:);
    case ProjectKey::MenuCommand::kEditPhrases: return @selector(editUserPhrases:);
    case ProjectKey::MenuCommand::kEditExcluded: return @selector(editExcludedPhrases:);
    case ProjectKey::MenuCommand::kOcr: return @selector(triggerOcr:);
    case ProjectKey::MenuCommand::kGameMode:  // not offered here yet
    case ProjectKey::MenuCommand::kSeparator: return nil;
  }
  return nil;
}

static int InterfaceLanguage() {
  NSInteger choice = [PKDefaults() integerForKey:@"InterfaceLanguage"];
  NSString *locale = NSLocale.preferredLanguages.firstObject;
  return choice ? (int)choice - 1 : [locale hasPrefix:@"ja"] ? 3 : ![locale hasPrefix:@"zh"] ? 2 : [locale containsString:@"Hans"] ? 1 : 0;
}

- (NSMenu *)menu {
  NSMenu *menu = [[NSMenu alloc] init];
  const ProjectKey::Settings &settings = *SharedEnvironment().settings;
  std::string release = gNewerRelease && settings.flag(ProjectKey::Setting::kCheckForUpdates) ? gNewerRelease.UTF8String : "";
  int language = InterfaceLanguage();
  NSMenuItem *status = [menu addItemWithTitle:MenuModeStatusTitle(SharedEnvironment(), language) action:nil keyEquivalent:@""];
  status.enabled = NO;
  [menu addItem:NSMenuItem.separatorItem];
  for (const ProjectKey::MenuItem &item : ProjectKey::InputMenu(ProjectKey::SwitchesScript(settings),
                                                                ProjectKey::WritesSimplified(SharedEnvironment()), SharedEnvironment().fullWidth, release,
                                                                settings.flag(ProjectKey::Setting::kFullWidthToggle), /*keyboardOffered=*/true,
                                                                PKOnScreenKeyboard.shared.visible, ProjectKey::GameState::kNotOffered,
                                                                settings.flag(ProjectKey::Setting::kOcr))) {
    if (item.command == ProjectKey::MenuCommand::kSeparator) {
      [menu addItem:NSMenuItem.separatorItem];
      continue;
    }
    NSMenuItem *added = [menu addItemWithTitle:@(Interface::FormatLabel(item.title, language).c_str()) action:MenuAction(item.command) keyEquivalent:@""];
    added.state = item.checked ? NSControlStateValueOn : NSControlStateValueOff;
  }
  if (PKStorageUnavailable()) {
    [menu addItem:NSMenuItem.separatorItem];
    [menu addItemWithTitle:@(Interface::Translate("授權存取鑰匙圈…", language))
                    action:@selector(authorizeStorage:) keyEquivalent:@""];
  }
  return menu;
}

- (void)authorizeStorage:(id)sender {
  PrepareLearning(&SharedEnvironment(), YES);
}

- (void)insertOcrText:(NSString *)text {
  if (!_client || !_client->client || IsSecureEventInputEnabled()) return;
  _client->flushPendingDirectCommit();
  @try {
    [_client->client insertText:text replacementRange:NSMakeRange(NSNotFound, NSNotFound)];
  } @catch (NSException *exception) {
    NSLog(@"Project Key: OCR insertText failed: %@", exception);
  }
}

- (void)triggerOcr:(id)sender {
  LaunchOcrHelper();
}

- (void)toggleOnScreenKeyboard:(id)sender {
  if (_hasServer && [self client]) _client->setClient([self client]);
  gFocused = self;
  PKOnScreenKeyboard *osk = PKOnScreenKeyboard.shared;
  osk.onTap = ^(const ProjectKey::OskTapResult &tap) {
    // The tests run without a bundle and must not change the user's input source.
    if (NSBundle.mainBundle.bundleIdentifier && CurrentInputSource() != Recovery::Source::ProjectKey) {
      gPendingTap = tap;
      gPendingTapAt = NSProcessInfo.processInfo.systemUptime;
      gPendingTapLayout = ProjectKey::KeyboardLayoutInUse(SharedEnvironment());
      SelectInputMethod();
      return;
    }
    PKInputController *target = gFocused;
    if (target) [target handleOnScreenKeyboardTap:tap];
  };
  osk.onCandidateClicked = ^(NSInteger row, NSInteger index) {
    PKInputController *target = gFocused;
    if (target) [target clickCandidateRow:row index:index];
  };
  osk.onClosed = ^{
    [PKOnScreenKeyboard.shared updatePanel:nil];
  };
  SyncOnScreenKeyboardLayout();
  [osk toggle];
  if (osk.visible) {
    if (_controller->panel() && !_controller->panel()->symbolKeyboard) {
      _client->moveToKeyboard(*_controller->panel());
    } else {
      [osk updatePanel:nil];
    }
  } else {
    [osk updatePanel:nil];
  }
}

- (void)deleteBackwardInClient {
  id client = _client->client;
  if (!client) return;
  @try {
    NSRange sel = [client selectedRange];
    if (sel.location != NSNotFound) {
      if (sel.length > 0) {
        [client insertText:@"" replacementRange:sel];
        return;
      }
      if (sel.location > 0) {
        [client insertText:@"" replacementRange:NSMakeRange(sel.location - 1, 1)];
        return;
      }
    }
  } @catch (NSException *exception) {
    NSLog(@"Project Key: on-screen backspace failed: %@", exception);
  }
}

- (void)handleOnScreenKeyboardTap:(const ProjectKey::OskTapResult &)tap {
  [self runProtected:"onScreenKeyboardTap"
               block:^BOOL {
                 if (self->_hasServer && !self->_client->client && [self client]) self->_client->setClient([self client]);
                 self->_client->flushPendingDirectCommit();
                 [self syncContextPolicy:self->_client->client];
                 if (tap.hasKeyEvent) {
                   BOOL handled = self->_review->handleKey(tap.keyEvent);
                   [self refineAfterKey];
                   if (!handled) {
                     if (tap.keyEvent.key == Key::kBackspace) {
                       [self deleteBackwardInClient];
                     } else if (!tap.directText.empty()) {
                       self->_client->insertText(tap.directText);
                     }
                   }
                   return YES;
                 }
                 if (!tap.directText.empty()) {
                   self->_controller->yieldToDirectText();
                   self->_client->insertText(tap.directText);
                 }
                 return YES;
               }];
}

- (void)toggleSimplified:(id)sender {
  if (_hasServer) _client->setClient([self client]);
  _client->flushPendingDirectCommit();
  [self syncContextPolicy:_client->client];
  _controller->toggleSimplified();
  SyncOnScreenKeyboardLayout();  // 繁簡 may each have their own
}

- (void)toggleFullWidth:(id)sender {
  if (_hasServer) _client->setClient([self client]);
  _client->flushPendingDirectCommit();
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
  _client->flushPendingDirectCommit();
  [self syncContextPolicy:_client->client];
  if (row < 0) {
    _controller->toggleGrid();
  } else {
    _review->clickCandidate(static_cast<int>(row), static_cast<int>(index));
  }
}

- (void)clickSymbolKind:(NSInteger)kind index:(NSInteger)index {
  _client->flushPendingDirectCommit();
  [self syncContextPolicy:_client->client];
  using Kind = ProjectKey::Metrics::PanelHit::Kind;
  switch (static_cast<Kind>(kind)) {
    case Kind::kSymbolTab: _controller->clickSymbolTab(static_cast<int>(index)); break;
    case Kind::kSymbolKey: _controller->clickSymbolSlot(static_cast<int>(index)); break;
    case Kind::kSymbolPin: _controller->toggleSymbolPin(); break;
    case Kind::kSymbolClose: _controller->closeSymbolKeyboard(); break;
    case Kind::kSymbolActionTab: _controller->nextSymbolTab(false); break;
    case Kind::kSymbolActionEnter: _controller->confirmSymbolSelection(); break;
    default: break;
  }
}

- (BOOL)scrollCandidates:(NSInteger)rows {
  _client->flushPendingDirectCommit();
  [self syncContextPolicy:_client->client];
  return _controller->scrollCandidates(static_cast<int>(rows));
}

// Clearing the lock sends the app a Caps Lock key, on which Electron apps end the composition: it waits
// for the composition's end. NO while it waits.
- (BOOL)syncCapsLockUnlessComposing {
  if (!gCapsLockStale) return YES;
  if (_controller->isComposing() || _client->hasPendingDirectCommit()) return NO;
  SyncCapsLock(/*leaving=*/false);
  return YES;
}

#ifdef PROJECTKEY_TEST
+ (void)setCapsLockClearHook:(BOOL (^)(void))hook {
  gClearCapsLockHook = [hook copy];
  gCapsLockClearedToOff = false;
  gCapsLockStale = false;
}

+ (void)setCapsLockQueryHook:(BOOL (^)(void))hook {
  gQueryCapsLockHook = [hook copy];
}

+ (void)setSecureInputOverrideForTest:(int)overrideState {
  gSecureInputOverrideForTest = overrideState;
}

+ (void)setEventCapsLockOverrideForTest:(int)overrideState {
  gEventCapsLockOverrideForTest = overrideState;
}
#endif

// Runs a controller action guarded against both Objective-C and C++ exceptions. On failure, resets
// transient controller state and returns NO so keystrokes still fall through to the client app.
- (BOOL)runProtected:(const char *)action block:(BOOL (^)(void))block {
  @try {
    try {
      BOOL wasEnglish = ProjectKey::EnglishModeActive(SharedEnvironment());
      BOOL handled = block();
      if (wasEnglish && !ProjectKey::EnglishModeActive(SharedEnvironment()) && !IsSecureInputActive() &&
          ProjectKey::SwitchesMode(*SharedEnvironment().settings, ProjectKey::Setting::kCapsLockToggle)) {
        gCapsLockStale = true;
      }
      [self syncCapsLockUnlessComposing];
      return handled;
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
  if (_heldDictationBinding &&
      ProjectKey::MatchesDictationUp(*_heldDictationBinding, event.keyCode, event.modifierFlags, true)) {
    _heldDictationBinding.reset();
    _controller->dictationKey(false);
    return;
  }
  if (kDictates && SharedEnvironment().settings->flag(ProjectKey::Setting::kDictation)) {
    ProjectKey::HotkeyBinding binding = DictationHotkey();
    if (ProjectKey::MatchesDictationDown(binding, event.keyCode, event.modifierFlags, true)) {
      if (SharedEnvironment().dictation.phase == ProjectKey::DictationState::kIdle && Dictation::Shared().choose().model < 0) {
        _controller->dictationUnavailable(false);
      } else {
        _heldDictationBinding = binding;
        _controller->dictationKey(true);
      }
      return;
    }
  }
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
      BOOL switches = ProjectKey::SwitchesMode(*SharedEnvironment().settings, ProjectKey::Setting::kCapsLockToggle);
      // Only a lock=0 transition right after ClearCapsLockIfOn() can be our synthetic echo.
      BOOL echo = gCapsLockClearedToOff && lock == 0 && switches;
      if (!repeat) {
        if (echo) {
          gCapsLockClearedToOff = false;
        } else {
          if (lock != 0) gCapsLockClearedToOff = false;
          _controller->handleCapsLock(lock != 0);
          if (lock != 0 && switches && !IsSecureInputActive() &&
              !ProjectKey::EnglishModeActive(SharedEnvironment())) {
            gCapsLockStale = true;
          }
        }
      }
      break;
    }
    case kVK_Shift:
    case kVK_RightShift:
      _controller->setCapsLock((event.modifierFlags & NSEventModifierFlagCapsLock) != 0);
      if (event.modifierFlags & (NSEventModifierFlagControl | NSEventModifierFlagCommand | NSEventModifierFlagOption)) {
        _controller->handleOtherModifier();
      } else {
        _controller->handleShift(event.modifierFlags & NSEventModifierFlagShift,
                                 event.keyCode == kVK_RightShift ? ProjectKey::ShiftKey::kRight : ProjectKey::ShiftKey::kLeft);
      }
      break;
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
  ReleasePagesWhenIdle();
  return [self runProtected:"handleInterceptedTabWithShift"
                      block:^BOOL {
                        self->_client->flushPendingDirectCommit();
                        [self syncContextPolicy:self->_client->client];
                        ProjectKey::KeyEvent key;
                        key.key = Key::kTab;
                        key.shift = shift;
                        key.characters = "\t";
                        return self->_review->handleKey(key);
                      }];
}

- (void)refreshPanelAnchor:(NSUInteger)revision {
  _client->refreshPanelAnchor(revision);
}

- (void)retakeTypedKeys {
  _client->retakeTypedKeys();
}

- (void)flushPendingDirectCommitForGeneration:(uint64_t)generation {
  if (_client->flushPendingDirectCommit(generation)) {
    [self syncCapsLockUnlessComposing];
  }
}

// The key's text is on its way to the app: the sentence model reads it after, in the background (Controller::refine).
- (void)refineAfterKey {
  if (!_controller->refinePending()) return;
  __weak PKInputController *owner = self;
  dispatch_async(dispatch_get_main_queue(), ^{
    PKInputController *target = owner;
    if (!target || !target->_client->client) return;
    target->_controller->refineAfterKey();
  });
}

- (BOOL)handleReadingKey:(NSEvent *)event {
  auto key = KeyEventFrom(event);
  auto previous = std::exchange(_reading, std::nullopt);
  id client = _client->client;
  // WebKit can move focus without ending the first mark. A new empty
  // field at a different position must not inherit the old reading.
  if (previous && !previous->interrupted && _controller->personalEnabled() && _controller->isTypingSyllable() &&
      [_client->bundleId isEqualToString:@"com.apple.Safari"]) {
    NSRange selection = SafeSelectedRange(client);
    NSRect rect = SafeLineRect(client);
    bool moved = NSHeight(rect) > 0 &&
                 (!previous->sameLine(rect) || fabs(NSMinX(rect) - NSMinX(previous->caret)) > 1);
    if (moved && NSEqualRanges(selection, NSMakeRange(0, 0))) {
      _client->clearMarked();
      _controller->reset();
    } else if (moved && previous->nearby(rect) && NSEqualRanges(selection, NSMakeRange(1, 0)) &&
               [SafeSubstringBeforeCaret(client, 1) isEqualToString:String(previous->symbol)]) {
      // The page replaced the field and kept the symbol as text; the mark went with the old field.
      _client->lostMark = NSMakeRange(0, 1);
      BOOL handled = _review->handleKey(key);
      _client->lostMark = kNoReplacementRange;
      return handled;
    }
  }
  if (_controller->isComposing() || _controller->isSymbolKeyboardOpen() || key.key != Key::kCharacter || key.characters.size() != 1 ||
      (key.shift && std::isalpha(static_cast<unsigned char>(key.characters[0]))) ||
      key.control || key.win || key.alt || key.numpad || key.capsLock || event.isARepeat ||
      !_controller->personalEnabled() || _controller->englishMode() || !BrowserClient(_client->bundleId) ||
      SharedEnvironment().settings->flag(ProjectKey::Setting::kInputWindow)) {
    return _review->handleKey(key);
  }
  NSRange selection = SafeSelectedRange(client);
  if (selection.length || selection.location > 1 || (selection.location && !previous)) {
    return _review->handleKey(key);
  }
  NSRect caret = SafeLineRect(client);
  if (NSHeight(caret) <= 0 || NSEqualPoints(caret.origin, NSZeroPoint)) return _review->handleKey(key);
  NSTimeInterval now = NSProcessInfo.processInfo.systemUptime;
  if (previous && previous->interrupted && previous->client == client && now - previous->started < 1 &&
      previous->sameLine(caret) &&
      CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateCombinedSessionState, kCGEventLeftMouseDown) >
          now - previous->started) {
    CGFloat advance = NSMinX(caret) - NSMinX(previous->caret);
    // shortcut: Chromium reports offset 0 for a replaced field too, so a page that turns the
    // symbol into another character loses it; reading the field over AX would need consent.
    bool forward = previous->caretBefore && !selection.location;
    bool retained = forward || selection.location == 1;
    bool matches = forward ? previous->nearby(caret) : fabs(advance) <= 1;
    if (retained && !forward) {
      NSString *prefix = SafeSubstringBeforeCaret(client, 1);
      if (prefix) {
        matches = [prefix isEqualToString:String(previous->symbol)] && fabs(advance) <= NSHeight(caret) + 1;
      } else {
        // Chromium can keep reporting offset 1 after clearing the field.
        // Never replace unreadable text, even when the caret moved by one glyph.
        retained = false;
        matches = [_client->bundleId hasPrefix:@"com.google.Chrome"] &&
                  (matches || (previous->reactivated && fabs(advance) <= NSHeight(caret) + 1));
      }
    }
    if (matches && _controller->resumeZhuyin(previous->symbol, key.characters.front(), retained)) {
      _client->replaceAfterCaret = forward;
      BOOL handled = _review->handleKey(key);
      _client->replaceAfterCaret = false;
      return handled;
    }
  }
  bool caretBefore = !selection.location && [_client->bundleId hasPrefix:@"com.google.Chrome"];
  _client->caretBeforeLoneSymbol = caretBefore;
  BOOL handled = _review->handleKey(key);
  _client->caretBeforeLoneSymbol = false;
  if (handled && !selection.location && _controller->isTypingSyllable() && client == _client->client) {
    auto symbol = _controller->typingReading();
    if (String(symbol).length == 1 && symbol >= "ㄅ" && symbol <= "ㄩ") {
      _reading = BrowserReading{client, caret, NSProcessInfo.processInfo.systemUptime, symbol};
      _reading->caretBefore = caretBefore;
    }
  }
  return handled;
}

- (BOOL)handleEvent:(NSEvent *)event client:(id)client {
  if (!event) {
    // macOS IMK can pass a nil event (FB11472618); commit and fall through safely.
    _reading.reset();
    [self commitComposition:client];
    return NO;
  }
  ReleasePagesWhenIdle();
  return [self runProtected:"handleEvent"
                      block:^BOOL {
                        if (client) gFocused = self;
                        self->_client->setClient(client);
                        std::optional<ClientAdapter::KeyDownScope> keyDownScope;
                        if (event.type == NSEventTypeKeyDown) {
                          keyDownScope.emplace(*self->_client, event);
                          self->_client->flushPendingDirectCommit();
                        } else if (self->_client->flushPendingDirectCommit()) {
                          [self syncCapsLockUnlessComposing];
                        }
                        // Ordinary key releases do no input work. Avoid a synchronous IMK
                        // lookup, but refresh privacy policy before any dictation release.
                        if (event.type == NSEventTypeKeyUp && !self->_heldDictationBinding) return NO;
                        // If secure input became active without a new activation and this very event is a
                        // physical Caps Lock ON press, preserve the lock the user just enabled for their password.
                        BOOL isPhysicalCapsLockOn = event.type == NSEventTypeFlagsChanged &&
                                                    event.keyCode == kVK_CapsLock &&
                                                    (event.modifierFlags & NSEventModifierFlagCapsLock) != 0;
                        [self syncContextPolicy:client refreshBundle:NO clearCapsLock:!isPhysicalCapsLockOn];
                        if (event.type != NSEventTypeKeyDown || event.keyCode == kVK_Tab || (self->_reading && self->_reading->client != client)) {
                          self->_reading.reset();
                        }
                        if (event.type == NSEventTypeFlagsChanged) {
                          [self handleFlagsChanged:event];
                          return NO;
                        }
                        if (event.type == NSEventTypeKeyUp) {
                          if (self->_heldDictationBinding &&
                              ProjectKey::MatchesDictationUp(*self->_heldDictationBinding, event.keyCode, event.modifierFlags, false)) {
                            self->_heldDictationBinding.reset();
                            self->_controller->dictationKey(false);
                            return YES;
                          }
                          return NO;
                        }
                        if (event.type != NSEventTypeKeyDown) return NO;
                        if (kDictates && SharedEnvironment().settings->flag(ProjectKey::Setting::kDictation)) {
                          if (self->_heldDictationBinding &&
                              ProjectKey::MatchesDictationDown(*self->_heldDictationBinding, event.keyCode, event.modifierFlags, false)) {
                            return YES;
                          }
                          ProjectKey::HotkeyBinding dictation = DictationHotkey();
                          if (ProjectKey::MatchesDictationDown(dictation, event.keyCode, event.modifierFlags, false)) {
                            if (event.isARepeat) return YES;  // also while the model is unavailable
                            if (SharedEnvironment().dictation.phase == ProjectKey::DictationState::kIdle &&
                                Dictation::Shared().choose().model < 0) {
                              self->_controller->dictationUnavailable(false);
                            } else {
                              self->_heldDictationBinding = dictation;
                              self->_controller->dictationKey(true);
                            }
                            return YES;
                          }
                        }
                        if (ProjectKey::SwitchesScript(*SharedEnvironment().settings) &&
                            SharedEnvironment().settings->flag(ProjectKey::Setting::kSimplifiedToggle) &&
                            ProjectKey::MatchesShortcut(SimplifiedHotkey(), event.keyCode, event.modifierFlags)) {
                          self->_controller->toggleSimplified();
                          SyncOnScreenKeyboardLayout();
                          return YES;
                        }
                        if (SharedEnvironment().settings->flag(ProjectKey::Setting::kOcr) &&
                            !IsSecureEventInputEnabled() &&
                            ProjectKey::MatchesShortcut(OcrHotkey(), event.keyCode, event.modifierFlags)) {
                          [self triggerOcr:nil];
                          return YES;
                        }
                        if (event.keyCode == kVK_Tab) {
                          if (TabEventTap::Shared().consumeLeakedTabIfDuplicate(event.timestamp)) {
                            if (NSBundle.mainBundle.bundleIdentifier) {
                              os_log(TabLog(), "tab leaked into handleEvent deduped=1 ts=%{public}.6f", event.timestamp);
                            }
                            return YES;
                          }
                          BOOL handled = self->_review->handleKey(KeyEventFrom(event));
                          if (NSBundle.mainBundle.bundleIdentifier) {
                            os_log(TabLog(),
                                   "tab handleEvent shift=%{public}d handled=%{public}d composing=%{public}d english=%{public}d",
                                   (event.modifierFlags & NSEventModifierFlagShift) != 0 ? 1 : 0, handled ? 1 : 0,
                                   self->_controller->isComposing() ? 1 : 0, self->_controller->englishMode() ? 1 : 0);
                          }
                          [self refineAfterKey];
                          return handled;
                        }
                        BOOL taken = [self handleReadingKey:event];
                        // If the key falls through to AppKit (e.g. CjkSpacing inserted " " before an
                        // English letter), flush any staged 1-char commit now so AppKit's character
                        // appends after it inside the same _textToBeInserted buffer.
                        if (!taken) self->_client->flushPendingDirectCommit();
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
                                                            PKInputController *focused = gFocused;
                                                            if (!focused || !focused->_controller->previewsDictation()) return;
                                                            Dictation::Shared().preview([](const std::string &text) {
                                                              PKInputController *shown = gFocused;
                                                              if (shown) shown->_controller->previewDictation(text);
                                                            });
                                                          }];
      return YES;
    case ProjectKey::DictationStep::kTranscribe:
      [gDictationTimer invalidate];
      gDictationTimer = nil;
      dictation.transcribe([](const std::optional<std::string> &text) {
        PKInputController *target = gFocused ?: gDictating;
        if (target && !text) {
          target->_controller->dictationFailed();
        } else if (target) {
          [target syncContextPolicy:target->_client->client];
          target->_controller->insertDictation(*text);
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

namespace {
#ifdef PROJECTKEY_TEST
BOOL (^gOcrPermissionGrantedHook)(void) = nil;
BOOL (^gOcrPermissionRequestHook)(void) = nil;
NSString *gOcrPermissionStatusNotificationForTest = nil;
#endif

void PublishOcrPermissionStatus(BOOL granted, BOOL requested) {
  NSString *name = PKOcrPermissionStatusNotification;
#ifdef PROJECTKEY_TEST
  if (gOcrPermissionStatusNotificationForTest) name = gOcrPermissionStatusNotificationForTest;
#endif
  PostSettingsReply(name, @{
    @"granted" : @(granted),
    @"requested" : @(requested),
  });
}

void HandleOcrPermissionNotification(BOOL requested) {
  BOOL granted = NO;
#ifdef PROJECTKEY_TEST
  if (requested && gOcrPermissionRequestHook) {
    granted = gOcrPermissionRequestHook();
  } else if (!requested && gOcrPermissionGrantedHook) {
    granted = gOcrPermissionGrantedHook();
  } else {
    granted = requested ? PKRequestOcrPermission() : PKOcrPermissionGranted();
  }
#else
  granted = requested ? PKRequestOcrPermission() : PKOcrPermissionGranted();
#endif
  PublishOcrPermissionStatus(granted, requested);
}

void StartOcrPermissionObservers() {
  if (!NSBundle.mainBundle.bundleIdentifier) return;  // bare tests never prompt or publish TCC state
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    NSDistributedNotificationCenter *center = NSDistributedNotificationCenter.defaultCenter;
    [center addObserverForName:PKQueryOcrPermissionNotification
                        object:nil
                         queue:NSOperationQueue.mainQueue
                    usingBlock:^(NSNotification *) {
                      HandleOcrPermissionNotification(NO);
                    }];
    [center addObserverForName:PKRequestOcrPermissionNotification
                        object:nil
                         queue:NSOperationQueue.mainQueue
                    usingBlock:^(NSNotification *) {
                      HandleOcrPermissionNotification(YES);
                    }];
  });
}

void InsertOcrTextIfFocused(NSString *text, PKInputController *origin, uint64_t generation) {
  if (generation != gOcrGeneration.load() || ![PKDefaults() boolForKey:PKOcrKey]) return;
  PKInputController *target = gFocused;
  if (target && origin && target == origin) [target insertOcrText:text];
}

void CheckSecureInputRecovery() {
  static Recovery recovery;
  static NSTimer *timer;
  auto source = CurrentInputSource();
  bool secure = IsSecureEventInputEnabled();
  if (recovery.shouldShow(source, secure, NSProcessInfo.processInfo.systemUptime)) {
    [PKModeIndicator.shared showRecoveryHint:@(Interface::Translate("macOS 已因安全輸入切換至英文。請切換至其他應用程式，再返回原應用程式。", InterfaceLanguage()))];
  } else if (timer && (secure || source != Recovery::Source::ABC)) {
    [PKModeIndicator.shared hideRecoveryHint];
  }
  // A release need not change the input source or deliver any more IMK events.
  if (timer && !recovery.watching() && !PKModeIndicator.shared.showingRecoveryHint) {
    [timer invalidate];
    timer = nil;
  } else if (!timer && recovery.watching()) {
    timer = [NSTimer scheduledTimerWithTimeInterval:0.25 repeats:YES block:^(NSTimer *) { CheckSecureInputRecovery(); }];
  }
}

void StartSecureInputRecovery() {
  CheckSecureInputRecovery();
  [NSDistributedNotificationCenter.defaultCenter addObserverForName:(__bridge NSString *)kTISNotifySelectedKeyboardInputSourceChanged
      object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *) {
        CheckSecureInputRecovery();
      }];
}
}  // namespace

void PKStartInputServices(void) {
  StartSecureInputRecovery();
  if (NSBundle.mainBundle.bundleIdentifier) {
    CheckForUpdate();
    [NSTimer scheduledTimerWithTimeInterval:86400 repeats:YES block:^(NSTimer *) { CheckForUpdate(); }];
  }
  // Settings may ask for devices before the first IMK session creates SharedEnvironment.
  [NSDistributedNotificationCenter.defaultCenter addObserverForName:PKQueryMicrophonesNotification
      object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *) {
        PublishMicrophones();
      }];
  [NSDistributedNotificationCenter.defaultCenter addObserverForName:PKReloadOcrNotification
      object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *) {
        OcrGlobalHotkey::Shared().sync([PKDefaults() boolForKey:PKOcrKey]);
      }];
  [NSDistributedNotificationCenter.defaultCenter addObserverForName:PKPauseOcrHotkeyNotification
      object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *) {
        OcrGlobalHotkey::Shared().pause();
      }];
  [NSWorkspace.sharedWorkspace.notificationCenter addObserverForName:NSWorkspaceDidTerminateApplicationNotification
      object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *note) {
        NSRunningApplication *app = note.userInfo[NSWorkspaceApplicationKey];
        if ([app.bundleIdentifier isEqualToString:PKSettingsAppBundleID] && OcrGlobalHotkey::Shared().isPaused()) {
          OcrGlobalHotkey::Shared().sync([PKDefaults() boolForKey:PKOcrKey]);
        }
      }];
  OcrGlobalHotkey::Shared().sync([PKDefaults() boolForKey:PKOcrKey]);
  StartOcrPermissionObservers();
  TabEventTap::Shared().startObservers();
}

BOOL PKTabEventTapActive(void) {
  return TabEventTap::Shared().isActive();
}

void PKShowSettings(void) {
  PKLaunchSettingsApp(NO);
}

#ifdef PROJECTKEY_TEST
void PKSetOcrPermissionHooksForTest(BOOL (^grantedHook)(void), BOOL (^requestHook)(void),
                                    NSString *statusNotificationName) {
  gOcrPermissionGrantedHook = [grantedHook copy];
  gOcrPermissionRequestHook = [requestHook copy];
  gOcrPermissionStatusNotificationForTest = [statusNotificationName copy];
}

void PKHandleOcrPermissionNotificationForTest(BOOL requested) {
  HandleOcrPermissionNotification(requested);
}
#endif
