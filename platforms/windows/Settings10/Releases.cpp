#include "Releases.h"

#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Web.Http.h>
#include <winrt/Windows.Web.Http.Headers.h>
#include <shobjidl.h>

#include <algorithm>
#include <fstream>
#include <numeric>

#include "model/Models.h"
#include "model/ThirdPartyModels.h"
#include "ocr/OcrModel.h"

namespace ProjectKey::Settings10 {

namespace fs = std::filesystem;
using namespace winrt::Windows::Data::Json;
using namespace winrt::Windows::Web::Http;
using winrt::Windows::Foundation::Uri;

const AddOn kBlackBear{"blackbear", "blackbear-", {"speech.gguf", "speech-encoder.gguf"}, "移除台灣黑熊？",
                       "將刪除此模型的所有版本與未完成的下載。重新下載後即可再次使用。"};
const AddOn kQwen{"speech", "speech-", {"speech.gguf", "speech-encoder.gguf"}, "移除 Qwen3-ASR？",
                  "將刪除此模型的所有版本與未完成的下載。重新下載後即可再次使用。"};
const AddOn kOcrModel{OcrModel::kFolder,
                      OcrModel::kReleasePrefix,
                      {OcrModel::kRequiredFiles.begin(), OcrModel::kRequiredFiles.end()},
                      "移除本機 OCR 模型？",
                      "將刪除此模型的所有版本與未完成的下載。重新下載後即可再次使用。"};

namespace {

// The fetched metadata names folders and files, so its dates and names must stay inside the folder.
bool SafeName(std::string_view name) {
  return !name.empty() && name.find_first_of("/\\:") == name.npos && name.find("..") == name.npos;
}

bool IsPartial(const fs::path& dir) {
  std::wstring name = dir.filename().wstring();
  return name.size() == 18 && name.ends_with(L".partial") && IsModelsReleaseDate(to_string(name.substr(0, 10)));
}

bool HasPartial(const fs::path& folder) {
  std::error_code error;
  for (const auto& entry : fs::directory_iterator(folder, error)) {
    if (entry.is_directory(error) && IsPartial(entry.path())) return true;
  }
  return false;
}

fs::path DownloadedModels() { return UserData() / L"models"; }

// build.ps1 puts this program in a folder beside the text service and the models it installs.
fs::path InstalledModels() { return fs::path(AppFolder()).parent_path().parent_path(); }

std::string InUse(const ReleasesRow& row) {
  return row.addOn ? AddOnVersion(*row.addOn) : ModelsVersion(ModelsInUse());
}

UIElement Installed(const ReleasesRow& row) {
  hstring text;
  if (row.addOn) {
    std::string version = AddOnVersion(*row.addOn);
    text = !version.empty() ? Tr("已下載 ") + to_hstring(version) : Tr(HasPartial(row.folder) ? "下載未完成" : "未下載");
  } else {
    fs::path dir = ModelsInUse();
    std::error_code error;
    bool installed = fs::exists(dir / L"bigram.bin", error) && fs::exists(dir / L"chars.bin", error);
    std::string version = ModelsVersion(dir);
    text = !installed ? Tr("未安裝") : !version.empty() ? to_hstring(version) : Tr("已安裝");
  }
  TextBlock block = Text(text, row.window->StyleNamed(L"Secondary"));
  block.VerticalAlignment(VerticalAlignment::Center);
  return block;
}

fire_and_forget RemoveAddOn(std::shared_ptr<ReleasesRow> row);

bool HasResidualFiles(const fs::path& folder) {
  std::error_code error;
  auto it = fs::directory_iterator(folder, error);
  return !error && it != fs::end(it);
}

// What the row shows, with 移除 beside it once there is something of the add-on to remove.
void Show(const std::shared_ptr<ReleasesRow>& row, const UIElement& shown) {
  if (row->shown) row->shown();
  if (!row->addOn || (AddOnVersion(*row->addOn).empty() && !HasPartial(row->folder) && !HasResidualFiles(row->folder))) {
    row->slot.Content(shown);
    return;
  }
  StackPanel panel;
  panel.Orientation(Orientation::Horizontal);
  panel.Spacing(12);
  panel.Children().Append(shown);
  Button remove;
  remove.Content(box_value(Tr("移除")));
  remove.Click([row](auto&&, auto&&) { RemoveAddOn(row); });
  panel.Children().Append(remove);
  row->slot.Content(panel);
}

// After a failed check, the models stay as they are; only an add-on not yet downloaded says so.
void ShowRetry(const std::shared_ptr<ReleasesRow>& row, bool checking) {
  if (checking && (!row->addOn || !InUse(*row).empty())) return;
  StackPanel panel;
  panel.Orientation(Orientation::Horizontal);
  panel.Spacing(8);
  if (checking) panel.Children().Append(Installed(*row));
  Button retry;
  retry.Content(box_value(Tr(checking ? "檢查失敗，重試" : "下載失敗，重試")));
  retry.Click([row](auto&&, auto&&) { CheckForReleases(row); });
  panel.Children().Append(retry);
  Show(row, panel);
}

// Held while a folder of releases changes; beside it, so removing the folder keeps it.
file_handle LockModels(const fs::path& folder) {
  fs::create_directories(folder.parent_path());
  file_handle lock(CreateFileW((folder.wstring() + L".lock").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr));
  if (!lock) throw_last_error();
  return lock;
}

fire_and_forget DownloadRelease(std::shared_ptr<ReleasesRow> row, std::string date, std::vector<ReleaseFile> files) {
  TextBlock status = Text(Tr("下載中 ") + L"0%", row->window->StyleNamed(L"Secondary"));
  row->slot.Content(status);
  uint64_t total = std::max<uint64_t>(1, std::accumulate(files.begin(), files.end(), uint64_t{0},
                                                         [](uint64_t sum, const ReleaseFile& file) { return sum + file.size; }));
  fs::path partial = row->folder / (to_hstring(date) + L".partial").c_str();
  file_handle lease;
  bool failed = false;
  try {
    lease = LockModels(row->folder);
    fs::create_directories(row->folder);
    fs::path target = row->folder / to_hstring(date).c_str(), previous = target;
    previous += L".previous";
    // A previous download that stopped between its two renames.
    if (fs::exists(previous)) {
      if (!fs::exists(target)) fs::rename(previous, target);
      else fs::remove_all(previous);
    }
    for (const auto& entry : fs::directory_iterator(row->folder)) {
      if (IsPartial(entry.path())) fs::remove_all(entry.path());
    }
    co_await Download(files, partial, [status, total](uint64_t done) { status.Text(Tr("下載中 ") + to_hstring(done * 100 / total) + L"%"); });
    // Written last: a folder with it is complete.
    std::ofstream version(partial / L"models-version.txt");
    version << date << "\n";
    version.close();
    if (!version) throw_hresult(E_FAIL);
    if (fs::exists(target)) fs::rename(target, previous);
    try {
      fs::rename(partial, target);
    } catch (const fs::filesystem_error&) {
      if (fs::exists(previous)) fs::rename(previous, target);
      throw;
    }
    fs::remove_all(previous);
  } catch (const fs::filesystem_error&) {
    failed = true;
  } catch (const hresult_error&) {
    failed = true;
  }
  if (failed) {
    std::error_code error;
    if (lease) fs::remove_all(partial, error);
    ShowRetry(row, false);
    co_return;
  }
  lease.close();
  SendToServer(!row->addOn ? Request::kReloadModels
                           : row->prefix == OcrModel::kReleasePrefix ? Request::kReloadOcr : Request::kReloadSpeech);
  Show(row, Installed(*row));
}

// Removes every release of it and has the server let go of it, then offers the newest again.
fire_and_forget RemoveAddOn(std::shared_ptr<ReleasesRow> row) {
  ContentDialog dialog;
  dialog.Title(box_value(Tr(row->addOn->removeTitle)));
  dialog.Content(box_value(Tr(row->addOn->removeBody)));
  dialog.PrimaryButtonText(Tr("移除"));
  dialog.CloseButtonText(Tr("取消"));
  dialog.DefaultButton(ContentDialogButton::Close);
  if (co_await ShowDialog(dialog, row->slot) != ContentDialogResult::Primary) co_return;
  apartment_context ui;
  bool removed = false;
  file_handle lease;
  try {
    lease = LockModels(row->folder);
  } catch (const fs::filesystem_error&) {
  } catch (const hresult_error&) {
  }
  if (lease) {
    // The server keeps the model open. Without its version file a folder is not one to load
    // (core/engine/model/Models.h), so the server lets go of it on kReloadSpeech, and then it can go.
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(row->folder, error)) fs::remove(entry.path() / L"models-version.txt", error);
    co_await SendToServer(row->prefix == OcrModel::kReleasePrefix ? Request::kReloadOcr : Request::kReloadSpeech);
    co_await resume_background();
    for (int attempt = 0; attempt < 20 && !removed; attempt++) {
      fs::remove_all(row->folder, error);
      removed = !error;
      if (!removed) Sleep(250);  // the server unloads it on a thread of its own
    }
    co_await ui;
    lease.close();
  }
  if (!removed) {
    Show(row, Text(Tr("無法移除"), row->window->StyleNamed(L"Secondary")));
    co_return;
  }
  CheckForReleases(row);
}

}  // namespace

