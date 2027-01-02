#include "TextService/TextService.h"

#include <ctffunc.h>
#include <inputscope.h>
#include "Common/AltGr.h"
#include "Common/ReviewRange.h"
#include <algorithm>
#include <cstdlib>
#include <chrono>
#include <cstdio>
#include <utility>

#include "Common/Win.h"
#include "TextService/DisplayAttributes.h"
#include "TextService/Globals.h"
#include "TextService/LangBarButton.h"

namespace ProjectKey {

namespace {

// An edit session that runs a function; it keeps the text service alive until it ran.
class EditSession : public ComObject<ITfEditSession> {
 public:
  EditSession(IUnknown* owner, std::function<void(TfEditCookie)> body) : owner_(owner), body_(std::move(body)) {
    owner_->AddRef();
  }
  STDMETHODIMP DoEditSession(TfEditCookie cookie) override {
    body_(cookie);
    return S_OK;
  }

 private:
  ~EditSession() { owner_->Release(); }
  IUnknown* owner_;
  std::function<void(TfEditCookie)> body_;
};

HRESULT SetSelection(TfEditCookie cookie, ITfContext* context, ITfRange* range) {
  TF_SELECTION selection{};
  selection.range = range;
  selection.style.ase = TF_AE_NONE;
  selection.style.fInterimChar = FALSE;
  return context->SetSelection(cookie, 1, &selection);
}

constexpr UINT kDictationPollMs = 33;  // while dictating, how often the server is asked for the level and what was said

// Posted to clickWindow_, in the app's own queue: registered, as an app may take a WM_APP message for its own
// whatever its window (Windows Terminal 1.18 to 1.22 closes its window on WM_APP).
UINT RefineMessage() {
  static const UINT message = RegisterWindowMessageW(L"ProjectKeyRefine");
  return message;
}

// openCompartment_ changed.
UINT OpenMessage() {
  static const UINT message = RegisterWindowMessageW(L"ProjectKeyOpenChanged");
  return message;
}

// Deferred kPlace from an asynchronous edit session, run outside DoEditSession.
UINT PlaceMessage() {
  static const UINT message = RegisterWindowMessageW(L"ProjectKeyPlace");
  return message;
}

// Deferred kReset + kHideWindows from OnCompositionTerminated, run outside the host edit lock.
UINT ResetMessage() {
  static const UINT message = RegisterWindowMessageW(L"ProjectKeyReset");
  return message;
}

bool IsDown(int key) {
  return (GetKeyState(key) & 0x8000) != 0;
}

ModifierKeys CurrentModifierKeys() {
  ModifierKeys mods;
  mods.lctrl = IsDown(VK_LCONTROL);
  mods.rctrl = IsDown(VK_RCONTROL);
  mods.lalt = IsDown(VK_LMENU);
  mods.ralt = IsDown(VK_RMENU);
  mods.lshift = IsDown(VK_LSHIFT);
  mods.rshift = IsDown(VK_RSHIFT);
  mods.win = IsDown(VK_LWIN) || IsDown(VK_RWIN);
  return mods;
}

UINT ResolveEventVk(WPARAM wParam, LPARAM lParam) {
  UINT vk = static_cast<UINT>(wParam);
  UINT scan = (static_cast<UINT>(lParam) >> 16) & 0xFF;
  if (vk == VK_SHIFT && scan) {
    UINT mapped = MapVirtualKeyW(scan, MAPVK_VSC_TO_VK_EX);
    if (mapped == VK_LSHIFT || mapped == VK_RSHIFT) return mapped;
  }
  bool extended = (lParam & (1 << 24)) != 0;
  return ResolveVirtualKey(vk, scan, extended, IsDown(VK_RSHIFT), IsDown(VK_LSHIFT));
}

// A kShift's event: the Caps Lock state, and which Shift it is (Protocol::ShiftSide).
KeyEvent ShiftEvent(WPARAM wParam, LPARAM lParam) {
  KeyEvent k;
  k.capsLock = (GetKeyState(VK_CAPITAL) & 1) != 0;
  UINT vk = ResolveEventVk(wParam, lParam);
  k.physicalKey = vk == VK_RSHIFT ? Protocol::kRightShiftCode : vk == VK_LSHIFT ? Protocol::kLeftShiftCode : 0;
  return k;
}

bool IsSettingsRecording() {
  HWND fg = GetForegroundWindow();
  HWND active = GetActiveWindow();
  return (fg && GetPropW(fg, kRecordingKeyProp) != nullptr) || (active && GetPropW(active, kRecordingKeyProp) != nullptr);
}

void SuppressAltMenu() {
  INPUT keys[2] = {};
  keys[0].type = keys[1].type = INPUT_KEYBOARD;
  keys[0].ki.wVk = keys[1].ki.wVk = static_cast<WORD>(kDummyMenuCancelVk);
  keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
  SendInput(2, keys, sizeof(INPUT));
}

// What the system's layout types with the key, which the app gets when the key passes through;
// `dead` for a dead key, which types with the next key instead. Without `capsLock`, as if Caps Lock were off.
std::string LayoutText(WPARAM vk, UINT scanCode, bool capsLock, bool* dead) {
  BYTE state[256];
  if (!GetKeyboardState(state)) return {};
  if (!capsLock) state[VK_CAPITAL] = 0;
  // With Ctrl the layout types no , or . at all; the key's own character is what the engine looks up
  // (Setting::kControlPunctuation). Ctrl with Alt is AltGr, part of the character.
  if ((state[VK_CONTROL] & 0x80) && !(state[VK_MENU] & 0x80)) state[VK_CONTROL] = state[VK_LCONTROL] = state[VK_RCONTROL] = 0;
  wchar_t text[8]{};
  // 4: leaves the keyboard state as it is, a dead key waiting in it among the rest.
  int length = ToUnicodeEx(static_cast<UINT>(vk), scanCode, state, text, 8, 4, GetKeyboardLayout(0));
  *dead = length < 0;
  if (length > 0) return Narrow(std::wstring(text, length));
  // Preserve the spacing dead-key character (e.g. German `, ^, ´) so the engine can open the
  // symbol table or type ^ in Chinese mode while still passing dead keys through in English mode.
  if (length < 0 && text[0]) return Narrow(std::wstring(text, 1));
  return {};
}

// The composition's underline (DisplayAttributes) draws in 主題色.
void UseTheme(const Protocol::Reply& reply) {
  bool system = reply.themeColor == Metrics::Colors::kSystemTheme;
  gTheme = Metrics::Colors::ThemeOf(reply.themeColor, system ? SystemAccent() : Metrics::Colors::kNoColor, reply.customThemeColor);
}

// Whether this is Windows Subsystem for Android's window host.
bool InWsa() {
  static const bool wsa = [] {
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    const wchar_t* name = n ? wcsrchr(path, L'\\') : nullptr;
    return name && !_wcsicmp(name + 1, L"WsaClient.exe");
  }();
  return wsa;
}

}  // namespace

TextService::TextService() {
  AddRefDll();
}

TextService::~TextService() {
  ReleaseDll();
}

STDMETHODIMP TextService::QueryInterface(REFIID riid, void** ppv) {
  if (!ppv) return E_INVALIDARG;
  if (riid == IID_IUnknown || riid == IID_ITfTextInputProcessor || riid == IID_ITfTextInputProcessorEx) {
    *ppv = static_cast<ITfTextInputProcessorEx*>(this);
  } else if (riid == IID_ITfThreadMgrEventSink) {
    *ppv = static_cast<ITfThreadMgrEventSink*>(this);
  } else if (riid == IID_ITfThreadFocusSink) {
    *ppv = static_cast<ITfThreadFocusSink*>(this);
  } else if (riid == IID_ITfKeyEventSink) {
    *ppv = static_cast<ITfKeyEventSink*>(this);
  } else if (riid == IID_ITfCompositionSink) {
    *ppv = static_cast<ITfCompositionSink*>(this);
  } else if (riid == IID_ITfDisplayAttributeProvider) {
    *ppv = static_cast<ITfDisplayAttributeProvider*>(this);
  } else if (riid == IID_ITfFunction || riid == IID_ITfFnConfigure) {
    *ppv = static_cast<ITfFnConfigure*>(this);
  } else if (riid == IID_ITfTextEditSink) {
    *ppv = static_cast<ITfTextEditSink*>(this);
  } else if (riid == IID_ITfTextLayoutSink) {
    *ppv = static_cast<ITfTextLayoutSink*>(this);
  } else if (riid == IID_ITfCompartmentEventSink) {
    *ppv = static_cast<ITfCompartmentEventSink*>(this);
  } else {
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  AddRef();
  return S_OK;
}

STDMETHODIMP_(ULONG) TextService::AddRef() {
  return InterlockedIncrement(&refs_);
}

STDMETHODIMP_(ULONG) TextService::Release() {
  LONG refs = InterlockedDecrement(&refs_);
  if (!refs) delete this;
  return refs;
}

// MARK: Activation

STDMETHODIMP TextService::Activate(ITfThreadMgr* threadMgr, TfClientId clientId) {
  return ActivateEx(threadMgr, clientId, 0);
}

STDMETHODIMP TextService::ActivateEx(ITfThreadMgr* threadMgr, TfClientId clientId, DWORD activateFlags) {
  threadMgr_ = threadMgr;
  threadMgr_->AddRef();
  clientId_ = clientId;
  ITfThreadMgrEx* threadMgrEx = nullptr;
  if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfThreadMgrEx, reinterpret_cast<void**>(&threadMgrEx)))) {
    DWORD flags = 0;
    const bool known = SUCCEEDED(threadMgrEx->GetActiveFlags(&flags));
    immersive_ = known && (flags & TF_TMF_IMMERSIVEMODE);
    secure_ = (activateFlags & TF_TMAE_SECUREMODE) || (known && (flags & TF_TMF_SECUREMODE));
    threadMgrEx->Release();
  }
  ITfSource* source = nullptr;
  if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source)))) {
    source->AdviseSink(IID_ITfThreadMgrEventSink, static_cast<ITfThreadMgrEventSink*>(this), &threadMgrCookie_);
    source->AdviseSink(IID_ITfThreadFocusSink, static_cast<ITfThreadFocusSink*>(this), &threadFocusCookie_);
    source->Release();
  }
  ITfKeystrokeMgr* keystrokes = nullptr;
  if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&keystrokes)))) {
    keystrokes->AdviseKeyEventSink(clientId_, static_cast<ITfKeyEventSink*>(this), TRUE);
    keystrokes->Release();
  }
  // Not CoCreateInstance: a TIPCAP_COMLESS thread has no COM. The SDK has no import library for it.
  const auto createCategories =
      reinterpret_cast<decltype(&TF_CreateCategoryMgr)>(GetProcAddress(GetModuleHandleW(L"msctf.dll"), "TF_CreateCategoryMgr"));
  ITfCategoryMgr* categories = nullptr;
  if (createCategories && SUCCEEDED(createCategories(&categories))) {
    categories->RegisterGUID(kAttributeInput, &inputAtom_);
    categories->RegisterGUID(kAttributeActive, &activeAtom_);
    categories->Release();
  }
  ITfLangBarItemMgr* items = nullptr;
  if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfLangBarItemMgr, reinterpret_cast<void**>(&items)))) {
    langBar_ = new LangBarButton(this);
    items->AddItem(langBar_);
    items->Release();
  }
  static const UINT clickMessage = RegisterWindowMessageW(Protocol::kClickMessage);
  WNDCLASSEXW wc{sizeof(wc)};
  wc.lpfnWndProc = ClickProc;
  wc.hInstance = gInstance;
  wc.lpszClassName = L"ProjectKeyClicks";
  RegisterClassExW(&wc);  // fails harmlessly once registered
  clickWindow_ = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, gInstance, nullptr);
  if (clickWindow_) {
    SetWindowLongPtrW(clickWindow_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    // From the server, which runs at medium integrity: an elevated app lets its message in.
    ChangeWindowMessageFilterEx(clickWindow_, clickMessage, MSGFLT_ALLOW, nullptr);
  }
  candidateList_ = new CandidateList;
  candidateList_->picked = [this](int row, int index) { candidateClicked({Metrics::PanelHit::kCandidate, row, index}); };
  candidateList_->aborted = [this] {
    KeyEvent escape;
    escape.key = Key::kEscape;
    if (compositionContext_) request(compositionContext_, {Protocol::Request::kKeyDown, escape});
  };
  candidateList_->shownChanged = [this](bool shown) {
    if (!shown) hideWindows();  // shown again with the next update, which knows where
  };
  engine_.useSecureEngine(secure_ ? ModuleDirectory(gInstance) + kSecureEngineDll : std::wstring());
  // Starts the server if needed and learns the mode for the language bar.
  if (std::optional<Protocol::Reply> reply = engine_.send({Protocol::Request::kState})) {
    englishMode_ = reply->englishMode;
    japanese_ = reply->japanese;
    cangjie_ = reply->cangjie;
    capsLockSwitch_ = reply->capsLockSwitch;
    fullWidth_ = reply->fullWidth;
    simplified_ = reply->simplified;
    widthOffered_ = reply->widthOffered;
    simplifiedOffered_ = reply->simplifiedOffered;
    update_ = reply->update;
    game_ = reply->game;
    UseTheme(*reply);
  }
  updateLangBar();
  syncCapsLock(/*leaving=*/false);
  ITfCompartmentMgr* compartments = nullptr;
  if (SUCCEEDED(threadMgr_->QueryInterface(IID_ITfCompartmentMgr, reinterpret_cast<void**>(&compartments)))) {
    if (SUCCEEDED(compartments->GetCompartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, &openCompartment_))) {
      syncOpen(/*leaving=*/false);
      if (SUCCEEDED(openCompartment_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source)))) {
        source->AdviseSink(IID_ITfCompartmentEventSink, static_cast<ITfCompartmentEventSink*>(this), &openCookie_);
        source->Release();
      }
    }
    compartments->Release();
  }
  ITfContext* active = focusedContext();
  if (!active || keyboardDisabled(active)) {
    noticeManagedKeyboard(active != nullptr);
  } else if (immManagedWindow_ && immManagedWindow_ == GetFocus()) {
    showFocusedField(active);
  }
  SafeRelease(active);
  refreshDictationConfig(true);
  previousActive_ = activeService_;
  activeService_ = this;
  keyHook_ = SetWindowsHookExW(WH_KEYBOARD, &TextService::KeyHookProc, nullptr, GetCurrentThreadId());
  return S_OK;
}

