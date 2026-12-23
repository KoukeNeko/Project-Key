#include "Server/RegistrySettings.h"

namespace ProjectKey {

std::string RegistryText(const char* name) {
  wchar_t text[256];
  DWORD size = sizeof(text);
  if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, Widen(name).c_str(), RRF_RT_REG_SZ, nullptr, text, &size) != ERROR_SUCCESS) {
    return {};
  }
  return Narrow(text);
}

}  // namespace ProjectKey