std::filesystem::path ModelsInUse() { return ModelsDirectory(InstalledModels(), DownloadedModels()); }

std::string AddOnVersion(const AddOn& addOn) {
  fs::path newest = NewestDownload(addOn.folder());
  return newest.empty() ? std::string() : ModelsVersion(newest);
}

std::shared_ptr<ReleasesRow> ModelsRow(XamlWindow& window, ContentControl slot) {
  std::vector<std::string> required(kModelsRequiredFiles.begin(), kModelsRequiredFiles.end());
  return std::make_shared<ReleasesRow>(
      ReleasesRow{&window, slot, kModelsReleasePrefix, std::move(required), DownloadedModels()});
}

std::shared_ptr<ReleasesRow> AddOnRow(XamlWindow& window, ContentControl slot, const AddOn& addOn) {
  return std::make_shared<ReleasesRow>(ReleasesRow{&window, slot, addOn.prefix, addOn.files, addOn.folder(), &addOn});
}

fire_and_forget CheckForReleases(std::shared_ptr<ReleasesRow> row, bool download) {
  Show(row, Installed(*row));
  std::string newestTag;
  std::vector<ReleaseFile> newestFiles;
  bool failed = false;
  try {
    // shortcut: add-on releases are found only within the newest 100, GitHub's page limit; page through once one falls further back.
    hstring text = co_await FetchReleases(100);
    for (const IJsonValue& value : JsonArray::Parse(text)) {
      JsonObject release = value.GetObject();
      std::string tag = to_string(release.GetNamedString(L"tag_name", L""));
      if (!tag.starts_with(row->prefix) || release.GetNamedBoolean(L"draft", false) || tag <= newestTag) continue;
      if (!IsModelsReleaseDate(std::string_view(tag).substr(row->prefix.size()))) continue;
      std::vector<ReleaseFile> files;
      for (const IJsonValue& item : release.GetNamedArray(L"assets", JsonArray())) {
        JsonObject asset = item.GetObject();
        if (!asset.HasKey(L"digest") || asset.GetNamedValue(L"digest").ValueType() != JsonValueType::String) continue;
        ReleaseFile file{to_string(asset.GetNamedString(L"name", L"")), to_string(asset.GetNamedString(L"digest")),
                         to_string(asset.GetNamedString(L"browser_download_url", L"")),
                         static_cast<uint64_t>(asset.GetNamedNumber(L"size", 0))};
        if (SafeName(file.name) && file.url.starts_with("https://")) files.push_back(std::move(file));
      }
      bool complete = std::all_of(row->required.begin(), row->required.end(), [&](const std::string& name) {
        return std::any_of(files.begin(), files.end(), [&](const ReleaseFile& file) { return file.name == name; });
      });
      if (complete) {
        newestTag = tag;
        newestFiles = std::move(files);
      }
    }
  } catch (const hresult_error&) {
    failed = true;
  }
  std::string date = newestTag.empty() ? "" : newestTag.substr(row->prefix.size());
  if (failed) {
    ShowRetry(row, true);
    co_return;
  }
  if (date.empty()) {
    if (row->addOn && InUse(*row).empty()) {
      TextBlock note = Text(Tr("尚未發布"), row->window->StyleNamed(L"Secondary"));
      note.VerticalAlignment(VerticalAlignment::Center);
      Show(row, note);
    }
    co_return;
  }
  if (date <= InUse(*row)) co_return;
  if (download) {
    DownloadRelease(row, date, newestFiles);
    co_return;
  }
  uint64_t bytes = 0;
  for (const ReleaseFile& file : newestFiles) bytes += file.size;
  Button offer;
  offer.Content(box_value(Tr(HasPartial(row->folder) ? "重新下載" : "下載") + L" " + to_hstring(date) + L"（" +
                          to_hstring(bytes / 1'000'000) + L" MB）"));
  offer.Click([row, date, newestFiles](auto&&, auto&&) { DownloadRelease(row, date, newestFiles); });
  Show(row, offer);
}

