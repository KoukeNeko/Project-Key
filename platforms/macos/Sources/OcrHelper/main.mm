// On-demand Shottr-style screen OCR helper for macOS (Contents/Helpers/ProjectKeyOCR).
// Runs outside the input method process so Vision and ScreenCaptureKit memory returns to the OS
// as soon as the Toast disappears. Captures displays in memory, lets the user drag-select a region,
// runs Apple Vision (VNRecognizeTextRequest + VNDetectBarcodesRequest) or the optional local OCR
// model helper over OcrProtocol.h, copies/inserts the result, and shows a non-activating Toast
// with one-click line-break toggling and safe QR URL opening.
#import <Carbon/Carbon.h>
#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <Vision/Vision.h>

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "common/InterfaceMessages.h"
#include "common/PanelMetrics.h"
#include "common/Settings.h"
#include "ocr/OcrModel.h"
#include "ocr/OcrPostProcess.h"
#include "ocr/OcrProtocol.h"
#include "ocr/OcrState.h"

using namespace ProjectKey;
using namespace ProjectKey::Ocr;

namespace {

NSUserDefaults *SharedDefaults() {
  static NSUserDefaults *defaults = [[NSUserDefaults alloc] initWithSuiteName:@"org.projectkey.SharedSettings"];
  return defaults;
}

int InterfaceLanguage() {
  NSInteger choice = [SharedDefaults() integerForKey:@"InterfaceLanguage"];
  if (choice > 0) return static_cast<int>(choice) - 1;
  NSString *locale = NSLocale.preferredLanguages.firstObject;
  if ([locale hasPrefix:@"ja"]) return 3;
  if (![locale hasPrefix:@"zh"]) return 2;
  return [locale containsString:@"Hans"] ? 1 : 0;
}

NSString *Tr(const char *source) {
  return @(Interface::Translate(source, InterfaceLanguage()));
}

NSString *FormatCount(const char *templateKey, uint32_t count) {
  std::string text = Interface::Translate(templateKey, InterfaceLanguage());
  size_t pos = text.find("%s");
  if (pos != std::string::npos) text.replace(pos, 2, std::to_string(count));
  return @(text.c_str());
}

NSColor *ColorFromRgb(uint32_t rgb, CGFloat alpha = 1.0) {
  return [NSColor colorWithSRGBRed:((rgb >> 16) & 0xFF) / 255.0
                             green:((rgb >> 8) & 0xFF) / 255.0
                              blue:(rgb & 0xFF) / 255.0
                             alpha:alpha];
}

uint32_t AccentRgb() {
  NSUserDefaults *d = SharedDefaults();
  int theme = [d objectForKey:@"ThemeColor"] ? static_cast<int>([d integerForKey:@"ThemeColor"])
                                             : Settings::DefaultValue(Setting::kThemeColor);
  uint32_t custom = [d objectForKey:@"CustomThemeColor"]
                        ? static_cast<uint32_t>([d integerForKey:@"CustomThemeColor"])
                        : static_cast<uint32_t>(Settings::DefaultValue(Setting::kCustomThemeColor));
  uint32_t systemColor = Metrics::Colors::kNoColor;
  if (NSColor *sys = [NSColor.controlAccentColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace]) {
    uint32_t r = static_cast<uint32_t>(std::lround(sys.redComponent * 255.0));
    uint32_t g = static_cast<uint32_t>(std::lround(sys.greenComponent * 255.0));
    uint32_t b = static_cast<uint32_t>(std::lround(sys.blueComponent * 255.0));
    systemColor = (r << 16) | (g << 8) | b;
  }
  return Metrics::Colors::ThemeOf(theme, systemColor, custom).accent;
}

std::filesystem::path UserDataDir() {
  if (const char *overrideDir = std::getenv("PROJECTKEY_DATA_DIR"); overrideDir && *overrideDir) {
    return overrideDir;
  }
  if (const char *home = std::getenv("HOME"); home && *home) {
    return std::filesystem::path(home) / "Library/Application Support/ProjectKey";
  }
  return {};
}

void CopyToClipboard(const std::string &utf8) {
  NSPasteboard *pb = NSPasteboard.generalPasteboard;
  [pb clearContents];
  [pb setString:@(utf8.c_str()) forType:NSPasteboardTypeString];
}

// Emits a single insert command on stdout so PKInputController can insert into the focused field
// without entering learning records or typing statistics.
void EmitInsert(const std::string &utf8) {
  if (utf8.empty()) return;
  uint32_t len = static_cast<uint32_t>(utf8.size());
  const uint8_t header[4] = {
      static_cast<uint8_t>(len & 0xFFu),
      static_cast<uint8_t>((len >> 8) & 0xFFu),
      static_cast<uint8_t>((len >> 16) & 0xFFu),
      static_cast<uint8_t>((len >> 24) & 0xFFu),
  };
  (void)write(STDOUT_FILENO, header, 4);
  const char *p = utf8.data();
  size_t remaining = utf8.size();
  while (remaining > 0) {
    ssize_t n = write(STDOUT_FILENO, p, remaining);
    if (n < 0) {
      if (errno == EINTR) continue;
      break;
    }
    p += n;
    remaining -= static_cast<size_t>(n);
  }
}

using SteadyClock = std::chrono::steady_clock;

int RemainingMs(SteadyClock::time_point deadline) {
  auto now = SteadyClock::now();
  if (now >= deadline) return 0;
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
  return static_cast<int>(std::clamp<long long>(ms, 1, 60000));
}

bool WriteAllFdUntil(int fd, const void *data, size_t bytes, SteadyClock::time_point deadline) {
  const auto *p = static_cast<const uint8_t *>(data);
  while (bytes > 0) {
    int timeout = RemainingMs(deadline);
    if (timeout == 0) return false;
    struct pollfd pfd{fd, POLLOUT, 0};
    int pr = poll(&pfd, 1, timeout);
    if (pr < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    if (pr == 0) return false;
    ssize_t n = write(fd, p, bytes);
    if (n < 0) {
      if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
      return false;
    }
    if (n == 0) return false;
    p += n;
    bytes -= static_cast<size_t>(n);
  }
  return true;
}

bool ReadAllFdUntil(int fd, void *data, size_t bytes, SteadyClock::time_point deadline) {
  auto *p = static_cast<uint8_t *>(data);
  while (bytes > 0) {
    int timeout = RemainingMs(deadline);
    if (timeout == 0) return false;
    struct pollfd pfd{fd, POLLIN, 0};
    int pr = poll(&pfd, 1, timeout);
    if (pr < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    if (pr == 0) return false;
    ssize_t n = read(fd, p, bytes);
    if (n < 0) {
      if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
      return false;
    }
    if (n == 0) return false;
    p += n;
    bytes -= static_cast<size_t>(n);
  }
  return true;
}

bool WaitChildUntil(pid_t pid, SteadyClock::time_point deadline) {
  int status = 0;
  for (;;) {
    pid_t r = waitpid(pid, &status, WNOHANG);
    if (r == pid) return WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if (r < 0) return errno == ECHILD;
    if (SteadyClock::now() >= deadline) {
      kill(pid, SIGKILL);
      (void)waitpid(pid, &status, 0);
      return false;
    }
    usleep(10000);
  }
}

// Optional downloaded local OCR model helper (<userData>/ocr/<version>/ocr-model) over OcrProtocol.h.
bool TryModelHelper(const std::filesystem::path &modelDir, CGImageRef image, bool detectQr,
                    std::vector<OcrBlock> &blocks, std::vector<OcrBarcode> &barcodes) {
  std::filesystem::path helper = modelDir / OcrModel::kRunnerName;
  if (access(helper.c_str(), X_OK) != 0) return false;

  uint32_t w = static_cast<uint32_t>(CGImageGetWidth(image));
  uint32_t h = static_cast<uint32_t>(CGImageGetHeight(image));
  if (w == 0 || h == 0 || w > OcrIPC::kMaxImageWidth || h > OcrIPC::kMaxImageHeight) return false;

  std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4u);
  CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
  uint32_t bitmapInfo =
      static_cast<uint32_t>(kCGImageAlphaPremultipliedLast) | static_cast<uint32_t>(kCGBitmapByteOrder32Big);
  CGContextRef ctx = CGBitmapContextCreate(rgba.data(), w, h, 8, w * 4u, cs, bitmapInfo);
  CGColorSpaceRelease(cs);
  if (!ctx) return false;
  CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), image);
  CGContextRelease(ctx);

