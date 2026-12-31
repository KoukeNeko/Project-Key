// Two-step welcome window (--welcome: ① 使用方向 → ② 啟用與試打) and independent post-update
// What's New window (--whats-new / --whats-new-auto) for Windows 10 XAML Islands.
#include "App.h"
#include "Releases.h"

#include <msctf.h>
#include <winrt/Windows.Data.Json.h>

#include <algorithm>
#include <fstream>
#include <sstream>

#include "TextService/Globals.h"

namespace ProjectKey::Settings10 {

namespace {

namespace fs = std::filesystem;
using namespace winrt::Windows::Data::Json;
using winrt::Windows::UI::Xaml::Controls::Primitives::ToggleButton;

constexpr wchar_t kTip[] = L"0404:{A11BBC41-85CF-449F-96B0-F1C5DBDB2213}{570A6239-8C24-43D1-A2E9-C7C45C7512DA}";
constexpr wchar_t kLastSeenKey[] = L"LastSeenVersion";
constexpr wchar_t kAutoShowKey[] = L"ShowWhatsNewOnUpdate";

std::wstring CurrentVersionString() {
  fs::path dll = fs::path(AppFolder()).parent_path() / L"ProjectKey.dll";
  auto ver = VersionOf(dll);
  if (!ver) return L"";
  return std::to_wstring((*ver)[0]) + L"." + std::to_wstring((*ver)[1]) + L"." + std::to_wstring((*ver)[2]);
}

std::vector<int> ParseVersionParts(const std::wstring& s) {
  std::wstring v = (!s.empty() && s[0] == L'v') ? s.substr(1) : s;
  std::vector<int> out;
  size_t pos = 0;
  while (pos <= v.size()) {
    size_t dot = v.find(L'.', pos);
    std::wstring part = dot == std::wstring::npos ? v.substr(pos) : v.substr(pos, dot - pos);
    if (part.empty() || !std::all_of(part.begin(), part.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; })) return {};
    out.push_back(std::stoi(part));
    if (dot == std::wstring::npos) break;
    pos = dot + 1;
  }
  return out;
}

bool VersionNewer(const std::wstring& a, const std::wstring& b) {
  auto na = ParseVersionParts(a), nb = ParseVersionParts(b);
  if (na.empty()) return false;
  if (nb.empty()) return true;
  size_t n = std::max(na.size(), nb.size());
  for (size_t i = 0; i < n; ++i) {
    int va = i < na.size() ? na[i] : 0, vb = i < nb.size() ? nb[i] : 0;
    if (va != vb) return va > vb;
  }
  return false;
}

void RecordCurrentVersion() {
  std::wstring cur = CurrentVersionString();
  if (!cur.empty()) WriteText(kLastSeenKey, cur);
}

struct FamilyInfo {
  int first;
  std::vector<const char*> layouts;
};

const std::vector<FamilyInfo>& Families() {
  static const std::vector<FamilyInfo> list = {
      {0, {"大千", "倚天", "許氏", "倚天 26 鍵", "IBM"}},
      {5, {"漢語拼音", "注音二式", "耶魯拼音", "華羅拼音", "通用拼音", "威妥瑪拼音", "國語羅馬字", "拉丁化新文字", "郵政式拼音", "法式拼音", "德式拼音"}},
      {16, {"微軟雙拼", "搜狗雙拼", "小鶴雙拼", "自然碼雙拼", "紫光雙拼", "智能 ABC 雙拼", "拼音加加雙拼", "國標雙拼"}},
  };
  return list;
}

constexpr wchar_t kWelcomeMarkup[] = LR"(
<StackPanel VerticalAlignment="Top" Padding="24,4,24,22" Spacing="16">
  <Grid ColumnSpacing="12">
    <Grid.ColumnDefinitions>
      <ColumnDefinition Width="Auto" />
      <ColumnDefinition Width="*" />
      <ColumnDefinition Width="Auto" />
    </Grid.ColumnDefinitions>
    <Border Width="44" Height="44" CornerRadius="8.8" Background="#14806F">
      <TextBlock Margin="0,2,0,0" HorizontalAlignment="Center" VerticalAlignment="Center" FontFamily="Microsoft JhengHei UI"
                 FontSize="27.2" FontWeight="Bold" Foreground="White" Text="ㄅ" />
    </Border>
    <StackPanel Grid.Column="1" VerticalAlignment="Center" Spacing="2">
      <TextBlock Style="{StaticResource SubtitleTextBlockStyle}" Text="Project Key" />
      <TextBlock x:Name="StepCrumb" Style="{StaticResource Caption}" />
    </StackPanel>
    <ComboBox x:Name="InterfacePicker" Grid.Column="2" VerticalAlignment="Center" />
  </Grid>

  <StackPanel x:Name="Step1Panel" Spacing="12">
    <Grid>
      <TextBlock x:Name="DirHeading" FontWeight="SemiBold" />
      <TextBlock x:Name="DirNote" HorizontalAlignment="Right" VerticalAlignment="Bottom" Style="{StaticResource Caption}" />
    </Grid>
    <Grid ColumnSpacing="8" RowSpacing="8">
      <Grid.ColumnDefinitions>
        <ColumnDefinition Width="*" />
        <ColumnDefinition Width="*" />
      </Grid.ColumnDefinitions>
      <Grid.RowDefinitions>
        <RowDefinition Height="Auto" />
        <RowDefinition Height="Auto" />
      </Grid.RowDefinitions>
      <ToggleButton x:Name="Preset0" Grid.Row="0" Grid.Column="0" HorizontalAlignment="Stretch" HorizontalContentAlignment="Left" Padding="10" />
      <ToggleButton x:Name="Preset1" Grid.Row="0" Grid.Column="1" HorizontalAlignment="Stretch" HorizontalContentAlignment="Left" Padding="10" />
      <ToggleButton x:Name="Preset2" Grid.Row="1" Grid.Column="0" HorizontalAlignment="Stretch" HorizontalContentAlignment="Left" Padding="10" />
      <ToggleButton x:Name="Preset3" Grid.Row="1" Grid.Column="1" HorizontalAlignment="Stretch" HorizontalContentAlignment="Left" Padding="10" />
    </Grid>
    <Grid>
      <TextBlock x:Name="FineHeading" Style="{StaticResource Caption}" FontWeight="SemiBold" />
      <TextBlock x:Name="GuardText" HorizontalAlignment="Right" Style="{StaticResource Error}" />
    </Grid>
    <StackPanel Spacing="8">
      <TextBlock x:Name="LangLabel" />
      <StackPanel Orientation="Horizontal" Spacing="6">
        <ToggleButton x:Name="LangTrad" />
        <ToggleButton x:Name="LangSimp" />
        <ToggleButton x:Name="LangJa" />
        <ComboBox x:Name="JaMode" Visibility="Collapsed" />
      </StackPanel>
    </StackPanel>
    <Grid ColumnSpacing="12" RowSpacing="10">
      <Grid.ColumnDefinitions>
        <ColumnDefinition Width="Auto" />
        <ColumnDefinition Width="*" />
      </Grid.ColumnDefinitions>
      <Grid.RowDefinitions>
        <RowDefinition Height="Auto" />
        <RowDefinition Height="Auto" />
        <RowDefinition Height="Auto" />
      </Grid.RowDefinitions>
      <TextBlock x:Name="MethodLabel" Grid.Row="0" VerticalAlignment="Center" />
      <StackPanel x:Name="MethodControls" Grid.Row="0" Grid.Column="1" Orientation="Horizontal" Spacing="6" HorizontalAlignment="Right">
        <ComboBox x:Name="FamilyCombo" />
        <ComboBox x:Name="LayoutCombo" />
      </StackPanel>