Sha256::Sha256() {
  check_nt(BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0));
  check_nt(BCryptCreateHash(algorithm_, &hash_, nullptr, 0, nullptr, 0, 0));
}

Sha256::~Sha256() {
  if (hash_) BCryptDestroyHash(hash_);
  if (algorithm_) BCryptCloseAlgorithmProvider(algorithm_, 0);
}

void Sha256::add(const void* data, size_t size) {
  check_nt(BCryptHashData(hash_, static_cast<PUCHAR>(const_cast<void*>(data)), static_cast<ULONG>(size), 0));
}

std::string Sha256::hex() {
  unsigned char digest[32];
  check_nt(BCryptFinishHash(hash_, digest, sizeof(digest), 0));
  std::string text;
  for (unsigned char byte : digest) {
    text += "0123456789abcdef"[byte >> 4];
    text += "0123456789abcdef"[byte & 15];
  }
  return text;
}

IAsyncAction Download(std::vector<ReleaseFile> files, std::filesystem::path folder, std::function<void(uint64_t)> progress) {
  apartment_context caller;
  // Off the UI thread: a hop back for every read would slow the download to a crawl.
  co_await resume_background();
  fs::create_directories(folder);
  HttpClient client;
  client.DefaultRequestHeaders().UserAgent().ParseAdd(L"ProjectKey");
  uint64_t total = 0, done = 0;
  for (const ReleaseFile& file : files) total += file.size;
  total = std::max<uint64_t>(total, 1);  // a file without a size must not divide by zero
  Windows::Storage::Streams::Buffer buffer(1 << 20);
  for (const ReleaseFile& file : files) {
    HttpResponseMessage response = co_await client.GetAsync(Uri(to_hstring(file.url)), HttpCompletionOption::ResponseHeadersRead);
    response.EnsureSuccessStatusCode();
    auto input = co_await response.Content().ReadAsInputStreamAsync();
    std::ofstream out(folder / to_hstring(file.name).c_str(), std::ios::binary);
    Sha256 hash;
    for (;;) {
      auto chunk = co_await input.ReadAsync(buffer, buffer.Capacity(), Windows::Storage::Streams::InputStreamOptions::None);
      if (chunk.Length() == 0) break;
      out.write(reinterpret_cast<const char*>(chunk.data()), chunk.Length());
      hash.add(chunk.data(), chunk.Length());
      uint64_t before = done * 100 / total;
      done += chunk.Length();
      if (done * 100 / total != before) {
        co_await caller;
        progress(done);
        co_await resume_background();
      }
    }
    out.close();
    if (!out || "sha256:" + hash.hex() != file.digest) throw_hresult(E_FAIL);
  }
  co_await caller;
}

