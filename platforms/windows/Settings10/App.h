// The windows, each opened by App.cpp from the command line, and what the setup and welcome
// windows share.
#pragma once

#include <optional>
#include <string>

namespace ProjectKey::Settings10 {

// The installer, with the unpacked release (--setup), or the uninstaller.
void OpenSetup(std::optional<std::wstring> package);
void OpenWelcome();
void OpenWhatsNew();
bool ShouldShowWhatsNewAuto();
void OpenSettings(const wchar_t* editFile = nullptr);

// The settings window's class, which a second start brings forward instead of opening another.
constexpr wchar_t kSettingsClass[] = L"ProjectKeySettings10";

// Whether the user's language list (設定 > 時間與語言 > 語言) has Project Key.
bool IsAdded();
// Adds it there; false when Windows would not.
bool AddKeyboard();
constexpr char kAddFailed[] = "無法加入，請到「設定 > 時間與語言 > 語言」新增鍵盤";

}  // namespace ProjectKey::Settings10
