// The installer and uninstaller, as SetupWindow.xaml (installer-preview.html). ProjectKeySetup.exe opens
// it with the release it unpacked (--setup), Apps & Features with --uninstall. install.ps1 and
// uninstall.ps1 -Setup do the work and report through their exit codes; after installing, this
// window adds the keyboard to the user's list.
#include "App.h"
#include "Releases.h"

#include <cwctype>
#include <fstream>
#include <optional>

namespace ProjectKey::Settings10 {

namespace {

namespace fs = std::filesystem;

constexpr DWORD kDeclined = 1223;  // the scripts' exit code when the administrator prompt is declined (ERROR_CANCELLED)
constexpr std::wstring_view kStale = L"these apps load the new text service when they restart: ";  // install.ps1 prints it before their names

constexpr wchar_t kMarkup[] = LR"(
<StackPanel VerticalAlignment="Top">
  <Grid MinHeight="282">
    <Grid.ColumnDefinitions>
      <ColumnDefinition Width="236" />
      <ColumnDefinition />
    </Grid.ColumnDefinitions>
    <Grid Width="120" Height="120" HorizontalAlignment="Center" VerticalAlignment="Center">
      <!-- The input switcher's icon, as build.ps1 draws it: ㄅ at 0.62 of the size, 4% low, corners a fifth. -->
      <Border CornerRadius="24" Background="#14806F">
        <TextBlock Margin="0,4.8,0,0" HorizontalAlignment="Center" VerticalAlignment="Center" FontFamily="Microsoft JhengHei UI"
                   FontSize="74.4" FontWeight="Bold" Foreground="White" Text="ㄅ" />
      </Border>
      <Grid x:Name="Badge" Width="40" Height="40" Margin="0,0,-8,-8" HorizontalAlignment="Right" VerticalAlignment="Bottom" Visibility="Collapsed">
        <Ellipse x:Name="BadgeFill" Stroke="{ThemeResource ApplicationPageBackgroundThemeBrush}" StrokeThickness="3" />
        <FontIcon x:Name="BadgeGlyph" FontSize="16" Foreground="White" />
      </Grid>
    </Grid>
    <StackPanel Grid.Column="1" Padding="0,26,32,26" VerticalAlignment="Center" Spacing="14">
      <TextBlock x:Name="Heading" FontSize="28" FontWeight="SemiLight" TextWrapping="Wrap" />
      <TextBlock x:Name="Body" Style="{StaticResource Secondary}" />
      <StackPanel x:Name="Steps" Spacing="6" />
      <ProgressBar x:Name="Progress" IsIndeterminate="True" />
      <StackPanel x:Name="Shortcut" Orientation="Horizontal" Spacing="4">
        <TextBlock VerticalAlignment="Center" Style="{StaticResource Caption}" Text="按" />
        <Border Style="{StaticResource Keycap}"><TextBlock FontSize="12" HorizontalAlignment="Center" Text="Win" /></Border>
        <TextBlock VerticalAlignment="Center" Style="{StaticResource Caption}" Text="+" />
        <Border Style="{StaticResource Keycap}"><TextBlock FontSize="12" HorizontalAlignment="Center" Text="Space" /></Border>
        <TextBlock VerticalAlignment="Center" Style="{StaticResource Caption}" Text="切換到 Project Key" />
      </StackPanel>
      <!-- After installing, the newest 選字模型 is downloaded, as the welcome window does. -->
      <Grid x:Name="ModelsRow" ColumnSpacing="12">
        <Grid.ColumnDefinitions>
          <ColumnDefinition Width="*" />
          <ColumnDefinition Width="Auto" />
        </Grid.ColumnDefinitions>
        <TextBlock VerticalAlignment="Center" Text="選字模型" />
        <ContentControl x:Name="Models" Grid.Column="1" VerticalAlignment="Center" />
      </Grid>
      <TextBlock x:Name="Note" Style="{StaticResource Caption}" TextWrapping="Wrap" />
      <Grid x:Name="Warning" ColumnSpacing="10">
        <Grid.ColumnDefinitions>
          <ColumnDefinition Width="Auto" />
          <ColumnDefinition Width="*" />
        </Grid.ColumnDefinitions>
        <FontIcon Glyph="&#xE7BA;" Foreground="#FFB900" VerticalAlignment="Top" Margin="0,2,0,0" />
        <TextBlock x:Name="WarningText" Grid.Column="1" TextWrapping="Wrap" />
      </Grid>
      <StackPanel x:Name="Details" Spacing="4">
        <HyperlinkButton x:Name="DetailsToggle" Padding="0" Content="詳細資料" />
        <ScrollViewer x:Name="DetailsScroll" MaxHeight="120" Visibility="Collapsed">
          <TextBlock x:Name="DetailsText" FontFamily="Consolas" FontSize="12" IsTextSelectionEnabled="True" TextWrapping="Wrap" />
        </ScrollViewer>
      </StackPanel>
    </StackPanel>
  </Grid>
  <Grid Padding="24,17" Background="{ThemeResource SystemControlBackgroundChromeMediumLowBrush}">
    <Button x:Name="LeftButton" MinWidth="104" HorizontalAlignment="Left" />
    <StackPanel HorizontalAlignment="Right" Orientation="Horizontal" Spacing="10">
      <Button x:Name="SecondButton" MinWidth="104" />
      <Button x:Name="MainButton" MinWidth="104" Style="{StaticResource Accent}" />
    </StackPanel>
  </Grid>
</StackPanel>)";

std::wstring VersionText(const Version& version) {
  return L"v" + std::to_wstring(version[0]) + L"." + std::to_wstring(version[1]) + L"." + std::to_wstring(version[2]);
}

class SetupWindow : public XamlWindow {
 public:
  explicit SetupWindow(std::optional<std::wstring> package)
      : XamlWindow(L"ProjectKeySetup10", kMarkup, 660), package_(std::move(package)), installed_(InstallFolder()) {
    SetTitle(L"Project Key 安裝程式");
    // Closing would leave the script running unseen, with its result unreported.
    canClose = [this] { return !busy_; };
    Find<Button>(L"LeftButton").Click([this](auto&&, auto&&) { if (onLeft_) onLeft_(); });
    Find<Button>(L"SecondButton").Click([this](auto&&, auto&&) { if (onSecond_) onSecond_(); });
    Find<Button>(L"MainButton").Click([this](auto&&, auto&&) { if (onMain_) onMain_(); });
    Find<HyperlinkButton>(L"DetailsToggle").Click([this](auto&&, auto&&) {
      auto scroll = Find<ScrollViewer>(L"DetailsScroll");
      scroll.Visibility(scroll.Visibility() == Visibility::Visible ? Visibility::Collapsed : Visibility::Visible);
    });
    // Apps & Features has already asked whether to remove it.
    if (!package_) Remove();
    else Start();
  }

