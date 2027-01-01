// Verifies Windows sentence-model layer streaming defaults: both compact Q4 models stay resident
// while typing (released on idle); PROJECTKEY_LAYER_STREAM=1 enables per-layer streaming for both
// and PROJECTKEY_LAYER_STREAM=0 explicitly disables streaming for both.
#undef NDEBUG
#include <windows.h>

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "model/SentenceModel.h"

using namespace ProjectKey;

int main(int argc, char** argv) {
  if (argc >= 2 && std::strcmp(argv[1], "--expect-default") == 0) {
    assert(!LayerStreamActive());
    return 0;
  }
  if (argc >= 2 && std::strcmp(argv[1], "--expect-disabled") == 0) {
    assert(!LayerStreamActive());
    return 0;
  }
  if (argc >= 2 && std::strcmp(argv[1], "--expect-enabled") == 0) {
    assert(LayerStreamActive());
    return 0;
  }

  // Spawn self with explicit environment values because flags cache on first call.
  wchar_t exePath[32768];
  DWORD len = GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(std::size(exePath)));
  assert(len > 0 && len < std::size(exePath));

  auto runChild = [&](const wchar_t* arg, const wchar_t* envVal) {
    if (envVal) SetEnvironmentVariableW(L"PROJECTKEY_LAYER_STREAM", envVal);
    else SetEnvironmentVariableW(L"PROJECTKEY_LAYER_STREAM", nullptr);
    std::wstring cmd = L"\"" + std::wstring(exePath, len) + L"\" " + arg;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    assert(CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi));
    assert(WaitForSingleObject(pi.hProcess, 10000) == WAIT_OBJECT_0);
    DWORD exitCode = 1;
    assert(GetExitCodeProcess(pi.hProcess, &exitCode));
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    assert(exitCode == 0);
  };

  runChild(L"--expect-default", nullptr);
  runChild(L"--expect-disabled", L"0");
  runChild(L"--expect-enabled", L"1");

  std::puts("LayerStreamTest passed");
  return 0;
}
