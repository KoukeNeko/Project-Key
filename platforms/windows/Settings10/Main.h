// The settings window, as Settings\MainWindow.xaml is on Windows 11: the macOS form's groups as
// pages of rows (docs/design/settings/windows.md). Changes are written at once; there is no Apply.
#pragma once

#include "Releases.h"
#include "common/GameApps.h"
#include "common/TextSnippets.h"

#include <winrt/Windows.Data.Json.h>

#include <map>

namespace ProjectKey::Settings10 {

// 按鍵's 輸入方式 and the 鍵盤排列 or 方案 under it, which make up KeyboardLayout's one value (#12):
// a method's layouts are the values from its first on.
struct InputMethod {
  const char* name;
  const char* layoutsTitle;
  int first;
  std::vector<const char*> layouts;
};
extern const std::vector<InputMethod> kInputMethods;

// A shortcut as the buttons show it: Ctrl+Shift+F.
std::wstring FormatHotkey(int vk, int mods);

// The machine's architecture (IMAGE_FILE_MACHINE_*), not this process's, which may be emulated.
USHORT NativeMachine();

// A setting of a page, as the Settings app of Windows 10 lays one out: its header and description, its
// control under them (slot).
struct Card {
  Grid grid{nullptr};
  StackPanel text{nullptr};
  TextBlock header{nullptr}, description{nullptr};
  ContentControl slot{nullptr};
  // Disabled, the control greys out and the text dims.
  void Enable(bool on) const {
    slot.IsEnabled(on);
    text.Opacity(on ? 1 : 0.4);
  }
  void Show(bool on) const { grid.Visibility(on ? Visibility::Visible : Visibility::Collapsed); }
};

class SettingsWindow : public XamlWindow {
 public:
  explicit SettingsWindow(const wchar_t* editFile);

 private:
  // The pages, built in Main.cpp.
  void BuildInputs();
  void BuildEnglish();
  void BuildJapanese();
  void BuildGeneral();
  void BuildMode();
  void BuildGames();
  void BuildVoice();
  void BuildOcr();
  void BuildWindow();
  void BuildChoose();
  void BuildWords(const wchar_t* editFile);
  void BuildSnippets();
  void BuildStats();
  void BuildUpdates();
  void BuildAbout();
  void BindAvailability();

  // The search over the pages.
  void BindSearch();
  void ShowFound();
  // Options of a card whose control has no Tag for them (AddCard), untranslated.
  void AddOptions(const Card& card, const std::vector<std::string>& options);
  void OpenSetting(size_t setting);

  // The page of a pane's entry, to which the search counts the cards added until the next call.
  StackPanel BeginPage(const wchar_t* item);
  void ShowPage(NavigationViewItem item);
  Style Resource(const wchar_t* key) const;
  void Group(StackPanel page, const char* title);
  // A string in the control's Tag is what else the search finds the card by, separated by tabs.
  Card AddCard(Panel parent, const char* header, const char* description, const UIElement& control = nullptr);
  // An 開啟/關閉 switch.
  ToggleSwitch Toggle();
  // A picker of the items, translated where the interface messages have them.
  ComboBox Combo(std::vector<std::string> items, double minWidth = 280);
  Button TextButton(const char* text);

  // The setting's DWORD under HKCU\Software\ProjectKey; values, what each item stores, else its index.
  void Bind(ToggleSwitch toggle, const wchar_t* name, bool fallback = true);
  void Bind(ComboBox box, const wchar_t* name, int fallback, std::vector<int> values = {});
  void BindLayout(ComboBox method, ComboBox layout, const wchar_t* name, int fallback, bool sameAsTraditional);
  void BindSwatches(StackPanel panel, TextBlock name, bool badge);
  void BindWidthMarks(StackPanel panel, ComboBox controlPunctuation);
  // MainKeys.cpp: a button that records a shortcut when pressed; returns a callback that resets it to default.
  std::function<void()> BindHotkey(Controls::Primitives::ToggleButton button, const wchar_t* keyValue, const wchar_t* modsValue, int defaultVk,
                                   int defaultMods, bool allowLoneModifier, std::function<void()> changed = nullptr,
                                   bool allowGlobalKeys = false);
  void StopKeyRecording();

  // MainGames.cpp.
  void ChangeGames(const std::function<void(std::vector<GameApp>&)>& change);
  void ShowGames();
  Grid GameRow(const GameApp& game);
  StackPanel ChatKeys(const GameApp& game);
  void AddGame(Button from);