Windows::Foundation::IAsyncOperation<hstring> FetchReleases(int count) {
  HttpClient client;
  client.DefaultRequestHeaders().UserAgent().ParseAdd(L"ProjectKey");  // GitHub turns away requests without one
  co_return co_await client.GetStringAsync(
      Uri(L"https://api.github.com/repos/KoukeNeko/Project-Key/releases?per_page=" + to_hstring(count)));
}

namespace {

struct ShanjieRowState {
  XamlWindow* window;
  ContentControl slot;
  std::function<void(bool)> onChanged;
};

std::optional<fs::path> PickFolderDialog(HWND owner) {
  IFileOpenDialog* dialog = nullptr;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
    return std::nullopt;
  }
  DWORD options = 0;
  dialog->GetOptions(&options);
  dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
  std::optional<fs::path> picked;
  if (SUCCEEDED(dialog->Show(owner))) {
    IShellItem* item = nullptr;
    if (SUCCEEDED(dialog->GetResult(&item))) {
      PWSTR path = nullptr;
      if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        picked = fs::path(path);
        CoTaskMemFree(path);
      }
      item->Release();
    }
  }
  dialog->Release();
  return picked;
}

void RefreshShanjieRow(const std::shared_ptr<ShanjieRowState>& state, const std::string& errorText = {});

