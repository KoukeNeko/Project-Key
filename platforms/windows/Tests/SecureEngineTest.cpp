// ProjectKeySecure.dll, loaded as the text service loads it on the secure desktop: with no server,
// Zhuyin typed into it composes and Enter commits it. Its arguments are the dictionary every test gets and the DLL, beside its models.
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <string>

#include "Common/Win.h"
#include "TextService/EngineClient.h"
#include "TextService/Globals.h"

namespace ProjectKey {
HINSTANCE gInstance = nullptr;
}

using namespace ProjectKey;

namespace {

std::string Type(EngineClient& client, const std::string& keys, std::string& composition) {
  std::string committed;
  for (char character : keys) {
    KeyEvent key;
    if (character == '\n') key.key = Key::kReturn;
    else key.characters = std::string(1, character);
    std::optional<Protocol::Reply> reply = client.send({Protocol::Request::kKeyDown, key});
    assert(reply && reply->handled);
    for (const Protocol::Operation& o : reply->operations) {
      if (o.op == Protocol::Op::kSetComposition) composition = o.composition.text;
      if (o.op == Protocol::Op::kInsertText) committed += o.text;
    }
  }
  return committed;
}

// Gives this process an empty HKEY_CURRENT_USER, so the engine runs on the default settings, as
// SYSTEM's are on the secure desktop, whatever the person running the test has chosen.
void UseDefaultSettings() {
  HKEY empty = nullptr;
  LSTATUS created = RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\ProjectKeySecureEngineTest", 0, nullptr, REG_OPTION_VOLATILE,
                                    KEY_ALL_ACCESS, nullptr, &empty, nullptr);
  assert(created == ERROR_SUCCESS);
  LSTATUS redirected = RegOverridePredefKey(HKEY_CURRENT_USER, empty);
  assert(redirected == ERROR_SUCCESS);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  assert(argc == 3);
  UseDefaultSettings();
  EngineClient client;
  client.useSecureEngine(argv[2]);
  std::string composition;
  assert(Type(client, "su3cl3", composition).empty());
  assert(composition == "\xE4\xBD\xA0\xE5\xA5\xBD");  // 你好
  assert(Type(client, "\n", composition) == "\xE4\xBD\xA0\xE5\xA5\xBD");
  RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
  RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\ProjectKeySecureEngineTest");
  std::puts("SecureEngineTest passed");
  return 0;
}
