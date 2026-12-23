#include "Common/Win.h"

#include <sddl.h>

#include <cstdint>
#include <memory>

#include "Common/Process.h"
#include "common/PanelMetrics.h"

namespace ProjectKey {

std::wstring UserSid() {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return L"unknown";
  DWORD size = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &size);
  auto buffer = std::make_unique<BYTE[]>(size);
  std::wstring result = L"unknown";
  if (GetTokenInformation(token, TokenUser, buffer.get(), size, &size)) {
    LPWSTR sid = nullptr;
    if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer.get())->User.Sid, &sid)) {
      result = sid;
      LocalFree(sid);
    }
  }
  CloseHandle(token);
  return result;
}

std::wstring ModuleDirectory(HMODULE module) {
  wchar_t path[MAX_PATH * 2];
  DWORD n = GetModuleFileNameW(module, path, static_cast<DWORD>(std::size(path)));
  std::wstring dir(path, n);
  return dir.substr(0, dir.find_last_of(L'\\') + 1);
}

std::wstring ProcessImage(DWORD processId) {
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
  if (!process) return {};
  wchar_t path[MAX_PATH * 2];
  DWORD size = static_cast<DWORD>(std::size(path));
  std::wstring result = QueryFullProcessImageNameW(process, 0, path, &size) ? std::wstring(path, size) : std::wstring();
  CloseHandle(process);
  return result;
}

bool InAppContainer() {
  static const bool result = [] {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    DWORD isAppContainer = 0, size = sizeof(isAppContainer);
    bool ok = GetTokenInformation(token, TokenIsAppContainer, &isAppContainer, size, &size) && isAppContainer != 0;
    CloseHandle(token);
    return ok;
  }();
  return result;
}

int InterfaceLanguageIndex() {
  DWORD value = 0, size = sizeof(value);
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\ProjectKey", L"InterfaceLanguage", RRF_RT_REG_DWORD,
                   nullptr, &value, &size) == ERROR_SUCCESS && value >= 1 && value <= 4)
    return static_cast<int>(value - 1);
  LANGID id = GetUserDefaultUILanguage();
  if (PRIMARYLANGID(id) == LANG_JAPANESE) return 3;
  if (PRIMARYLANGID(id) != LANG_CHINESE) return 2;
  return SUBLANGID(id) == SUBLANG_CHINESE_SIMPLIFIED || SUBLANGID(id) == SUBLANG_CHINESE_SINGAPORE;
}


bool LaunchSettings(const std::wstring& directory, const wchar_t* option) {
  // On the secure desktop the caller is SYSTEM, and so would the settings window and all it opens be.
  if (UserSid() == kLocalSystemSid) return false;
  std::wstring path = directory + SettingsExe();
  HANDLE process = LaunchUnpackaged(path.c_str(), L"\"" + path + L"\"" + option);
  if (!process) return false;
  CloseHandle(process);
  return true;
}

uint32_t SystemAccent() {
  DWORD abgr = 0, size = sizeof(abgr);
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", L"AccentColorMenu",
                   RRF_RT_REG_DWORD, nullptr, &abgr, &size) != ERROR_SUCCESS) {
    return Metrics::Colors::kNoColor;
  }
  return (abgr & 0xff) << 16 | (abgr & 0xff00) | (abgr >> 16 & 0xff);
}

}  // namespace ProjectKey
