// ProjectKeySecure.dll, loaded as the text service loads it on the secure desktop: with no server,
// Zhuyin typed into it composes and Enter commits it. Its arguments are the dictionary every test gets and the DLL, beside its models.
#undef NDEBUG
#include <cassert>
#include <cstdio>
#include <filesystem>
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

// An update moves the models aside while a secure host still has the engine loaded, so none may be held
// in a way that forbids renaming it. Asking for DELETE access says whether it would be allowed.
bool AllRenamable(const std::filesystem::path& models) {
  bool renamable = true;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(models)) {
    const std::filesystem::path extension = entry.path().extension();
    if (extension != L".txt" && extension != L".bin" && extension != L".tsv" && extension != L".pklx") continue;
    HANDLE file = CreateFileW(entry.path().c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
      std::fwprintf(stderr, L"held: %ls\n", entry.path().c_str());
      renamable = false;
    } else {
      CloseHandle(file);
    }
  }
  return renamable;
}

// An update can have a model moved away just as the first session opens; a later one must still work.
void AssertRecoversFromMissingModel(EngineClient& client, const std::filesystem::path& models) {
  const std::filesystem::path dictionary = models / "data.txt";
  const std::filesystem::path aside = models / "data.txt.aside";
  std::filesystem::rename(dictionary, aside);
  KeyEvent key;
  key.characters = "s";
  const bool answered = client.send({Protocol::Request::kKeyDown, key}).has_value();
  std::filesystem::rename(aside, dictionary);  // before the assert, which would leave the dictionary away
  assert(!answered);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  assert(argc == 3);
  UseDefaultSettings();
  EngineClient client;
  client.useSecureEngine(argv[2]);
  const std::filesystem::path models = std::filesystem::path(argv[2]).parent_path();
  AssertRecoversFromMissingModel(client, models);
  std::string composition;
  assert(Type(client, "su3cl3", composition).empty());
  assert(composition == "\xE4\xBD\xA0\xE5\xA5\xBD");  // 你好
  assert(Type(client, "\n", composition) == "\xE4\xBD\xA0\xE5\xA5\xBD");
  assert(AllRenamable(models));
  RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
  RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\ProjectKeySecureEngineTest");
  std::puts("SecureEngineTest passed");
  return 0;
}
