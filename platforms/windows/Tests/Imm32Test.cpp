// Types with the real text service, and a scripted engine behind it, into a window that takes text through IMM32
// as SDL 3 does (Minecraft): each WM_IME_COMPOSITION with a result adds the result there is when it is handled,
// so a composition ended twice types its text twice.
// Needs a desktop it can bring its window to the front of, and Project Key registered (regsvr32), whose
// class this program replaces with its own for itself. The text service talks only to a ProjectKeyServer.exe
// beside it, so this program is built under that name, in a folder of its own; no other server may be running.
#include <windows.h>
#include <imm.h>
#include <msctf.h>
#include <objbase.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "Common/Protocol.h"
#include "Common/Win.h"
#include "TextService/Globals.h"

using namespace ProjectKey;
using std::chrono::milliseconds;
using std::chrono::steady_clock;

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void** ppv);

namespace {

constexpr DWORD kBufferBytes = 65536;
constexpr milliseconds kSettle{300};   // for a second copy of the text to arrive
constexpr milliseconds kPatience{5000};

HWND gWindow = nullptr;
std::wstring gText;  // what the window was given

[[noreturn]] void Fail(const char* what) {
  std::printf("Imm32Test: %s (error %lu)\n", what, GetLastError());
  std::exit(1);
}

// MARK: The scripted engine: gg composes ッg, Tab makes it GG and switches to English, Enter and Shift commit it.

std::atomic<bool> gAsked{false};  // the text service is active: it asks for the state first
std::atomic<bool> gEnglish{false};
std::atomic<bool> gGameForcedOn{false};  // simulates a game with explicit "on" in GameApps
std::atomic<int> gGameState{static_cast<int>(GameState::kNotOffered)};
std::atomic<int> gShowModeCount{0};
std::atomic<bool> gLastShowModeManaged{false};
std::atomic<int> gOpenTrueCount{0};
std::atomic<int> gDeactivateCount{0};
std::string gComposed;  // the pipe thread's

void Commit(Protocol::Reply& reply, const std::string& text) {
  Protocol::Operation insert;
  insert.op = Protocol::Op::kInsertText;
  insert.text = text;
  reply.operations.push_back(insert);
  gComposed.clear();  // last: text may be it
}

Protocol::Reply Answer(const Protocol::Message& message) {
  Protocol::Reply reply;
  if (message.type == Protocol::Request::kKeyDown) {
    if (!gEnglish && message.key.characters == "g") {
      gComposed = gComposed.empty() ? "g" : "ッg";
      Protocol::Operation compose;
      compose.op = Protocol::Op::kSetComposition;
      compose.composition.text = gComposed;
      compose.composition.caret = static_cast<uint32_t>(Widen(gComposed).size());
      reply.operations.push_back(compose);
      reply.handled = true;
    } else if (!gComposed.empty() && (message.key.key == Key::kTab || message.key.key == Key::kReturn)) {
      const bool converts = message.key.key == Key::kTab;
      Commit(reply, converts ? "GG" : gComposed);
      if (converts) gEnglish = true;
      reply.handled = true;
    }
  } else if (message.type == Protocol::Request::kShift && !message.down) {
    if (!gComposed.empty()) Commit(reply, gComposed);
    gEnglish = !gEnglish;
  } else if (message.type == Protocol::Request::kShowMode) {
    gLastShowModeManaged = message.down;
    gShowModeCount++;
    if (gGameForcedOn) {
      gGameState = static_cast<int>(GameState::kSuspended);
    } else if (gGameState == static_cast<int>(GameState::kSuspended) && message.down) {
      gGameState = static_cast<int>(GameState::kOff);
    }
  } else if (message.type == Protocol::Request::kOpen) {
    if (message.down && gGameState == static_cast<int>(GameState::kSuspended)) {
      gOpenTrueCount++;
      gGameState = static_cast<int>(GameState::kChatting);
    } else if (!message.down && gGameState == static_cast<int>(GameState::kChatting)) {
      gGameState = static_cast<int>(GameState::kSuspended);
    }
  } else if (message.type == Protocol::Request::kDeactivate) {
    gDeactivateCount++;
    if (!gComposed.empty()) Commit(reply, gComposed);
    if (gGameState == static_cast<int>(GameState::kChatting)) gGameState = static_cast<int>(GameState::kSuspended);
  } else if (message.type == Protocol::Request::kReset) {
    gComposed.clear();
  }
  const auto game = static_cast<GameState>(gGameState.load());
  reply.game = game;
  reply.englishMode = game == GameState::kSuspended ? true : gEnglish.load();
  reply.japanese = game == GameState::kSuspended ? false : !gEnglish.load();
  return reply;
}

void Serve(HANDLE pipe) {
  std::string buffer(kBufferBytes, '\0');
  DWORD read = 0, written = 0;
  while (ReadFile(pipe, buffer.data(), kBufferBytes, &read, nullptr)) {
    Protocol::Message message;
    if (!Protocol::ReadMessage(buffer.substr(0, read), message)) break;
    gAsked = true;
    const std::string reply = Protocol::WriteReply(Answer(message));
    if (!WriteFile(pipe, reply.data(), static_cast<DWORD>(reply.size()), &written, nullptr)) break;
  }
  CloseHandle(pipe);
}

HANDLE CreateInstance(DWORD flags) {
  HANDLE pipe = CreateNamedPipeW(PipeName().c_str(), PIPE_ACCESS_DUPLEX | flags, PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
                                 PIPE_UNLIMITED_INSTANCES, kBufferBytes, kBufferBytes, 0, nullptr);
  if (pipe == INVALID_HANDLE_VALUE) Fail("no pipe; is a ProjectKeyServer running?");
  return pipe;
}

void Listen(HANDLE pipe) {
  for (;; pipe = CreateInstance(0)) {
    if (ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED) std::thread(Serve, pipe).detach();
    else CloseHandle(pipe);
  }
}

// MARK: The window

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
  switch (message) {
    case WM_IME_SETCONTEXT:
      return DefWindowProcW(window, message, wParam, lParam & ~ISC_SHOWUIALL);
    case WM_IME_STARTCOMPOSITION:
    case WM_IME_ENDCOMPOSITION:
      return 0;
    case WM_IME_COMPOSITION: {
      if (!(lParam & GCS_RESULTSTR)) return 0;
      HIMC context = ImmGetContext(window);
      const LONG bytes = ImmGetCompositionStringW(context, GCS_RESULTSTR, nullptr, 0);
      std::wstring result(bytes > 0 ? bytes / sizeof(wchar_t) : 0, L'\0');
      if (bytes > 0) ImmGetCompositionStringW(context, GCS_RESULTSTR, result.data(), bytes);
      ImmReleaseContext(window, context);
      std::printf("    result: %s\n", Narrow(result).c_str());
      gText += result;
      return 0;
    }
    case WM_CHAR:
      if (wParam >= L' ') gText += static_cast<wchar_t>(wParam);
      return 0;
  }
  return DefWindowProcW(window, message, wParam, lParam);
}