STDMETHODIMP TextService::Deactivate() {
  finishReview();
  if (keyHook_) {
    UnhookWindowsHookEx(keyHook_);
    keyHook_ = nullptr;
  }
  if (activeService_ == this) {
    activeService_ = previousActive_;
  } else {
    for (TextService* cur = activeService_; cur; cur = cur->previousActive_) {
      if (cur->previousActive_ == this) {
        cur->previousActive_ = previousActive_;
        break;
      }
    }
  }
  previousActive_ = nullptr;
  if (dictatingService_ == this) dictatingService_ = nullptr;
  if (dictationTimer_) KillTimer(clickWindow_, dictationTimer_);
  dictationTimer_ = 0;
  releaseDictationHold(/*updateUi=*/false);
  SafeRelease(dictationContext_);
  leaveField();
  hideWindows();
  syncCapsLock(/*leaving=*/true);
  capsLockEchoes_ = 0;
  ITfSource* source = nullptr;
  if (openCompartment_) {
    if (SUCCEEDED(openCompartment_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source)))) {
      source->UnadviseSink(openCookie_);
      source->Release();
    }
    syncOpen(/*leaving=*/true);
  }
  openCookie_ = TF_INVALID_COOKIE;
  SafeRelease(openCompartment_);
  if (clickWindow_) {
    KillTimer(clickWindow_, kRefineTimer);
    KillTimer(clickWindow_, kReviewTimer);
    KillTimer(clickWindow_, kLayoutTimer);
  }
  deferredPlace_.reset();
  layoutPending_ = false;
  pendingReset_ = false;
  refineDelayMs_ = 0;
  // Destroyed here, on the app's thread, not when TSF lets go of this object, which may be later
  // or on another thread, where DestroyWindow fails.
  if (clickWindow_) DestroyWindow(clickWindow_);
  clickWindow_ = nullptr;
  mirror_.stop();
  // Fail while another thread's text service keeps one; else a newer DLL loaded later registers its own.
  UnregisterClassW(L"ProjectKeyClicks", gInstance);
  UnregisterClassW(L"ProjectKeyMirror", gInstance);
  if (threadMgr_ && SUCCEEDED(threadMgr_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source)))) {
    source->UnadviseSink(threadMgrCookie_);
    source->UnadviseSink(threadFocusCookie_);
    source->Release();
  }
  threadMgrCookie_ = threadFocusCookie_ = TF_INVALID_COOKIE;
  ITfKeystrokeMgr* keystrokes = nullptr;
  if (threadMgr_ && SUCCEEDED(threadMgr_->QueryInterface(IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&keystrokes)))) {
    keystrokes->UnadviseKeyEventSink(clientId_);
    keystrokes->Release();
  }
  ITfLangBarItemMgr* items = nullptr;
  if (langBar_ && threadMgr_ && SUCCEEDED(threadMgr_->QueryInterface(IID_ITfLangBarItemMgr, reinterpret_cast<void**>(&items)))) {
    items->RemoveItem(langBar_);
    items->Release();
  }
  if (langBar_) langBar_->detach();
  SafeRelease(langBar_);
  if (candidateList_) {
    candidateList_->end(threadMgr_);
    candidateList_->picked = nullptr;  // an app may hold the element past this
    candidateList_->aborted = nullptr;
    candidateList_->shownChanged = nullptr;
  }
  SafeRelease(candidateList_);
  if (composition_) publishPreedit({});  // the session that would have ended it may not have run yet
  SafeRelease(composition_);
  SafeRelease(compositionContext_);
  panelCaret_ = 0;
  caretTracker_ = {};
  fieldKind_ = FieldKind::kNormal;
  watchLayout(nullptr);
  SafeRelease(threadMgr_);
  if (immManagedWindow_ && !IsWindow(immManagedWindow_)) immManagedWindow_ = nullptr;
  engine_.disconnect();
  clientId_ = TF_CLIENTID_NULL;
  return S_OK;
}

// MARK: Focus

// Focus moved to another document: commit, as the macOS version does when the client changes.
STDMETHODIMP TextService::OnSetFocus(ITfDocumentMgr* focus, ITfDocumentMgr*) {
  finishReview();
  refreshDictationConfig(true);
  if (composition_) {
    request(compositionContext_, {Protocol::Request::kDeactivate});
    symbolKeyboardShown_ = false;
  } else {
    if (symbolKeyboardShown_) {
      Protocol::Message close{Protocol::Request::kClickSymbol};
      close.row = static_cast<int>(Metrics::PanelHit::kSymbolClose);
      engine_.send(close);
      symbolKeyboardShown_ = false;
    }
    if (candidateList_) candidateList_->end(threadMgr_);
    hideWindows();
  }
  // The badge tells which mode the field starts in.
  ITfContext* context = nullptr;
  if (focus) focus->GetTop(&context);
  if (!context || keyboardDisabled(context)) {
    fieldKind_ = FieldKind::kNormal;
    mirror_.stop();
    noticeManagedKeyboard(context != nullptr);
    if (game_ == GameState::kChatting) {
      if (std::optional<Protocol::Reply> reply = engine_.send({Protocol::Request::kDeactivate})) applyState(*reply);
    }
  } else {
    showFocusedField(context);
  }
  if (context) context->Release();
  return S_OK;
}

void TextService::showFocusedField(ITfContext* context) {
  HWND focusWindow = GetFocus();
  const bool immManaged = immManagedWindow_ && immManagedWindow_ == focusWindow;
  const bool managed = immManaged || (managedWindow_ && managedWindow_ == focusWindow);
  KeyEvent k;
  k.capsLock = (GetKeyState(VK_CAPITAL) & 1) != 0;
  Protocol::Message show{Protocol::Request::kShowMode, k, managed};
  fieldKind_ = fieldKindOf(context);
  show.fieldKind = fieldKind_;
  request(context, show);
  // A game that explicitly detached IMM32 outside text fields (SDL3 / Minecraft 26.3) just re-attached it for a
  // focused field (chat or custom UI): enter chatting even when the user explicitly forced Game Mode on for the app.
  if (immManaged && game_ == GameState::kSuspended && fieldKind_ == FieldKind::kNormal) {
    request(context, {Protocol::Request::kOpen, {}, true});
  }
  syncOpen(/*leaving=*/false);  // the mode may have changed in another app, or the state in a field without input
}

// Whether the app has taken the input method away from the window with the focus, as games do between chats: by a
// document that takes no input (Chromium), or by the window's input context (ImmAssociateContext). No document has the
// focus then, but nor does one for a moment as the focus moves between windows of an app, so the window itself is
// asked. Buttons and the like never have an input method: only a top-level window counts.
void TextService::noticeManagedKeyboard(bool documentDisabled) {
  HWND window = GetFocus();
  if (!window) window = GetActiveWindow();
  if (!window) return;
  bool immDisabled = false;
  if (GetAncestor(window, GA_ROOT) == window) {
    if (HIMC input = ImmGetContext(window)) {
      ImmReleaseContext(window, input);
    } else {
      immDisabled = true;
    }
  }
  if (!documentDisabled && !immDisabled) return;
  managedWindow_ = window;
  if (immDisabled) immManagedWindow_ = window;
}

// Commits what is composed, and ends a game's chat, whose mode the next app must not get.
void TextService::leaveField() {
  if (composition_) {
    request(compositionContext_, {Protocol::Request::kDeactivate});
  } else if (game_ == GameState::kChatting) {
    if (std::optional<Protocol::Reply> reply = engine_.send({Protocol::Request::kDeactivate})) applyState(*reply);
  } else if (symbolKeyboardShown_) {
    Protocol::Message close{Protocol::Request::kClickSymbol};
    close.row = static_cast<int>(Metrics::PanelHit::kSymbolClose);
    engine_.send(close);
  }
  symbolKeyboardShown_ = false;
}

STDMETHODIMP TextService::OnSetThreadFocus() {
  ITfContext* active = focusedContext();
  if (!active || keyboardDisabled(active)) noticeManagedKeyboard(active != nullptr);
  SafeRelease(active);
  return S_OK;
}

// The app lost focus to another app.
STDMETHODIMP TextService::OnKillThreadFocus() {
  finishReview();
  releaseDictationHold(/*updateUi=*/true);
  leaveField();
  if (candidateList_) candidateList_->end(threadMgr_);
  hideWindows();
  mirror_.stop();
  return S_OK;
}

STDMETHODIMP TextService::OnCompositionTerminated(TfEditCookie cookie, ITfComposition* composition) {
  // The app ended the composition (a click elsewhere, say): its text stays, the engine forgets it. Except the
  // preview of dictation: what was said is still to be typed as a whole.
  ITfRange* range = nullptr;
  if (composition && SUCCEEDED(composition->GetRange(&range))) {
    ITfProperty* property = nullptr;
    if (compositionContext_ && SUCCEEDED(compositionContext_->GetProperty(GUID_PROP_ATTRIBUTE, &property))) {
      property->Clear(cookie, range);
      property->Release();
    }
    if (composition == composition_ && dictationPreview_) range->SetText(cookie, 0, L"", 0);
    range->Release();
  }
  if (composition == composition_) {
    publishPreedit({});
    SafeRelease(composition_);
    SafeRelease(compositionContext_);
    panelCaret_ = 0;
    caretTracker_ = {};
  }
  if (candidateList_) candidateList_->end(threadMgr_);
  // OnCompositionTerminated runs inside the host's document edit lock: defer pipe IPC until the lock exits.
  symbolKeyboardShown_ = false;
  panelShown_ = false;
  hintShown_ = false;
  badgeUntil_ = 0;
  lastPlacedAnchor_ = {};
  lastPlacedWindow_ = nullptr;
  layoutPending_ = false;
  if (clickWindow_) {
    KillTimer(clickWindow_, kLayoutTimer);
    pendingReset_ = true;
    PostMessageW(clickWindow_, ResetMessage(), 0, 0);
  } else {
    engine_.send({Protocol::Request::kReset});
    engine_.send({Protocol::Request::kHideWindows});
  }
  return S_OK;
}

// MARK: Keys

bool TextService::keyboardDisabled(ITfContext* context) {
  ITfCompartmentMgr* compartments = nullptr;
  if (FAILED(context->QueryInterface(IID_ITfCompartmentMgr, reinterpret_cast<void**>(&compartments)))) return false;
  bool disabled = false;
  for (const GUID& guid : {GUID_COMPARTMENT_KEYBOARD_DISABLED, GUID_COMPARTMENT_EMPTYCONTEXT}) {
    ITfCompartment* compartment = nullptr;
    if (SUCCEEDED(compartments->GetCompartment(guid, &compartment))) {
      VARIANT value;
      VariantInit(&value);
      if (compartment->GetValue(&value) == S_OK && value.vt == VT_I4 && value.lVal) disabled = true;
      VariantClear(&value);
      compartment->Release();
    }
  }
  compartments->Release();
  return disabled;
}

