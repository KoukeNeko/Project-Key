#include "Common/Win.h"

#include <sddl.h>

#include <cstdint>
#include <memory>

#include "PanelMetrics.h"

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

bool LaunchSettings(const std::wstring& directory) {
  std::wstring path = directory + kSettingsExe;
  std::wstring command = L"\"" + path + L"\"";
  STARTUPINFOW startup{sizeof(startup)};
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) return false;
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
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