      <TextBlock x:Name="StyleLabel" Grid.Row="1" VerticalAlignment="Center" />
      <StackPanel x:Name="StyleControls" Grid.Row="1" Grid.Column="1" Spacing="4">
        <StackPanel Orientation="Horizontal" Spacing="8" HorizontalAlignment="Right">
          <ToggleButton x:Name="BtnSentence" />
          <ToggleButton x:Name="BtnBoBan" />
          <CheckBox x:Name="ChkDigit" MinWidth="0" Visibility="Collapsed" />
          <CheckBox x:Name="ChkMixed" MinWidth="0" />
        </StackPanel>
        <TextBlock x:Name="StyleSub" Style="{StaticResource Caption}" HorizontalAlignment="Right" TextAlignment="Right" TextWrapping="Wrap" />
      </StackPanel>

      <TextBlock x:Name="SwitchOptLabel" Grid.Row="2" VerticalAlignment="Center" />
      <StackPanel Grid.Row="2" Grid.Column="1" Orientation="Horizontal" Spacing="6" HorizontalAlignment="Right">
        <ComboBox x:Name="SwitchKeyCombo" />
        <ToggleButton x:Name="BtnHoriz" />
        <ToggleButton x:Name="BtnVert" />
      </StackPanel>
    </Grid>
    <Grid Margin="0,4,0,0">
      <HyperlinkButton x:Name="Settings1" Padding="0" />
      <Button x:Name="ApplyNext" HorizontalAlignment="Right" Style="{StaticResource Accent}" />
    </Grid>
  </StackPanel>

  <StackPanel x:Name="Step2Panel" Spacing="16" Visibility="Collapsed">
    <Grid ColumnSpacing="14" RowSpacing="16">
      <Grid.ColumnDefinitions>
        <ColumnDefinition Width="Auto" />
        <ColumnDefinition Width="*" />
        <ColumnDefinition Width="Auto" />
      </Grid.ColumnDefinitions>
      <Grid.RowDefinitions>
        <RowDefinition Height="Auto" />
        <RowDefinition Height="Auto" />
        <RowDefinition Height="Auto" />
        <RowDefinition Height="Auto" />
      </Grid.RowDefinitions>
      <FontIcon x:Name="AddMark" FontSize="20" VerticalAlignment="Center" />
      <StackPanel Grid.Column="1" VerticalAlignment="Center">
        <TextBlock x:Name="AddHeader" />
        <TextBlock x:Name="AddError" Style="{StaticResource Error}" Visibility="Collapsed" />
      </StackPanel>
      <Button x:Name="Add" Grid.Column="2" Style="{StaticResource Accent}" />
      <TextBlock x:Name="Added" Grid.Column="2" VerticalAlignment="Center" Style="{StaticResource Secondary}" />

      <FontIcon x:Name="SwitchMark" Grid.Row="1" FontSize="20" VerticalAlignment="Center" />
      <StackPanel Grid.Row="1" Grid.Column="1" VerticalAlignment="Center">
        <TextBlock x:Name="SwitchHeader" />
        <TextBlock x:Name="SwitchSub" Style="{StaticResource Caption}" />
      </StackPanel>
      <StackPanel x:Name="Shortcut" Grid.Row="1" Grid.Column="2" Orientation="Horizontal" Spacing="4">
        <Border Style="{StaticResource Keycap}"><TextBlock FontSize="12" HorizontalAlignment="Center" Text="Win" /></Border>
        <Border Style="{StaticResource Keycap}"><TextBlock FontSize="12" HorizontalAlignment="Center" Text="Space" /></Border>
      </StackPanel>
      <TextBlock x:Name="InUse" Grid.Row="1" Grid.Column="2" VerticalAlignment="Center" Style="{StaticResource Secondary}" />

      <FontIcon x:Name="TryMark" Grid.Row="2" FontSize="20" VerticalAlignment="Center" />
      <TextBlock x:Name="TryHeader" Grid.Row="2" Grid.Column="1" VerticalAlignment="Center" />
      <StackPanel x:Name="TryArea" Grid.Row="3" Grid.Column="1" Grid.ColumnSpan="2" Spacing="8">
        <StackPanel x:Name="Hints" Orientation="Horizontal" Spacing="12" />
        <TextBox x:Name="Try" Height="76" AcceptsReturn="True" FontSize="15" TextWrapping="Wrap" />
        <TextBlock x:Name="SummaryText" Style="{StaticResource Caption}" />
      </StackPanel>
    </Grid>
    <Grid ColumnSpacing="14">
      <Grid.ColumnDefinitions>
        <ColumnDefinition Width="*" />
        <ColumnDefinition Width="Auto" />
      </Grid.ColumnDefinitions>
      <TextBlock x:Name="ModelsHeader" VerticalAlignment="Center" />
      <ContentControl x:Name="Models" Grid.Column="1" VerticalAlignment="Center" />
    </Grid>
    <Grid>
      <StackPanel Orientation="Horizontal" Spacing="12">
        <Button x:Name="BackBtn" />
        <HyperlinkButton x:Name="Settings" Padding="0" />
      </StackPanel>
      <Button x:Name="Done" HorizontalAlignment="Right" MinWidth="96" />
    </Grid>
  </StackPanel>
</StackPanel>)";