KeyEvent TextService::keyEvent(WPARAM vk, LPARAM lParam) const {
  KeyEvent event;
  event.shift = IsDown(VK_SHIFT);
  event.repeat = (lParam & (1u << 30)) != 0;
  {
    unsigned scan = (lParam >> 16) & 0xff;
    if (!(lParam & (1u << 24))) {
      if (scan <= 88) event.physicalKey = static_cast<uint8_t>(scan);
      if (scan == 0x73) event.physicalKey = 89;   // JIS Ro
      if (scan == 0x7d) event.physicalKey = 124;  // Yen
      if (scan == 0x79) event.physicalKey = 92;   // Henkan
      if (scan == 0x7b) event.physicalKey = 94;   // Muhenkan
    } else if (scan == 28 || scan == 53) {
      event.physicalKey = scan == 28 ? 96 : 98;
    } else if (scan >= 71 && scan <= 83) {
      static constexpr uint8_t navigation[] = {102, 103, 104, 0, 105, 0, 106, 0, 107, 108, 109, 110, 111};
      event.physicalKey = navigation[scan - 71];
    }
  }
  event.control = IsDown(VK_CONTROL);
  event.alt = IsDown(VK_MENU);
  event.win = IsDown(VK_LWIN) || IsDown(VK_RWIN);
  event.capsLock = (GetKeyState(VK_CAPITAL) & 1) != 0;
  event.isP = vk == 'P';
  if (emojiListEnabled_ && !IsDefaultEmojiHotkey(emojiBinding_) &&
      MatchesShortcut(emojiBinding_, ResolveEventVk(vk, lParam), CurrentModifierKeys())) {
    event.emojiList = true;
  }
  event.numpad = vk >= VK_NUMPAD0 && vk <= VK_DIVIDE;
  if (vk >= '1' && vk <= '9') event.digitKey = static_cast<char>(vk);  // the digit row's, AZERTY's too
  switch (vk) {
    case VK_SPACE: event.key = Key::kSpace; event.characters = " "; break;
    case VK_RETURN: event.key = Key::kReturn; break;
    case VK_TAB: event.key = Key::kTab; break;
    case VK_BACK: event.key = Key::kBackspace; break;
    case VK_ESCAPE: event.key = Key::kEscape; break;
    case VK_LEFT: event.key = Key::kLeft; break;
    case VK_RIGHT: event.key = Key::kRight; break;
    case VK_UP: event.key = Key::kUp; break;
    case VK_DOWN: event.key = Key::kDown; break;
    case VK_HOME: event.key = Key::kHome; break;
    case VK_END: event.key = Key::kEnd; break;
    case VK_PRIOR: event.key = Key::kPageUp; break;
    case VK_NEXT: event.key = Key::kPageDown; break;
    case VK_DELETE: event.key = Key::kForwardDelete; break;
    case VK_F6: event.key = Key::kF6; break;
    case VK_F7: event.key = Key::kF7; break;
    case VK_F8: event.key = Key::kF8; break;
    case VK_F9: event.key = Key::kF9; break;
    case VK_F10: event.key = Key::kF10; break;
    default: {
      // An app sending keys by virtual key alone leaves the scan code out.
      UINT scanCode = (lParam >> 16) & 0xFF;
      if (!scanCode) scanCode = MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC);
      event.characters = LayoutText(vk, scanCode, event.capsLock, &event.dead);
      if (event.capsLock) {
        bool dead = false;
        std::string unlocked = LayoutText(vk, scanCode, /*capsLock=*/false, &dead);
        if (!dead && unlocked != event.characters) event.unlocked = std::move(unlocked);
      }
      break;
    }
  }
  NormalizeWindowsAltGr(event);
  return event;
}

// TSF normally asks OnTestKeyDown first and calls OnKeyDown only for keys the
// test took, but some apps (Chromium among them) call OnKeyDown and OnKeyUp
// directly. Each key is handled once, in whichever call comes first.
STDMETHODIMP TextService::OnTestKeyDown(ITfContext* context, WPARAM wParam, LPARAM lParam, BOOL* eaten) {
  *eaten = FALSE;
  if (pending_ && !pending_->reviewText.empty()) {
    // The first probe already committed the composer on the server. Reuse
    // its reply only for another probe of that same Windows key message.
    if (pendingKey_ == wParam && reviewProbeFlags_ == lParam && reviewProbeTime_ == GetMessageTime() &&
        context && context == compositionContext_ && hasReviewFocus(context) && GetTickCount64() < reviewDeadline_) {
      *eaten = TRUE;
      return S_OK;
    }
    finishReview();
  }
  pending_.reset();
  testedDown_ = wParam;
  keyDown(context, wParam, lParam, eaten, true);
  return S_OK;
}

STDMETHODIMP TextService::OnKeyDown(ITfContext* context, WPARAM wParam, LPARAM lParam, BOOL* eaten) {
  *eaten = FALSE;
  if (pending_ && pendingKey_ == wParam) {
    Protocol::Reply reply = std::move(*pending_);
    pending_.reset();
    testedDown_ = 0;
    if (context) apply(context, reply);
    else if (!reply.reviewText.empty()) {
      if (clickWindow_) KillTimer(clickWindow_, kReviewTimer);
      engine_.send({Protocol::Request::kFinishReview});
    }
    else finishReview();
    *eaten = reply.handled;
    return S_OK;
  }
  if (testedDown_ == wParam) {  // the test already handled it and left it to the app
    testedDown_ = 0;
    *eaten = !keyHook_ && dictationHeld_ && MatchesDictationUp(dictationHeldVk_, ResolveEventVk(wParam, lParam));
    return S_OK;
  }
  keyDown(context, wParam, lParam, eaten, false);
  return S_OK;
}

STDMETHODIMP TextService::OnTestKeyUp(ITfContext* context, WPARAM wParam, LPARAM lParam, BOOL* eaten) {
  *eaten = FALSE;
  testedUp_ = wParam;
  dictationUpEaten_ = false;
  keyUp(context, wParam, lParam, eaten);
  return S_OK;
}

STDMETHODIMP TextService::OnKeyUp(ITfContext* context, WPARAM wParam, LPARAM lParam, BOOL* eaten) {
  *eaten = FALSE;
  if (testedUp_ == wParam) {
    testedUp_ = 0;
    *eaten = !keyHook_ && std::exchange(dictationUpEaten_, false);
    return S_OK;
  }
  keyUp(context, wParam, lParam, eaten);
  return S_OK;
}

static LONG ReviewPosition(ITfRange* range) {
  ITfRangeACP* acp = nullptr;
  if (FAILED(range->QueryInterface(IID_ITfRangeACP, reinterpret_cast<void**>(&acp)))) return -1;
  LONG start = -1, length = -1;
  HRESULT hr = acp->GetExtent(&start, &length);
  acp->Release();
  return hr == S_OK && !length ? start : -1;
}

// Chromium shares one HWND between DOM editors. Require the focused TSF
// context, its view, an editable input scope and uninterrupted edit notifications.
static HWND ReviewView(ITfContext* context) {
  ITfDocumentMgr* document = nullptr;
  if (context->GetDocumentMgr(&document) != S_OK || !document) return nullptr;
  ITfContext* top = nullptr;
  HRESULT topResult = document->GetTop(&top);
  document->Release();
  bool current = topResult == S_OK && top == context;
  SafeRelease(top);
  if (!current) return nullptr;
  ITfContextView* view = nullptr;
  if (context->GetActiveView(&view) != S_OK || !view) return nullptr;
  HWND hwnd = nullptr;
  HRESULT hr = view->GetWnd(&hwnd);
  view->Release();
  HWND focus = GetFocus();
  if (hr != S_OK || !hwnd || !focus || GetAncestor(hwnd, GA_ROOT) != GetAncestor(focus, GA_ROOT)) return nullptr;
  return hwnd;
}

// Reads TSF GUID_PROP_INPUTSCOPE into `scopes`. Returns false on COM failure, true with empty `scopes` when unset.
static bool ReadInputScopes(ITfContext* context, TfEditCookie cookie, ITfRange* range,
                            std::vector<InputScope>& scopes, bool* missing = nullptr) {
  scopes.clear();
  if (missing) *missing = false;
  // The SDK declares this GUID in InputScope.h but not all uuid.lib versions define it.
  static constexpr GUID scopeId = {0x1713dd5a, 0x68e7, 0x4a5b, {0x9a,0xf6,0x59,0x2a,0x59,0x5c,0x77,0x8d}};
  ITfReadOnlyProperty* prop = nullptr;
  HRESULT hr = context->GetAppProperty(scopeId, &prop);
  VARIANT value{};
  if (hr == S_OK && prop) hr = prop->GetValue(cookie, range, &value);
  else if (hr != S_FALSE) hr = E_FAIL;
  SafeRelease(prop);
  ITfInputScope* scope = nullptr;
  if (hr == S_OK && value.vt == VT_UNKNOWN && value.punkVal)
    value.punkVal->QueryInterface(IID_PPV_ARGS(&scope));
  bool isEmpty = value.vt == VT_EMPTY;
  if (missing) *missing = isEmpty;
  VariantClear(&value);
  if (!scope) return (hr == S_FALSE || hr == S_OK) && isEmpty;
  InputScope* list = nullptr;
  UINT count = 0;
  hr = scope->GetInputScopes(&list, &count);
  scope->Release();
  if (hr != S_OK || !list || !count || count > 32) {
    CoTaskMemFree(list);
    return false;
  }
  scopes.assign(list, list + count);
  CoTaskMemFree(list);
  return true;
}

static bool IsPasswordEdit(HWND focus) {
  if (!focus) return false;
  wchar_t name[80]{};
  if (!GetClassNameW(focus, name, 80) || _wcsicmp(name, L"Edit") != 0) return false;
  return (GetWindowLongPtrW(focus, GWL_STYLE) & ES_PASSWORD) != 0 || SendMessageW(focus, EM_GETPASSWORDCHAR, 0, 0) != 0;
}

FieldKind TextService::fieldKindOf(ITfContext* context) {
  if (IsPasswordEdit(GetFocus())) return FieldKind::kPassword;
  if (!context) return FieldKind::kNormal;
  FieldKind kind = FieldKind::kNormal;
  editSession(context, TF_ES_READ, [&](TfEditCookie cookie) {
    ITfRange* range = nullptr;
    TF_SELECTION sel{};
    ULONG count = 0;
    if (context->GetSelection(cookie, TF_DEFAULT_SELECTION, 1, &sel, &count) == S_OK && count == 1 && sel.range) {
      range = sel.range;
    } else {
      context->GetStart(cookie, &range);
    }
    if (!range) return;
    std::vector<InputScope> scopes;
    bool ok = ReadInputScopes(context, cookie, range, scopes);
    range->Release();
    if (!ok) return;
    for (InputScope s : scopes) {
      if (s == IS_PASSWORD || s == IS_NUMERIC_PASSWORD || s == IS_NUMERIC_PIN ||
          s == IS_ALPHANUMERIC_PIN || s == IS_ALPHANUMERIC_PIN_SET) {
        kind = FieldKind::kPassword;
        return;
      }
      if (s == IS_EMAIL_SMTPEMAILADDRESS || s == IS_EMAIL_USERNAME || s == IS_EMAILNAME_OR_ADDRESS ||
          s == IS_LOGINNAME || s == IS_ALPHANUMERIC_HALFWIDTH || s == IS_NUMBER || s == IS_DIGITS ||
          s == IS_TELEPHONE_FULLTELEPHONENUMBER || s == IS_TELEPHONE_LOCALNUMBER) {
        kind = FieldKind::kLatin;
      }
    }
  }, true);
  return kind;
}

// Chromium / Electron / WebView2 share one ITfContext across inputs on a page and update
// GUID_PROP_INPUTSCOPE without firing OnSetFocus; sync before acting on keys or dictation outside composition.
void TextService::syncFieldKind(ITfContext* context) {
  if (!context || composition_) return;
  FieldKind now = fieldKindOf(context);
  if (now == fieldKind_) return;
  fieldKind_ = now;
  KeyEvent k;
  k.capsLock = (GetKeyState(VK_CAPITAL) & 1) != 0;
  HWND focusWindow = GetFocus();
  const bool managed = (immManagedWindow_ && immManagedWindow_ == focusWindow) ||
                       (managedWindow_ && managedWindow_ == focusWindow);
  Protocol::Message show{Protocol::Request::kShowMode, k, managed};
  show.fieldKind = now;
  request(context, show);
  syncOpen(/*leaving=*/false);
}

static bool ReviewScope(ITfContext* context, TfEditCookie cookie, ITfRange* range) {
  TF_STATUS status{};
  if (context->GetStatus(&status) != S_OK || (status.dwDynamicFlags & (TS_SD_READONLY | TS_SD_LOADING)) ||
      (status.dwStaticFlags & TS_SS_DISJOINTSEL)) return false;
  HWND focus = GetFocus();
  wchar_t name[80]{};
  if (!focus || !GetClassNameW(focus, name, 80)) return false;
  if (!_wcsicmp(name, L"Edit"))
    return IsWindowUnicode(focus) && !(GetWindowLongPtrW(focus, GWL_STYLE) & (ES_PASSWORD | ES_READONLY)) &&
           !SendMessageW(focus, EM_GETPASSWORDCHAR, 0, 0);

  std::vector<InputScope> scopes;
  bool missing = false;
  if (!ReadInputScopes(context, cookie, range, scopes, &missing)) return false;
  if (scopes.empty()) {
    // Word document panes may have no input-scope property. Only accept a
    // missing value in the editor itself, never a password dialog or a failed query.
    if (!missing || _wcsicmp(name, L"_WwG")) return false;
    wchar_t path[MAX_PATH]{};
    DWORD size = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (!size || size >= MAX_PATH) return false;
    const wchar_t* file = wcsrchr(path, L'\\');
    return file && !_wcsicmp(file + 1, L"WINWORD.EXE");
  }
  for (InputScope s : scopes) {
    if (s != IS_DEFAULT && s != IS_TEXT && s != IS_CHAT && s != IS_SEARCH && s != IS_SEARCH_INCREMENTAL) return false;
  }
  return true;
}

bool TextService::hasReviewFocus(ITfContext* context) const {
  ITfDocumentMgr* focused = nullptr;
  if (!threadMgr_ || threadMgr_->GetFocus(&focused) != S_OK || !focused) return false;
  ITfContext* top = nullptr;
  HRESULT hr = focused->GetTop(&top);
  focused->Release();
  bool current = hr == S_OK && top == context;
  SafeRelease(top);
  return current;
}

bool TextService::reviewableField(ITfContext* context) {
  if (!hasReviewFocus(context) || !ReviewView(context)) return false;
  bool allowed = false;
  editSession(context, TF_ES_READ, [&](TfEditCookie cookie) {
    ITfRange* range = nullptr;
    if (composition_ && compositionContext_ == context && composition_->GetRange(&range) == S_OK && range) {
      allowed = ReviewScope(context, cookie, range);
      range->Release();
    }
  }, true);
  return allowed;
}