void Pump(milliseconds time) {
  const auto end = steady_clock::now() + time;
  do {
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
    Sleep(5);
  } while (steady_clock::now() < end);
}

void Press(WORD key) {
  INPUT inputs[2]{};
  for (INPUT& input : inputs) {
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = key;
    input.ki.wScan = static_cast<WORD>(MapVirtualKeyW(key, MAPVK_VK_TO_VSC));
  }
  inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
  if (SendInput(2, inputs, sizeof(INPUT)) != 2) Fail("no key could be sent");
  Pump(milliseconds(100));
}

void OpenWindow() {
  WNDCLASSW windowClass{};
  windowClass.lpfnWndProc = WindowProc;
  windowClass.hInstance = GetModuleHandleW(nullptr);
  windowClass.lpszClassName = L"ProjectKeyImm32Test";
  RegisterClassW(&windowClass);
  gWindow = CreateWindowW(windowClass.lpszClassName, L"Project Key IMM32 test", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 500, 300,
                          nullptr, nullptr, windowClass.hInstance, nullptr);
  SetForegroundWindow(gWindow);
  Pump(milliseconds(300));
  if (GetForegroundWindow() != gWindow) {
    // A background process may not take the foreground; an Alt press lifts that lock, and Escape leaves the menu it opens.
    Press(VK_MENU);
    SetForegroundWindow(gWindow);
    Pump(milliseconds(300));
    if (GetForegroundWindow() != gWindow) Fail("the window could not come to the front");
    Press(VK_ESCAPE);
  }
  SetFocus(gWindow);
}