class WelcomeWindow : public XamlWindow {
 public:
  WelcomeWindow() : XamlWindow(L"ProjectKeyWelcome10", kWelcomeMarkup, 580) {
    LoadDirection();
    BindLanguagePicker(*this, Find<ComboBox>(L"InterfacePicker"));
    PopulateStaticCombos();
    Localize([this] {
      SetTitle(L"Project Key");
      Find<TextBlock>(L"DirHeading").Text(Tr("先選一個最接近的使用方向"));
      Find<TextBlock>(L"DirNote").Text(Tr("之後隨時可在設定微調"));
      Find<ToggleButton>(L"Preset0").Content(box_value(L"ㄅ  " + std::wstring(Tr("繁體注音（整句）").c_str()) + L"\n" + Tr("大千鍵盤、上下文選字").c_str()));
      Find<ToggleButton>(L"Preset1").Content(box_value(L"半  " + std::wstring(Tr("傳統注音（ㄅ半）").c_str()) + L"\n" + Tr("打完聲調逐字選字").c_str()));
      Find<ToggleButton>(L"Preset2").Content(box_value(L"拼  " + std::wstring(Tr("拼音／雙拼").c_str()) + L"\n" + Tr("漢語拼音、數字鍵選字").c_str()));
      Find<ToggleButton>(L"Preset3").Content(box_value(L"あ  " + std::wstring(Tr("中・英・日多語").c_str()) + L"\n" + Tr("繁中整句加日文羅馬字").c_str()));
      Find<TextBlock>(L"FineHeading").Text(Tr("微調選項"));
      Find<TextBlock>(L"LangLabel").Text(Tr("輸入語言"));
      Find<ToggleButton>(L"LangTrad").Content(box_value(Tr("繁體中文")));
      Find<ToggleButton>(L"LangSimp").Content(box_value(Tr("簡體中文")));
      Find<ToggleButton>(L"LangJa").Content(box_value(Tr("日文")));
      Find<TextBlock>(L"MethodLabel").Text(Tr("中文輸入方式"));
      Find<ToggleButton>(L"BtnSentence").Content(box_value(Tr("整句選字")));
      Find<ToggleButton>(L"BtnBoBan").Content(box_value(Tr("ㄅ半逐字")));
      Find<CheckBox>(L"ChkDigit").Content(box_value(Tr("數字鍵選字")));
      Find<CheckBox>(L"ChkMixed").Content(box_value(Tr("中英混打")));
      Find<TextBlock>(L"SwitchOptLabel").Text(Tr("切換與候選列"));
      Find<ToggleButton>(L"BtnHoriz").Content(box_value(Tr("橫式")));
      Find<ToggleButton>(L"BtnVert").Content(box_value(Tr("直式")));
      Find<HyperlinkButton>(L"Settings1").Content(box_value(Tr("設定…")));
      Find<Button>(L"ApplyNext").Content(box_value(Tr("套用並繼續")));
      Find<Button>(L"BackBtn").Content(box_value(L"← " + std::wstring(Tr("調整方向").c_str())));
      Find<TextBlock>(L"AddHeader").Text(Tr("加入鍵盤"));
      Find<Button>(L"Add").Content(box_value(Tr("加入")));
      Find<TextBlock>(L"Added").Text(Tr("已加入"));
      Find<TextBlock>(L"SwitchHeader").Text(Tr("切換到 Project Key"));
      Find<TextBlock>(L"SwitchSub").Text(Tr("按快捷鍵或從選單列切換"));
      Find<TextBlock>(L"InUse").Text(Tr("使用中"));
      Find<TextBlock>(L"TryHeader").Text(Tr("試打"));
      Find<TextBlock>(L"ModelsHeader").Text(Tr("選字模型"));
      Find<HyperlinkButton>(L"Settings").Content(box_value(Tr("設定…")));
      if (Find<TextBlock>(L"AddError").Visibility() == Visibility::Visible) Find<TextBlock>(L"AddError").Text(Tr(kAddFailed));
      SyncDirectionUI();
      UpdateCrumb();
    });
    check_hresult(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(profiles_.put())));
    WireEvents();
    poll_.Interval(std::chrono::milliseconds(500));
    poll_.Tick([this](auto&&, auto&&) { Refresh(); });
    poll_.Start();
    SyncDirectionUI();
    UpdateCrumb();
    Refresh();
    CheckForReleases(ModelsRow(*this, Find<ContentControl>(L"Models")), true);
  }

  ~WelcomeWindow() override { RecordCurrentVersion(); }

 private:
  void PopulateStaticCombos() {
    auto add = [](ComboBox c, std::initializer_list<const char*> items) {
      c.Items().Clear();
      for (const char* s : items) c.Items().Append(box_value(Tr(s)));
    };
    add(Find<ComboBox>(L"JaMode"), {"羅馬字", "注音", "JIS かな"});
    add(Find<ComboBox>(L"FamilyCombo"), {"注音", "拼音（Beta）", "雙拼"});
    add(Find<ComboBox>(L"SwitchKeyCombo"), {"單按 Shift 切換", "Caps Lock 切換", "Shift 與 Caps Lock"});
  }

  void LoadDirection() {
    traditional_ = Read(L"TraditionalChinese", 1) != 0;
    simplified_ = Read(L"Simplified", 0) != 0;
    japanese_ = Read(L"Japanese", 0);
    if (!traditional_ && !simplified_ && japanese_ == 0) traditional_ = true;
    layout_ = Read(L"KeyboardLayout", 0);
    boBan_ = Read(L"BoBan", 0) != 0;
    digitPicks_ = Read(L"DigitPicks", 0) != 0;
    mixedInput_ = Read(L"MixedInput", 1) != 0;
    bool shift = Read(L"ShiftToggle", 1) != 0, caps = Read(L"CapsLockToggle", 0) != 0;
    switchMode_ = shift && caps ? 2 : (caps && !shift ? 1 : 0);
    vertical_ = Read(L"Vertical", 0) != 0;
  }

  void SaveDirection() {
    if (!dirty_) return;
    Write(L"TraditionalChinese", traditional_ ? 1 : 0);
    Write(L"Simplified", simplified_ ? 1 : 0);
    Write(L"Japanese", japanese_);
    Write(L"KeyboardLayout", layout_);
    if (simplified_ && !traditional_) Write(L"SimplifiedKeyboardLayout", -1);
    bool isZh = layout_ < 5;
    Write(L"BoBan", isZh && boBan_ ? 1 : 0);
    Write(L"DigitPicks", !isZh && digitPicks_ ? 1 : 0);
    Write(L"MixedInput", mixedInput_ ? 1 : 0);
    Write(L"ShiftToggle", switchMode_ != 1 ? 1 : 0);
    Write(L"CapsLockToggle", switchMode_ != 0 ? 1 : 0);
    Write(L"Vertical", vertical_ ? 1 : 0);
    dirty_ = false;
  }

  int FamilyIndex() const { return layout_ < 5 ? 0 : (layout_ < 16 ? 1 : 2); }

  int MatchPreset() const {
    if (traditional_ && !simplified_ && japanese_ == 0 && layout_ == 0 && !boBan_ && mixedInput_) return 0;
    if (traditional_ && !simplified_ && japanese_ == 0 && layout_ == 0 && boBan_) return 1;
    if (!traditional_ && simplified_ && japanese_ == 0 && layout_ == 5 && !boBan_ && digitPicks_ && mixedInput_) return 2;
    if (traditional_ && !simplified_ && japanese_ == 1 && layout_ == 0 && !boBan_ && mixedInput_) return 3;
    return -1;
  }

  void UpdateCrumb() {
    std::wstring s1 = Tr("使用方向").c_str(), s2 = Tr("啟用與試打").c_str();
    Find<TextBlock>(L"StepCrumb").Text(page_ == 1 ? (L"1 " + s1 + L"  ›  2 " + s2) : (L"✓ " + s1 + L"  ›  2 " + s2));
  }

  void RebuildHints() {
    auto hints = Find<StackPanel>(L"Hints");
    hints.Children().Clear();
    bool hasCh = traditional_ || simplified_, isZh = layout_ < 5;
    std::wstring switchKey = switchMode_ == 1 ? L"Caps Lock" : L"Shift";
    hstring switchLabel = (hasCh && japanese_ > 0) ? Tr("切換 中／英／日") : Tr("切換語言");
    std::vector<std::pair<std::wstring, hstring>> items;
    if (!hasCh && japanese_ > 0) items = {{L"Space", Tr("轉換／選字")}, {L"Enter", Tr("送出")}, {switchKey, switchLabel}};
    else if (isZh && boBan_) items = {{L"↑↓", Tr("選字")}, {L"Space", Tr("翻頁")}, {L"Enter", Tr("送出")}, {switchKey, switchLabel}};
    else if (!isZh && digitPicks_) items = {{L"1–9", Tr("選字")}, {L"Space", Tr("確認詞彙")}, {L"Enter", Tr("送出")}, {switchKey, switchLabel}};
    else if (!isZh) items = {{L"↓", Tr("選字")}, {L"Space", Tr("送出整句")}, {switchKey, switchLabel}};
    else items = {{L"Space", Tr("選字")}, {L"Enter", Tr("送出")}, {switchKey, switchLabel}};

    for (const auto& [k, lbl] : items) {
      StackPanel row;
      row.Orientation(Orientation::Horizontal);
      row.Spacing(6);
      Border cap;
      cap.Style(StyleNamed(L"Keycap"));
      TextBlock kt;
      kt.FontSize(12);
      kt.Text(k);
      cap.Child(kt);
      row.Children().Append(cap);
      TextBlock lt = Text(lbl, StyleNamed(L"Caption"));
      lt.VerticalAlignment(VerticalAlignment::Center);
      row.Children().Append(lt);
      hints.Children().Append(row);
    }

    std::wstring summary;
    auto addLang = [&](const std::wstring& s) {
      if (!summary.empty()) summary += L" + ";
      summary += s;
    };
    if (traditional_) addLang(Tr("繁體中文").c_str());
    if (simplified_) addLang(Tr("簡體中文").c_str());
    if (japanese_ > 0) {
      std::wstring mode = japanese_ == 2 ? Tr("注音").c_str() : (japanese_ == 3 ? L"JIS かな" : Tr("羅馬字").c_str());
      addLang(std::wstring(Tr("日文").c_str()) + L" (" + mode + L")");
    }
    if (hasCh) {
      int fam = FamilyIndex();
      const auto& f = Families()[fam];
      int idx = std::clamp(layout_ - f.first, 0, static_cast<int>(f.layouts.size()) - 1);
      summary += L" · ";
      summary += Tr(f.layouts[idx]).c_str();
      if (isZh) { summary += L" · "; summary += Tr(boBan_ ? "ㄅ半逐字" : "整句選字").c_str(); }
      else if (digitPicks_) { summary += L" · "; summary += Tr("數字鍵選字").c_str(); }
    }
    summary += L" · ";
    summary += Tr(vertical_ ? "直式" : "橫式").c_str();
    Find<TextBlock>(L"SummaryText").Text(summary);
  }

  void SyncDirectionUI() {
    syncing_ = true;
    int p = MatchPreset();
    Find<ToggleButton>(L"Preset0").IsChecked(p == 0);
    Find<ToggleButton>(L"Preset1").IsChecked(p == 1);
    Find<ToggleButton>(L"Preset2").IsChecked(p == 2);
    Find<ToggleButton>(L"Preset3").IsChecked(p == 3);
    Find<ToggleButton>(L"LangTrad").IsChecked(traditional_);
    Find<ToggleButton>(L"LangSimp").IsChecked(simplified_);
    Find<ToggleButton>(L"LangJa").IsChecked(japanese_ > 0);
    auto ja = Find<ComboBox>(L"JaMode");
    ja.Visibility(japanese_ > 0 ? Visibility::Visible : Visibility::Collapsed);
    if (japanese_ > 0) ja.SelectedIndex(std::clamp(japanese_ - 1, 0, 2));

    bool hasCh = traditional_ || simplified_;
    auto chVis = hasCh ? Visibility::Visible : Visibility::Collapsed;
    Find<TextBlock>(L"MethodLabel").Visibility(chVis);
    Find<StackPanel>(L"MethodControls").Visibility(chVis);
    Find<TextBlock>(L"StyleLabel").Visibility(chVis);
    Find<StackPanel>(L"StyleControls").Visibility(chVis);
    if (hasCh) {
      int fam = FamilyIndex();
      Find<ComboBox>(L"FamilyCombo").SelectedIndex(fam);
      auto lc = Find<ComboBox>(L"LayoutCombo");
      lc.Items().Clear();
      for (const char* name : Families()[fam].layouts) lc.Items().Append(box_value(Tr(name)));
      lc.SelectedIndex(std::clamp(layout_ - Families()[fam].first, 0, static_cast<int>(Families()[fam].layouts.size()) - 1));
      bool isZh = fam == 0;
      Find<TextBlock>(L"StyleLabel").Text(Tr(isZh ? "注音手感" : "拼音手感"));
      Find<ToggleButton>(L"BtnSentence").Visibility(isZh ? Visibility::Visible : Visibility::Collapsed);
      Find<ToggleButton>(L"BtnBoBan").Visibility(isZh ? Visibility::Visible : Visibility::Collapsed);
      Find<CheckBox>(L"ChkDigit").Visibility(isZh ? Visibility::Collapsed : Visibility::Visible);
      Find<ToggleButton>(L"BtnSentence").IsChecked(!boBan_);
      Find<ToggleButton>(L"BtnBoBan").IsChecked(boBan_);
      Find<CheckBox>(L"ChkDigit").IsChecked(digitPicks_);
      bool mixedDisabled = isZh && boBan_;
      auto styleSub = Find<TextBlock>(L"StyleSub");
      styleSub.Text(Tr("習慣手動切換中英時，可關閉「中英混打」"));
      styleSub.Visibility(mixedDisabled ? Visibility::Collapsed : Visibility::Visible);
      Find<CheckBox>(L"ChkMixed").IsEnabled(!mixedDisabled);
      Find<CheckBox>(L"ChkMixed").IsChecked(!mixedDisabled && mixedInput_);
    }
    Find<ComboBox>(L"SwitchKeyCombo").SelectedIndex(switchMode_);
    Find<ToggleButton>(L"BtnHoriz").IsChecked(!vertical_);
    Find<ToggleButton>(L"BtnVert").IsChecked(vertical_);
    RebuildHints();
    syncing_ = false;
  }

  void WireEvents() {
    auto bindPreset = [&](const wchar_t* name, int id) {
      Find<ToggleButton>(name).Click([this, id](auto&&, auto&&) {
        if (syncing_) return;
        Find<TextBlock>(L"GuardText").Text(L"");
        if (id == 0) { traditional_ = true; simplified_ = false; japanese_ = 0; layout_ = 0; boBan_ = false; digitPicks_ = false; mixedInput_ = true; }
        else if (id == 1) { traditional_ = true; simplified_ = false; japanese_ = 0; layout_ = 0; boBan_ = true; digitPicks_ = false; mixedInput_ = false; }
        else if (id == 2) { traditional_ = false; simplified_ = true; japanese_ = 0; layout_ = 5; boBan_ = false; digitPicks_ = true; mixedInput_ = true; }
        else if (id == 3) { traditional_ = true; simplified_ = false; japanese_ = 1; layout_ = 0; boBan_ = false; digitPicks_ = false; mixedInput_ = true; }
        dirty_ = true;
        SyncDirectionUI();
      });
    };
    bindPreset(L"Preset0", 0); bindPreset(L"Preset1", 1); bindPreset(L"Preset2", 2); bindPreset(L"Preset3", 3);

    auto onLang = [this](auto&&, auto&&) {
      if (syncing_) return;
      bool t = Find<ToggleButton>(L"LangTrad").IsChecked().Value();
      bool s = Find<ToggleButton>(L"LangSimp").IsChecked().Value();
      bool j = Find<ToggleButton>(L"LangJa").IsChecked().Value();
      if (!t && !s && !j) {
        Find<TextBlock>(L"GuardText").Text(Tr("至少保留一種輸入語言"));
        SyncDirectionUI();
        return;
      }
      Find<TextBlock>(L"GuardText").Text(L"");
      traditional_ = t; simplified_ = s;
      if (j && japanese_ == 0) japanese_ = 1;
      if (!j) japanese_ = 0;
      dirty_ = true;
      SyncDirectionUI();
    };
    Find<ToggleButton>(L"LangTrad").Click(onLang);
    Find<ToggleButton>(L"LangSimp").Click(onLang);
    Find<ToggleButton>(L"LangJa").Click(onLang);
    Find<ComboBox>(L"JaMode").SelectionChanged([this](auto&&, auto&&) {
      if (syncing_ || japanese_ == 0) return;
      int i = Find<ComboBox>(L"JaMode").SelectedIndex();
      if (i >= 0) { japanese_ = i + 1; dirty_ = true; SyncDirectionUI(); }
    });
    Find<ComboBox>(L"FamilyCombo").SelectionChanged([this](auto&&, auto&&) {
      if (syncing_) return;
      int fam = Find<ComboBox>(L"FamilyCombo").SelectedIndex();
      if (fam >= 0 && fam < 3) { layout_ = Families()[fam].first; if (fam != 0) boBan_ = false; dirty_ = true; SyncDirectionUI(); }
    });
    Find<ComboBox>(L"LayoutCombo").SelectionChanged([this](auto&&, auto&&) {
      if (syncing_) return;
      int i = Find<ComboBox>(L"LayoutCombo").SelectedIndex();
      if (i >= 0) { layout_ = Families()[FamilyIndex()].first + i; dirty_ = true; SyncDirectionUI(); }
    });
    Find<ToggleButton>(L"BtnSentence").Click([this](auto&&, auto&&) { if (!syncing_) { boBan_ = false; dirty_ = true; SyncDirectionUI(); } });
    Find<ToggleButton>(L"BtnBoBan").Click([this](auto&&, auto&&) { if (!syncing_) { boBan_ = true; dirty_ = true; SyncDirectionUI(); } });
    Find<CheckBox>(L"ChkDigit").Click([this](auto&&, auto&&) { if (!syncing_) { digitPicks_ = Find<CheckBox>(L"ChkDigit").IsChecked().Value(); dirty_ = true; SyncDirectionUI(); } });
    Find<CheckBox>(L"ChkMixed").Click([this](auto&&, auto&&) { if (!syncing_) { mixedInput_ = Find<CheckBox>(L"ChkMixed").IsChecked().Value(); dirty_ = true; SyncDirectionUI(); } });
    Find<ComboBox>(L"SwitchKeyCombo").SelectionChanged([this](auto&&, auto&&) {
      if (syncing_) return;
      int i = Find<ComboBox>(L"SwitchKeyCombo").SelectedIndex();
      if (i >= 0) { switchMode_ = i; dirty_ = true; SyncDirectionUI(); }
    });
    Find<ToggleButton>(L"BtnHoriz").Click([this](auto&&, auto&&) { if (!syncing_) { vertical_ = false; dirty_ = true; SyncDirectionUI(); } });
    Find<ToggleButton>(L"BtnVert").Click([this](auto&&, auto&&) { if (!syncing_) { vertical_ = true; dirty_ = true; SyncDirectionUI(); } });

    Find<Button>(L"ApplyNext").Click([this](auto&&, auto&&) {
      SaveDirection();
      page_ = 2;
      Find<StackPanel>(L"Step1Panel").Visibility(Visibility::Collapsed);
      Find<StackPanel>(L"Step2Panel").Visibility(Visibility::Visible);
      UpdateCrumb();
      RebuildHints();
      if (step_ == 2) Find<TextBox>(L"Try").Focus(FocusState::Programmatic);
    });
    Find<Button>(L"BackBtn").Click([this](auto&&, auto&&) {
      page_ = 1;
      Find<StackPanel>(L"Step2Panel").Visibility(Visibility::Collapsed);
      Find<StackPanel>(L"Step1Panel").Visibility(Visibility::Visible);
      UpdateCrumb();
    });
    Find<Button>(L"Add").Click([this](auto&&, auto&&) {
      if (!AddKeyboard()) {
        auto error = Find<TextBlock>(L"AddError");
        error.Text(Tr(kAddFailed));
        error.Visibility(Visibility::Visible);
      }
      Refresh();
    });
    Find<TextBox>(L"Try").TextChanged([this](auto&&, auto&&) { Refresh(); });
    TypeNatively(Find<TextBox>(L"Try"));
    Find<HyperlinkButton>(L"Settings1").Click([](auto&&, auto&&) { OpenSettings(); });
    Find<HyperlinkButton>(L"Settings").Click([](auto&&, auto&&) { OpenSettings(); });
    Find<Button>(L"Done").Click([this](auto&&, auto&&) { Close(); });
  }

  bool IsInUse() {
    TF_INPUTPROCESSORPROFILE profile{};
    return SUCCEEDED(profiles_->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD, &profile)) && profile.clsid == kClsid;
  }

  void Refresh() {
    if (closed()) { poll_.Stop(); return; }
    bool added = IsAdded(), tried = !Find<TextBox>(L"Try").Text().empty();
    int now = !added ? 0 : !tried && !IsInUse() ? 1 : !tried ? 2 : 3;
    if (now == step_) return;
    step_ = now;
    auto visible = [](bool shown) { return shown ? Visibility::Visible : Visibility::Collapsed; };
    Find<Button>(L"Add").Visibility(visible(step_ == 0));
    Find<TextBlock>(L"Added").Visibility(visible(step_ > 0));
    Find<StackPanel>(L"Shortcut").Visibility(visible(step_ <= 1));
    Find<TextBlock>(L"InUse").Visibility(visible(step_ > 1));
    Find<TextBlock>(L"SwitchHeader").Opacity(step_ >= 1 ? 1 : 0.5);
    Mark(Find<FontIcon>(L"AddMark"), 0);
    Mark(Find<FontIcon>(L"SwitchMark"), 1);
    Mark(Find<FontIcon>(L"TryMark"), 2);
    auto tryBox = Find<TextBox>(L"Try");
    Find<StackPanel>(L"TryArea").Opacity(step_ >= 2 ? 1 : (step_ == 1 ? 0.8 : 0.5));
    tryBox.IsEnabled(step_ >= 1);
    Find<Button>(L"Done").Content(box_value(Tr(step_ >= 2 ? "完成" : "稍後再試")));
    Find<Button>(L"Done").Style(step_ >= 2 ? StyleNamed(L"Accent") : nullptr);
    if (step_ == 2 && page_ == 2) tryBox.Focus(FocusState::Programmatic);
  }

  void Mark(FontIcon icon, int row) {
    icon.Glyph(step_ > row ? L"\xEC61" : step_ == row ? L"\xECCB" : L"\xECCA");
    icon.Style(StyleNamed(step_ > row ? L"SuccessIcon" : step_ == row ? L"AccentIcon" : L"QuietIcon"));
  }

  com_ptr<ITfInputProcessorProfileMgr> profiles_;
  DispatcherTimer poll_;
  int step_ = -1;
  int page_ = 1;
  bool syncing_ = false, dirty_ = false;
  bool traditional_ = true, simplified_ = false, boBan_ = false, digitPicks_ = false, mixedInput_ = true, vertical_ = false;
  int japanese_ = 0, layout_ = 0, switchMode_ = 0;
};

