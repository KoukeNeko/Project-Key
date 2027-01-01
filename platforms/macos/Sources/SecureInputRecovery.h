#pragma once

namespace ProjectKey {

// A secure switch from Project Key to ABC can outlive secure input.
// Wait for three uninterrupted seconds after release before offering help.
class SecureInputRecovery {
 public:
  enum class Source { Other, ProjectKey, ABC };

  bool watching() const { return pending_; }

  bool shouldShow(Source source, bool secure, double now) {
    if (source != Source::ABC) pending_ = false;
    else if (previous_ == Source::ProjectKey && secure) pending_ = true;
    previous_ = source;
    if (!pending_) return false;
    if (secure) {
      deadline_ = 0;
      return false;
    }
    if (!deadline_) deadline_ = now + 3;
    if (now < deadline_) return false;
    pending_ = false;
    return true;
  }

 private:
  Source previous_ = Source::Other;
  bool pending_ = false;
  double deadline_ = 0;
};

}  // namespace ProjectKey