  OcrIPC::Request req;
  req.width = w;
  req.height = h;
  req.stride = w * 4u;
  req.format = OcrIPC::PixelFormat::kRgba8;
  req.detectQrCode = detectQr;
  req.languages = {"zh-Hant", "zh-Hans", "en-US", "ja-JP"};
  req.pixels = std::move(rgba);
  std::vector<uint8_t> wire;
  if (!OcrIPC::EncodeRequest(req, wire)) return false;

  int toChild[2]{-1, -1}, fromChild[2]{-1, -1};
  if (pipe(toChild) != 0 || pipe(fromChild) != 0) {
    if (toChild[0] >= 0) close(toChild[0]);
    if (toChild[1] >= 0) close(toChild[1]);
    if (fromChild[0] >= 0) close(fromChild[0]);
    if (fromChild[1] >= 0) close(fromChild[1]);
    return false;
  }

  pid_t pid = fork();
  if (pid < 0) {
    close(toChild[0]);
    close(toChild[1]);
    close(fromChild[0]);
    close(fromChild[1]);
    return false;
  }
  if (pid == 0) {
    dup2(toChild[0], STDIN_FILENO);
    dup2(fromChild[1], STDOUT_FILENO);
    close(toChild[0]);
    close(toChild[1]);
    close(fromChild[0]);
    close(fromChild[1]);
    execl(helper.c_str(), helper.c_str(), modelDir.c_str(), static_cast<char *>(nullptr));
    _exit(127);
  }
  close(toChild[0]);
  close(fromChild[1]);
  fcntl(toChild[1], F_SETFL, fcntl(toChild[1], F_GETFL, 0) | O_NONBLOCK);
  fcntl(fromChild[0], F_SETFL, fcntl(fromChild[0], F_GETFL, 0) | O_NONBLOCK);

