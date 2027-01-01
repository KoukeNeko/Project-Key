// Unsandboxed CLI helper inside ProjectKey.app/Contents/Helpers/ProjectKeyRegister.
//
// Invoked by pkg/postinstall, Homebrew Cask postflight, and install.sh outside App Sandbox so
// TISRegisterInputSource updates the top-level user TIS cache and stale per-app sandboxed caches
// under DARWIN_USER_CACHE_DIR can be invalidated without widening ProjectKey.app's sandbox.
#import <Foundation/Foundation.h>

#include <mach-o/dyld.h>
#include <stdio.h>

#include <cstdint>
#include <vector>

#include "InputSourceRegistration.h"

namespace {

// Pop three path components: ProjectKeyRegister -> Helpers -> Contents -> ProjectKey.app.
constexpr int kHelperBundleAncestorComponents = 3;
NSString *const kExpectedInputMethodBundleID = @"org.projectkey.inputmethod.ProjectKey";

NSURL *ResolveEnclosingAppBundleURL() {
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  if (size == 0) return nil;

  std::vector<char> path(size, '\0');
  if (_NSGetExecutablePath(path.data(), &size) != 0) return nil;

  NSURL *url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path.data()]];
  url = url.URLByResolvingSymlinksInPath;
  for (int i = 0; i < kHelperBundleAncestorComponents; ++i) {
    url = url.URLByDeletingLastPathComponent;
  }
  if (!url || ![url.pathExtension isEqualToString:@"app"]) return nil;

  BOOL isDir = NO;
  if (![NSFileManager.defaultManager fileExistsAtPath:url.path isDirectory:&isDir] || !isDir) {
    return nil;
  }
  return url;
}

}  // namespace

int main(int argc, const char *argv[]) {
  @autoreleasepool {
    if (argc > 1) {
      fprintf(stderr, "ProjectKeyRegister takes no arguments.\n");
      return 2;
    }

    NSURL *bundleURL = ResolveEnclosingAppBundleURL();
    if (!bundleURL) {
      fprintf(stderr, "ProjectKeyRegister: cannot locate enclosing .app bundle.\n");
      return 1;
    }

    NSBundle *bundle = [NSBundle bundleWithURL:bundleURL];
    if (!bundle || ![bundle.bundleIdentifier isEqualToString:kExpectedInputMethodBundleID] ||
        ![bundle.infoDictionary[@"ComponentInputModeDict"] isKindOfClass:NSDictionary.class]) {
      fprintf(stderr, "ProjectKeyRegister: invalid input method bundle at %s.\n",
              bundleURL.fileSystemRepresentation);
      return 1;
    }

    OSStatus status = ProjectKey::RegisterInputSourceAndRefreshCaches(bundle, bundleURL);
    if (status != noErr) {
      fprintf(stderr, "ProjectKeyRegister: TISRegisterInputSource failed: %d\n", (int)status);
      return 1;
    }
  }
  return 0;
}