// Into the user's keyboards, as the welcome window does; it stays there. TSF activates no other.
void AddKeyboard() {
  wchar_t clsid[39], profile[39], tip[96];
  StringFromGUID2(kClsid, clsid, ARRAYSIZE(clsid));
  StringFromGUID2(kProfile, profile, ARRAYSIZE(profile));
  swprintf_s(tip, L"%04x:%s%s", kLangId, clsid, profile);
  using Install = BOOL(WINAPI*)(LPCWSTR, DWORD);
  const HMODULE input = LoadLibraryExW(L"input.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  const auto install = input ? reinterpret_cast<Install>(GetProcAddress(input, "InstallLayoutOrTip")) : nullptr;
  if (!install || !install(tip, 0)) Fail("the keyboard could not be added");
}

// Makes this program's text service the keyboard of this process only.
void Activate() {
  IClassFactory* factory = nullptr;
  DWORD cookie = 0;
  if (FAILED(DllGetClassObject(kClsid, IID_IClassFactory, reinterpret_cast<void**>(&factory))) ||
      FAILED(CoRegisterClassObject(kClsid, factory, CLSCTX_INPROC_SERVER, REGCLS_MULTIPLEUSE, &cookie))) {
    Fail("the text service's class could not be replaced");
  }
  ITfInputProcessorProfileMgr* profiles = nullptr;
  if (FAILED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER, IID_ITfInputProcessorProfileMgr,
                              reinterpret_cast<void**>(&profiles)))) {
    Fail("no input processor profiles");
  }
  // In another input language TSF would keep the profile for when this one is switched to.
  if (!LoadKeyboardLayoutW(L"00000404", KLF_ACTIVATE)) Fail("no Traditional Chinese keyboard layout");
  HRESULT result = E_FAIL;
  // A keyboard added a moment ago may take TSF a while to know.
  for (const auto end = steady_clock::now() + kPatience; result != S_OK && steady_clock::now() < end; Pump(milliseconds(200))) {
    result = profiles->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR, kLangId, kClsid, kProfile, nullptr,
                                       TF_IPPMF_FORPROCESS | TF_IPPMF_DONTCARECURRENTINPUTLANGUAGE);
  }
  if (result != S_OK) {
    TF_INPUTPROCESSORPROFILE profile{};
    const HRESULT known = profiles->GetProfile(TF_PROFILETYPE_INPUTPROCESSOR, kLangId, kClsid, kProfile, nullptr, &profile);
    std::printf("ActivateProfile: %lx, GetProfile: %lx, flags: %lx\n", static_cast<unsigned long>(result), static_cast<unsigned long>(known),
                static_cast<unsigned long>(profile.dwFlags));
    Fail("the text service could not be activated; is it registered?");
  }
  Pump(milliseconds(700));
  if (GetModuleHandleW(L"ProjectKey.dll")) Fail("the registered text service was loaded instead of this program's");
  if (!gAsked) Fail("the text service did not start");
}