STDMETHODIMP TextService::OnEndEdit(ITfContext* context, TfEditCookie, ITfEditRecord*) {
  // Any intervening write session invalidates the anchor, including move-away-and-back.
  if (context == layoutContext_ && reviewWindow_) {
    reviewDeadline_ = 0;
    if (clickWindow_) SetTimer(clickWindow_, kReviewTimer, USER_TIMER_MINIMUM, nullptr);
  }
  return S_OK;
}

void TextService::finishReview(bool applied) {
  if (!reviewWindow_) {
    if (pending_ && !pending_->reviewText.empty()) {
      pending_->reviewText.clear();
      if (clickWindow_) KillTimer(clickWindow_, kReviewTimer);
      engine_.send({Protocol::Request::kFinishReview});
    }
    return;
  }
  const bool wasShowing = reviewing_;
  reviewWindow_ = nullptr;
  reviewAnchor_ = {};
  reviewing_ = false;
  reviewText_.clear();
  if (clickWindow_) KillTimer(clickWindow_, kReviewTimer);
  ITfSource* source = nullptr;
  if (reviewCookie_ != TF_INVALID_COOKIE && layoutContext_ &&
      SUCCEEDED(layoutContext_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source)))) {
    source->UnadviseSink(reviewCookie_);
    source->Release();
  }
  reviewCookie_ = TF_INVALID_COOKIE;
  auto reply = engine_.send({Protocol::Request::kFinishReview, {}, applied});
  if (wasShowing || (reply && !reply->operations.empty())) {
    if (candidateList_) candidateList_->end(threadMgr_);
    hideWindows();
  }
}

void TextService::armReview(ITfContext* context, const std::string& sent) {
  reviewWindow_ = GetFocus();
  ITfSource* source = nullptr;
  if (reviewWindow_ && reviewWindow_ == reviewAnchor_.focus && reviewAnchor_.view == ReviewView(context) &&
      context == layoutContext_ && clickWindow_ &&
      SUCCEEDED(context->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source)))) {
    HRESULT hr = source->AdviseSink(IID_ITfTextEditSink, static_cast<ITfTextEditSink*>(this), &reviewCookie_);
    source->Release();
    if (SUCCEEDED(hr) && SetTimer(clickWindow_, kReviewTimer, 10000, nullptr)) {
      reviewDeadline_ = GetTickCount64() + 10000;
      reviewText_ = Widen(sent);
      return;
    }
  }
  if (reviewWindow_) finishReview();
  else {
    reviewAnchor_ = {};
    engine_.send({Protocol::Request::kFinishReview});
  }
}

bool TextService::checkReview(ITfContext* context, const std::string* replacement) {
  if (!context || context != layoutContext_ || composition_ || !reviewEnabled_ || !reviewWindow_ ||
      reviewWindow_ != GetFocus() || reviewAnchor_.view != ReviewView(context) ||
      GetTickCount64() >= reviewDeadline_) return false;
  if (!hasReviewFocus(context)) return false;
  bool ok = false;
  editSession(context, replacement ? TF_ES_READWRITE : TF_ES_READ, [&](TfEditCookie cookie) {
    TF_SELECTION sel{};
    ULONG count = 0;
    if (context->GetSelection(cookie, TF_DEFAULT_SELECTION, 1, &sel, &count) != S_OK || count != 1 || !sel.range) return;
    std::shared_ptr<ITfRange> range(sel.range, [](ITfRange* r) { r->Release(); });
    BOOL empty = FALSE;
    LONG shifted = 0;
    LONG length = static_cast<LONG>(reviewText_.size());
    std::wstring actual(length, 0);
    ULONG read = 0;
    LONG order = -1;
    auto caret = reviewAnchor_.caret;
    if (!length || !caret || !ReviewScope(context, cookie, range.get()) ||
        (reviewAnchor_.position >= 0 && ReviewPosition(range.get()) != reviewAnchor_.position) ||
        range->CompareStart(cookie, caret.get(), TF_ANCHOR_START, &order) != S_OK || order ||
        sel.style.fInterimChar || FAILED(range->IsEmpty(cookie, &empty)) || !empty ||
        FAILED(range->ShiftStart(cookie, -length, &shifted, nullptr)) || shifted != -length ||
        FAILED(range->GetText(cookie, 0, actual.data(), length, &read)) || read != actual.size() ||
        actual != reviewText_ || GetTickCount64() >= reviewDeadline_ || reviewWindow_ != GetFocus() || reviewAnchor_.view != ReviewView(context)) return;
    if (replacement) {
      auto text = Widen(*replacement);
      if (text.empty() || text == actual) return;
      auto [prefix, suffix] = ChangedRange(actual, text);
      // Chromium commits through the caret even when SetText ends earlier.
      // Include the verified tail in both the range and the replacement there.
      // Keep the minimal edit in rich-text hosts such as Word.
      wchar_t windowClass[128]{};
      if (suffix && GetClassNameW(GetAncestor(reviewWindow_, GA_ROOT), windowClass, 128) &&
          std::wstring_view(windowClass).starts_with(L"Chrome_WidgetWin_")) suffix = 0;
      const LONG left = static_cast<LONG>(prefix), right = static_cast<LONG>(suffix);
      if ((left && (range->ShiftStart(cookie, left, &shifted, nullptr) != S_OK || shifted != left)) ||
          (right && (range->ShiftEnd(cookie, -right, &shifted, nullptr) != S_OK || shifted != -right))) return;
      if (range->SetText(cookie, 0, text.data() + prefix, static_cast<LONG>(text.size() - prefix - suffix)) != S_OK) return;
      // The write succeeded. Never repeat it if the host refuses caret placement.
      if (range->Collapse(cookie, TF_ANCHOR_END) == S_OK &&
          (!right || (range->ShiftEnd(cookie, right, &shifted, nullptr) == S_OK && shifted == right &&
                      range->Collapse(cookie, TF_ANCHOR_END) == S_OK))) SetSelection(cookie, context, range.get());
    }
    ok = true;
  }, true);
  return ok;
}

// Applies the reply that took a key; one TSF only tests is kept for OnKeyDown, which changes the document.
bool TextService::takeReply(const KeyPress& press, std::optional<Protocol::Reply> reply, BOOL* eaten) {
  if (!reply || !reply->handled) return false;
  *eaten = TRUE;
  if (press.testing) {
    pending_ = std::move(reply);
    pendingKey_ = press.wParam;
  } else {
    apply(press.context, *reply);
  }
  return true;
}

bool TextService::takeDictationKey(const KeyPress& press, BOOL* eaten) {
  if (keyHook_ || IsSettingsRecording() || !dictationEnabled_) return false;
  if (press.repeat && dictationHeld_ && MatchesDictationUp(dictationHeldVk_, press.vk)) {
    *eaten = TRUE;
    return true;
  }
  if (press.repeat || !matchesDictationDown(press.vk)) return false;
  Protocol::Message dictation{Protocol::Request::kDictationKey, {}, true};
  dictation.fieldKind = fieldKind_;
  std::optional<Protocol::Reply> reply = engine_.send(dictation);
  if (reply && reply->handled) {
    dictationHeld_ = true;
    dictationHeldVk_ = press.vk;
  }
  return takeReply(press, std::move(reply), eaten);
}

// Shift, Caps Lock and the other modifiers, which the app gets too.
bool TextService::takeModifier(const KeyPress& press) {
  const bool repeat = press.repeat;
  auto otherModifier = [&] {
    const Protocol::Message message{Protocol::Request::kOtherModifier};
    if (dictationPreview_) request(press.context, message);  // it may cancel dictation: the preview goes too
    else engine_.send(message);
  };
  switch (press.wParam) {
    case VK_SHIFT:
      if (!repeat) {
        const auto mods = CurrentModifierKeys();
        if (mods.lctrl || mods.rctrl || mods.lalt || mods.ralt || mods.win)
          otherModifier();
        else
          request(press.context, {Protocol::Request::kShift, ShiftEvent(press.wParam, press.lParam), true});
      }
      return true;
    case VK_CAPITAL:
      if (capsLockEchoes_ > 0) {  // sent by syncCapsLock, not pressed
        if (!repeat) capsLockEchoes_--;
        return true;
      }
      if (!repeat) {
        KeyEvent k;
        k.capsLock = (GetKeyState(VK_CAPITAL) & 1) != 0;
        request(press.context, {Protocol::Request::kCapsLock, k});
      }
      return true;
    case VK_MENU:
    case VK_CONTROL:
    case VK_LWIN:
    case VK_RWIN:
      if (!repeat) otherModifier();
      return true;
  }
  return false;
}

// A key for the sentence just sent, while it can be corrected; any other key ends that.
bool TextService::takeReviewKey(const KeyPress& press, const KeyEvent& key, BOOL* eaten) {
  const bool repeat = press.repeat, testing = press.testing;
  const std::string& text = UnlockedText(key);
  bool shortcut = key.key == Key::kBackspace && key.shift;
  bool navigation = key.key == Key::kEscape || key.key == Key::kReturn ||
                    key.key == Key::kLeft || key.key == Key::kRight || key.key == Key::kUp || key.key == Key::kDown ||
                    (key.key == Key::kCharacter && text.size() == 1 && text[0] >= '1' && text[0] <= '6');
  bool switchWord = reviewing_ && key.control && !key.shift && (key.key == Key::kLeft || key.key == Key::kRight);
  bool reviewKey = !key.control && (shortcut || (reviewing_ && navigation));
  if (!key.alt && !key.win && (switchWord || reviewKey) && checkReview(press.context)) {
    if (shortcut && repeat && reviewing_) {
      *eaten = TRUE;  // holding the shortcut must not delete the original
      return true;
    }
    if (testing && !(shortcut && repeat)) {
      // Let OnKeyDown revalidate and dispatch once, just as in a direct
      // Chromium key event. A probe alone must not select, cancel or learn.
      testedDown_ = 0;
      *eaten = TRUE;
      return true;
    }
    if (!testing && !(shortcut && repeat)) {
      auto result = engine_.send({Protocol::Request::kReview, key});
      if (result && result->handled) {
        *eaten = TRUE;
        reviewing_ = true;
        apply(press.context, *result, true);
        return true;
      }
    }
  }
  finishReview();
  return false;
}

// What Enter, Tab and the other keys took, for RefineTrace.py: only with TraceRefine on.
std::optional<Protocol::Reply> TextService::sendKey(const Protocol::Message& message, WPARAM wParam) {
  using Clock = std::chrono::steady_clock;
  const auto start = traceRefine_ ? Clock::now() : Clock::time_point{};
  const DWORD posted = traceRefine_ ? static_cast<DWORD>(GetMessageTime()) : 0;
  std::optional<Protocol::Reply> reply = engine_.send(message);
  if (traceRefine_) {
    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
    // Approximate overlap only. TSF does not always originate from a queued key message.
    const DWORD overlap = posted - refineStart_ < refineEnd_ - refineStart_ ? refineEnd_ - posted : 0;
    char line[128];
    std::snprintf(line, sizeof(line), "PK101TSF,%lu,%s,%lld,%lu\n", GetCurrentThreadId(),
                  wParam == VK_RETURN ? "enter" : wParam == VK_TAB ? "tab" : "key",
                  static_cast<long long>(elapsed), overlap);
    OutputDebugStringA(line);
  }
  return reply;
}

void TextService::keyDown(ITfContext* context, WPARAM wParam, LPARAM lParam, BOOL* eaten, bool testing) {
  if (wParam == kDummyMenuCancelVk) return;
  flushPendingReset();
  refineDelayMs_ = 0;
  if (!context || keyboardDisabled(context)) {
    noticeManagedKeyboard(context != nullptr);
    finishReview();
    return;
  }
  const bool repeat = (lParam & (1 << 30)) != 0;
  const UINT vk = ResolveEventVk(wParam, lParam);
  const KeyPress press{context, wParam, lParam, vk, repeat, testing};
  if (!repeat) refreshDictationConfig();
  if (reviewWindow_ && (!reviewEnabled_ || wParam == VK_CAPITAL || (wParam == VK_CONTROL && !reviewing_) ||
                        wParam == VK_MENU || wParam == VK_LWIN || wParam == VK_RWIN)) finishReview();
  if (!repeat) syncFieldKind(context);
  if (takeDictationKey(press, eaten)) return;
  if (!repeat && MatchesShortcut(simplifiedBinding_, vk, CurrentModifierKeys()) &&
      takeReply(press, engine_.send({Protocol::Request::kToggleSimplified, {}, true}), eaten)) return;
  if (takeModifier(press)) return;
  Protocol::Message message{Protocol::Request::kKeyDown, keyEvent(wParam, lParam)};
  message.fieldKind = fieldKind_;
  const auto tag = static_cast<uint32_t>(GetMessageExtraInfo());
  message.onScreen = tag == Protocol::kOnScreenKeyTag;
  message.key.chinesePage = tag == Protocol::kOnScreenChineseKeyTag;
  if (reviewWindow_ && takeReviewKey(press, message.key, eaten)) return;
  message.reviewable = reviewEnabled_ && composition_ && compositionContext_ == context &&
      (wParam == VK_RETURN || wParam == VK_TAB) && clickWindow_ && reviewableField(context);
  // In 英, typing and Backspace check the text before the caret for the Tab conversion preview, and
  // Tab checks it is still there before replacing it. Apps reached through the IMM32 compatibility
  // layer expose no text, so there no preview is offered and Tab stays a Tab.
  // In 中, the key that may start a composition sends the text before the caret too: the
  // composition is ranked after the Han characters there, as on macOS and Linux.
  bool typing = !message.key.characters.empty() && !message.key.control && !message.key.alt && !message.key.win;
  bool backspace = wParam == VK_BACK && !message.key.shift && !message.key.control && !message.key.alt && !message.key.win;
  bool reconvert = wParam == VK_BACK && message.key.shift && !message.key.control && !message.key.alt && !message.key.win;
  const bool sendsText = fieldKind_ != FieldKind::kPassword &&
                         ((englishMode_ && game_ != GameState::kSuspended && (wParam == VK_TAB || typing || backspace)) ||
                          (!englishMode_ && !composition_ && (typing || reconvert)));
  if (sendsText) {
    if (auto before = textBeforeCaret(context)) message.context = std::move(*before);
    else message.contextUnknown = true;
  }
  // On every key, as the engine remembers the ones such an app types itself. One that does give its text is
  // known all the same.
  const bool transitory = isTransitory(context);
  if (transitory && message.context.empty()) {
    message.contextUnknown = true;
  }
  std::optional<Protocol::Reply> reply = sendKey(message, wParam);
  if (!reply) return;
  *eaten = reply->handled;
  if (reply->handled && testing) {
    if (!reply->reviewText.empty()) {
      reviewProbeFlags_ = lParam;
      reviewProbeTime_ = GetMessageTime();
      reviewDeadline_ = GetTickCount64() + 10000;
      if (!SetTimer(clickWindow_, kReviewTimer, 10000, nullptr)) {
        reply->reviewText.clear();
        engine_.send({Protocol::Request::kFinishReview});
      }
    }
    // TSF calls OnKeyDown next; the document is changed there.
    pending_ = std::move(reply);
    pendingKey_ = wParam;
    return;
  }
  apply(context, *reply);  // e.g. the commit before a shortcut the app handles
}

