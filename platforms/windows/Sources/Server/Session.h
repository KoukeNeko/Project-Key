// What answers one text service: its controller, the replies it records and the windows they show.
// Shared by the server, one Session per pipe connection, and by ProjectKeySecure.dll, which runs
// one inside the app on the secure desktop, where no server can be reached.
#pragma once

#include <windows.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Common/DictationKey.h"
#include "Common/Layout.h"
#include "Common/Protocol.h"
#include "Common/Win.h"
#include "Server/Panels.h"
#include "controller/Controller.h"

namespace ProjectKey {

// Records what the controller does as reply operations.
class Recorder : public Client {
 public:
  // The pointer is the desktop's, so this holds for the app with the focus, whose keys come here.
  bool pointerHidden() const override {
    CURSORINFO pointer{sizeof(pointer)};
    return GetCursorInfo(&pointer) && pointer.flags == 0;  // CURSOR_SUPPRESSED is a touch or a pen, not the app
  }
  Protocol::Reply reply;
  std::string context;
  bool contextUnknown = false;  // as of the last key: a click or a timer has no context of its own

  void insertText(const std::string& text) override { add({Protocol::Op::kInsertText, text}); }
  void setComposition(const Composition& composition) override {
    Protocol::Operation o;
    o.op = Protocol::Op::kSetComposition;
    o.composition = composition;
    add(std::move(o));
  }
  void showPanel(const PanelContent& content) override {
    reply.columns = content.columns;
    Protocol::Operation o;
    o.op = Protocol::Op::kShowPanel;
    o.panel = content;
    add(std::move(o));
  }
  void hidePanel() override { add({Protocol::Op::kHidePanel}); }
  void showHint(const PanelContent& content) override {
    Protocol::Operation o;
    o.op = Protocol::Op::kShowHint;
    o.panel = content;
    add(std::move(o));
  }
  void hideHint() override { add({Protocol::Op::kHideHint}); }
  void showIndicator(const std::string& label) override { add({Protocol::Op::kIndicator, label}); }
  void beep() override { add({Protocol::Op::kBeep}); }
  std::string textBeforeCaret() override { return context; }
  bool knowsTextBeforeCaret() const override { return !contextUnknown; }
  void showDictation(const DictationView& view) override {
    Protocol::Operation o;
    o.op = Protocol::Op::kDictation;
    o.dictation = view;
    add(std::move(o));
  }
  // Its connection carries out dictation's steps (Serve).
  std::function<bool(DictationStep)> dictateStep;
  bool dictate(DictationStep step) override { return dictateStep(step); }

 private:
  void add(Protocol::Operation operation) { reply.operations.push_back(std::move(operation)); }
};

// The parts of the environment both hosts set the same way.
void ConfigureEnvironment(Environment& environment, Settings& settings, Layout::Fonts& fonts);

class Session {
 public:
  // `lock` guards `environment`, shared by every Session, and is held for each request.
  Session(Environment& environment, Settings& settings, std::mutex& lock, DWORD clientProcess, bool plainApp, bool learns,
          const std::string& program);
  virtual ~Session();

  // The reply to one request, serialized.
  std::string answer(Protocol::Message& message);

 protected:
  // Carries out one request, with `lock_` held; a host overrides it for the requests only it serves.
  virtual void handle(Protocol::Message& message);
  // What only this host adds to every reply, with `lock_` held.
  virtual void fillHostState(Protocol::Reply&) {}

  Environment& environment_;
  Settings& settings_;
  std::mutex& lock_;
  const DWORD clientProcess_;
  const bool plainApp_;
  const uint64_t connection_;
  Recorder recorder_;
  std::unique_ptr<Controller> controller_;
  bool awaitingRefine_ = false;

 private:
  void place(Protocol::Place& place);
  Panels::Look look() const;
  void refine(bool polls);
  void fillState(Protocol::Request type);

  static inline std::atomic<uint64_t> nextConnection_{1};
  // Text services of version 5 on leave the windows to the host (Panels): what a reply shows waits
  // here for the kPlace that says where.
  std::vector<Protocol::Operation> unplaced_;
  std::optional<int> placedAppearance_;
  uint64_t prefixTicket_ = 0;
};

}  // namespace ProjectKey
