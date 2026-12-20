#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "controller/ReviewCandidates.h"
#include "controller/ReviewTarget.h"

namespace ProjectKey {

// A correction is provisional until the host acknowledges the replacement.
class CommitReview {
 public:
  using Clock = std::chrono::steady_clock;
  using Action = ReviewCandidates::Action;

  CommitReview(std::string original, std::string sent, std::string previous, std::vector<Segment> segments,
               Clock::time_point now = Clock::now())
      : original_(std::move(original)), sent_(std::move(sent)), previous_(std::move(previous)),
        segments_(std::move(segments)), expires_(now + std::chrono::seconds(10)) {}

  bool expired(Clock::time_point now) const { return now >= expires_; }
  const std::string& sent() const { return sent_; }
  bool showing() const { return !choices_.empty(); }

  template <typename Lookup>
  Action handle(const KeyEvent& event, Lookup lookup) {
    pending_.reset();
    if (!showing()) {
      if (!event.shift || event.key != Key::kBackspace) return Action::PassThrough;
      auto target = FindReviewTarget(original_, sent_, segments_);
      if (!target) return Action::PassThrough;
      const auto word = original_.substr(target->rawStart, target->length);
      for (const auto& unigram : lookup(target->reading)) {
        choices_.add(unigram.value(), word);
        if (choices_.full()) break;
      }
      if (choices_.empty()) return Action::PassThrough;
      target_ = std::move(*target);
      return Action::Update;
    }
    auto action = choices_.handle(event);
    if (action == Action::Confirm) {
      pending_ = sent_;
      pending_->replace(target_.sentStart, target_.length, choices_.selected());
    }
    return action;
  }

  PanelContent panel() const { return choices_.panel(sent_, target_.sentStart, target_.length); }
  const std::string& replacement() const { return pending_.value(); }

  struct Result {
    std::string learningText;
    std::string previous;
    std::optional<std::string> corrected;
  };

  Result finish(bool applied) && {
    auto pending = std::exchange(pending_, std::nullopt);
    if (!applied || !pending) return {std::exchange(original_, {}), {}, std::nullopt};
    original_.replace(target_.rawStart, target_.length, choices_.selected());
    return {std::exchange(original_, {}), std::move(previous_), std::move(pending)};
  }

 private:
  std::string original_, sent_, previous_;
  std::vector<Segment> segments_;
  Clock::time_point expires_;
  ReviewTarget target_{};
  ReviewCandidates choices_;
  std::optional<std::string> pending_;
};

}  // namespace ProjectKey