void TextService::keyUp(ITfContext* context, WPARAM wParam, LPARAM lParam, BOOL* eaten) {
  if (!keyHook_ && dictationHeld_ && MatchesDictationUp(dictationHeldVk_, ResolveEventVk(wParam, lParam))) {
    dictationHeld_ = false;
    dictationHeldVk_ = 0;
    *eaten = dictationUpEaten_ = true;
    Protocol::Message msg{Protocol::Request::kDictationKey, {}, false};
    if (context) {
      request(context, msg);
    } else {
      engine_.send(msg);
    }
    return;
  }
  if (wParam != VK_SHIFT || !context || keyboardDisabled(context)) {
    if (!context || keyboardDisabled(context)) noticeManagedKeyboard(context != nullptr);
    return;
  }
  request(context, {Protocol::Request::kShift, ShiftEvent(wParam, lParam), false});
}

thread_local TextService* TextService::dictatingService_ = nullptr;
thread_local TextService* TextService::activeService_ = nullptr;
thread_local HWND TextService::immManagedWindow_ = nullptr;

static bool ReadRegistryBool(HKEY key, const wchar_t* name, bool fallback = false) {
  DWORD value = 0, size = sizeof(value), type = 0;
  if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(&value), &size) == ERROR_SUCCESS &&
      type == REG_DWORD) {
    return value != 0;
  }
  return fallback;
}

static DictationBinding ReadRegistryBinding(HKEY key, const wchar_t* vkName, const wchar_t* modsName,
                                              DictationBinding defaults) {
  DictationBinding binding = defaults;
  DWORD value = 0, size = sizeof(value), type = 0;
  if (RegQueryValueExW(key, vkName, nullptr, &type, reinterpret_cast<LPBYTE>(&value), &size) == ERROR_SUCCESS &&
      type == REG_DWORD && value != 0) {
    binding.vk = value;
  }
  size = sizeof(value);
  if (RegQueryValueExW(key, modsName, nullptr, &type, reinterpret_cast<LPBYTE>(&value), &size) == ERROR_SUCCESS &&
      type == REG_DWORD) {
    binding.modifiers = value & kModMask;
  }
  return binding;
}

void TextService::refreshDictationConfig(bool force) {
  ULONGLONG now = GetTickCount64();
  if (!force && dictationConfigAt_ && now - dictationConfigAt_ < 250) return;
  dictationConfigAt_ = now;
  traceRefine_ = false;
  reviewEnabled_ = false;
  dictationEnabled_ = false;
  dictationBinding_ = {};
  emojiListEnabled_ = false;
  simplifiedBinding_ = {kDefaultSimplifiedVk, kDefaultSimplifiedMods};
  emojiBinding_ = {kDefaultEmojiVk, kDefaultEmojiMods};
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return;
  DWORD trace = 0, traceSize = sizeof(trace);
  traceRefine_ = RegGetValueW(key, nullptr, L"TraceRefine", RRF_RT_REG_DWORD, nullptr, &trace, &traceSize) == ERROR_SUCCESS &&
                 trace == 1;
  reviewEnabled_ = ReadRegistryBool(key, L"ZhuyinReconversion");
  dictationEnabled_ = ReadRegistryBool(key, L"Dictation");
  emojiListEnabled_ = ReadRegistryBool(key, L"EmojiList");
  dictationBinding_ = ReadRegistryBinding(key, kDictationKeyValue, kDictationModifiersValue, {});
  simplifiedBinding_ =
      ReadRegistryBinding(key, kSimplifiedKeyValue, kSimplifiedModifiersValue, {kDefaultSimplifiedVk, kDefaultSimplifiedMods});
  emojiBinding_ = ReadRegistryBinding(key, kEmojiKeyValue, kEmojiModifiersValue, {kDefaultEmojiVk, kDefaultEmojiMods});
  RegCloseKey(key);
  // The secure desktop has no microphone or review.
  if (secure_) reviewEnabled_ = dictationEnabled_ = false;
}

bool TextService::matchesDictationDown(UINT resolvedVk) const {
  // While Caps Lock switches 中/英, syncCapsLock sends presses of it, which a hold would take for its release.
  if (resolvedVk == VK_CAPITAL && capsLockSwitch_) return false;
  return MatchesDictationDown(dictationBinding_, resolvedVk, CurrentModifierKeys());
}

ITfContext* TextService::focusedContext() {
  ITfDocumentMgr* document = nullptr;
  ITfContext* context = nullptr;
  if (threadMgr_ && SUCCEEDED(threadMgr_->GetFocus(&document)) && document) {
    document->GetTop(&context);
    document->Release();
  }
  if (!context && compositionContext_) {
    context = compositionContext_;
    context->AddRef();
  }
  return context;
}

// Where the dictation key goes, for the caller to release: the document being dictated into, wherever
// the focus is by then, or else the focused one.
ITfContext* TextService::dictationTarget() {
  ITfContext* context = dictating() ? nullptr : focusedContext();
  if (!context && dictationContext_) {
    context = dictationContext_;
    context->AddRef();
  }
  return context;
}

void TextService::releaseDictationHold(bool updateUi) {
  if (!dictationHeld_) return;
  dictationHeld_ = false;
  dictationHeldVk_ = 0;
  dictationUpEaten_ = false;
  Protocol::Message msg{Protocol::Request::kDictationKey, {}, false};
  if (updateUi && dictationContext_) {
    request(dictationContext_, msg);
  } else {
    engine_.send(msg);
  }
}

LRESULT CALLBACK TextService::KeyHookProc(int code, WPARAM wParam, LPARAM lParam) {
  if (code == HC_ACTION && activeService_ && activeService_->handleHookKey(wParam, lParam)) return 1;
  return CallNextHookEx(nullptr, code, wParam, lParam);
}

bool TextService::handleHookKey(WPARAM wParam, LPARAM lParam) {
  if (inHook_) return false;
  inHook_ = true;
  struct Guard {
    bool& flag;
    ~Guard() { flag = false; }
  } guard{inHook_};

  if (wParam == kDummyMenuCancelVk || IsSettingsRecording()) return false;
  bool up = (lParam & (1u << 31)) != 0;
  bool repeat = !up && (lParam & (1u << 30)) != 0;
  if (!up && !repeat && !composition_) {
    // SDL3 games (Minecraft 26.3) detach IMM32 before ShowWindow, so TSF never fires OnSetFocus(NULL) until after
    // the first text field closes; noticing ImmGetContext == NULL on gameplay keys catches it before the first field.
    HWND focusWindow = GetFocus();
    if (focusWindow && immManagedWindow_ != focusWindow) noticeManagedKeyboard(/*documentDisabled=*/false);
  }
  UINT vk = ResolveEventVk(wParam, lParam);
  if (up) {
    if (!dictationHeld_ || !MatchesDictationUp(dictationHeldVk_, vk)) return false;
    dictationHeld_ = false;
    dictationHeldVk_ = 0;
    ITfContext* context = dictationTarget();
    Protocol::Message msg{Protocol::Request::kDictationKey, {}, false};
    if (context) {
      request(context, msg);
      context->Release();
    } else {
      engine_.send(msg);
    }
    return true;
  }
  if (repeat) return dictationHeld_ && MatchesDictationUp(dictationHeldVk_, vk);
  refreshDictationConfig();
  if (!dictationEnabled_) return false;
  if (matchesDictationDown(vk)) {
    ITfContext* context = dictationTarget();
    if (!context || (!dictating() && keyboardDisabled(context))) {
      SafeRelease(context);
      return false;
    }
    syncFieldKind(context);
    std::optional<Protocol::Reply> reply = request(context, {Protocol::Request::kDictationKey, {}, true});
    context->Release();
    if (!reply || !reply->handled) return false;
    dictationHeld_ = true;
    dictationHeldVk_ = vk;
    if ((dictationBinding_.modifiers & kModAlt) != 0) SuppressAltMenu();
    return true;
  }
  if (dictationHeld_) {
    if (ITfContext* context = dictationTarget()) {
      request(context, {Protocol::Request::kOtherModifier});
      context->Release();
    } else {
      engine_.send({Protocol::Request::kOtherModifier});
    }
  }
  return false;
}

// Asks the server for dictation's level and what was said, into this document wherever the focus is by
// then, while a reply shows dictation.
void TextService::pollDictation(ITfContext* context) {
  if (!context) return;
  if (context != dictationContext_ && !dictating()) {
    SafeRelease(dictationContext_);
    dictationContext_ = context;
    dictationContext_->AddRef();
  }
  if (dictationTimer_) return;
  if (clickWindow_) {
    dictationTimer_ = SetTimer(clickWindow_, kDictationTimer, kDictationPollMs, nullptr);
  } else {
    dictatingService_ = this;
    dictationTimer_ = SetTimer(nullptr, 0, kDictationPollMs, &TextService::OnDictationTimer);
  }
}

// Whether what is typed goes to the document being dictated into. TSF has one composition here at a time, so a
// preview left in another document would take the keys typed in this one.
bool TextService::dictationFocused() {
  BOOL focused = FALSE;
  ITfDocumentMgr* document = nullptr;
  ITfContext* context = nullptr;
  if (threadMgr_ && SUCCEEDED(threadMgr_->IsThreadFocus(&focused)) && focused && SUCCEEDED(threadMgr_->GetFocus(&document)) && document) {
    document->GetTop(&context);
    document->Release();
  }
  const bool same = context && context == dictationContext_;
  SafeRelease(context);
  return same;
}

void TextService::tickDictation() {
  if (!dictationContext_) return;
  const Protocol::Message tick{Protocol::Request::kDictated, {}, dictationFocused()};
  dictationTicking_ = true;
  std::optional<Protocol::Reply> reply = request(dictationContext_, tick);
  dictationTicking_ = false;
  if (reply && reply->handled) return;  // still dictating
  if (dictationTimer_) {
    KillTimer(clickWindow_, dictationTimer_);
    dictationTimer_ = 0;
  }
  SafeRelease(dictationContext_);
  dictationShown_ = false;  // ended by another app, or the server went away
}

void CALLBACK TextService::OnDictationTimer(HWND, UINT, UINT_PTR, DWORD) {
  if (TextService* self = dictatingService_) self->tickDictation();
}