fire_and_forget DownloadShanjiePack(std::shared_ptr<ShanjieRowState> state) {
  TextBlock status = Text(Tr("下載中 ") + L"0%", state->window->StyleNamed(L"Secondary"));
  state->slot.Content(status);
  std::vector<ReleaseFile> files;
  files.reserve(ThirdPartyModels::kShanjieAssets.size());
  uint64_t total = 0;
  for (const auto& asset : ThirdPartyModels::kShanjieAssets) {
    files.push_back({asset.file, std::string("sha256:") + asset.sha256, asset.url, asset.size});
    total += asset.size;
  }
  total = std::max<uint64_t>(total, 1);
  const fs::path folder = ThirdPartyModels::ShanjieRoot(UserData());
  const std::string version = ThirdPartyModels::kShanjieVersion;
  const fs::path partial = folder / (to_hstring(version) + L".partial").c_str();
  file_handle lease;
  bool failed = false;
  try {
    lease = LockModels(folder);
    fs::create_directories(folder);
    const fs::path target = folder / to_hstring(version).c_str();
    fs::path previous = target;
    previous += L".previous";
    if (fs::exists(previous)) {
      if (!fs::exists(target)) fs::rename(previous, target);
      else fs::remove_all(previous);
    }
    if (fs::exists(partial)) fs::remove_all(partial);
    co_await Download(files, partial, [status, total](uint64_t done) {
      status.Text(Tr("下載中 ") + to_hstring(done * 100 / total) + L"%");
    });
    std::ofstream ver(partial / L"models-version.txt", std::ios::binary | std::ios::trunc);
    ver << version << "\n";
    ver.close();
    if (!ver) throw_hresult(E_FAIL);
    if (fs::exists(target)) fs::rename(target, previous);
    try {
      fs::rename(partial, target);
    } catch (const fs::filesystem_error&) {
      if (fs::exists(previous)) fs::rename(previous, target);
      throw;
    }
    fs::remove_all(previous);
    ThirdPartyModels::DeactivateShanjieImported(UserData());
  } catch (const fs::filesystem_error&) {
    failed = true;
  } catch (const hresult_error&) {
    failed = true;
  }
  if (failed) {
    std::error_code ec;
    if (lease) fs::remove_all(partial, ec);
    RefreshShanjieRow(state, "下載失敗");
    co_return;
  }
  lease.close();
  SendToServer(Request::kReloadModels);
  RefreshShanjieRow(state);
}

fire_and_forget RemoveShanjiePack(std::shared_ptr<ShanjieRowState> state) {
  ContentDialog dialog;
  dialog.Title(box_value(Tr("移除善解輸入法模型？")));
  dialog.Content(box_value(Tr("將刪除此第三方模型的所有版本與未完成的下載，並切回內建選字模型。")));
  dialog.PrimaryButtonText(Tr("移除"));
  dialog.CloseButtonText(Tr("取消"));
  dialog.DefaultButton(ContentDialogButton::Close);
  if (co_await ShowDialog(dialog, state->slot) != ContentDialogResult::Primary) co_return;
  if (state->onChanged) state->onChanged(false);
  apartment_context ui;
  const fs::path folder = ThirdPartyModels::ShanjieRoot(UserData());
  bool removed = false;
  file_handle lease;
  try {
    lease = LockModels(folder);
  } catch (const fs::filesystem_error&) {
  } catch (const hresult_error&) {
  }
  if (lease) {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(folder, ec)) {
      fs::remove(entry.path() / L"models-version.txt", ec);
    }
    co_await SendToServer(Request::kReloadModels);
    co_await resume_background();
    for (int attempt = 0; attempt < 20 && !removed; ++attempt) {
      fs::remove_all(folder, ec);
      removed = !ec;
      if (!removed) Sleep(250);
    }
    co_await ui;
    lease.close();
  }
  RefreshShanjieRow(state, removed ? "" : "無法移除");
}