  auto deadline = SteadyClock::now() + std::chrono::seconds(15);
  uint32_t reqLen = static_cast<uint32_t>(wire.size());
  bool ok = WriteAllFdUntil(toChild[1], &reqLen, sizeof(reqLen), deadline) &&
            WriteAllFdUntil(toChild[1], wire.data(), wire.size(), deadline);
  close(toChild[1]);

  uint32_t respLen = 0;
  std::vector<uint8_t> respWire;
  if (ok && ReadAllFdUntil(fromChild[0], &respLen, sizeof(respLen), deadline) && respLen > 0 &&
      respLen <= OcrIPC::kMaxFrameBytes) {
    respWire.resize(respLen);
    ok = ReadAllFdUntil(fromChild[0], respWire.data(), respLen, deadline);
  } else {
    ok = false;
  }
  close(fromChild[0]);
  if (!ok) {
    kill(pid, SIGKILL);
    int status = 0;
    (void)waitpid(pid, &status, 0);
    return false;
  }
  (void)WaitChildUntil(pid, deadline);

  OcrIPC::Response resp;
  if (!ok || !OcrIPC::DecodeResponse(respWire.data(), respWire.size(), resp) || resp.status != OcrIPC::Status::kOk) {
    return false;
  }
  blocks = std::move(resp.blocks);
  barcodes = std::move(resp.barcodes);
  return true;
}

// Apple Vision recognition (exact same native technology as Shottr: text + QR codes on-device).
bool RecognizeWithVision(CGImageRef image, bool detectQr, std::vector<OcrBlock> &blocks,
                         std::vector<OcrBarcode> &barcodes) {
  if (!image) return false;
  NSMutableArray<VNRequest *> *requests = [NSMutableArray array];

  VNRecognizeTextRequest *textReq = [[VNRecognizeTextRequest alloc] init];
  textReq.recognitionLevel = VNRequestTextRecognitionLevelAccurate;
  textReq.usesLanguageCorrection = YES;
  textReq.automaticallyDetectsLanguage = YES;
  textReq.recognitionLanguages = @[ @"zh-Hant", @"zh-Hans", @"en-US", @"ja-JP" ];
  [requests addObject:textReq];

  VNDetectBarcodesRequest *qrReq = nil;
  if (detectQr) {
    qrReq = [[VNDetectBarcodesRequest alloc] init];
    qrReq.symbologies = @[ VNBarcodeSymbologyQR ];
    [requests addObject:qrReq];
  }

  VNImageRequestHandler *handler = [[VNImageRequestHandler alloc] initWithCGImage:image options:@{}];
  NSError *error = nil;
  if (![handler performRequests:requests error:&error]) {
    return false;
  }

  if (qrReq) {
    for (VNBarcodeObservation *obs in qrReq.results) {
      if (obs.payloadStringValue.length > 0) {
        barcodes.push_back({"QR", obs.payloadStringValue.UTF8String});
      }
    }
  }

  for (VNRecognizedTextObservation *obs in textReq.results) {
    VNRecognizedText *top = [obs topCandidates:1].firstObject;
    if (!top || top.string.length == 0) continue;
    CGRect bb = obs.boundingBox;  // Vision origin is bottom-left; convert to top-left
    OcrBlock block;
    block.text = top.string.UTF8String;
    block.box = {
        static_cast<float>(bb.origin.x),
        static_cast<float>(1.0 - bb.origin.y - bb.size.height),
        static_cast<float>(bb.size.width),
        static_cast<float>(bb.size.height),
        top.confidence,
    };
    blocks.push_back(std::move(block));
  }
  return true;
}