  // MainReports.cpp.
  void LoadStats();
  fire_and_forget ClearStats();
  std::wstring DiagnosticsReport();
  fire_and_forget ShowDiagnostics();
  fire_and_forget OpenUserFile(Button button, const wchar_t* name, std::string_view header, const char* title);
  fire_and_forget OpenSymbolKeyboardFile(Button button);
  fire_and_forget ResetSymbolKeyboardFile(Button button);

  // MainLearning.cpp.
  fire_and_forget ManageLearning();

  // MainSnippets.cpp.
  void ReloadSnippets();
  bool SaveSnippets(std::vector<TextSnippet> updated);
  void RenderSnippets();
  fire_and_forget OpenSnippetEditor(std::optional<TextSnippet> existing);
  fire_and_forget ImportSnippetsCsv();
  void ExportSnippetsCsv();
  fire_and_forget ClearSnippets();

  // MainUpdates.cpp.
  void LoadContributors();
  void LoadBundledChangelog();
  fire_and_forget CheckForUpdate();
  fire_and_forget InstallUpdate(ReleaseFile zip);

  // MainLicenses.cpp.
  void OpenLicenses(Control from);
  void ShowLicenses(const hstring& from = {});
  void ShowLicense(const Windows::Data::Json::JsonObject& item);
  void AddLicenseText(const StackPanel& page, const Windows::Data::Json::JsonObject& text);
  TextBlock SubpageHeading(const hstring& text);
  StackPanel BeginSubpage(const hstring& title, std::function<void()> back);
  void ReturnTo(double offset, Control from);

  fire_and_forget Restore();
  fire_and_forget ListMicrophones(ComboBox picker, Card card);

  struct Setting {
    const char* title;
    NavigationViewItem item{nullptr};
    Card card;
    std::vector<std::string> texts;  // SettingLine's
  };
  std::vector<Setting> settings_;
  // Where AddCard is, while the pages are built: the pane's entry and its name, and the last heading.
  const std::pair<const wchar_t*, const char*>* page_ = nullptr;
  const char* group_ = "";
  AutoSuggestBox search_{nullptr};
  std::vector<std::pair<hstring, size_t>> found_;  // the results as listed, and their settings

  // Puts each bound control back to its default once the settings are gone, without writing it.
  std::vector<std::function<void()>> showDefaults_;
  bool quiet_ = false;  // the window, not the user, changes a control: nothing is written
  // 自我診斷's [Settings]: every switch and picker bound, as what is stored now, else what its control shows.
  std::vector<std::pair<std::wstring, std::function<std::wstring()>>> reported_;
  // The bound controls, and the cards BindAvailability enables or hides, by their settings' names.
  std::map<std::wstring, ToggleSwitch> toggles_;
  std::map<std::wstring, ComboBox> combos_;
  std::map<std::wstring, Card> cards_;
  StackPanel traditionalSelectors_{nullptr}, simplifiedSelectors_{nullptr};
  std::function<void()> stopRecording_;
  std::function<void()> themeColorChanged_;
  std::wstring version_;  // the text service's, as ProjectKey.rc gives it

  ToggleSwitch traditional_{nullptr}, simplified_{nullptr};
  ComboBox japanese_{nullptr}, statsShape_{nullptr}, statsLegends_{nullptr};
  StackPanel statsReport_{nullptr}, updateWhatsNew_{nullptr}, releaseHistory_{nullptr};
  StackPanel games_{nullptr};
  TextBlock noGames_{nullptr};
  std::optional<std::wstring> shownGames_;  // GameApps as games_ shows it; none: to be drawn again
  StackPanel snippetsList_{nullptr}, snippetsEmpty_{nullptr};
  TextBox snippetsSearch_{nullptr};
  TextBlock snippetsStatus_{nullptr}, snippetsCount_{nullptr};
  Button addSnippet_{nullptr}, importSnippets_{nullptr}, exportSnippets_{nullptr}, clearSnippets_{nullptr};
  std::vector<TextSnippet> snippets_;
  std::string snippetsRaw_;
  bool snippetsLoaded_ = false;
  Button clearStats_{nullptr}, restore_{nullptr};
  Windows::Data::Json::JsonObject licenses_{nullptr};
  std::function<void()> showSubpage_;  // draws the open one again; empty on the pane's own pages
  Control openedLicenses_{nullptr};
  double aboutOffset_ = 0, licensesOffset_ = 0;  // where 關於 and the list were left
  Card update_;
  ProgressBar updateProgress_{nullptr};
};

}  // namespace ProjectKey::Settings10