constexpr wchar_t kWhatsNewMarkup[] = LR"(
<StackPanel VerticalAlignment="Top" Padding="24,4,24,22" Spacing="14">
  <Grid ColumnSpacing="12">
    <Grid.ColumnDefinitions>
      <ColumnDefinition Width="Auto" />
      <ColumnDefinition Width="*" />
    </Grid.ColumnDefinitions>
    <Border Width="44" Height="44" CornerRadius="8.8" Background="#14806F">
      <TextBlock Margin="0,2,0,0" HorizontalAlignment="Center" VerticalAlignment="Center" FontFamily="Microsoft JhengHei UI"
                 FontSize="27.2" FontWeight="Bold" Foreground="White" Text="ㄅ" />
    </Border>
    <StackPanel Grid.Column="1" VerticalAlignment="Center" Spacing="3">
      <StackPanel Orientation="Horizontal" Spacing="8">
        <TextBlock x:Name="Heading" Style="{StaticResource SubtitleTextBlockStyle}" />
        <Border Padding="8,2" VerticalAlignment="Center" CornerRadius="10" Background="{ThemeResource SystemControlBackgroundBaseLowBrush}">
          <TextBlock x:Name="VersionBadge" FontFamily="Consolas" FontSize="12" FontWeight="SemiBold" />
        </Border>
      </StackPanel>
      <TextBlock x:Name="SubHeading" Style="{StaticResource Caption}" />
    </StackPanel>
  </Grid>
  <TextBlock x:Name="Summary" Style="{StaticResource Secondary}" TextWrapping="Wrap" />
  <StackPanel x:Name="Highlights" Spacing="10" />
  <StackPanel x:Name="DetailsBox" Spacing="8">
    <HyperlinkButton x:Name="DetailsToggle" Padding="0" />
    <StackPanel x:Name="DetailsDrawer" Spacing="8" Visibility="Collapsed">
      <Grid>
        <StackPanel Orientation="Horizontal" Spacing="6">
          <ToggleButton x:Name="FilterLocal" IsChecked="True" />
          <ToggleButton x:Name="FilterAll" />
        </StackPanel>
        <HyperlinkButton x:Name="GitHubLink" HorizontalAlignment="Right" Padding="0" Visibility="Collapsed" />
      </Grid>
      <ScrollViewer MaxHeight="210" VerticalScrollBarVisibility="Auto">
        <StackPanel x:Name="DetailsList" Spacing="6" Padding="0,0,8,8" />
      </ScrollViewer>
    </StackPanel>
  </StackPanel>
  <Grid Margin="0,4,0,0">
    <StackPanel Orientation="Horizontal" Spacing="12" VerticalAlignment="Center">
      <CheckBox x:Name="AutoShow" MinWidth="0" />
      <HyperlinkButton x:Name="SettingsLink" Padding="0" />
    </StackPanel>
    <Button x:Name="OkBtn" HorizontalAlignment="Right" MinWidth="88" Style="{StaticResource Accent}" />
  </Grid>