CGImageRef CaptureDisplayImage(NSScreen *screen) {
  NSNumber *num = screen.deviceDescription[@"NSScreenNumber"];
  if (!num) return nullptr;
  CGDirectDisplayID displayId = static_cast<CGDirectDisplayID>(num.unsignedIntValue);

  if (@available(macOS 14.0, *)) {
    __block CGImageRef captured = nullptr;
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    [SCShareableContent getShareableContentExcludingDesktopWindows:NO
                                               onScreenWindowsOnly:YES
                                                 completionHandler:^(SCShareableContent *content, NSError *) {
                                                   SCDisplay *target = nil;
                                                   for (SCDisplay *d in content.displays) {
                                                     if (d.displayID == displayId) {
                                                       target = d;
                                                       break;
                                                     }
                                                   }
                                                   if (!target) {
                                                     dispatch_semaphore_signal(sem);
                                                     return;
                                                   }
                                                   SCContentFilter *filter =
                                                       [[SCContentFilter alloc] initWithDisplay:target excludingWindows:@[]];
                                                   SCStreamConfiguration *cfg = [[SCStreamConfiguration alloc] init];
                                                   CGFloat scale = screen.backingScaleFactor;
                                                   cfg.width = static_cast<size_t>(std::lround(screen.frame.size.width * scale));
                                                   cfg.height = static_cast<size_t>(std::lround(screen.frame.size.height * scale));
                                                   cfg.showsCursor = NO;
                                                   [SCScreenshotManager captureImageWithFilter:filter
                                                                                 configuration:cfg
                                                                             completionHandler:^(CGImageRef img, NSError *) {
                                                                               if (img) captured = CGImageRetain(img);
                                                                               dispatch_semaphore_signal(sem);
                                                                             }];
                                                 }];
    dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC));
    if (captured) return captured;
  }

  using LegacyCaptureFn = CGImageRef (*)(CGDirectDisplayID);
  if (auto legacy = reinterpret_cast<LegacyCaptureFn>(dlsym(RTLD_DEFAULT, "CGDisplayCreateImage"))) {
    return legacy(displayId);
  }
  return nullptr;
}

}  // namespace

// MARK: Shottr-Style Selection Overlay

@class PKOcrOverlayWindow;

@interface PKOcrOverlayView : NSView
@property(nonatomic) CGImageRef snapshot;
@property(nonatomic, strong) NSColor *accentColor;
@property(nonatomic, copy) NSString *hintText;
@property(nonatomic, copy) void (^onFinish)(BOOL accepted, NSRect selectionInView, BOOL invertBreaks);
@end

@implementation PKOcrOverlayView {
  BOOL _dragging;
  BOOL _panning;
  NSPoint _anchor;
  NSPoint _current;
  NSPoint _panLast;
  SelectionRect _selection;
}

- (BOOL)acceptsFirstMouse:(NSEvent *)event {
  return YES;
}

- (BOOL)acceptsFirstResponder {
  return YES;
}

- (void)resetCursorRects {
  [self addCursorRect:self.bounds cursor:NSCursor.crosshairCursor];
}

- (void)updateTrackingAreas {
  [super updateTrackingAreas];
  for (NSTrackingArea *area in self.trackingAreas) [self removeTrackingArea:area];
  NSTrackingArea *area = [[NSTrackingArea alloc]
      initWithRect:self.bounds
           options:NSTrackingMouseMoved | NSTrackingActiveAlways | NSTrackingInVisibleRect
             owner:self
          userInfo:nil];
  [self addTrackingArea:area];
}

- (void)mouseMoved:(NSEvent *)event {
  _current = [self convertPoint:event.locationInWindow fromView:nil];
  [self setNeedsDisplay:YES];
}

- (void)mouseDown:(NSEvent *)event {
  _dragging = YES;
  _panning = NO;
  _anchor = [self convertPoint:event.locationInWindow fromView:nil];
  _current = _anchor;
  _selection = SelectionRect::FromPoints(static_cast<int32_t>(_anchor.x), static_cast<int32_t>(_anchor.y),
                                         static_cast<int32_t>(_current.x), static_cast<int32_t>(_current.y));
  [self setNeedsDisplay:YES];
}

- (void)mouseDragged:(NSEvent *)event {
  if (!_dragging) return;
  NSPoint pt = [self convertPoint:event.locationInWindow fromView:nil];
  int32_t bw = static_cast<int32_t>(self.bounds.size.width);
  int32_t bh = static_cast<int32_t>(self.bounds.size.height);
  if (_panning) {
    int32_t dx = static_cast<int32_t>(std::lround(pt.x - _panLast.x));
    int32_t dy = static_cast<int32_t>(std::lround(pt.y - _panLast.y));
    _selection = _selection.movedBy(dx, dy).clampedTo(0, 0, bw, bh);
    _anchor.x += dx;
    _anchor.y += dy;
    _panLast = pt;
  } else {
    _selection = SelectionRect::FromPoints(static_cast<int32_t>(_anchor.x), static_cast<int32_t>(_anchor.y),
                                           static_cast<int32_t>(pt.x), static_cast<int32_t>(pt.y))
                     .clippedTo(0, 0, bw, bh);
  }
  _current = pt;
  [self setNeedsDisplay:YES];
}

