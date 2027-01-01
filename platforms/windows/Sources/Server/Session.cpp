#include "Server/Session.h"

namespace ProjectKey {

// A text setting under HKCU\Software\ProjectKey; empty when there is none.
void ConfigureEnvironment(Environment& environment, Settings& settings, Layout::Fonts& fonts) {
  environment.settings = &settings;
  environment.systemSwitch = true;  // Ctrl+Space (Protocol::Request::kOpen)
  environment.hintWindow = true;
  environment.columnsSpannedBy = [&fonts](const std::string& candidate) { return fonts.ok() ? fonts.span(candidate) : 1; };
}

Session::Session(Environment& environment, Settings& settings, std::mutex& lock, DWORD clientProcess, bool plainApp, bool learns,
                 const std::string& program)
    : environment_(environment), settings_(settings), lock_(lock), clientProcess_(clientProcess), plainApp_(plainApp),
      connection_(nextConnection_++) {
  std::lock_guard guard(lock_);
  controller_ = std::make_unique<Controller>(environment_, recorder_, learns);
  if (environment_.refines->background()) controller_->requireSettledRefine(/*incremental=*/true);
  controller_->setApp(program);
  recorder_.dictateStep = [](DictationStep) { return false; };
}

Session::~Session() {
  {
    std::lock_guard guard(lock_);
    controller_->finishReview(false);
    controller_.reset();
  }
  Panels::Hide(connection_);
}

std::string Session::answer(Protocol::Message& message) {
  std::string reply;
  prefixTicket_ = 0;
  {
    std::lock_guard guard(lock_);
    recorder_.reply = {};
    placedAppearance_.reset();
    recorder_.context = message.context;
    if (message.type == Protocol::Request::kKeyDown) recorder_.contextUnknown = message.contextUnknown;
    controller_->setDeferredRerank(message.refines);
    controller_->setSymbolKeyboardSupported(message.version >= Protocol::kFirstSymbolKeyboard);
    if (message.type != Protocol::Request::kRefine && message.type != Protocol::Request::kPlace &&
        message.type != Protocol::Request::kState) awaitingRefine_ = false;
    if (message.type == Protocol::Request::kShowMode) {
      // Focus moved to a new field (the text service already committed any real old composition via kDeactivate);
      // discard any orphaned composition or unplaced symbol keyboard so the new field starts clean.
      if (controller_->isComposing()) controller_->reset();
      controller_->closeSymbolKeyboard();
      controller_->setFieldKind(message.fieldKind);
    } else if (message.type == Protocol::Request::kKeyDown || message.type == Protocol::Request::kShift ||
               message.type == Protocol::Request::kCapsLock || message.type == Protocol::Request::kDictationKey) {
      controller_->setFieldKind(message.fieldKind);
    }
    handle(message);
    if (message.version >= Protocol::kFirstFramed) {
      for (const Protocol::Operation& o : recorder_.reply.operations) {
        if (Panels::IsWindowOperation(o.op)) {
          if (unplaced_.size() >= 64) unplaced_.erase(unplaced_.begin());
          unplaced_.push_back(o);
        }
      }
    }
    fillState(message.type);
    reply = Protocol::WriteReply(recorder_.reply, message.version);
  }
  // Only the deferred request can yield to the first batch. Never hold lock_
  // while waiting, and never retry the wait on a timer poll.
  if (prefixTicket_) environment_.refines->waitForPrefix(prefixTicket_);
  return reply;
}

void Session::handle(Protocol::Message& message) {
  switch (message.type) {
    case Protocol::Request::kKeyDown:
      if (message.onScreen && message.key.key != Key::kReturn) {
        controller_->yieldToDirectText();
        break;  // unhandled: the app takes the text itself
      }
      message.key.sendsSentence = message.onScreen;
      if (message.reviewable) {
        recorder_.reply.handled = controller_->handleReviewableCommit(message.key);
        recorder_.reply.reviewText = controller_->reviewText();
      } else recorder_.reply.handled = controller_->handleKey(message.key);
      break;
    case Protocol::Request::kReview:
      recorder_.reply.handled = controller_->reviewKey(message.key, recorder_.reply.replacement);
      break;
    case Protocol::Request::kFinishReview:
      controller_->finishReview(message.down);
      break;
    case Protocol::Request::kShift:
      controller_->setCapsLock(message.key.capsLock);
      controller_->handleShift(message.down, Protocol::ShiftSide(message.key));
      break;
    case Protocol::Request::kCapsLock:
      controller_->handleCapsLock(message.key.capsLock);
      break;
    case Protocol::Request::kOtherModifier: controller_->handleOtherModifier(); break;
    case Protocol::Request::kDeactivate:
      unplaced_.clear();
      controller_->deactivate();
      break;
    case Protocol::Request::kReset:
      if (controller_->dictationPreviewEnded()) break;
      unplaced_.clear();
      controller_->reset();
      break;
    case Protocol::Request::kDictationKey:
      if (message.down) controller_->handleOtherModifier();  // an ordinary Alt
      break;
    case Protocol::Request::kToggleMode: controller_->toggleMode(); break;
    case Protocol::Request::kOpen: controller_->setOpen(message.down); break;
    case Protocol::Request::kToggleSimplified:
      // The shortcut or 簡體中文 is off, or this is a game: the app's Ctrl+Shift+F.
      if (message.down && (controller_->gameState() == GameState::kSuspended ||
                           !(SwitchesScript(settings_) && settings_.flag(Setting::kSimplifiedToggle)))) break;
      controller_->toggleSimplified();
      recorder_.reply.handled = true;
      break;
    case Protocol::Request::kToggleFullWidth: controller_->toggleFullWidth(); break;
    case Protocol::Request::kToggleGame: controller_->toggleGameMode(); break;
    case Protocol::Request::kToggleKeyboard: Panels::ToggleKeyboard(look()); break;
    case Protocol::Request::kClickCandidate: controller_->clickCandidate(message.row, message.index); break;
    case Protocol::Request::kClickSymbol:
      switch (static_cast<Metrics::PanelHit::Kind>(message.row)) {
        case Metrics::PanelHit::kSymbolTab: controller_->clickSymbolTab(message.index); break;
        case Metrics::PanelHit::kSymbolKey: controller_->clickSymbolSlot(message.index); break;
        case Metrics::PanelHit::kSymbolPin: controller_->toggleSymbolPin(); break;
        case Metrics::PanelHit::kSymbolClose: controller_->closeSymbolKeyboard(); break;
        case Metrics::PanelHit::kSymbolActionTab: controller_->nextSymbolTab(false); break;
        case Metrics::PanelHit::kSymbolActionEnter: controller_->confirmSymbolSelection(); break;
        default: break;
      }
      break;
    case Protocol::Request::kToggleGrid: controller_->toggleGrid(); break;
    case Protocol::Request::kScrollCandidates: controller_->scrollCandidates(message.row); break;
    case Protocol::Request::kShowMode:
      controller_->setCapsLock(message.key.capsLock);
      controller_->showMode(message.down);
      break;
    case Protocol::Request::kPlace: place(message.place); break;
    case Protocol::Request::kHideWindows:
      unplaced_.clear();
      Panels::Hide(connection_);
      break;
    case Protocol::Request::kRefine: refine(message.pollsRefine); break;
    case Protocol::Request::kPause:
    case Protocol::Request::kRanked:  // retired: leaving both unhandled tells older text services to stop asking
    default: break;                   // the rest are the server's own
  }
}

// Shows what the replies since the last one put on the windows, where the app says.
void Session::place(Protocol::Place& place) {
  // Clicks and window ownership must belong to the app at the other end of the pipe.
  DWORD owner = 0;
  HWND clicks = reinterpret_cast<HWND>(static_cast<uintptr_t>(place.clicks));
  if (clicks && (!GetWindowThreadProcessId(clicks, &owner) || owner != clientProcess_)) place.clicks = 0;
  HWND target = reinterpret_cast<HWND>(static_cast<uintptr_t>(place.window));
  if (target) {
    DWORD targetPid = 0;
    if (!GetWindowThreadProcessId(target, &targetPid) || targetPid != clientProcess_) {
      unplaced_.clear();
      Panels::Hide(connection_);
      return;
    }
    place.window = reinterpret_cast<uintptr_t>(GetAncestor(target, GA_ROOT));
  } else if (!plainApp_) {
    // A sandboxed app without a verified own HWND cannot place topmost overlays arbitrarily.
    unplaced_.clear();
    Panels::Hide(connection_);
    return;
  }
  const Panels::Look now = look();
  placedAppearance_ = now.appearance;
  Panels::Place(connection_, std::exchange(unplaced_, {}), place, now);
}

Panels::Look Session::look() const {
  return {settings_.get(Setting::kAppearance), settings_.get(Setting::kThemeColor),
          static_cast<uint32_t>(settings_.get(Setting::kCustomThemeColor)),
          settings_.flag(Setting::kInputWindow) ? Metrics::InputWindowScale(settings_.get(Setting::kInputWindowScale)) : 1.f,
          KeyboardLayoutInUse(environment_)};
}

void Session::refine(bool polls) {
  // A displaced poll must not requeue and evict another connection's newer job.
  if (polls && (awaitingRefine_ || controller_->refining())) {
    awaitingRefine_ = controller_->pollRefine();
  } else if (controller_->canRefine()) {
    controller_->refine(!polls);
    awaitingRefine_ = controller_->refining();
    prefixTicket_ = controller_->prefixTicket();
  }
}

// What every reply tells of the settings and modes.
void Session::fillState(Protocol::Request type) {
  if (!settings_.flag(Setting::kEnglishMode)) environment_.englishMode = false;
  const bool passwordField = controller_->fieldKind() == Controller::FieldKind::kPassword;
  const bool fieldDirect = controller_->fieldDirect();
  recorder_.reply.englishMode = controller_->englishMode();
  recorder_.reply.widthOffered = settings_.flag(Setting::kFullWidthToggle);
  recorder_.reply.fullWidth = fieldDirect ? false : environment_.fullWidth;
  recorder_.reply.simplified = WritesSimplified(environment_);
  recorder_.reply.simplifiedOffered = SwitchesScript(settings_);
  const int keyboardLayout = KeyboardLayoutInUse(environment_);
  Panels::UseKeyboardLayout(keyboardLayout);
  recorder_.reply.romanized = RomanizationOf(keyboardLayout) != Romanization::kNone;
  recorder_.reply.appearance = placedAppearance_.value_or(settings_.get(Setting::kAppearance));
  recorder_.reply.themeColor = settings_.get(Setting::kThemeColor);
  recorder_.reply.customThemeColor = static_cast<uint32_t>(settings_.get(Setting::kCustomThemeColor));
  recorder_.reply.capsLockSwitch = passwordField ? false : SwitchesMode(settings_, Setting::kCapsLockToggle);
  recorder_.reply.refine = type == Protocol::Request::kRefine ? awaitingRefine_ : controller_->canRefine();
  recorder_.reply.japanese = fieldDirect ? false : JapaneseModeActive(environment_);
  recorder_.reply.cangjie = !fieldDirect && CangjieModeActive(environment_) ? settings_.get(Setting::kCangjie) : 0;
  recorder_.reply.game = controller_->gameState();
  if (recorder_.reply.game == GameState::kSuspended) {  // as an English keyboard, to an older text service too
    recorder_.reply.englishMode = true;
    recorder_.reply.japanese = false;
    recorder_.reply.cangjie = 0;
  }
  fillHostState(recorder_.reply);
}

}  // namespace ProjectKey