LRESULT CALLBACK TextService::ClickProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  static const UINT clickMessage = RegisterWindowMessageW(Protocol::kClickMessage);
  auto* self = reinterpret_cast<TextService*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  if (message == WM_TIMER && wParam == kReviewTimer && self) {
    if (GetTickCount64() >= self->reviewDeadline_) self->finishReview();
    return 0;
  }
  if (message == WM_TIMER && wParam == kLayoutTimer && self) {
    self->flushLayoutChange();
    return 0;
  }
  if (message == PlaceMessage() && self) {
    if (auto pending = std::exchange(self->deferredPlace_, std::nullopt)) {
      self->placeReply(pending->reply, pending->target.get(), &pending->anchor, pending->window);
    }
    return 0;
  }
  if (message == ResetMessage() && self) {
    self->flushPendingReset();
    return 0;
  }
  if ((message == RefineMessage() || (message == WM_TIMER && wParam == kRefineTimer)) && self) {
    // Keys typed ahead go first and the model reads them all once (a timer comes after input); else
    // rerank now, as a timer would wait for the next system tick (15.6 ms).
    MSG typedAhead;
    if (message == RefineMessage() && PeekMessageW(&typedAhead, nullptr, WM_KEYDOWN, WM_KEYDOWN, PM_NOREMOVE | PM_NOYIELD)) {
      SetTimer(hwnd, kRefineTimer, USER_TIMER_MINIMUM, nullptr);
      return 0;
    }
    KillTimer(hwnd, kRefineTimer);
    if (self->compositionContext_) {
      Protocol::Message poll{Protocol::Request::kRefine};
      poll.pollsRefine = true;
      if (self->traceRefine_) self->refineStart_ = GetTickCount();
      if (!self->request(self->compositionContext_, poll)) self->refineDelayMs_ = 0;
      if (self->traceRefine_) self->refineEnd_ = GetTickCount();
    } else {
      self->refineDelayMs_ = 0;
    }
    return 0;
  }
  if (message == OpenMessage() && self) {
    self->openChanged();
    return 0;
  }
  if (message == WM_TIMER && wParam == kDictationTimer && self) {
    self->tickDictation();
    return 0;
  }
  if (message == clickMessage && self && wParam == Protocol::kScrolled) {
    Protocol::Message scroll{Protocol::Request::kScrollCandidates};
    scroll.row = static_cast<int>(lParam);
    if (self->compositionContext_) self->request(self->compositionContext_, scroll);
    return 0;
  }
  if (message == clickMessage && self) {
    Metrics::PanelHit hit;
    if ((wParam >> 8) != (self->reviewing_ ? self->reviewPanel_ : 0)) return 0;
    const uint32_t rawKind = static_cast<uint32_t>(wParam & 0xff);
    if (rawKind > static_cast<uint32_t>(Metrics::PanelHit::kSymbolActionEnter)) return 0;
    hit.kind = static_cast<Metrics::PanelHit::Kind>(rawKind);
    hit.row = HIWORD(lParam);
    hit.index = LOWORD(lParam);
    self->candidateClicked(hit);
    return 0;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

void TextService::candidateClicked(const Metrics::PanelHit& hit) {
  if (hit.kind >= Metrics::PanelHit::kSymbolTab && hit.kind <= Metrics::PanelHit::kSymbolActionEnter) {
    ITfContext* owned = nullptr;
    ITfContext* target = compositionContext_;
    if (!target) target = owned = focusedContext();
    if (!target) target = layoutContext_;
    if (target) {
      syncFieldKind(target);
      if (fieldKind_ == FieldKind::kPassword) {
        Protocol::Message close{Protocol::Request::kClickSymbol};
        close.row = static_cast<int>(Metrics::PanelHit::kSymbolClose);
        if (std::optional<Protocol::Reply> reply = engine_.send(close)) placeReply(*reply, nullptr, nullptr, nullptr);
        symbolKeyboardShown_ = false;
        SafeRelease(owned);
        return;
      }
    }
    Protocol::Message message{Protocol::Request::kClickSymbol};
    message.row = static_cast<int>(hit.kind);
    message.index = hit.index;
    if (target) {
      request(target, message);
    } else if (hit.kind != Metrics::PanelHit::kSymbolKey && hit.kind != Metrics::PanelHit::kSymbolActionEnter) {
      if (std::optional<Protocol::Reply> reply = engine_.send(message)) placeReply(*reply, nullptr, nullptr, nullptr);
    }
    SafeRelease(owned);
    return;
  }
  if (reviewing_) {
    if (hit.kind == Metrics::PanelHit::kCandidate && hit.row == 0 && hit.index >= 0 && hit.index < 6 &&
        checkReview(layoutContext_)) {
      KeyEvent key;
      key.characters = std::string(1, static_cast<char>('1' + hit.index));
      request(layoutContext_, {Protocol::Request::kReview, key});
    } else finishReview();
    return;
  }
  if (!compositionContext_) return;
  Protocol::Message message{hit.kind == Metrics::PanelHit::kChevron ? Protocol::Request::kToggleGrid : Protocol::Request::kClickCandidate};
  message.row = hit.row;
  message.index = hit.index;
  request(compositionContext_, message);
}

void TextService::toggleMode() {
  requestForFocus({Protocol::Request::kToggleMode});
}

void TextService::toggleSimplified() {
  requestForFocus({Protocol::Request::kToggleSimplified});
}

void TextService::toggleKeyboard() {
  requestForFocus({Protocol::Request::kToggleKeyboard});
}

void TextService::toggleFullWidth() {
  requestForFocus({Protocol::Request::kToggleFullWidth});
}

void TextService::toggleGame() {
  requestForFocus({Protocol::Request::kToggleGame});
}

void TextService::triggerOcr() {
  if (!secure_) engine_.send({Protocol::Request::kTriggerOcr});
}

void TextService::requestForFocus(const Protocol::Message& message) {
  finishReview();
  ITfDocumentMgr* document = nullptr;
  ITfContext* context = nullptr;
  if (threadMgr_ && SUCCEEDED(threadMgr_->GetFocus(&document)) && document) {
    document->GetTop(&context);
    document->Release();
  }
  std::optional<Protocol::Reply> reply = context ? request(context, message) : engine_.send(message);
  if (!context && reply) applyState(*reply);
  SafeRelease(context);
}

// MARK: Applying replies

std::optional<Protocol::Reply> TextService::request(ITfContext* context, const Protocol::Message& message) {
  flushPendingReset();
  Protocol::Message out = message;
  out.fieldKind = fieldKind_;
  std::optional<Protocol::Reply> reply = engine_.send(out);
  if (reply && context) {
    // Retry pending work after input with progressive backoff (20..250 ms), never in a tight loop.
    if (message.pollsRefine && reply->refine && clickWindow_) {
      refineDelayMs_ = refineDelayMs_ ? std::min<UINT>(refineDelayMs_ * 2, 250) : 20;
      if (!SetTimer(clickWindow_, kRefineTimer, refineDelayMs_, nullptr)) {
        // Without a timer, let the server finish synchronously as for an older client.
        reply = engine_.send({Protocol::Request::kRefine});
        if (!reply) return reply;
      }
      reply->refine = false;
    } else if (message.pollsRefine) {
      refineDelayMs_ = 0;
    }
    apply(context, *reply, message.type == Protocol::Request::kReview);
  }
  return reply;
}

HRESULT TextService::editSession(ITfContext* context, DWORD flags, std::function<void(TfEditCookie)> body, bool syncOnly) {
  auto* session = new EditSession(static_cast<ITfTextInputProcessorEx*>(this), std::move(body));
  HRESULT result = E_FAIL;
  HRESULT hr = context->RequestEditSession(clientId_, session, TF_ES_SYNC | flags, &result);
  if (!syncOnly && (FAILED(hr) || result == TF_E_SYNCHRONOUS)) {
    hr = context->RequestEditSession(clientId_, session, TF_ES_ASYNCDONTCARE | flags, &result);
  }
  session->Release();
  return FAILED(hr) ? hr : result;
}

bool TextService::applyState(const Protocol::Reply& reply, bool deferClose) {
  bool closes = false;
  if (reply.englishMode != englishMode_ || reply.japanese != japanese_ || reply.cangjie != cangjie_ || reply.fullWidth != fullWidth_ || reply.simplified != simplified_ ||
      reply.widthOffered != widthOffered_ || reply.simplifiedOffered != simplifiedOffered_ || reply.update != update_ ||
      reply.game != game_) {
    // The light is out as a game takes the keys, and from then on the game's to switch.
    if (reply.game == GameState::kSuspended && game_ != GameState::kSuspended) syncCapsLock(/*leaving=*/true);
    game_ = reply.game;
    englishMode_ = reply.englishMode;
    japanese_ = reply.japanese;
    cangjie_ = reply.cangjie;
    fullWidth_ = reply.fullWidth;
    simplified_ = reply.simplified;
    widthOffered_ = reply.widthOffered;
    simplifiedOffered_ = reply.simplifiedOffered;
    update_ = reply.update;
    updateLangBar();
    // Open before a composition starts, but closed only once the document is written: closing ends a composition
    // reached through IMM32, whose app would then take the text twice (Minecraft: GG from Tab as GGGG).
    closes = deferClose && englishMode_;
    if (!closes) syncOpen(/*leaving=*/false);
  }
  UseTheme(reply);
  // Entering a password field turns off a Caps Lock lit by the mode switch, then leaves Caps Lock alone.
  if (capsLockSwitch_ && !reply.capsLockSwitch && fieldKind_ == FieldKind::kPassword) syncCapsLock(/*leaving=*/true);
  capsLockSwitch_ = reply.capsLockSwitch;
  syncCapsLock(/*leaving=*/false);
  return closes;
}

void TextService::apply(ITfContext* context, const Protocol::Reply& reply, bool reviewReply) {
  if (!reply.replacement.empty()) {
    finishReview(reviewing_ && checkReview(context, &reply.replacement));
    return;
  }
  if (reviewReply && (!reviewing_ || !checkReview(context))) {
    finishReview();
    return;
  }
  // Mode and dictation replies still have to reach the language bar and app.
  if (reviewing_ && !reviewReply &&
      (reply.englishMode || reply.japanese || reply.cangjie || reply.simplified || reply.fullWidth != fullWidth_ ||
       !checkReview(context))) finishReview();
  if (reviewing_ && std::any_of(reply.operations.begin(), reply.operations.end(),
      [](const auto& op) { return op.op == Protocol::Op::kHidePanel; })) finishReview();
  const bool closes = applyState(reply, /*deferClose=*/true);
  if (reply.refine && clickWindow_) {
    refineDelayMs_ = 0;
    PostMessageW(clickWindow_, RefineMessage(), 0, 0);
  }
  // The reply came from a new server session (the server restarted, or a request
  // timed out): it knows nothing of the composition in the document, so that
  // text stays as typed instead of being replaced by the new session's.
  bool orphaned = engine_.takeNewSession() && composition_;
  bool writesDocument = orphaned;
  bool needsDocument = orphaned;
  for (const Protocol::Operation& o : reply.operations) {
    bool writes = o.op == Protocol::Op::kInsertText || o.op == Protocol::Op::kSetComposition;
    writesDocument |= writes;
    needsDocument |= writes || o.op == Protocol::Op::kShowPanel || o.op == Protocol::Op::kIndicator;
    if (o.op == Protocol::Op::kBeep) MessageBeep(MB_OK);
    // Dictation is placed when it starts; its ticks redraw it where it is.
    bool dictating = o.op == Protocol::Op::kDictation && o.dictation.state != DictationView::kHidden;
    needsDocument |= dictating && !dictationShown_;
    if (dictating) pollDictation(context);
  }
  if (!needsDocument || !context) {
    placeReply(reply, context, nullptr, nullptr);
    if (closes) syncOpen(/*leaving=*/false);
    return;
  }
  // Invalidate queued clicks before the host can defer placement of the new preview.
  const auto preview = reviewReply && reviewing_ ? Protocol::NextReviewPanel(reviewPanel_) : 0;
  if (preview) reviewPanel_ = preview;
  // An app may run the session later, once the caller has let go of the context.
  context->AddRef();
  std::shared_ptr<ITfContext> held(context, [](ITfContext* c) { c->Release(); });
  auto anchorPosition = reply.reviewText.empty() ? std::shared_ptr<ReviewAnchor>{} : std::make_shared<ReviewAnchor>();
  if (anchorPosition && clickWindow_) KillTimer(clickWindow_, kReviewTimer);
  struct EditOut {
    bool inApply = true;
    std::optional<PendingPlace> pending;
  };
  auto editOut = std::make_shared<EditOut>();
  HRESULT hr = editSession(composition_ ? compositionContext_ : context, writesDocument ? TF_ES_READWRITE : TF_ES_READ,
                           [this, held, reply, orphaned, writesDocument, anchorPosition, preview, ticking = dictationTicking_, editOut](TfEditCookie cookie) {
    // An app may run the session later, after Deactivate let go of the composition and sinks.
    if (!threadMgr_ || (preview && (!reviewing_ || preview != reviewPanel_))) return;
    if (orphaned && composition_) keepComposition(cookie);
    ITfContext* target = composition_ ? compositionContext_ : held.get();
    target->AddRef();
    std::shared_ptr<ITfContext> targetHeld(target, [](ITfContext* c) { c->Release(); });
    watchLayout(target);
    if (writesDocument) {
      for (const Protocol::Operation& o : reply.operations) {
        if (o.op == Protocol::Op::kInsertText) {
          dictationPreview_ = false;
          bool track = anchorPosition && target == held.get() && !orphaned && o.text == reply.reviewText;
          insertText(cookie, target, Widen(o.text), track ? anchorPosition.get() : nullptr);
        } else if (o.op == Protocol::Op::kSetComposition) {
          dictationPreview_ = ticking;
          setComposition(cookie, target, o.composition);
        }
      }
    }
    // Capture the anchor inside the edit session, then send kPlace only after the document lock exits.
    HWND window = nullptr;
    TextAnchor anchor = anchorRect(cookie, target, &window);
    PendingPlace placed{reply, std::move(targetHeld), anchor, window};
    if (editOut->inApply) {
      editOut->pending = std::move(placed);
    } else if (clickWindow_) {
      deferredPlace_ = std::move(placed);
      PostMessageW(clickWindow_, PlaceMessage(), 0, 0);
    }
  });
  editOut->inApply = false;
  if (editOut->pending) {
    placeReply(editOut->pending->reply, editOut->pending->target.get(), &editOut->pending->anchor, editOut->pending->window);
  } else if (FAILED(hr)) {
    placeReply(reply, context, nullptr, nullptr);
  }
  if (!reply.reviewText.empty()) {
    if (hr == S_OK && !composition_ && anchorPosition->caret && anchorPosition->view && context == layoutContext_) {
      reviewAnchor_ = *anchorPosition;
      armReview(context, reply.reviewText);
    }
    else engine_.send({Protocol::Request::kFinishReview});
  }
  if (closes) syncOpen(/*leaving=*/false);
}

bool TextService::anyWindowShown() const {
  return panelShown_ || hintShown_ || dictationShown_ || (badgeUntil_ != 0 && GetTickCount64() < badgeUntil_);
}

void TextService::flushPendingReset() {
  if (!std::exchange(pendingReset_, false)) return;
  engine_.send({Protocol::Request::kReset});
  engine_.send({Protocol::Request::kHideWindows});
}

void TextService::placeReply(const Protocol::Reply& reply, ITfContext* context, const TextAnchor* anchor, HWND window) {
  constexpr ULONGLONG kBadgeLifetimeMs =
      static_cast<ULONGLONG>(Metrics::kBadgeFadeInMs + Metrics::kBadgeHoldMs + Metrics::kBadgeFadeOutMs + 150);
  const Protocol::Operation* panel = nullptr;
  bool hasWindows = false;
  for (const Protocol::Operation& o : reply.operations) {
    if (o.op == Protocol::Op::kShowPanel || o.op == Protocol::Op::kHidePanel) panel = &o;
    switch (o.op) {
      case Protocol::Op::kShowPanel:
        panelShown_ = true;
        hasWindows = true;
        break;
      case Protocol::Op::kHidePanel:
        panelShown_ = false;
        hintShown_ = false;
        hasWindows = true;
        break;
      case Protocol::Op::kShowHint:
        if (o.panel.transient) badgeUntil_ = GetTickCount64() + kBadgeLifetimeMs;
        else hintShown_ = true;
        hasWindows = true;
        break;
      case Protocol::Op::kHideHint:
        hintShown_ = false;
        hasWindows = true;
        break;
      case Protocol::Op::kIndicator:
        badgeUntil_ = GetTickCount64() + kBadgeLifetimeMs;
        hasWindows = true;
        break;
      case Protocol::Op::kDictation:
        dictationShown_ = o.dictation.state != DictationView::kHidden;
        hasWindows = true;
        break;
      default:
        break;
    }
  }
  if (panel) {
    symbolKeyboardShown_ = panel->op == Protocol::Op::kShowPanel && panel->panel.symbolKeyboard != nullptr;
  }
  // An app that draws the candidates itself (CandidateList) keeps the window hidden.
  bool appDraws = false;
  if (panel && panel->op == Protocol::Op::kShowPanel && anchor && candidateList_) {
    appDraws = !candidateList_->present(threadMgr_, composition_ ? compositionContext_ : context, &panel->panel);
    if (appDraws) panelShown_ = false;
  } else if (panel && panel->op == Protocol::Op::kHidePanel && candidateList_) {
    candidateList_->end(threadMgr_);
  }
  if (hasWindows) place(anchor, window, appDraws);
}

void TextService::place(const TextAnchor* anchor, HWND window, bool appDraws) {
  Protocol::Message message{Protocol::Request::kPlace};
  HWND owner = window ? GetAncestor(window, GA_ROOT) : GetForegroundWindow();
  // The field's own window, which the server checks is this process's: in WebView2 and UWP apps
  // its root belongs to another process.
  message.place.window = reinterpret_cast<uintptr_t>(window ? window : owner);
  message.place.appDraws = appDraws;
  message.place.clicks = reinterpret_cast<uintptr_t>(clickWindow_);
  message.place.scrolls = true;
  if (reviewing_) message.place.reviewPanel = reviewPanel_;
  if (anchor && anchor->rect.bottom > anchor->rect.top) {
    lastPlacedAnchor_ = *anchor;
    lastPlacedWindow_ = window;
    // The server draws at physical pixels; an app that is not per-monitor DPI aware measures in its own.
    POINT corners[2] = {{anchor->rect.left, anchor->rect.top}, {anchor->rect.right, anchor->rect.bottom}};
    if (owner) {
      for (POINT& corner : corners) LogicalToPhysicalPointForPerMonitorDPI(owner, &corner);
    }
    message.place.anchored = true;
    message.place.left = corners[0].x;
    message.place.top = corners[0].y;
    message.place.right = corners[1].x;
    message.place.bottom = corners[1].y;
    message.place.verticalText = anchor->verticalText;
  }
  std::optional<Protocol::Reply> reply = engine_.send(message);
  DWORD ownerProcess = 0;
  if (reply && immersive_ && !secure_ && window && GetWindowThreadProcessId(owner, &ownerProcess) && ownerProcess == GetCurrentProcessId()) {
    mirror_.follow(owner, engine_.serverProcess(), !HasSystemBackdrops() && MaterialOf(reply->appearance) != 0);
  }
}

void TextService::hideWindows() {
  symbolKeyboardShown_ = false;
  const bool hadAny = anyWindowShown();
  panelShown_ = false;
  hintShown_ = false;
  badgeUntil_ = 0;
  lastPlacedAnchor_ = {};
  lastPlacedWindow_ = nullptr;
  layoutPending_ = false;
  if (clickWindow_) KillTimer(clickWindow_, kLayoutTimer);
  if (!hadAny) return;
  engine_.send({Protocol::Request::kHideWindows});
}

void TextService::watchLayout(ITfContext* context) {
  if (context == layoutContext_) return;
  ITfSource* source = nullptr;
  finishReview();
  if (layoutContext_ && SUCCEEDED(layoutContext_->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source)))) {
    source->UnadviseSink(layoutCookie_);
    source->Release();
  }
  SafeRelease(layoutContext_);
  layoutCookie_ = TF_INVALID_COOKIE;
  if (!context || FAILED(context->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source)))) return;
  if (SUCCEEDED(source->AdviseSink(IID_ITfTextLayoutSink, static_cast<ITfTextLayoutSink*>(this), &layoutCookie_))) {
    layoutContext_ = context;
    layoutContext_->AddRef();
  }
  source->Release();
}

