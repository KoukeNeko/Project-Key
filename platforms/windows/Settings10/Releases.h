// Downloads from GitHub releases named <prefix>YYYY-MM-DD: the 選字模型, which the setup, welcome
// and settings windows offer, and the speech models, which the settings window does.
#pragma once

#include "Xaml.h"

#include <bcrypt.h>

#include <functional>
#include <memory>

namespace ProjectKey::Settings10 {

// A model downloaded apart from the 選字模型 and never installed: a speech model
// (core/engine/speech/SpeechModel.h), in a folder of its own under the user's data, a release per folder.
struct AddOn {
  const char* folderName;  // under UserData(), as SpeechFolder names it (core/engine/controller/Controller.h)
  const char* prefix;
  std::vector<std::string> files;
  const char* removeTitle;
  const char* removeBody;
  std::filesystem::path folder() const { return UserData() / folderName; }
};
// The speech models Setting::kSpeechModel chooses between, in its order, plus optional local OCR model.
extern const AddOn kBlackBear, kQwen, kOcrModel;

struct ReleaseFile {
  std::string name, digest, url;  // digest: sha256:<hex>, as GitHub gives it
  uint64_t size = 0;
};

// A row's offer of the newest such release: in slot, what is in use, a download, its progress,
// or a retry.
struct ReleasesRow {
  XamlWindow* window;
  ContentControl slot;
  std::string prefix;
  std::vector<std::string> required;
  std::filesystem::path folder;
  const AddOn* addOn = nullptr;  // 移除 once one is downloaded
  std::function<void()> shown;  // after each change to what it shows, as a download or removal may have changed what is downloaded
};

std::shared_ptr<ReleasesRow> ModelsRow(XamlWindow& window, ContentControl slot);
std::shared_ptr<ReleasesRow> AddOnRow(XamlWindow& window, ContentControl slot, const AddOn& addOn);
// Offers the newest release when newer than the one in use, or with download, downloads it at once.
fire_and_forget CheckForReleases(std::shared_ptr<ReleasesRow> row, bool download = false);

// The 選字模型 in use: those installed beside the text service, or a newer download (core/engine/model/Models.h).
std::filesystem::path ModelsInUse();
// The newest downloaded release of an add-on; empty when there is none.
std::string AddOnVersion(const AddOn& addOn);

// SHA-256, fed piece by piece.
class Sha256 {
 public:
  Sha256();
  ~Sha256();
  void add(const void* data, size_t size);
  std::string hex();  // lower case, once

 private:
  BCRYPT_ALG_HANDLE algorithm_ = nullptr;
  BCRYPT_HASH_HANDLE hash_ = nullptr;
};

// Downloads the files into folder, each checked against its SHA-256; progress(bytes so far) is called
// on the calling thread at each whole percent. Throws hresult_error when one cannot be.
IAsyncAction Download(std::vector<ReleaseFile> files, std::filesystem::path folder, std::function<void(uint64_t)> progress);

// GitHub's list of releases as JSON (newest first), with the User-Agent it asks for.
Windows::Foundation::IAsyncOperation<hstring> FetchReleases(int count);

// Third-party Shanjie (BopoMola) model pack row: status, Download, Import..., and Remove.
void SetupShanjieModelRow(XamlWindow& window, ContentControl slot, std::function<void(bool installed)> onChanged);

}  // namespace ProjectKey::Settings10
