// 遊戲模式's chat keys for the settings window: the engine's own rule (common/GameApps.h).
#include "Returned.h"
#include <algorithm>
#include "common/GameApps.h"

// The stored list (kGameApps) with the key set to open the app's chats or not; null when the list is empty.
extern "C" __declspec(dllexport) char* SetGameChatKey(const char* stored, const char* name, const char* key, int opens) noexcept {
  auto apps = ProjectKey::ReadGameApps(stored);
  auto app = std::ranges::find(apps, name, &ProjectKey::GameApp::name);
  if (app != apps.end()) ProjectKey::SetChatKey(app->chatKeys, app->otherKeys, key, opens != 0);
  return Returned(ProjectKey::WriteGameApps(apps));
}