- (void)mouseUp:(NSEvent *)event {
  if (!_dragging) return;
  _dragging = NO;
  _panning = NO;
  BOOL invert = (event.modifierFlags & NSEventModifierFlagShift) != 0;
  BOOL ok = _selection.isValid();
  NSRect rect = NSMakeRect(_selection.x, _selection.y, _selection.width, _selection.height);
  if (self.onFinish) self.onFinish(ok, rect, invert);
}

- (void)rightMouseDown:(NSEvent *)event {
  if (self.onFinish) self.onFinish(NO, NSZeroRect, NO);
}

- (void)keyDown:(NSEvent *)event {
  if (event.keyCode == kVK_Escape) {
    if (self.onFinish) self.onFinish(NO, NSZeroRect, NO);
    return;
  }
  if (event.keyCode == kVK_Space && _dragging && !_panning) {
    _panning = YES;
    _panLast = _current;
  }
}

- (void)keyUp:(NSEvent *)event {
  if (event.keyCode == kVK_Space) _panning = NO;
}

- (void)drawRect:(NSRect)dirtyRect {
  CGContextRef ctx = NSGraphicsContext.currentContext.CGContext;
  if (!ctx || !self.snapshot) return;

  CGContextDrawImage(ctx, self.bounds, self.snapshot);
  [[NSColor colorWithWhite:0.0 alpha:0.38] setFill];
  NSRectFillUsingOperation(self.bounds, NSCompositingOperationSourceOver);

  if (_dragging && _selection.width > 0 && _selection.height > 0) {
    NSRect sel = NSMakeRect(_selection.x, _selection.y, _selection.width, _selection.height);
    CGContextSaveGState(ctx);
    CGContextClipToRect(ctx, sel);
    CGContextDrawImage(ctx, self.bounds, self.snapshot);
    CGContextRestoreGState(ctx);

    NSBezierPath *border = [NSBezierPath bezierPathWithRect:NSInsetRect(sel, 1.0, 1.0)];
    border.lineWidth = 2.0;
    [self.accentColor setStroke];
    [border stroke];

    NSString *dim = [NSString stringWithFormat:@"%d × %d", _selection.width, _selection.height];
    NSDictionary *attrs = @{
      NSFontAttributeName : [NSFont monospacedDigitSystemFontOfSize:12 weight:NSFontWeightMedium],
      NSForegroundColorAttributeName : NSColor.whiteColor,
    };
    NSSize sz = [dim sizeWithAttributes:attrs];
    CGFloat pillW = sz.width + 16;
    CGFloat pillH = sz.height + 6;
    CGFloat pillX = std::clamp(sel.origin.x, (CGFloat)8.0, std::max((CGFloat)8.0, self.bounds.size.width - pillW - 8.0));
    CGFloat pillY = NSMaxY(sel) + pillH + 8 <= self.bounds.size.height ? NSMaxY(sel) + 6
                                                                       : std::max((CGFloat)8.0, sel.origin.y - pillH - 6);
    NSRect pill = NSMakeRect(pillX, pillY, pillW, pillH);
    [[NSColor colorWithWhite:0.08 alpha:0.86] setFill];
    [[NSBezierPath bezierPathWithRoundedRect:pill xRadius:6 yRadius:6] fill];
    [dim drawAtPoint:NSMakePoint(pillX + 8, pillY + 3) withAttributes:attrs];
  } else {
    [[NSColor colorWithWhite:1.0 alpha:0.45] setStroke];
    NSBezierPath *v = [NSBezierPath bezierPath];
    [v moveToPoint:NSMakePoint(_current.x, 0)];
    [v lineToPoint:NSMakePoint(_current.x, self.bounds.size.height)];
    [v stroke];
    NSBezierPath *h = [NSBezierPath bezierPath];
    [h moveToPoint:NSMakePoint(0, _current.y)];
    [h lineToPoint:NSMakePoint(self.bounds.size.width, _current.y)];
    [h stroke];
  }

  if (self.hintText.length > 0) {
    NSDictionary *attrs = @{
      NSFontAttributeName : [NSFont systemFontOfSize:13 weight:NSFontWeightMedium],
      NSForegroundColorAttributeName : NSColor.whiteColor,
    };
    NSSize sz = [self.hintText sizeWithAttributes:attrs];
    CGFloat barW = sz.width + 28;
    CGFloat barH = sz.height + 14;
    NSRect bar = NSMakeRect((self.bounds.size.width - barW) * 0.5, 34, barW, barH);
    [[NSColor colorWithWhite:0.08 alpha:0.84] setFill];
    [[NSBezierPath bezierPathWithRoundedRect:bar xRadius:10 yRadius:10] fill];
    [self.hintText drawAtPoint:NSMakePoint(bar.origin.x + 14, bar.origin.y + 7) withAttributes:attrs];
  }
}

@end

@interface PKOcrOverlayWindow : NSWindow
@end

@implementation PKOcrOverlayWindow
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }
@end

// MARK: Shottr-Style Non-Activating Toast Panel

