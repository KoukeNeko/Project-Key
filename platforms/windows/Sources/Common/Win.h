// Small Windows helpers shared by the server, the text service and the tools.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>

namespace ProjectKey {

inline std::wstring Widen(const std::string& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

inline std::string Narrow(const std::wstring& w) {
  if (w.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}

// For the server's threads a key waits on. They sleep between keys, so running them ahead of a busy
// computer's other work costs it little; a process without a window in front is also slowed to save
// power unless it says otherwise. Either call failing leaves the thread as it was.
inline void PrioritizeTypingThread() {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
  THREAD_POWER_THROTTLING_STATE unthrottled{THREAD_POWER_THROTTLING_CURRENT_VERSION, THREAD_POWER_THROTTLING_EXECUTION_SPEED, 0};
  SetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &unthrottled, sizeof(unthrottled));
}

// The user's SID as a string, from the process token; also correct inside an
// app container, whose token keeps the user.
std::wstring UserSid();

// The one pipe of a user, whatever the session: text services up to 0.21.5, which stay loaded in running apps, use it.
inline std::wstring LegacyPipeName() {
  return L"\\\\.\\pipe\\ProjectKey-" + UserSid();
}

// One engine server per user and session, as its windows show only on its own desktop: \\.\pipe\ProjectKey-<SID>-<session>.
inline std::wstring PipeName() {
  DWORD session = 0;
  ProcessIdToSessionId(GetCurrentProcessId(), &session);
  return LegacyPipeName() + L"-" + std::to_wstring(session);
}

// The folder a module (or the executable, for nullptr) was loaded from, with a trailing backslash.
std::wstring ModuleDirectory(HMODULE module);

// The full path of a running process's executable; empty when it cannot be read.
std::wstring ProcessImage(DWORD processId);

// Whether the current process runs inside an AppContainer sandbox.
bool InAppContainer();

// Whether two paths name the same file, ignoring case as Windows does.
inline bool SamePath(const std::wstring& a, const std::wstring& b) {
  return CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

// Where settings live: HKEY_CURRENT_USER\Software\ProjectKey.
constexpr const wchar_t* kSettingsKey = L"Software\\ProjectKey";

// The build of Windows that runs: GetVersionEx reports what the manifest declares; ntdll reports the system.
inline DWORD WindowsBuild() {
  static const DWORD build = [] {
    using GetVersion = LONG(WINAPI*)(OSVERSIONINFOW*);
    auto get = reinterpret_cast<GetVersion>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
    OSVERSIONINFOW info{sizeof(info)};
    return get && get(&info) == 0 ? info.dwBuildNumber : 0;
  }();
  return build;
}

// Windows 11's first build, whose look Settings\ (WinUI 3) and the candidate window's corners take.
constexpr DWORD kWindows11Build = 22000;

constexpr const wchar_t* kServerExe = L"ProjectKeyServer.exe";
// The settings app under the install folder: WinUI 3 on Windows 11, Windows 10's own XAML before it.
inline const wchar_t* SettingsExe() {
  return WindowsBuild() >= kWindows11Build ? L"Settings\\ProjectKeySettings.exe" : L"Settings10\\ProjectKeySettings.exe";
}

int InterfaceLanguageIndex();

// LocalSystem, which consent.exe (UAC) and LogonUI run as.
constexpr const wchar_t* kLocalSystemSid = L"S-1-5-18";

// Starts the settings window installed in `directory` (with a trailing backslash).
bool LaunchSettings(const std::wstring& directory, const wchar_t* option = L"");

// 設定 → 個人化 → 色彩's 輔色 as 0xRRGGBB, or Metrics::Colors::kNoColor before Windows has one; read
// each time, so a change of it takes effect with the next key.
uint32_t SystemAccent();

}  // namespace ProjectKey