</StackPanel>)";

class WhatsNewWindow : public XamlWindow {
 public:
  WhatsNewWindow() : XamlWindow(L"ProjectKeyWhatsNew10", kWhatsNewMarkup, 564) {
    SetTitle(L"Project Key");
    Find<TextBlock>(L"Heading").Text(Tr("已更新至 Project Key"));
    Find<HyperlinkButton>(L"GitHubLink").Content(box_value(Tr("在 GitHub 查看完整發行說明")));
    Find<CheckBox>(L"AutoShow").Content(box_value(Tr("更新後自動顯示")));
    Find<CheckBox>(L"AutoShow").IsChecked(Read(kAutoShowKey, 1) != 0);
    Find<HyperlinkButton>(L"SettingsLink").Content(box_value(Tr("偏好設定…")));
    Find<Button>(L"OkBtn").Content(box_value(Tr("知道了")));

    LoadChangelog();

    Find<HyperlinkButton>(L"DetailsToggle").Click([this](auto&&, auto&&) {
      auto d = Find<StackPanel>(L"DetailsDrawer");
      d.Visibility(d.Visibility() == Visibility::Visible ? Visibility::Collapsed : Visibility::Visible);
    });
    Find<ToggleButton>(L"FilterLocal").Click([this](auto&&, auto&&) {
      localOnly_ = true;
      Find<ToggleButton>(L"FilterLocal").IsChecked(true);
      Find<ToggleButton>(L"FilterAll").IsChecked(false);
      PopulateDetails();
    });
    Find<ToggleButton>(L"FilterAll").Click([this](auto&&, auto&&) {
      localOnly_ = false;
      Find<ToggleButton>(L"FilterLocal").IsChecked(false);
      Find<ToggleButton>(L"FilterAll").IsChecked(true);
      PopulateDetails();
    });
    Find<HyperlinkButton>(L"GitHubLink").Click([this](auto&&, auto&&) {
      if (!url_.empty()) Open(url_);
    });
    Find<HyperlinkButton>(L"SettingsLink").Click([](auto&&, auto&&) { OpenSettings(); });
    Find<Button>(L"OkBtn").Click([this](auto&&, auto&&) { Close(); });
  }