@interface PKOcrToastPanel : NSPanel
@end

@implementation PKOcrToastPanel
- (BOOL)canBecomeKeyWindow { return NO; }
- (BOOL)canBecomeMainWindow { return NO; }
@end

@interface PKOcrToastController : NSObject
- (void)showResult:(OcrResult)result keepBreaks:(BOOL)keepBreaks action:(OcrAction)action
        permission:(BOOL)missingPermission screen:(NSScreen *)screen;
@end

@implementation PKOcrToastController {
  PKOcrToastPanel *_panel;
  NSTextField *_titleLabel;
  NSTextField *_previewLabel;
  NSButton *_toggleButton;
  NSTimer *_dismissTimer;
  OcrSessionState _session;
  OcrAction _action;
  BOOL _missingPermission;
}

- (NSString *)headerString {
  if (_missingPermission) return Tr("螢幕錄製權限");
  const OcrResult &res = _session.lastResult();
  if (res.empty()) return Tr("未偵測到文字");
  uint32_t chars = CountChars(_session.activeText());
  if (_action == OcrAction::kCopyAndInsert) return FormatCount("已複製並輸入 %s 字", chars);
  if (_action == OcrAction::kInsert) return FormatCount("已輸入 %s 字", chars);
  if (res.kind == OcrKind::kBarcode) return Tr("已複製 QR Code");
  return FormatCount("已複製 %s 字", chars);
}

- (void)scheduleDismiss:(NSTimeInterval)seconds {
  [_dismissTimer invalidate];
  _dismissTimer = [NSTimer scheduledTimerWithTimeInterval:seconds
                                                  repeats:NO
                                                    block:^(NSTimer *) {
                                                      [NSApp terminate:nil];
                                                    }];
}

- (void)onToggleLineBreaks:(id)sender {
  if (auto updated = _session.toggleLineBreaks()) {
    if (_action != OcrAction::kInsert) {
      CopyToClipboard(*updated);
    }
    _titleLabel.stringValue = [self headerString];
    _previewLabel.stringValue = @(FormatPreview(*updated, 3, 140).c_str());
    _toggleButton.title = Tr(_session.keepLineBreaks() ? "移除換行" : "保留換行");
    [self scheduleDismiss:4.2];
  }
}

- (void)onOpenUrl:(id)sender {
  const std::string &url = _session.lastResult().openableUrl;
  if (!url.empty()) {
    NSURL *nsUrl = [NSURL URLWithString:@(url.c_str())];
    if (nsUrl) [NSWorkspace.sharedWorkspace openURL:nsUrl];
  }
  [NSApp terminate:nil];
}

- (void)onInsert:(id)sender {
  EmitInsert(_session.activeText());
  [NSApp terminate:nil];
}

- (void)onOpenPermission:(id)sender {
  CGRequestScreenCaptureAccess();
  NSURL *url = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture"];
  if (url) [NSWorkspace.sharedWorkspace openURL:url];
  [NSApp terminate:nil];
}

