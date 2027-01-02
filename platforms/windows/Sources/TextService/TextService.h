// The TSF text input processor: forwards keys to the engine server, applies
// what it answers to the document, and tells the server where its windows go
// (Protocol::Request::kPlace); the server draws them. As little as can be lives
// here, since an app keeps the DLL it loaded until it restarts. One instance per
// UI thread that activates the input method.
#pragma once

#include <windows.h>
#include <msctf.h>
#include <ctffunc.h>

#include <functional>
#include <memory>
#include <optional>

#include "Common/DictationKey.h"
#include "Common/Protocol.h"
#include "common/CaretTracker.h"
#include "common/PanelMetrics.h"
#include "TextService/CandidateList.h"
#include "TextService/EngineClient.h"
#include "TextService/Mirror.h"

namespace ProjectKey {

class LangBarButton;

class TextService : public ITfTextInputProcessorEx,
                    public ITfThreadMgrEventSink,
                    public ITfThreadFocusSink,
                    public ITfKeyEventSink,
                    public ITfCompositionSink,
                    public ITfDisplayAttributeProvider,
                    public ITfFnConfigure,
                    public ITfTextEditSink, public ITfTextLayoutSink,
                    public ITfCompartmentEventSink {
 public:
  TextService();
  STDMETHODIMP OnEndEdit(ITfContext*, TfEditCookie, ITfEditRecord*) override;

  // IUnknown
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
  STDMETHODIMP_(ULONG) AddRef() override;
  STDMETHODIMP_(ULONG) Release() override;

  // ITfTextInputProcessor(Ex)
  STDMETHODIMP Activate(ITfThreadMgr* threadMgr, TfClientId clientId) override;
  STDMETHODIMP ActivateEx(ITfThreadMgr* threadMgr, TfClientId clientId, DWORD flags) override;
  STDMETHODIMP Deactivate() override;

  // ITfThreadMgrEventSink
  STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr*) override { return S_OK; }
  STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr*) override { return S_OK; }
  STDMETHODIMP OnSetFocus(ITfDocumentMgr* focus, ITfDocumentMgr* previous) override;
  STDMETHODIMP OnPushContext(ITfContext*) override { finishReview(); return S_OK; }
  STDMETHODIMP OnPopContext(ITfContext*) override { finishReview(); return S_OK; }

  // ITfThreadFocusSink
  STDMETHODIMP OnSetThreadFocus() override;
  STDMETHODIMP OnKillThreadFocus() override;

  // ITfKeyEventSink
  STDMETHODIMP OnSetFocus(BOOL foreground) override { if (!foreground) finishReview(); return S_OK; }
  STDMETHODIMP OnTestKeyDown(ITfContext* context, WPARAM wParam, LPARAM lParam, BOOL* eaten) override;
  STDMETHODIMP OnKeyDown(ITfContext* context, WPARAM wParam, LPARAM lParam, BOOL* eaten) override;
  STDMETHODIMP OnTestKeyUp(ITfContext* context, WPARAM wParam, LPARAM lParam, BOOL* eaten) override;
  STDMETHODIMP OnKeyUp(ITfContext* context, WPARAM wParam, LPARAM lParam, BOOL* eaten) override;
  STDMETHODIMP OnPreservedKey(ITfContext*, REFGUID, BOOL* eaten) override {
    *eaten = FALSE;
    return S_OK;
  }

  // ITfCompositionSink
  STDMETHODIMP OnCompositionTerminated(TfEditCookie cookie, ITfComposition* composition) override;

  // ITfDisplayAttributeProvider
  STDMETHODIMP EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** result) override;
  STDMETHODIMP GetDisplayAttributeInfo(REFGUID guid, ITfDisplayAttributeInfo** result) override;

  // ITfFnConfigure: the Options button in Windows Settings.
  STDMETHODIMP GetDisplayName(BSTR* name) override;
  STDMETHODIMP Show(HWND parent, LANGID langid, REFGUID profile) override;

  // ITfTextLayoutSink: apps like Chromium report positions only once laid out.
  STDMETHODIMP OnLayoutChange(ITfContext* context, TfLayoutCode code, ITfContextView* view) override;

  // ITfCompartmentEventSink: openCompartment_ changed.
  STDMETHODIMP OnChange(REFGUID guid) override;

  // From the language bar button.
  void toggleMode();
  // The language bar's menu.
  void toggleSimplified();
  void toggleFullWidth();
  void toggleGame();
  void toggleKeyboard();
  void triggerOcr();
  bool englishMode() const { return englishMode_; }
  // On the secure desktop (UAC, sign-in): the engine runs in this process and nothing else is started.
  bool secure() const { return secure_; }
  // Asks the server to open the settings window: an app in a sandbox could
  // only start it inside the sandbox.
  void showSettings();

 private:
  ~TextService();

  // Sends a request and applies the reply to `context`; nullopt without a server.
  std::optional<Protocol::Reply> request(ITfContext* context, const Protocol::Message& message);
  void apply(ITfContext* context, const Protocol::Reply& reply, bool reviewReply = false);
  bool applyState(const Protocol::Reply& reply, bool deferClose = false);
  // Runs `body` in an edit session on `context`, synchronously when the app allows it, else later unless syncOnly.
  HRESULT editSession(ITfContext* context, DWORD flags, std::function<void(TfEditCookie)> body, bool syncOnly = false);
  struct ReviewAnchor;
  void insertText(TfEditCookie cookie, ITfContext* context, const std::wstring& text, ReviewAnchor* anchor);
  void setComposition(TfEditCookie cookie, ITfContext* context, const Composition& composition);
  HRESULT endComposition(TfEditCookie cookie);
  // Sets kPreeditCompartment; empty when nothing is being composed.
  void publishPreedit(const std::wstring& value);
  void keepComposition(TfEditCookie cookie);
  void setAttribute(TfEditCookie cookie, ITfContext* context, ITfRange* range, TfGuidAtom atom);
  TextAnchor anchorRect(TfEditCookie cookie, ITfContext* context, HWND* window);
  std::optional<std::string> textBeforeCaret(ITfContext* context);
  static bool isTransitory(ITfContext* context);
  bool keyboardDisabled(ITfContext* context);
  FieldKind fieldKindOf(ITfContext* context);
  void syncFieldKind(ITfContext* context);
  FieldKind fieldKind_ = FieldKind::kNormal;
  KeyEvent keyEvent(WPARAM wParam, LPARAM lParam) const;
  void keyDown(ITfContext* context, WPARAM wParam, LPARAM lParam, BOOL* eaten, bool testing);
  struct KeyPress {
    ITfContext* context;
    WPARAM wParam;
    LPARAM lParam;
    UINT vk;  // ResolveEventVk
    bool repeat, testing;
  };
  // keyDown's steps, in the order they are tried; each returns whether the key goes no further.
  bool takeDictationKey(const KeyPress& press, BOOL* eaten);
  bool takeModifier(const KeyPress& press);
  bool takeReviewKey(const KeyPress& press, const KeyEvent& key, BOOL* eaten);
  bool takeReply(const KeyPress& press, std::optional<Protocol::Reply> reply, BOOL* eaten);
  std::optional<Protocol::Reply> sendKey(const Protocol::Message& message, WPARAM wParam);
  void keyUp(ITfContext* context, WPARAM wParam, LPARAM lParam, BOOL* eaten);
  void candidateClicked(const Metrics::PanelHit& hit);
  // Tells the server where the windows of the last reply go: `anchor` in the app's coordinates, or
  // none when the document gave no position. Without operations, moves the windows shown.
  void place(const TextAnchor* anchor, HWND window, bool appDraws);
  // After a reply was applied: where its windows go, for the server, and the candidates for an app that draws them.
  void placeReply(const Protocol::Reply& reply, ITfContext* context, const TextAnchor* anchor, HWND window);
  void hideWindows();
  bool anyWindowShown() const;
  void flushLayoutChange();
  void flushPendingReset();
  // Takes the server's clicks on the candidates (Protocol::kClickMessage) on this thread.
  static LRESULT CALLBACK ClickProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
  HWND clickWindow_ = nullptr;
  // In an immersive app (TF_TMF_IMMERSIVEMODE), the server's windows shown again above the app's.
  bool immersive_ = false;
  bool secure_ = false;  // TF_TMF_SECUREMODE
  Mirror mirror_;
  // On clickWindow_: asks the server to rerank (Protocol::Request::kRefine) right after a key's reply
  // (RefineMessage), or once the keys typed ahead are handled (kRefineTimer), polls dictation (kDictationTimer),
  // expires review (kReviewTimer), and coalesces host layout changes (kLayoutTimer).
  static constexpr UINT_PTR kRefineTimer = 1;
  static constexpr UINT_PTR kDictationTimer = 2;
  static constexpr UINT_PTR kReviewTimer = 3;
  static constexpr UINT_PTR kLayoutTimer = 4;
  void updateLangBar();
  void syncCapsLock(bool leaving);
  void leaveField();
  void showFocusedField(ITfContext* context);
  void noticeManagedKeyboard(bool documentDisabled);
  // GUID_COMPARTMENT_KEYBOARD_OPENCLOSE of this thread, which the system's Ctrl+Space and apps
  // (ImmSetOpenStatus) change: open is 中 or 日, closed is 英. syncOpen sets it to the mode, openChanged takes its mode.
  std::optional<bool> isOpen();
  void syncOpen(bool leaving);
  void openChanged();
  ITfCompartment* openCompartment_ = nullptr;
  DWORD openCookie_ = TF_INVALID_COOKIE;
  // A request from the language bar, for the document in focus, or for the server alone without one.
  void requestForFocus(const Protocol::Message& message);
  // Dictation (Protocol::Request::kDictationKey, kDictated): a thread-local WH_KEYBOARD hook takes the
  // configured hotkey (including Alt/WM_SYSKEYDOWN that TSF sinks miss), with TSF fallback when unhooked.
  static LRESULT CALLBACK KeyHookProc(int code, WPARAM wParam, LPARAM lParam);
  bool handleHookKey(WPARAM wParam, LPARAM lParam);
  void refreshDictationConfig(bool force = false);
  bool matchesDictationDown(UINT resolvedVk) const;
  ITfContext* focusedContext();
  ITfContext* dictationTarget();
  bool dictating() const { return dictationContext_ && dictationTimer_ && dictationShown_; }
  void tickDictation();
  bool dictationFocused();
  void releaseDictationHold(bool updateUi = true);
  void pollDictation(ITfContext* context);
  static void CALLBACK OnDictationTimer(HWND, UINT, UINT_PTR, DWORD);
  static thread_local TextService* dictatingService_;
  static thread_local TextService* activeService_;
  TextService* previousActive_ = nullptr;
  HHOOK keyHook_ = nullptr;
  bool inHook_ = false;
  bool traceRefine_ = false;
  DWORD refineStart_ = 0, refineEnd_ = 0;
  uint32_t reviewPanel_ = 0;
  bool reviewEnabled_ = false, reviewing_ = false;
  struct ReviewAnchor {
    LONG position = -1;
    std::shared_ptr<ITfRange> caret;
    HWND focus = nullptr, view = nullptr;
  };
  ReviewAnchor reviewAnchor_;
  bool hasReviewFocus(ITfContext* context) const;
  bool reviewableField(ITfContext* context);
  HWND reviewWindow_ = nullptr;
  DWORD reviewCookie_ = TF_INVALID_COOKIE;
  ULONGLONG reviewDeadline_ = 0;
  std::wstring reviewText_;
  void finishReview(bool applied = false);
  bool checkReview(ITfContext*, const std::string* replacement = nullptr);
  void armReview(ITfContext*, const std::string&);
  bool dictationEnabled_ = false;
  DictationBinding dictationBinding_{};
  bool emojiListEnabled_ = false;
  DictationBinding simplifiedBinding_{kDefaultSimplifiedVk, kDefaultSimplifiedMods};
  DictationBinding emojiBinding_{kDefaultEmojiVk, kDefaultEmojiMods};
  ULONGLONG dictationConfigAt_ = 0;
  UINT dictationHeldVk_ = 0;
  bool dictationHeld_ = false;   // the server took the dictation key's press
  bool dictationUpEaten_ = false;  // and its release, which OnKeyUp eats too after OnTestKeyUp
  UINT_PTR dictationTimer_ = 0;
  ITfContext* dictationContext_ = nullptr;  // the document it was said in
  bool dictationShown_ = false;             // the server shows it, placed where it started
  bool dictationPreview_ = false;           // the composition is what was said so far, not what is typed
  bool dictationTicking_ = false;           // the reply being applied is to kDictated

  LONG refs_ = 1;
  ITfThreadMgr* threadMgr_ = nullptr;
  TfClientId clientId_ = TF_CLIENTID_NULL;
  DWORD threadMgrCookie_ = TF_INVALID_COOKIE;
  DWORD threadFocusCookie_ = TF_INVALID_COOKIE;
  ITfComposition* composition_ = nullptr;
  ITfContext* compositionContext_ = nullptr;
  CaretTracker caretTracker_;
  LONG panelCaret_ = 0;  // UTF-16 offset within the composition
  LONG previousWidth_ = 1;  // UTF-16 units in the preceding scalar
  TfGuidAtom inputAtom_ = TF_INVALID_GUIDATOM, activeAtom_ = TF_INVALID_GUIDATOM;
  EngineClient engine_;
  bool panelShown_ = false;         // candidate window or symbol keyboard currently shown on the server
  bool hintShown_ = false;          // persistent Tab hint window currently shown on the server
  ULONGLONG badgeUntil_ = 0;        // mode badge / transient hint visible until this tick (ms)
  bool symbolKeyboardShown_ = false;  // the server is showing the keyboard-style symbol table
  bool layoutPending_ = false;      // a coalesced OnLayoutChange check is armed on kLayoutTimer
  bool pendingReset_ = false;       // OnCompositionTerminated deferred kReset + kHideWindows past the edit lock
  UINT refineDelayMs_ = 0;          // progressive backoff for kRefineTimer polls
  struct PendingPlace {
    Protocol::Reply reply;
    std::shared_ptr<ITfContext> target;
    TextAnchor anchor{};
    HWND window = nullptr;
  };
  std::optional<PendingPlace> deferredPlace_;  // async edit session result to place outside DoEditSession
  TextAnchor lastPlacedAnchor_{};
  HWND lastPlacedWindow_ = nullptr;
  CandidateList* candidateList_ = nullptr;  // the candidates for apps that draw them themselves
  LangBarButton* langBar_ = nullptr;
  bool englishMode_ = false;
  bool japanese_ = false;  // Reply::japanese
  int cangjie_ = 0;        // Reply::cangjie
  bool widthOffered_ = true;
  bool fullWidth_ = false;
  bool simplified_ = false;
  bool simplifiedOffered_ = true;  // Reply::simplifiedOffered
  GameState game_ = GameState::kNotOffered;  // Reply::game
  HWND managedWindow_ = nullptr;  // the window the app has itself taken the input method away from, as games do between chats
  // Top-level window whose IMM32 context was detached (ImmAssociateContext(hwnd, 0), e.g. SDL3 / Minecraft 26.3);
  // thread-local so switching layouts inside a text field keeps knowing the app manages its own IME.
  static thread_local HWND immManagedWindow_;
  bool capsLockSwitch_ = false;    // Reply::capsLockSwitch
  int capsLockEchoes_ = 0;         // Caps Lock presses syncCapsLock sent that have yet to come back
  std::string update_;  // Reply::update
  // OnTestKeyDown already sent this key; OnKeyDown applies the reply.
  std::optional<Protocol::Reply> pending_;
  WPARAM pendingKey_ = 0;
  LPARAM reviewProbeFlags_ = 0;
  LONG reviewProbeTime_ = 0;
  // The document whose layout changes move the windows.
  void watchLayout(ITfContext* context);
  ITfContext* layoutContext_ = nullptr;
  DWORD layoutCookie_ = TF_INVALID_COOKIE;
  // The last real position the windows were placed at, and the document window it was in.
  TextAnchor lastAnchor_{};
  HWND lastAnchorWindow_ = nullptr;
  // The keys the test calls handled, so OnKeyDown and OnKeyUp skip them.
  WPARAM testedDown_ = 0, testedUp_ = 0;
};

}  // namespace ProjectKey