  ~WhatsNewWindow() override {
    Write(kAutoShowKey, Find<CheckBox>(L"AutoShow").IsChecked().Value() ? 1 : 0);
    RecordCurrentVersion();
  }

 private:
  struct Entry { std::wstring title, detail; bool local = true, isFix = false; };
  struct Section { std::wstring title; std::vector<Entry> items; };

  static bool IsIssueLine(const std::wstring& s) {
    size_t a = s.find_first_not_of(L" \t\r\n");
    if (a == std::wstring::npos || s[a] != L'#') return false;
    return std::all_of(s.begin() + a, s.end(), [](wchar_t c) {
      return c == L'#' || c == L' ' || c == L',' || c == L'·' || (c >= L'0' && c <= L'9');
    });
  }

  static bool IsWindowsLocal(const std::wstring& s) {
    for (const wchar_t* tag : {L"macOS｜", L"Windows｜", L"Linux｜", L"iOS｜"}) {
      if (s.rfind(tag, 0) == 0) return std::wstring_view(tag) == L"Windows｜";
    }
    return true;
  }

  static Entry SplitEntry(const std::wstring& raw, bool local, bool isFix) {
    for (const wchar_t* sep : {L" — ", L"：", L": "}) {
      auto pos = raw.find(sep);
      if (pos != std::wstring::npos && pos > 0 && pos < 45) {
        return {raw.substr(0, pos), raw.substr(pos + wcslen(sep)), local, isFix};
      }
    }
    return {raw, L"", local, isFix};
  }