 private:
  struct Choice {
    std::wstring label;
    std::function<void()> run;
  };

  void Start() {
    // An x64 setup also runs on ARM64, emulated, but would install a text service ARM64 apps cannot load.
    USHORT process = 0, native = 0;
#ifdef _M_ARM64
    constexpr USHORT kBuilt = IMAGE_FILE_MACHINE_ARM64;
#else
    constexpr USHORT kBuilt = IMAGE_FILE_MACHINE_AMD64;
#endif
    if (IsWow64Process2(GetCurrentProcess(), &process, &native) && native != kBuilt) {
      Problem(L"無法安裝", std::wstring(L"這台電腦需要 ") + (native == IMAGE_FILE_MACHINE_ARM64 ? L"ARM64" : L"x64") + L" 版的安裝程式。", L"", nullptr);
      return;
    }
    std::optional<Version> installed = VersionOf(installed_ / L"ProjectKey.dll");
    Version offered = VersionOf(fs::path(*package_) / L"ProjectKey.dll").value_or(Version{});
    if (!installed) {
      Page(L"安裝 Project Key", L"用注音或拼音輸入整句話，依上下文選字。", {L"安裝", [this] { Install(std::nullopt); }}, Choice{L"取消", [this] { Close(); }});
      ShowNote(L"安裝需要系統管理員權限。");
    } else if (*installed < offered) {
      Page(L"更新 Project Key", L"目前版本 " + VersionText(*installed), {L"更新到 " + VersionText(offered), [this, offered] { Install(offered); }},
           Choice{L"取消", [this] { Close(); }});
      ShowNote(L"安裝需要系統管理員權限。");
    } else {
      Page(L"已安裝 Project Key", L"目前版本 " + VersionText(*installed), {L"重新安裝", [this] { Install(std::nullopt); }},
           Choice{L"取消", [this] { Close(); }}, Choice{L"移除", [this] { ConfirmRemove(); }});
    }
  }