- (void)showResult:(OcrResult)result keepBreaks:(BOOL)keepBreaks action:(OcrAction)action
        permission:(BOOL)missingPermission screen:(NSScreen *)screen {
  _action = action;
  _missingPermission = missingPermission;
  uint64_t gen = _session.beginCapture(keepBreaks);
  _session.beginRecognize(gen, false);
  _session.complete(gen, std::move(result));

  const OcrResult &res = _session.lastResult();
  BOOL hasBody = _missingPermission || !res.empty();
  CGFloat width = 360;
  CGFloat height = hasBody ? 138 : 52;
  NSRect visible = (screen ?: NSScreen.mainScreen).visibleFrame;
  NSRect frame = NSMakeRect(NSMaxX(visible) - width - 18, visible.origin.y + 18, width, height);

  _panel = [[PKOcrToastPanel alloc]
      initWithContentRect:frame
                styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                  backing:NSBackingStoreBuffered
                    defer:NO];
  _panel.level = NSFloatingWindowLevel;
  _panel.opaque = NO;
  _panel.backgroundColor = NSColor.clearColor;
  _panel.hasShadow = YES;
  _panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorTransient;

  NSVisualEffectView *bg = [[NSVisualEffectView alloc] initWithFrame:NSMakeRect(0, 0, width, height)];
  bg.material = NSVisualEffectMaterialHUDWindow;
  bg.state = NSVisualEffectStateActive;
  bg.wantsLayer = YES;
  bg.layer.cornerRadius = 12;
  bg.layer.masksToBounds = YES;
  bg.layer.borderWidth = 1;
  bg.layer.borderColor = [NSColor colorWithWhite:1.0 alpha:0.16].CGColor;
  _panel.contentView = bg;

  NSView *accentBar = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 4, height)];
  accentBar.wantsLayer = YES;
  accentBar.layer.backgroundColor = ColorFromRgb(AccentRgb()).CGColor;
  [bg addSubview:accentBar];

  _titleLabel = [NSTextField labelWithString:[self headerString]];
  _titleLabel.font = [NSFont systemFontOfSize:13.5 weight:NSFontWeightSemibold];
  _titleLabel.frame = NSMakeRect(16, height - 30, width - 28, 20);
  [bg addSubview:_titleLabel];

  if (hasBody) {
    NSString *bodyText = _missingPermission
                             ? Tr("需要「螢幕錄製」權限才能擷取畫面文字，影像僅在本機處理，不會儲存或上傳")
                             : @(FormatPreview(_session.activeText(), 3, 140).c_str());
    _previewLabel = [NSTextField wrappingLabelWithString:bodyText];
    _previewLabel.font = [NSFont systemFontOfSize:12];
    _previewLabel.textColor = NSColor.secondaryLabelColor;
    _previewLabel.maximumNumberOfLines = 3;
    _previewLabel.frame = NSMakeRect(16, 44, width - 28, height - 78);
    [bg addSubview:_previewLabel];

    __block CGFloat bx = 16;
    NSButton * (^addBtn)(NSString *, SEL) = ^NSButton *(NSString *title, SEL sel) {
      NSButton *btn = [NSButton buttonWithTitle:title target:self action:sel];
      btn.bezelStyle = NSBezelStyleRounded;
      btn.controlSize = NSControlSizeSmall;
      [btn sizeToFit];
      btn.frame = NSMakeRect(bx, 11, btn.frame.size.width + 6, 24);
      [bg addSubview:btn];
      bx += btn.frame.size.width + 8;
      return btn;
    };

    if (_missingPermission) {
      addBtn(Tr("要求權限…"), @selector(onOpenPermission:));
    } else {
      if (res.canToggleLineBreaks() && _action != OcrAction::kInsert) {
        _toggleButton = addBtn(Tr(_session.keepLineBreaks() ? "移除換行" : "保留換行"), @selector(onToggleLineBreaks:));
      }
      if (!res.openableUrl.empty()) {
        addBtn(Tr("開啟連結"), @selector(onOpenUrl:));
      }
      if (_action == OcrAction::kCopy) {
        addBtn(Tr("插入"), @selector(onInsert:));
      }
    }
  }

  NSTrackingArea *hover = [[NSTrackingArea alloc]
      initWithRect:bg.bounds
           options:NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways
             owner:self
          userInfo:nil];
  [bg addTrackingArea:hover];

  [_panel orderFrontRegardless];
  [self scheduleDismiss:4.2];
}

- (void)mouseEntered:(NSEvent *)event {
  [_dismissTimer invalidate];
}

- (void)mouseExited:(NSEvent *)event {
  [self scheduleDismiss:1.5];
}

@end

// MARK: App Controller

@interface PKOcrAppDelegate : NSObject <NSApplicationDelegate>
@end

@implementation PKOcrAppDelegate {
  NSMutableArray<PKOcrOverlayWindow *> *_windows;
  std::vector<CGImageRef> _snapshots;
  PKOcrToastController *_toast;
  BOOL _finished;
}

- (void)closeOverlays {
  for (PKOcrOverlayWindow *w in _windows) [w orderOut:nil];
  [_windows removeAllObjects];
}

- (void)releaseSnapshots {
  for (CGImageRef img : _snapshots) {
    if (img) CGImageRelease(img);
  }
  _snapshots.clear();
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
  if (!CGPreflightScreenCaptureAccess()) {
    CGRequestScreenCaptureAccess();
    _toast = [[PKOcrToastController alloc] init];
    [_toast showResult:{} keepBreaks:YES action:OcrAction::kCopy permission:YES screen:NSScreen.mainScreen];
    return;
  }

  _windows = [NSMutableArray array];
  NSColor *accent = ColorFromRgb(AccentRgb());
  NSString *hint = Tr("拖曳框選文字或 QR Code · 按住空白鍵移動 · Esc 取消");

  for (NSScreen *screen in NSScreen.screens) {
    CGImageRef shot = CaptureDisplayImage(screen);
    if (!shot) continue;
    _snapshots.push_back(shot);

    PKOcrOverlayWindow *win = [[PKOcrOverlayWindow alloc]
        initWithContentRect:screen.frame
                  styleMask:NSWindowStyleMaskBorderless
                    backing:NSBackingStoreBuffered
                      defer:NO];
    win.level = NSScreenSaverWindowLevel;
    win.opaque = YES;
    win.hasShadow = NO;
    win.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;

    PKOcrOverlayView *view = [[PKOcrOverlayView alloc] initWithFrame:NSMakeRect(0, 0, screen.frame.size.width, screen.frame.size.height)];
    view.snapshot = shot;
    view.accentColor = accent;
    view.hintText = hint;
    PKOcrAppDelegate *__weak weakSelf = self;
    view.onFinish = ^(BOOL accepted, NSRect selInView, BOOL invertBreaks) {
      [weakSelf handleSelection:accepted rect:selInView onScreen:screen snapshot:shot invertBreaks:invertBreaks];
    };
    win.contentView = view;
    [win makeKeyAndOrderFront:nil];
    [_windows addObject:win];
  }

  if (_windows.count == 0) {
    [NSApp terminate:nil];
    return;
  }
  [NSApp activateIgnoringOtherApps:YES];
  [NSCursor.crosshairCursor set];
}