  void LoadChangelog() {
    std::wstring current = CurrentVersionString(), lastSeen = ReadText(kLastSeenKey);
    std::ifstream in(fs::path(AppFolder()) / L"changelog.json", std::ios::binary);
    std::ostringstream buf;
    buf << in.rdbuf();
    std::string bytes = buf.str();
    JsonObject root{nullptr};
    if (bytes.empty() || !JsonObject::TryParse(to_hstring(bytes), root) || !root.HasKey(L"releases")) {
      Find<TextBlock>(L"VersionBadge").Text(current.empty() ? L"" : L"v" + current);
      Find<TextBlock>(L"Summary").Visibility(Visibility::Collapsed);
      Find<StackPanel>(L"Highlights").Children().Append(Text(Tr("本次更新沒有可顯示的摘要。")));
      Find<StackPanel>(L"DetailsBox").Visibility(Visibility::Collapsed);
      return;
    }
    std::vector<JsonObject> included = ReleasesSince(root.GetNamedArray(L"releases"), lastSeen, current);
    if (included.empty()) return;
    ShowHeading(included, lastSeen);
    ShowHighlights(CollectSections(included));
    ShowDetails();
  }

  // The releases since the version last seen, at most five; without one, the current release.
  static std::vector<JsonObject> ReleasesSince(const JsonArray& rels, const std::wstring& lastSeen, const std::wstring& current) {
    std::vector<JsonObject> included;
    const size_t limit = lastSeen.empty() ? 1 : 5;
    for (uint32_t i = 0; i < rels.Size(); ++i) {
      JsonObject r = rels.GetObjectAt(i);
      std::wstring ver = r.GetNamedString(L"version", L"").c_str();
      if (ver.empty()) continue;
      if (!current.empty() && VersionNewer(ver, current)) continue;
      if (!lastSeen.empty() && !VersionNewer(ver, lastSeen)) break;
      included.push_back(r);
      if (included.size() >= limit) break;
    }
    if (included.empty() && rels.Size() > 0) included.push_back(rels.GetObjectAt(0));
    return included;
  }

  void ShowHeading(const std::vector<JsonObject>& included, const std::wstring& lastSeen) {
    JsonObject newest = included.front();
    std::wstring newVer = newest.GetNamedString(L"version", L"").c_str();
    std::wstring fromVer = (!lastSeen.empty() && VersionNewer(newVer, lastSeen)) ? (L"v" + lastSeen) : L"";
    Find<TextBlock>(L"VersionBadge").Text((included.size() > 1 && !fromVer.empty()) ? (fromVer + L" → v" + newVer) : (L"v" + newVer));
    std::wstring sub;
    if (included.size() > 1) sub = Tr("涵蓋 %s 個版本更新", std::to_wstring(included.size())).c_str();
    else if (!fromVer.empty()) sub = Tr("從 %s 升級", fromVer).c_str();
    std::wstring date = newest.GetNamedString(L"date", L"").c_str();
    if (!date.empty()) sub += (sub.empty() ? L"" : L" · ") + date;
    Find<TextBlock>(L"SubHeading").Text(sub);
    Find<TextBlock>(L"SubHeading").Visibility(sub.empty() ? Visibility::Collapsed : Visibility::Visible);

    std::wstring summary = newest.GetNamedString(L"summary", L"").c_str();
    Find<TextBlock>(L"Summary").Text(summary);
    Find<TextBlock>(L"Summary").Visibility(summary.empty() ? Visibility::Collapsed : Visibility::Visible);
    url_ = newest.GetNamedString(L"url", L"").c_str();
    if (url_.rfind(L"https://", 0) == 0) Find<HyperlinkButton>(L"GitHubLink").Visibility(Visibility::Visible);
  }