  // update: the version an update brings, which the finished page shows.
  fire_and_forget Install(std::optional<Version> update) {
    Busy(update ? L"正在更新 Project Key" : L"正在安裝 Project Key", update ? L"更新中…" : L"安裝中…", {L"註冊輸入法", L"加入鍵盤清單"});
    fs::path package(*package_), zip = package / L"package.zip", script = installed_ / L"install.ps1";
    if (!fs::exists(script)) script = package / L"install.ps1";
    ScriptResult result;
    if (fs::exists(zip)) {
      apartment_context ui;
      co_await resume_background();
      std::string digest;
      try {
        Sha256 hash;
        std::ifstream in(zip, std::ios::binary);
        std::vector<char> buffer(1 << 20);
        while (in.read(buffer.data(), buffer.size()) || in.gcount()) hash.add(buffer.data(), static_cast<size_t>(in.gcount()));
        if (in.bad()) throw_hresult(E_FAIL);
        digest = "sha256:" + hash.hex();
      } catch (const hresult_error&) {
      }
      co_await ui;
      if (digest.empty()) {
        busy_ = false;
        Problem(L"無法安裝", L"", L"無法讀取 " + zip.wstring(), [this, update] { Install(update); });
        co_return;
      }
      co_await RunScript(script, {L"-Zip", zip.wstring(), L"-Digest", std::wstring(to_hstring(digest)), L"-Setup"}, &result);
    } else {
      co_await RunScript(script, {L"-Source", package.wstring(), L"-Setup"}, &result);
    }
    if (result.code != 0) {
      busy_ = false;
      if (result.code == kDeclined) Problem(L"無法安裝", L"未取得系統管理員權限，電腦沒有任何變更。", L"", [this, update] { Install(update); });
      else Problem(L"無法安裝", L"", result.output, [this, update] { Install(update); });
      co_return;
    }
    ShowSteps(1);
    bool added = IsAdded() || AddKeyboard();
    // This window may have loaded the old text service too; it is about to close.
    std::wstring stale;
    for (size_t start = 0; start < result.output.size();) {
      size_t end = std::min(result.output.find(L'\n', start), result.output.size());
      std::wstring_view line(result.output.data() + start, end - start);
      if (line.starts_with(kStale)) {
        line.remove_prefix(kStale.size());
        while (!line.empty()) {
          size_t comma = std::min(line.find(L", "), line.size());
          std::wstring name(line.substr(0, comma));
          while (!name.empty() && iswspace(name.back())) name.pop_back();
          if (name != L"ProjectKeySettings") stale += (stale.empty() ? L"" : L"、") + name;
          line.remove_prefix(std::min(comma + 2, line.size()));
        }
      }
      start = end + 1;
    }
    busy_ = false;
    const wchar_t* done = update ? L"更新完成" : L"安裝完成";
    if (!added) {
      Page(done, L"", {L"開啟設定", [this] { OpenLanguageSettings(); }}, Choice{L"完成", [this] { Close(); }});
      ShowBadge(L"\xE171", 0xFFB900);  // Important
      Find<TextBlock>(L"WarningText").Text(Tr(kAddFailed));
      Find<Grid>(L"Warning").Visibility(Visibility::Visible);
      co_return;
    }
    if (update) {
      Page(done, L"目前版本 " + VersionText(*update), {L"完成", [this] { Close(); }},
           Choice{L"更新摘要", [this] { OpenInstalled(L" --whats-new"); }});
    } else {
      Page(done, L"Project Key 已加入鍵盤清單。", {L"完成", [this] { Close(); }},
           Choice{L"使用方向設定", [this] { OpenInstalled(L" --welcome-force"); }});
    }
    ShowBadge(L"\xE73E", 0x107C10);  // CheckMark
    if (!update) {
      Find<StackPanel>(L"Shortcut").Visibility(Visibility::Visible);
      Find<Grid>(L"ModelsRow").Visibility(Visibility::Visible);
      CheckForReleases(ModelsRow(*this, Find<ContentControl>(L"Models")), true);
    }
    if (!stale.empty()) ShowNote(L"以下程式重新開啟後才會使用新版：\n" + stale);
  }

  void ConfirmRemove() {
    Page(L"移除 Project Key？", L"將從鍵盤清單移除 Project Key，並刪除程式檔案。", {L"移除", [this] { Remove(); }}, Choice{L"取消", [this] { Close(); }});
    ShowNote(L"設定會保留，重新安裝後沿用。");
  }

  fire_and_forget Remove() {
    Busy(L"正在移除 Project Key", L"移除中…", {});
    // The unpacked release has its own; Apps & Features runs this program from Program Files, beside the installed one.
    fs::path scripts = package_ ? fs::path(*package_) : fs::path(AppFolder()).parent_path().parent_path();
    ScriptResult result;
    co_await RunScript(scripts / L"uninstall.ps1", {L"-Setup"}, &result);
    busy_ = false;
    if (result.code == kDeclined) Problem(L"無法移除", L"未取得系統管理員權限，程式檔案沒有刪除。", L"", [this] { Remove(); });
    else if (result.code != 0) Problem(L"無法移除", L"", result.output, [this] { Remove(); });
    else Page(L"已移除 Project Key", L"", {L"完成", [this] { Close(); }});
  }