- (void)handleSelection:(BOOL)accepted rect:(NSRect)selInView onScreen:(NSScreen *)screen
               snapshot:(CGImageRef)snapshot invertBreaks:(BOOL)invertBreaks {
  if (_finished) return;
  _finished = YES;

  CGImageRef cropped = nullptr;
  if (accepted && snapshot) {
    CGFloat imgW = static_cast<CGFloat>(CGImageGetWidth(snapshot));
    CGFloat imgH = static_cast<CGFloat>(CGImageGetHeight(snapshot));
    CGFloat sx = imgW / std::max((CGFloat)1.0, screen.frame.size.width);
    CGFloat sy = imgH / std::max((CGFloat)1.0, screen.frame.size.height);
    // NSView origin is bottom-left; CGImageCreateWithImageInRect origin is top-left.
    CGRect cropRect = CGRectMake(
        selInView.origin.x * sx,
        (screen.frame.size.height - NSMaxY(selInView)) * sy,
        selInView.size.width * sx,
        selInView.size.height * sy);
    cropped = CGImageCreateWithImageInRect(snapshot, CGRectIntegral(cropRect));
  }

  [self closeOverlays];
  [self releaseSnapshots];

  if (!cropped) {
    [NSApp terminate:nil];
    return;
  }

  NSUserDefaults *d = SharedDefaults();
  bool keepBreaks = [d objectForKey:@"OcrKeepLineBreaks"]
                        ? [d boolForKey:@"OcrKeepLineBreaks"]
                        : (Settings::DefaultValue(Setting::kOcrKeepLineBreaks) != 0);
  if (invertBreaks) keepBreaks = !keepBreaks;
  bool detectQr = [d objectForKey:@"OcrQrCode"]
                      ? [d boolForKey:@"OcrQrCode"]
                      : (Settings::DefaultValue(Setting::kOcrQrCode) != 0);
  OcrAction action = static_cast<OcrAction>(
      std::clamp<int>([d objectForKey:@"OcrAction"] ? static_cast<int>([d integerForKey:@"OcrAction"]) : 0, 0, 2));
  OcrEngineMode engineMode = static_cast<OcrEngineMode>(
      std::clamp<int>([d objectForKey:@"OcrEngine"] ? static_cast<int>([d integerForKey:@"OcrEngine"]) : 0, 0, 1));

  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    std::vector<OcrBlock> blocks;
    std::vector<OcrBarcode> barcodes;
    bool ok = false;
    if (engineMode == OcrEngineMode::kModel) {
      std::filesystem::path modelDir = OcrModel::FindInstalled(UserDataDir());
      if (!modelDir.empty()) {
        ok = TryModelHelper(modelDir, cropped, detectQr, blocks, barcodes);
      }
    }
    if (!ok) {
      ok = RecognizeWithVision(cropped, detectQr, blocks, barcodes);
    }
    CGImageRelease(cropped);

    OcrOptions opts;
    opts.keepLineBreaks = keepBreaks;
    opts.detectQrCode = detectQr;
    opts.cleanCjkSpaces = false;  // Vision already outputs clean CJK spacing
    OcrResult result = BuildResult(blocks, barcodes, opts);

    dispatch_async(dispatch_get_main_queue(), ^{
      if (!result.empty()) {
        const std::string &text = result.text(keepBreaks);
        if (action == OcrAction::kCopy || action == OcrAction::kCopyAndInsert) {
          CopyToClipboard(text);
        }
        if (action == OcrAction::kCopyAndInsert || action == OcrAction::kInsert) {
          EmitInsert(text);
        }
      }
      self->_toast = [[PKOcrToastController alloc] init];
      [self->_toast showResult:std::move(result) keepBreaks:keepBreaks action:action permission:NO screen:screen];
    });
  });
}

@end

int main(int argc, const char *argv[]) {
  (void)argc;
  (void)argv;
  @autoreleasepool {
    signal(SIGPIPE, SIG_IGN);
    NSApplication *app = NSApplication.sharedApplication;
    app.activationPolicy = NSApplicationActivationPolicyAccessory;
    PKOcrAppDelegate *delegate = [[PKOcrAppDelegate alloc] init];
    app.delegate = delegate;
    [app run];
  }
  return 0;
}
