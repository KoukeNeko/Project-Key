#include "Server/RegistrySettings.h"

namespace ProjectKey {

std::string RegistryText(const char* name) {
  const std::wstring value = Widen(name);
  std::wstring text(256, L'\0');
  DWORD size = static_cast<DWORD>(text.size() * sizeof(wchar_t));
  LSTATUS status;
  while ((status = RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, value.c_str(), RRF_RT_REG_SZ, nullptr, text.data(), &size)) == ERROR_MORE_DATA) {
    text.resize(size / sizeof(wchar_t) + 1);
    size = static_cast<DWORD>(text.size() * sizeof(wchar_t));
  }
  return status == ERROR_SUCCESS ? Narrow(text.c_str()) : std::string{};
}

}  // namespace ProjectKey