  // Resets the page to a heading, a body and up to three buttons; the Show* methods below add the rest.
  void Page(const std::wstring& heading, const std::wstring& body, Choice main, std::optional<Choice> second = std::nullopt,
            std::optional<Choice> left = std::nullopt) {
    Find<TextBlock>(L"Heading").Text(heading);
    auto bodyText = Find<TextBlock>(L"Body");
    bodyText.Text(body);
    bodyText.Visibility(body.empty() ? Visibility::Collapsed : Visibility::Visible);
    Find<StackPanel>(L"Steps").Children().Clear();
    for (const wchar_t* name : {L"Progress", L"Shortcut", L"ModelsRow", L"Note", L"Warning", L"Details", L"Badge"}) {
      root.FindName(name).as<UIElement>().Visibility(Visibility::Collapsed);
    }
    auto button = [](Button target, const std::optional<Choice>& choice, std::function<void()>& action) {
      target.Content(box_value(choice ? choice->label : L""));
      target.Visibility(choice ? Visibility::Visible : Visibility::Collapsed);
      action = choice ? choice->run : nullptr;
    };
    button(Find<Button>(L"MainButton"), main, onMain_);
    Find<Button>(L"MainButton").IsEnabled(main.run != nullptr);
    button(Find<Button>(L"SecondButton"), second, onSecond_);
    button(Find<Button>(L"LeftButton"), left, onLeft_);
  }

  void Busy(const std::wstring& heading, const std::wstring& label, std::vector<std::wstring> steps) {
    busy_ = true;
    Page(heading, L"", {label, nullptr});
    Find<ProgressBar>(L"Progress").Visibility(Visibility::Visible);
    steps_ = std::move(steps);
    ShowSteps(0);
  }

  // Done, in progress, or not yet, as the welcome window marks its steps.
  void ShowSteps(size_t current) {
    auto list = Find<StackPanel>(L"Steps");
    list.Children().Clear();
    for (size_t i = 0; i < steps_.size(); i++) {
      StackPanel row;
      row.Orientation(Orientation::Horizontal);
      row.Spacing(10);
      if (i == current) {
        ProgressRing ring;
        ring.Width(16);
        ring.Height(16);
        ring.IsActive(true);
        row.Children().Append(ring);
      } else {
        FontIcon icon;
        icon.FontSize(16);
        icon.Glyph(i < current ? L"\xEC61" : L"\xECCA");  // CompletedSolid, RadioBtnOff
        icon.Style(StyleNamed(i < current ? L"AccentIcon" : L"QuietIcon"));
        row.Children().Append(icon);
      }
      TextBlock name;
      name.Text(steps_[i]);
      name.FontWeight(i == current ? Windows::UI::Text::FontWeights::SemiBold() : Windows::UI::Text::FontWeights::Normal());
      row.Children().Append(name);
      list.Children().Append(row);
    }
  }

  void ShowNote(const std::wstring& text) {
    auto note = Find<TextBlock>(L"Note");
    note.Text(text);
    note.Visibility(Visibility::Visible);
  }

  void ShowBadge(const wchar_t* glyph, uint32_t rgb) {
    Find<FontIcon>(L"BadgeGlyph").Glyph(glyph);
    Find<Shapes::Ellipse>(L"BadgeFill").Fill(Media::SolidColorBrush(Windows::UI::ColorHelper::FromArgb(
        255, static_cast<uint8_t>(rgb >> 16), static_cast<uint8_t>(rgb >> 8), static_cast<uint8_t>(rgb))));
    Find<Grid>(L"Badge").Visibility(Visibility::Visible);
  }

  // details: what the script printed, under 詳細資料; retry: what 重試 runs again, if anything.
  void Problem(const std::wstring& heading, const std::wstring& body, const std::wstring& details, std::function<void()> retry) {
    if (retry) Page(heading, body, {L"重試", retry}, Choice{L"取消", [this] { Close(); }});
    else Page(heading, body, {L"關閉", [this] { Close(); }});
    ShowBadge(L"\xE711", 0xE81123);  // Cancel
    if (!details.empty()) {
      Find<TextBlock>(L"DetailsText").Text(details);
      Find<StackPanel>(L"Details").Visibility(Visibility::Visible);
    }
  }

  // In its own process: a second window of this one may stay blank once this one closes.
  void OpenInstalled(const wchar_t* option) {
    if (LaunchSettings((installed_ / L"").wstring(), option)) Close();
    else Problem(L"無法開啟", L"", L"", [this, option] { OpenInstalled(option); });
  }

  void OpenLanguageSettings() {
    Open(L"ms-settings:regionlanguage");
    Close();
  }

  std::optional<std::wstring> package_;
  fs::path installed_;  // install.ps1's $Dest
  std::vector<std::wstring> steps_;
  bool busy_ = false;
  std::function<void()> onLeft_, onSecond_, onMain_;
};

}  // namespace

void OpenSetup(std::optional<std::wstring> package) { (new SetupWindow(std::move(package)))->Show(); }

}  // namespace ProjectKey::Settings10