bool Types(const char* name, const std::vector<WORD>& keys, const std::wstring& expected) {
  gText.clear();
  std::printf("  %s\n", name);
  for (WORD key : keys) {
    if (GetForegroundWindow() != gWindow) Fail("another window came to the front, and would get the keys");
    Press(key);
  }
  for (const auto end = steady_clock::now() + kPatience; gText.empty() && steady_clock::now() < end;) Pump(milliseconds(20));
  Pump(kSettle);
  const bool passed = gText == expected;
  std::printf("  %s: typed %s, expected %s\n", passed ? "ok" : "FAILED", Narrow(gText).c_str(), Narrow(expected).c_str());
  if (gEnglish) Press(VK_SHIFT);  // back to Japanese
  return passed;
}

}  // namespace

int main() {
  SetConsoleOutputCP(CP_UTF8);
  std::setvbuf(stdout, nullptr, _IONBF, 0);  // ExitProcess flushes nothing
  std::thread(Listen, CreateInstance(FILE_FLAG_FIRST_PIPE_INSTANCE)).detach();
  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) Fail("no COM");
  AddKeyboard();
  OpenWindow();
  Activate();

  bool passed = Types("Enter commits the composition", {'G', 'G', VK_RETURN}, L"ッg");
  passed &= Types("Tab converts it and switches to English", {'G', 'G', VK_TAB}, L"GG");
  passed &= Types("Shift commits it and switches to English", {'G', 'G', VK_SHIFT}, L"ッg");
  passed &= Types("Enter still commits after switching back", {'G', 'G', VK_RETURN}, L"ッg");

  // SDL3 (Minecraft 26.3) detaches IMM32 during gameplay and re-attaches it on focused text fields (including
  // custom UI dialogs opened without a chat key).
  gGameForcedOn = true;
  gGameState = static_cast<int>(GameState::kSuspended);
  gShowModeCount = 0;
  gLastShowModeManaged = false;
  gOpenTrueCount = 0;
  gDeactivateCount = 0;
  ImmAssociateContext(gWindow, nullptr);  // SDL_StopTextInput
  Pump(milliseconds(150));
  ImmAssociateContextEx(gWindow, nullptr, IACE_DEFAULT);  // SDL_StartTextInput on a custom UI EditBox
  Pump(milliseconds(150));
  const bool sdlForcedEntered = gShowModeCount > 0 && gLastShowModeManaged && gOpenTrueCount > 0 &&
                                gGameState == static_cast<int>(GameState::kChatting);
  std::printf("  SDL3 custom UI (forced on): %s (showMode=%d managed=%d open=%d game=%d)\n",
              sdlForcedEntered ? "ok" : "FAILED", gShowModeCount.load(), (int)gLastShowModeManaged.load(),
              gOpenTrueCount.load(), gGameState.load());
  passed &= sdlForcedEntered;
  passed &= Types("SDL3 custom UI types immediately when forced on", {'G', 'G', VK_RETURN}, L"ッg");
  ImmAssociateContext(gWindow, nullptr);  // SDL_StopTextInput leaving custom UI
  Pump(milliseconds(150));
  const bool sdlLeft = gDeactivateCount > 0 && gGameState == static_cast<int>(GameState::kSuspended);
  std::printf("  SDL3 custom UI leave: %s (deactivate=%d game=%d)\n",
              sdlLeft ? "ok" : "FAILED", gDeactivateCount.load(), gGameState.load());
  passed &= sdlLeft;

  gGameForcedOn = false;
  gShowModeCount = 0;
  gLastShowModeManaged = false;
  ImmAssociateContextEx(gWindow, nullptr, IACE_DEFAULT);  // SDL_StartTextInput (auto mode)
  Pump(milliseconds(150));
  const bool sdlAutoOff = gShowModeCount > 0 && gLastShowModeManaged && gGameState == static_cast<int>(GameState::kOff);
  std::printf("  SDL3 custom UI (auto): %s (showMode=%d managed=%d game=%d)\n",
              sdlAutoOff ? "ok" : "FAILED", gShowModeCount.load(), (int)gLastShowModeManaged.load(), gGameState.load());
  passed &= sdlAutoOff;

  std::puts(passed ? "Imm32Test passed" : "Imm32Test FAILED");
  ExitProcess(passed ? 0 : 1);  // the text service's threads may still run
}