// The document laid out again: the composition or caret may be somewhere else,
// or (in Chromium) known only now. Coalesce layout notifications and run kPlace outside DoEditSession.
STDMETHODIMP TextService::OnLayoutChange(ITfContext* context, TfLayoutCode code, ITfContextView*) {
  if (code == TF_LC_DESTROY) {
    if (context == layoutContext_) watchLayout(nullptr);  // let go of the closed view's document
    return S_OK;
  }
  if (!context || !anyWindowShown() || !clickWindow_) return S_OK;
  if (!layoutPending_) {
    layoutPending_ = true;
    SetTimer(clickWindow_, kLayoutTimer, USER_TIMER_MINIMUM, nullptr);
  }
  return S_OK;
}

void TextService::flushLayoutChange() {
  layoutPending_ = false;
  if (clickWindow_) KillTimer(clickWindow_, kLayoutTimer);
  if (!threadMgr_ || !layoutContext_ || !anyWindowShown()) return;
  HWND window = nullptr;
  TextAnchor anchor{};
  bool hasAnchor = false;
  // Synchronous read-only probe so rapid streaming layouts never pile up async edit sessions.
  editSession(layoutContext_, TF_ES_READ, [&](TfEditCookie cookie) {
    if (!threadMgr_ || !anyWindowShown()) return;
    anchor = anchorRect(cookie, layoutContext_, &window);
    hasAnchor = anchor.rect.bottom > anchor.rect.top;
  }, /*syncOnly=*/true);
  if (!hasAnchor) return;
  if (window == lastPlacedWindow_ &&
      anchor.rect.left == lastPlacedAnchor_.rect.left &&
      anchor.rect.top == lastPlacedAnchor_.rect.top &&
      anchor.rect.right == lastPlacedAnchor_.rect.right &&
      anchor.rect.bottom == lastPlacedAnchor_.rect.bottom &&
      anchor.verticalText == lastPlacedAnchor_.verticalText) {
    return;
  }
  place(&anchor, window, false);  // no operations: the windows shown move
}

void TextService::setAttribute(TfEditCookie cookie, ITfContext* context, ITfRange* range, TfGuidAtom atom) {
  ITfProperty* property = nullptr;
  if (FAILED(context->GetProperty(GUID_PROP_ATTRIBUTE, &property))) return;
  if (atom == TF_INVALID_GUIDATOM) {
    property->Clear(cookie, range);
  } else {
    VARIANT value;
    value.vt = VT_I4;
    value.lVal = static_cast<LONG>(atom);
    property->SetValue(cookie, range, &value);
  }
  property->Release();
}

void TextService::insertText(TfEditCookie cookie, ITfContext* context, const std::wstring& text, ReviewAnchor* anchor) {
  if (composition_) {
    // Committing: the composition's text becomes plain text and the caret goes after it.
    ITfRange* range = nullptr;
    if (SUCCEEDED(composition_->GetRange(&range))) {
      HRESULT wrote = range->SetText(cookie, 0, text.c_str(), static_cast<LONG>(text.size()));
      setAttribute(cookie, compositionContext_, range, TF_INVALID_GUIDATOM);
      HRESULT collapsed = range->Collapse(cookie, TF_ANCHOR_END);
      HRESULT placed = SetSelection(cookie, compositionContext_, range);
      if (anchor && wrote == S_OK && collapsed == S_OK && placed == S_OK && hasReviewFocus(context) && ReviewScope(context, cookie, range)) {
        ITfRange* clone = nullptr;
        if (range->Clone(&clone) == S_OK && clone) {
          anchor->caret.reset(clone, [](ITfRange* r) { r->Release(); });
          anchor->position = ReviewPosition(range);  // Word may expose only an ITfRange.
          anchor->focus = GetFocus();
          anchor->view = ReviewView(context);
        }
      }
      range->Release();
    }
    if (endComposition(cookie) != S_OK && anchor) *anchor = {};
    return;
  }
  if (text.empty()) return;
  ITfInsertAtSelection* insert = nullptr;
  if (FAILED(context->QueryInterface(IID_ITfInsertAtSelection, reinterpret_cast<void**>(&insert)))) return;
  ITfRange* range = nullptr;
  if (SUCCEEDED(insert->InsertTextAtSelection(cookie, 0, text.c_str(), static_cast<LONG>(text.size()), &range)) && range) {
    range->Collapse(cookie, TF_ANCHOR_END);
    SetSelection(cookie, context, range);
    range->Release();
  }
  insert->Release();
}

// Ends the composition, leaving its text in the document as plain text.
void TextService::keepComposition(TfEditCookie cookie) {
  ITfRange* range = nullptr;
  if (SUCCEEDED(composition_->GetRange(&range))) {
    setAttribute(cookie, compositionContext_, range, TF_INVALID_GUIDATOM);
    range->Release();
  }
  endComposition(cookie);
}

void TextService::publishPreedit(const std::wstring& value) {
  ITfCompartmentMgr* compartments = nullptr;
  if (!threadMgr_ || FAILED(threadMgr_->QueryInterface(IID_ITfCompartmentMgr, reinterpret_cast<void**>(&compartments)))) return;
  ITfCompartment* compartment = nullptr;
  if (SUCCEEDED(compartments->GetCompartment(kPreeditCompartment, &compartment))) {
    VARIANT variant;
    VariantInit(&variant);
    variant.vt = VT_BSTR;
    variant.bstrVal = SysAllocStringLen(value.data(), static_cast<UINT>(value.size()));
    // Nothing to recover on failure: the app reads the previous value until the next key.
    if (variant.bstrVal) compartment->SetValue(clientId_, &variant);
    VariantClear(&variant);
    compartment->Release();
  }
  compartments->Release();
}

HRESULT TextService::endComposition(TfEditCookie cookie) {
  if (!composition_) return S_FALSE;
  publishPreedit({});
  HRESULT result = composition_->EndComposition(cookie);
  SafeRelease(composition_);
  SafeRelease(compositionContext_);
  panelCaret_ = 0;
  caretTracker_ = {};
  return result;
}

