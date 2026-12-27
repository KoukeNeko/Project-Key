// Says how to get back to Project Key when macOS leaves the user on ABC after Secure Input ends (#252).
#pragma once

#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>

#include <string>

#import "CandidatePanel.h"
#import "SettingsWindow.h"
#include "common/InterfaceMessages.h"

namespace ProjectKey {

// Whether Secure Input took the user from Project Key to a keyboard layout and left them there.
class SecureInputWatch {
 public:
  // The input source and Secure Input as they are at `now`, in seconds. True once, when the hint is due.
  bool update(const std::string &source, bool secure, double now) {
    if (source != source_) {
      bool left = source_.starts_with(PKInputMethodBundleID.UTF8String) && source.starts_with("com.apple.keylayout.");
      source_ = source;
      state_ = left ? State::kLeft : State::kIdle;
      since_ = now;
    }
    if (state_ == State::kIdle) return false;
    if (secure) {
      state_ = State::kHeld;
    } else if (state_ == State::kHeld) {
      state_ = State::kReleased;
      since_ = now;
    } else if (now - since_ >= (state_ == State::kLeft ? kSecureLag : kGrace)) {
      bool due = state_ == State::kReleased;
      state_ = State::kIdle;
      return due;
    }
    return false;
  }

  // Seconds until the next update is needed without a change of source, or 0 for none.
  // Nothing reports the end of Secure Input, so it is asked for while this waits.
  double nextCheck() const { return state_ == State::kIdle ? 0 : state_ == State::kLeft ? kSecureLag : 1; }

 private:
  // A password field changes the source up to 20 ms before it turns Secure Input on.
  static constexpr double kSecureLag = 0.1;
  // Leaving a password field brings Project Key back within milliseconds.
  static constexpr double kGrace = 3;
  enum class State { kIdle, kLeft, kHeld, kReleased };
  State state_ = State::kIdle;
  std::string source_;
  double since_ = 0;
};

class SecureInputHint {
 public:
  static SecureInputHint &Shared() {
    static SecureInputHint shared;
    return shared;
  }

  void start() {
    [NSDistributedNotificationCenter.defaultCenter addObserverForName:(__bridge NSString *)kTISNotifySelectedKeyboardInputSourceChanged
                                                               object:nil
                                                                queue:NSOperationQueue.mainQueue
                                                           usingBlock:^(NSNotification *) {
                                                             [badge_ hide];
                                                             check();
                                                           }];
    check();
  }

 private:
  void check() {
    [timer_ invalidate];
    timer_ = nil;
    TISInputSourceRef source = TISCopyCurrentKeyboardInputSource();
    if (!source) return;
    NSString *identifier = (__bridge NSString *)TISGetInputSourceProperty(source, kTISPropertyInputSourceID);
    NSString *name = (__bridge NSString *)TISGetInputSourceProperty(source, kTISPropertyLocalizedName);
    if (watch_.update(identifier.UTF8String ?: "", IsSecureEventInputEnabled(), NSProcessInfo.processInfo.systemUptime)) show(name);
    CFRelease(source);
    if (double seconds = watch_.nextCheck()) {
      timer_ = [NSTimer scheduledTimerWithTimeInterval:seconds repeats:NO block:^(NSTimer *) { check(); }];
    }
  }

  void show(NSString *source) {
    constexpr NSTimeInterval kHold = 4;  // a sentence, longer to read than a mode
    // Its own badge: hiding it must not take away the mode shown as Project Key comes back.
    if (!badge_) badge_ = [[PKModeIndicator alloc] init];
    NSString *hint = [@(Interface::Translate("目前是 %s，請切到其他 App 再切回來", PKInterfaceLanguage()))
        stringByReplacingOccurrencesOfString:@"%s" withString:source];
    // Without an input session there is no caret to ask for.
    [badge_ show:hint below:NSZeroRect hold:kHold];
    NSAccessibilityPostNotificationWithUserInfo(NSApp, NSAccessibilityAnnouncementRequestedNotification,
                                                @{NSAccessibilityAnnouncementKey : hint, NSAccessibilityPriorityKey : @(NSAccessibilityPriorityHigh)});
  }

  SecureInputWatch watch_;
  NSTimer *timer_ = nil;
  PKModeIndicator *badge_ = nil;
};

}  // namespace ProjectKey