  // Fills sections_ with every entry, and returns the ones for this platform that lead: features, then fixes.
  std::vector<Entry> CollectSections(const std::vector<JsonObject>& included) {
    std::vector<Entry> features, fixes;
    for (const auto& r : included) {
      std::wstring rv = r.GetNamedString(L"version", L"").c_str();
      if (!r.HasKey(L"sections")) continue;
      JsonArray secs = r.GetNamedArray(L"sections");
      for (uint32_t s = 0; s < secs.Size(); ++s) {
        JsonObject sec = secs.GetObjectAt(s);
        std::wstring title = sec.GetNamedString(L"title", L"").c_str();
        bool isFix = title.find(L"修正") != std::wstring::npos || title.find(L"安全") != std::wstring::npos;
        bool isMaint = title.find(L"維護") != std::wstring::npos || title.find(L"測試") != std::wstring::npos;
        Section outSec{included.size() > 1 ? (L"v" + rv + L" · " + title) : title, {}};
        if (sec.HasKey(L"items")) {
          JsonArray arr = sec.GetNamedArray(L"items");
          for (uint32_t j = 0; j < arr.Size(); ++j) {
            std::wstring raw = arr.GetStringAt(j).c_str();
            if (IsIssueLine(raw)) continue;
            bool isHeadline = raw.find(L" — ") != std::wstring::npos || raw.find(L"：") != std::wstring::npos || raw.find(L"｜") != std::wstring::npos;
            bool local = IsWindowsLocal(raw);
            Entry e = SplitEntry(raw, local, isFix);
            if (isHeadline || outSec.items.empty()) {
              outSec.items.push_back(e);
              if (local && !isMaint && !e.title.empty()) {
                if (!isFix) features.push_back(e); else fixes.push_back(e);
              }
            }
          }
        }
        if (!outSec.items.empty()) sections_.push_back(std::move(outSec));
      }
    }
    features.insert(features.end(), fixes.begin(), fixes.end());
    return features;
  }

  void ShowHighlights(const std::vector<Entry>& entries) {
    auto hl = Find<StackPanel>(L"Highlights");
    for (size_t i = 0; i < entries.size() && i < 3; i++) {
      const Entry& e = entries[i];
      StackPanel item;
      item.Spacing(2);
      TextBlock t;
      t.Text(e.title);
      t.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
      t.TextWrapping(TextWrapping::Wrap);
      item.Children().Append(t);
      if (!e.detail.empty()) {
        TextBlock d = Text(hstring(e.detail), StyleNamed(L"Secondary"));
        d.TextWrapping(TextWrapping::Wrap);
        item.Children().Append(d);
      }
      hl.Children().Append(item);
    }
  }

  void ShowDetails() {
    size_t localCount = 0, totalCount = 0;
    for (const Section& section : sections_) {
      totalCount += section.items.size();
      localCount += std::count_if(section.items.begin(), section.items.end(), [](const Entry& e) { return e.local; });
    }
    if (totalCount == 0) {
      Find<StackPanel>(L"DetailsBox").Visibility(Visibility::Collapsed);
      return;
    }
    std::wstring label = std::wstring(Tr("查看完整修正與改進").c_str()) + L"（" + std::to_wstring(localCount) + L" / " + std::to_wstring(totalCount) + L"）";
    Find<HyperlinkButton>(L"DetailsToggle").Content(box_value(label));
    Find<ToggleButton>(L"FilterLocal").Content(box_value(std::wstring(Tr("共通與本機").c_str()) + L" " + std::to_wstring(localCount)));
    Find<ToggleButton>(L"FilterAll").Content(box_value(std::wstring(Tr("全部平台").c_str()) + L" " + std::to_wstring(totalCount)));
    PopulateDetails();
  }

  void PopulateDetails() {
    auto list = Find<StackPanel>(L"DetailsList");
    list.Children().Clear();
    for (const auto& sec : sections_) {
      std::vector<const Entry*> items;
      for (const auto& e : sec.items) if (!localOnly_ || e.local) items.push_back(&e);
      if (items.empty()) continue;
      TextBlock h;
      h.Text(sec.title);
      h.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
      list.Children().Append(h);
      for (const auto* e : items) {
        TextBlock line = Text(hstring(L"• " + e->title + (e->detail.empty() ? L"" : L"：" + e->detail)), StyleNamed(L"Secondary"));
        line.TextWrapping(TextWrapping::Wrap);
        list.Children().Append(line);
      }
    }
  }

  std::vector<Section> sections_;
  std::wstring url_;
  bool localOnly_ = true;
};

}  // namespace

bool IsAdded() {
  HKEY languages;
  if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\International\\User Profile", 0, KEY_READ, &languages) != ERROR_SUCCESS) return false;
  bool added = false;
  wchar_t language[LOCALE_NAME_MAX_LENGTH];
  for (DWORD i = 0; !added; i++) {
    DWORD length = LOCALE_NAME_MAX_LENGTH;
    if (RegEnumKeyExW(languages, i, language, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
    added = RegGetValueW(languages, language, kTip, RRF_RT_ANY, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
  }
  RegCloseKey(languages);
  return added;
}

bool AddKeyboard() {
  using Install = BOOL(WINAPI*)(LPCWSTR, DWORD);
  HMODULE input = LoadLibraryExW(L"input.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  auto install = input ? reinterpret_cast<Install>(GetProcAddress(input, "InstallLayoutOrTip")) : nullptr;
  bool added = install && install(kTip, 0);
  if (input) FreeLibrary(input);
  return added;
}

bool ShouldShowWhatsNewAuto() {
  if (Read(kAutoShowKey, 1) == 0) return false;
  std::wstring cur = CurrentVersionString();
  if (cur.empty()) return false;
  std::wstring seen = ReadText(kLastSeenKey);
  if (seen.empty()) return true;
  return VersionNewer(cur, seen);
}

void OpenWelcome() {
  if (!XamlWindow::OpenElsewhere(L" --welcome-force")) (new WelcomeWindow)->Show();
}
void OpenWhatsNew() {
  if (!XamlWindow::OpenElsewhere(L" --whats-new")) (new WhatsNewWindow)->Show();
}

}  // namespace ProjectKey::Settings10