void TextService::setComposition(TfEditCookie cookie, ITfContext* context, const Composition& composition) {
  std::wstring text = Widen(composition.text);
  if (text.empty()) {
    if (!composition_) return;
    ITfRange* range = nullptr;
    if (SUCCEEDED(composition_->GetRange(&range))) {
      range->SetText(cookie, 0, L"", 0);
      range->Release();
    }
    endComposition(cookie);
    return;
  }
  if (!composition_) {
    ITfInsertAtSelection* insert = nullptr;
    ITfContextComposition* compositions = nullptr;
    ITfRange* range = nullptr;
    if (SUCCEEDED(context->QueryInterface(IID_ITfInsertAtSelection, reinterpret_cast<void**>(&insert))) &&
        SUCCEEDED(insert->InsertTextAtSelection(cookie, TF_IAS_QUERYONLY, nullptr, 0, &range)) && range &&
        SUCCEEDED(context->QueryInterface(IID_ITfContextComposition, reinterpret_cast<void**>(&compositions)))) {
      // The preview of dictation takes no selected text's place: cancelling would not bring it back.
      BOOL empty = FALSE;
      const bool starts = !dictationPreview_ || (range->IsEmpty(cookie, &empty) == S_OK && empty);
      // The composition takes the place of the English typed before it.
      if (composition.replaceBefore) {
        LONG shifted = 0;
        range->ShiftStart(cookie, -static_cast<LONG>(composition.replaceBefore), &shifted, nullptr);
      }
      if (starts && SUCCEEDED(compositions->StartComposition(cookie, range, static_cast<ITfCompositionSink*>(this), &composition_)) &&
          composition_) {
        compositionContext_ = context;
        compositionContext_->AddRef();
      }
    }
    SafeRelease(range);
    SafeRelease(compositions);
    SafeRelease(insert);
    if (!composition_) return;
  }
  ITfRange* range = nullptr;
  if (FAILED(composition_->GetRange(&range))) return;
  range->SetText(cookie, 0, text.c_str(), static_cast<LONG>(text.size()));
  setAttribute(cookie, compositionContext_, range, inputAtom_);
  LONG shifted = 0;
  if (composition.activeLength) {
    ITfRange* active = nullptr;
    if (SUCCEEDED(range->Clone(&active))) {
      active->Collapse(cookie, TF_ANCHOR_START);
      active->ShiftEnd(cookie, composition.activeStart + composition.activeLength, &shifted, nullptr);
      active->ShiftStart(cookie, composition.activeStart, &shifted, nullptr);
      setAttribute(cookie, compositionContext_, active, activeAtom_);
      active->Release();
    }
  }
  ITfRange* caret = nullptr;
  if (SUCCEEDED(range->Clone(&caret))) {
    caret->Collapse(cookie, TF_ANCHOR_START);
    caret->ShiftEnd(cookie, composition.caret, &shifted, nullptr);
    caret->Collapse(cookie, TF_ANCHOR_END);
    SetSelection(cookie, compositionContext_, caret);
    caret->Release();
  }
  panelCaret_ = static_cast<LONG>(std::min<size_t>(composition.panelCaret(), text.size()));
  caretTracker_.edit(composition);
  previousWidth_ = panelCaret_ >= 2 && IS_LOW_SURROGATE(text[panelCaret_ - 1]) ? 2 : 1;
  range->Release();
  // A server from before the preedit fields sends only the composition's text.
  bool older = composition.typed.empty() && composition.sentence.empty();
  wchar_t separator = L'\x1F';
  publishPreedit(std::to_wstring(older ? composition.caret : composition.typedCaret) + separator +
                 (older ? text : Widen(composition.typed)) + separator + Widen(composition.sentence));
}

// TSF's TSATTRID_Text_VerticalWriting (tsattrs.h), which Word sets on vertical text. An app without
// it writes horizontally.
static bool IsVerticalWriting(ITfContext* context, TfEditCookie cookie, ITfRange* range) {
  static constexpr GUID attributeId = {0x6bba8195, 0x046f, 0x4ea9, {0xb3,0x11,0x97,0xfd,0x66,0xc4,0x27,0x4b}};
  ITfReadOnlyProperty* property = nullptr;
  if (context->GetAppProperty(attributeId, &property) != S_OK || !property) return false;
  VARIANT value{};
  const bool vertical = property->GetValue(cookie, range, &value) == S_OK && value.vt == VT_BOOL && value.boolVal != VARIANT_FALSE;
  VariantClear(&value);
  property->Release();
  return vertical;
}

// Whether the app gave no line: horizontal writing needs its height, vertical writing its width.
static bool IsNoLine(const RECT& rect, bool verticalText) {
  return verticalText ? rect.right <= rect.left : rect.bottom <= rect.top;
}

// The caret after the character in `rect`: its right edge, or in vertical writing its bottom edge.
static void CollapseToTextEnd(RECT& rect, bool verticalText) {
  if (verticalText) rect.top = rect.bottom;
  else rect.left = rect.right;
}

// Anchor the panel before pending Zhuyin without moving the TSF selection.
TextAnchor TextService::anchorRect(TfEditCookie cookie, ITfContext* context, HWND* window) {
  RECT rect{}, field{};
  bool verticalText = false;
  ITfContextView* view = nullptr;
  if (SUCCEEDED(context->GetActiveView(&view))) {
    view->GetWnd(window);
    view->GetScreenExt(&field);
    auto rectFor = [&](ITfRange* r) {
      RECT rc{};
      BOOL clipped = FALSE;
      if (FAILED(view->GetTextExt(cookie, r, &rc, &clipped))) return RECT{};
      // WSA (Android apps) adds its window's position to an Android text field's caret a second
      // time; its screen extent is then that same point. Its own composition popup, used when no
      // field takes the text, reports true coordinates with the window as the extent.
      if (field.right == field.left && *window && InWsa()) {
        RECT frame{};
        if (GetWindowRect(GetAncestor(*window, GA_ROOT), &frame)) {
          OffsetRect(&rc, -frame.left, -frame.top);
          // Before any composition the caret is a point on the line's bottom; (0,0) means it knows none.
          if (rc.bottom == rc.top && (rc.left || rc.top)) rc.top--;
        }
      }
      return rc;
    };
    ITfRange* range = nullptr;
    LONG shifted = 0;
    if (composition_ && SUCCEEDED(composition_->GetRange(&range))) {
      verticalText = IsVerticalWriting(context, cookie, range);
      range->Collapse(cookie, TF_ANCHOR_START);
      if (panelCaret_ > 0 && SUCCEEDED(range->ShiftEnd(cookie, panelCaret_, &shifted, nullptr)) &&
          shifted == panelCaret_) {
        range->Collapse(cookie, TF_ANCHOR_END);
        rect = rectFor(range);
        // Chromium may only provide geometry for a nonempty range.
        if (IsNoLine(rect, verticalText) || (!rect.left && !rect.top)) {
          range->ShiftStart(cookie, -previousWidth_, &shifted, nullptr);
          rect = rectFor(range);
          if (shifted < 0) CollapseToTextEnd(rect, verticalText);
        }
      } else {
        range->Collapse(cookie, TF_ANCHOR_START);
        range->ShiftEnd(cookie, 1, &shifted, nullptr);
        rect = rectFor(range);
      }
      range->Release();
    } else {
      TF_SELECTION selection{};
      ULONG fetched = 0;
      if (SUCCEEDED(context->GetSelection(cookie, TF_DEFAULT_SELECTION, 1, &selection, &fetched)) && fetched) {
        range = selection.range;
        // Chromium answers an empty range with a zero-height rect at the
        // screen's corner; the character before the caret has a real one.
        range->Collapse(cookie, TF_ANCHOR_START);
        range->ShiftStart(cookie, -1, &shifted, nullptr);
        verticalText = IsVerticalWriting(context, cookie, range);
        rect = rectFor(range);
        if (shifted == -1) CollapseToTextEnd(rect, verticalText);
        range->Release();
      }
    }
    view->Release();
  }
  // A vertical caret has no height, which below means no position: make it one pixel. CaretTracker
  // predicts a caret that moves right, so it takes no part.
  if (verticalText) {
    if (IsNoLine(rect, verticalText)) rect = {};
    else rect.bottom = rect.top + 1;
  } else if (composition_ && context == compositionContext_) {
    auto point = caretTracker_.resolve({double(rect.left), double(rect.top), double(rect.bottom - rect.top)});
    if (point.valid()) {
      rect.left = rect.right = std::lround(point.x);
      rect.top = std::lround(point.y);
      rect.bottom = rect.top + std::lround(point.height);
    } else {
      rect = {};
    }
  }
  // A zero-height rect is no position: keep the last real one in the same window.
  if (rect.bottom > rect.top) {
    lastAnchor_ = {rect, verticalText};
    lastAnchorWindow_ = window ? *window : nullptr;
    return lastAnchor_;
  }
  if (lastAnchor_.rect.bottom > lastAnchor_.rect.top && window && *window == lastAnchorWindow_) return lastAnchor_;
  rect = {};
  // Apps without a text layout: the system caret.
  GUITHREADINFO info{sizeof(info)};
  if (GetGUIThreadInfo(GetCurrentThreadId(), &info) && info.hwndCaret) {
    rect = info.rcCaret;
    MapWindowPoints(info.hwndCaret, nullptr, reinterpret_cast<POINT*>(&rect), 2);
    if (window && !*window) *window = info.hwndCaret;
  }
  // Nothing knows the caret: the text field itself (in Chromium, the focused element).
  if (rect.bottom <= rect.top && field.bottom > field.top) rect = {field.left, field.top, field.left, field.bottom};
  return {rect};
}

bool TextService::isTransitory(ITfContext* context) {
  TF_STATUS status{};
  return SUCCEEDED(context->GetStatus(&status)) && (status.dwStaticFlags & TS_SS_TRANSITORY);
}

// Empty for a caret at the start of the document; nothing when the app did not give the text.
std::optional<std::string> TextService::textBeforeCaret(ITfContext* context) {
  std::wstring text;
  bool read = false;
  editSession(context, TF_ES_READ, [&text, &read, context](TfEditCookie cookie) {
    TF_SELECTION selection{};
    ULONG fetched = 0;
    if (FAILED(context->GetSelection(cookie, TF_DEFAULT_SELECTION, 1, &selection, &fetched)) || !fetched) return;
    ITfRange* range = selection.range;
    range->Collapse(cookie, TF_ANCHOR_START);
    LONG shifted = 0;
    constexpr LONG kLookbackChars = 80;
    if (SUCCEEDED(range->ShiftStart(cookie, -kLookbackChars, &shifted, nullptr))) {
      read = true;
      wchar_t buffer[kLookbackChars];
      while (text.size() < static_cast<size_t>(kLookbackChars)) {
        ULONG length = 0;
        if (FAILED(range->GetText(cookie, TF_TF_MOVESTART, buffer, static_cast<ULONG>(kLookbackChars - text.size()), &length))) {
          read = false;
          break;
        }
        if (!length) break;
        text.append(buffer, length);
      }
    }
    range->Release();
  }, true);  // the result is needed now
  if (!read) return std::nullopt;
  return Narrow(text);
}

// MARK: Display attributes

STDMETHODIMP TextService::EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** result) {
  return CreateDisplayAttributeEnum(result);
}

STDMETHODIMP TextService::GetDisplayAttributeInfo(REFGUID guid, ITfDisplayAttributeInfo** result) {
  return CreateDisplayAttributeInfo(guid, result);
}

// MARK: Settings

STDMETHODIMP TextService::GetDisplayName(BSTR* name) {
  if (!name) return E_INVALIDARG;
  *name = SysAllocString(kDisplayName);
  return *name ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP TextService::Show(HWND, LANGID, REFGUID) {
  showSettings();
  return S_OK;
}

void TextService::showSettings() {
  if (secure_) return;
  // The user just clicked here; let the window the server starts come to the front.
  AllowSetForegroundWindow(ASFW_ANY);
  if (!engine_.send({Protocol::Request::kShowSettings})) LaunchSettings(ModuleDirectory(gInstance));
}

void TextService::updateLangBar() {
  if (langBar_) langBar_->update(englishMode_, japanese_, cangjie_, fullWidth_, simplified_, simplifiedOffered_, widthOffered_, update_, game_);
}

// Never turn Caps Lock on synthetically: Shift/Tab/focus switches must not emit VK_CAPITAL.
// Only clear a lock left on by a physical Caps Lock press when leaving English mode or leaving
// Project Key, so the next text service, password field or game does not type capitals. The press
// it sends comes back to keyDown, which leaves it alone; until it has, nothing more is sent.
void TextService::syncCapsLock(bool leaving) {
  if (!capsLockSwitch_ || capsLockEchoes_ > 0 || (!leaving && game_ == GameState::kSuspended)) return;
  if (!leaving && englishMode_) return;
  if ((GetKeyState(VK_CAPITAL) & 1) == 0) return;
  INPUT keys[2] = {};
  keys[0].type = keys[1].type = INPUT_KEYBOARD;
  keys[0].ki.wVk = keys[1].ki.wVk = VK_CAPITAL;
  keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
  if (SendInput(2, keys, sizeof(INPUT)) == 2 && !leaving) capsLockEchoes_++;
}

std::optional<bool> TextService::isOpen() {
  VARIANT value;
  VariantInit(&value);
  std::optional<bool> open;
  if (openCompartment_ && openCompartment_->GetValue(&value) == S_OK && value.vt == VT_I4) open = value.lVal != 0;
  VariantClear(&value);
  return open;
}

// Left open for the next text service, which may take no keys while it is closed.
void TextService::syncOpen(bool leaving) {
  bool open = leaving || !englishMode_;
  if (!openCompartment_ || isOpen() == open) return;
  VARIANT value;
  VariantInit(&value);
  value.vt = VT_I4;
  value.lVal = open;
  openCompartment_->SetValue(clientId_, &value);
}

// The change is taken once this returns: the compartment cannot be set meanwhile.
STDMETHODIMP TextService::OnChange(REFGUID guid) {
  if (guid == GUID_COMPARTMENT_KEYBOARD_OPENCLOSE && clickWindow_) PostMessageW(clickWindow_, OpenMessage(), 0, 0);
  return S_OK;
}

void TextService::openChanged() {
  std::optional<bool> open = isOpen();
  if (!open || *open == !englishMode_) return;  // syncOpen's own change among them
  // The mode is every app's: one in the background, or a field without input (a password's), leaves it alone.
  BOOL focused = FALSE;
  if (!threadMgr_ || FAILED(threadMgr_->IsThreadFocus(&focused)) || !focused) return;
  ITfContext* context = focusedContext();
  if (context && !keyboardDisabled(context)) {
    finishReview();
    const bool answered = request(context, {Protocol::Request::kOpen, {}, *open}).has_value();
    if (answered && game_ == GameState::kChatting) syncOpen(/*leaving=*/false);  // closed by the game, yet its chat goes on (setOpen)
  }
  SafeRelease(context);
}

}  // namespace ProjectKey
