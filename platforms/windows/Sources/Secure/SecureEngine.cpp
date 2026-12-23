#include "Secure/SecureEngine.h"

#include <windows.h>

#include <clocale>
#include <memory>
#include <mutex>
#include <string>

#include "Common/Layout.h"
#include "Common/Protocol.h"
#include "Common/Win.h"
#include "Server/CandidateWindow.h"  // gInstance, which this DLL sets for its windows
#include "Server/Panels.h"
#include "Server/RegistrySettings.h"
#include "Server/Session.h"
#include "model/Models.h"

namespace ProjectKey {
namespace {

// Everything the sessions share, made for the first one and kept for the life of the process.
struct Host {
  std::mutex lock;
  RegistrySettings settings;  // SYSTEM's own, the defaults unless someone set them
  Layout::Fonts fonts;
  Environment environment;
  bool loaded = false;

  Host() {
    // McBopomofo opens the models by narrow path, in the code page of the host app; this sets this DLL's CRT only.
    setlocale(LC_CTYPE, ".UTF8");
    // The installed models only: what the user downloaded is in a profile anyone's programs can write.
    if (!UseNewestModels(environment, Narrow(ModuleDirectory(gInstance)), "")) return;
    environment.userModel = NewUserModel();
    environment.personal = std::make_shared<PersonalModel>();
    environment.userChoices = std::make_shared<UserChoices>();
    ConfigureEnvironment(environment, settings, fonts);
    loaded = Panels::Start();  // last: a failed Host must not leave its windows' thread running
  }

  // Null when it cannot start. The next session tries again: an update may have been replacing the models.
  static Host* Shared() {
    static std::mutex making;
    static Host* host = nullptr;  // never destroyed: its windows' thread outlives every session
    std::lock_guard guard(making);
    if (!host) {
      auto made = std::make_unique<Host>();
      if (made->loaded) host = made.release();
    }
    return host;
  }
};

class SecureSession : public Session {
 public:
  explicit SecureSession(Host& host)
      : Session(host.environment, host.settings, host.lock, GetCurrentProcessId(), /*plainApp=*/true, /*learns=*/false, "") {}
};

}  // namespace
}  // namespace ProjectKey

using namespace ProjectKey;

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    gInstance = instance;  // Panels' window classes belong to this module, not to the app
    DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}

// An exception must not cross into consent.exe or LogonUI: each export reports failure instead,
// and the keys then reach the app as without an input method.
extern "C" void* ProjectKeyOpenSession() {
  try {
    Host* host = Host::Shared();
    return host ? new SecureSession(*host) : nullptr;
  } catch (...) {
    return nullptr;
  }
}

extern "C" bool ProjectKeySend(void* session, const char* request, size_t size, SecureReplySink sink, void* context) {
  try {
    Protocol::Message message;
    if (!session || !Protocol::ReadMessage(std::string(request, size), message)) return false;
    const std::string reply = static_cast<SecureSession*>(session)->answer(message);
    sink(context, reply.data(), reply.size());
    return true;
  } catch (...) {
    return false;
  }
}

extern "C" void ProjectKeyCloseSession(void* session) {
  delete static_cast<SecureSession*>(session);
}