void RefreshShanjieRow(const std::shared_ptr<ShanjieRowState>& state, const std::string& errorText) {
  const fs::path userData = UserData();
  const fs::path folder = ThirdPartyModels::ShanjieRoot(userData);
  const std::string version = ThirdPartyModels::InstalledShanjieVersion(userData);
  const bool installed = !version.empty();
  if (state->onChanged) state->onChanged(installed);

  StackPanel panel;
  panel.Orientation(Orientation::Horizontal);
  panel.Spacing(8);

  hstring statusText;
  if (!errorText.empty()) {
    statusText = Tr(errorText.c_str());
  } else if (version == ThirdPartyModels::kImportedVersion) {
    statusText = Tr("已匯入");
  } else if (installed) {
    statusText = Tr("已下載 ") + to_hstring(version);
  } else {
    statusText = Tr("未下載");
  }
  TextBlock label = Text(statusText, state->window->StyleNamed(L"Secondary"));
  label.VerticalAlignment(VerticalAlignment::Center);
  panel.Children().Append(label);

  if (version != ThirdPartyModels::kShanjieVersion) {
    const uint64_t mb = ThirdPartyModels::ShanjieTotalBytes() / 1'000'000;
    Button downloadBtn;
    downloadBtn.Content(box_value(Tr("下載") + L" " + to_hstring(ThirdPartyModels::kShanjieVersion) + L"（" +
                                  to_hstring(mb) + L" MB）"));
    downloadBtn.Click([state](auto&&, auto&&) { DownloadShanjiePack(state); });
    panel.Children().Append(downloadBtn);
  }

  Button importBtn;
  importBtn.Content(box_value(Tr("匯入…")));
  importBtn.Click([state](auto&&, auto&&) -> fire_and_forget {
    auto picked = PickFolderDialog(state->window->hwnd);
    if (!picked) co_return;
    apartment_context ui;
    state->slot.Content(Text(Tr("匯入中…"), state->window->StyleNamed(L"Secondary")));
    const fs::path src = *picked;
    const fs::path userData = UserData();
    const fs::path folder = ThirdPartyModels::ShanjieRoot(userData);
    co_await resume_background();
    std::string err;
    bool ok = false;
    try {
      file_handle lease = LockModels(folder);
      if (lease) ok = ThirdPartyModels::ImportShanjieDirectory(src, userData, err);
    } catch (const fs::filesystem_error&) {
    } catch (const hresult_error&) {
    }
    co_await ui;
    if (!ok) {
      RefreshShanjieRow(state, err.empty() ? "匯入失敗" : err);
      co_return;
    }
    co_await SendToServer(Request::kReloadModels);
    RefreshShanjieRow(state);
  });
  panel.Children().Append(importBtn);

  if (installed || HasResidualFiles(folder)) {
    Button removeBtn;
    removeBtn.Content(box_value(Tr("移除")));
    removeBtn.Click([state](auto&&, auto&&) { RemoveShanjiePack(state); });
    panel.Children().Append(removeBtn);
  }
  state->slot.Content(panel);
}

}  // namespace

void SetupShanjieModelRow(XamlWindow& window, ContentControl slot, std::function<void(bool installed)> onChanged) {
  auto state = std::make_shared<ShanjieRowState>(ShanjieRowState{&window, slot, std::move(onChanged)});
  RefreshShanjieRow(state);
}

}  // namespace ProjectKey::Settings10
