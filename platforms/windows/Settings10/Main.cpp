#include "Main.h"

#include "App.h"

#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Media.Devices.h>

#include <algorithm>
#include <span>
#include <sstream>
#include <utility>

#include "Common/DictationKey.h"
#include "Common/Win.h"
#include "common/LearningFile.h"
#include "common/Settings.h"
#include "common/SettingsSearch.h"

namespace ProjectKey::Settings10 {

namespace fs = std::filesystem;
using Controls::Primitives::ToggleButton;
using Media::Brush;
using Media::SolidColorBrush;
using Shapes::Ellipse;

const std::vector<InputMethod> kInputMethods = {
    {"注音", "鍵盤排列", 0, {"大千", "倚天", "許氏", "倚天 26 鍵", "IBM"}},
    {"拼音（Beta）", "方案", 5,
     {"漢語拼音", "注音二式", "耶魯拼音", "華羅拼音", "通用拼音", "威妥瑪拼音", "國語羅馬字", "拉丁化新文字", "郵政式拼音", "法式拼音", "德式拼音"}},
    {"雙拼", "方案", 16, {"微軟", "搜狗", "國標", "自然碼", "紫光", "智能 ABC", "拼音加加"}},
};

namespace {

constexpr wchar_t kMarkup[] = LR"(
<NavigationView x:Name="Pages" PaneDisplayMode="Auto" OpenPaneLength="280" IsBackButtonVisible="Collapsed"
                ExpandedModeThresholdWidth="640" CompactModeThresholdWidth="640"
                IsPaneToggleButtonVisible="False" IsSettingsVisible="False" AlwaysShowHeader="True"
                Background="{ThemeResource ApplicationPageBackgroundThemeBrush}">
  <NavigationView.Resources>
    <ResourceDictionary>
      <!-- As the Settings app of Windows 10: the pane on acrylic, as SystemControlAcrylicWindowBrush is, the page
           on the page color. -->
      <ResourceDictionary.ThemeDictionaries>
        <ResourceDictionary x:Key="Light">
          <AcrylicBrush x:Key="NavigationViewDefaultPaneBackground" BackgroundSource="HostBackdrop" TintOpacity="0.8"
                        TintColor="{ThemeResource SystemChromeAltHighColor}" FallbackColor="{ThemeResource SystemChromeMediumColor}" />
        </ResourceDictionary>
        <ResourceDictionary x:Key="Dark">
          <AcrylicBrush x:Key="NavigationViewDefaultPaneBackground" BackgroundSource="HostBackdrop" TintOpacity="0.8"
                        TintColor="{ThemeResource SystemChromeAltHighColor}" FallbackColor="{ThemeResource SystemChromeMediumColor}" />
        </ResourceDictionary>
      </ResourceDictionary.ThemeDictionaries>
      <Thickness x:Key="NavigationViewHeaderMargin">24,12,24,4</Thickness>
      <!-- A row of a list (release history, learning records). -->
      <Style x:Key="Card" TargetType="Grid">
        <Setter Property="Background" Value="{ThemeResource SystemControlBackgroundListLowBrush}" />
        <Setter Property="Padding" Value="16,10" />
        <Setter Property="MinHeight" Value="60" />
        <Setter Property="ColumnSpacing" Value="16" />
      </Style>
      <Style x:Key="Panel" TargetType="StackPanel">
        <Setter Property="Background" Value="{ThemeResource SystemControlBackgroundListLowBrush}" />
      </Style>
      <!-- Such a row that opens something. -->
      <Style x:Key="RowButton" TargetType="Button">
        <Setter Property="Background" Value="{ThemeResource SystemControlBackgroundListLowBrush}" />
        <Setter Property="Padding" Value="16,8" />
        <Setter Property="MinHeight" Value="60" />
        <Setter Property="HorizontalAlignment" Value="Stretch" />
        <Setter Property="HorizontalContentAlignment" Value="Stretch" />
      </Style>
      <!-- A bare swatch; the ring BindSwatches draws around it marks the chosen one. -->
      <Style x:Key="Swatch" TargetType="ToggleButton">
        <Setter Property="UseSystemFocusVisuals" Value="True" />
        <Setter Property="Template">
          <Setter.Value>
            <ControlTemplate TargetType="ToggleButton">
              <ContentPresenter Background="Transparent" Content="{TemplateBinding Content}" />
            </ControlTemplate>
          </Setter.Value>
        </Setter>
      </Style>
      <!-- The secondary text's color, which a swatch's local color replaces and ClearValue brings back. -->
      <Style x:Key="QuietStroke" TargetType="Ellipse">
        <Setter Property="Stroke" Value="{ThemeResource SystemControlForegroundBaseMediumBrush}" />
      </Style>
      <!-- Behind a mark of BindWidthMarks, and the mark on it. -->
      <Style x:Key="MarkFill" TargetType="Rectangle">
        <Setter Property="Fill" Value="{ThemeResource SystemControlHighlightAccentBrush}" />
      </Style>
      <Style x:Key="MarkOnFill" TargetType="TextBlock">
        <Setter Property="Foreground" Value="{ThemeResource SystemControlHighlightAltChromeWhiteBrush}" />
        <Setter Property="HorizontalAlignment" Value="Center" />
        <Setter Property="VerticalAlignment" Value="Center" />
        <Setter Property="FontSize" Value="20" />
      </Style>
      <Style x:Key="QuietFill" TargetType="Rectangle">
        <Setter Property="Fill" Value="{ThemeResource SystemControlForegroundBaseMediumBrush}" />
      </Style>
    </ResourceDictionary>
  </NavigationView.Resources>
  <NavigationView.AutoSuggestBox>
    <AutoSuggestBox x:Name="Search" QueryIcon="Find" UpdateTextOnSelect="False">
      <AutoSuggestBox.ItemTemplate>
        <DataTemplate>
          <TextBlock Text="{Binding}" TextWrapping="Wrap" Margin="0,8" />
        </DataTemplate>
      </AutoSuggestBox.ItemTemplate>
    </AutoSuggestBox>
  </NavigationView.AutoSuggestBox>
  <NavigationView.MenuItems>
    <NavigationViewItemHeader x:Name="LanguagesHeader" />
    <NavigationViewItem x:Name="InputsItem" Tag="InputsPage">
      <NavigationViewItem.Icon><FontIcon FontFamily="XamlAutoFontFamily" Glyph="中" /></NavigationViewItem.Icon>
    </NavigationViewItem>
    <NavigationViewItem x:Name="EnglishItem" Tag="EnglishPage">
      <NavigationViewItem.Icon><FontIcon FontFamily="XamlAutoFontFamily" Glyph="Ａ" /></NavigationViewItem.Icon>
    </NavigationViewItem>
    <NavigationViewItem x:Name="JapaneseItem" Tag="JapanesePage">
      <NavigationViewItem.Icon><FontIcon FontFamily="XamlAutoFontFamily" Glyph="あ" /></NavigationViewItem.Icon>
    </NavigationViewItem>
    <NavigationViewItemHeader x:Name="SharedHeader" />
    <NavigationViewItem x:Name="GeneralItem" Tag="GeneralPage">
      <NavigationViewItem.Icon><FontIcon Glyph="&#xE713;" /></NavigationViewItem.Icon>
    </NavigationViewItem>
    <NavigationViewItem x:Name="ModeItem" Tag="ModePage">
      <NavigationViewItem.Icon><FontIcon Glyph="&#xE8C1;" /></NavigationViewItem.Icon>
    </NavigationViewItem>
    <NavigationViewItem x:Name="GamesItem" Tag="GamesPage">
      <NavigationViewItem.Icon><FontIcon Glyph="&#xE7FC;" /></NavigationViewItem.Icon>
    </NavigationViewItem>
    <NavigationViewItem x:Name="VoiceItem" Tag="VoicePage" Visibility="Collapsed">
      <NavigationViewItem.Icon><FontIcon Glyph="&#xE720;" /></NavigationViewItem.Icon>
    </NavigationViewItem>
    <NavigationViewItem x:Name="OcrItem" Tag="OcrPage">
      <NavigationViewItem.Icon><FontIcon Glyph="&#xE8FE;" /></NavigationViewItem.Icon>
    </NavigationViewItem>
    <NavigationViewItem x:Name="ChooseItem" Tag="ChoosePage">
      <NavigationViewItem.Icon><FontIcon Glyph="&#xE8FD;" /></NavigationViewItem.Icon>
    </NavigationViewItem>
    <NavigationViewItem x:Name="WindowItem" Tag="WindowPage">
      <NavigationViewItem.Icon><FontIcon Glyph="&#xE8A9;" /></NavigationViewItem.Icon>
    </NavigationViewItem>
    <NavigationViewItemHeader x:Name="PersonalHeader" />
    <NavigationViewItem x:Name="WordsItem" Tag="WordsPage">
      <NavigationViewItem.Icon><FontIcon Glyph="&#xE82D;" /></NavigationViewItem.Icon>
    </NavigationViewItem>
    <NavigationViewItem x:Name="SnippetsItem" Tag="SnippetsPage">
      <NavigationViewItem.Icon><FontIcon Glyph="&#xE8A5;" /></NavigationViewItem.Icon>
    </NavigationViewItem>
    <NavigationViewItem x:Name="StatsItem" Tag="StatsPage">
      <NavigationViewItem.Icon><FontIcon Glyph="&#xE9D2;" /></NavigationViewItem.Icon>
    </NavigationViewItem>
    <NavigationViewItemHeader x:Name="SystemHeader" />
    <NavigationViewItem x:Name="UpdatesItem" Tag="UpdatesPage">
      <NavigationViewItem.Icon><FontIcon Glyph="&#xE896;" /></NavigationViewItem.Icon>
    </NavigationViewItem>
    <NavigationViewItem x:Name="AboutItem" Tag="AboutPage">
      <NavigationViewItem.Icon><FontIcon Glyph="&#xE946;" /></NavigationViewItem.Icon>
    </NavigationViewItem>
  </NavigationView.MenuItems>
  <ScrollViewer x:Name="PageScroll">
    <Grid x:Name="PageHost" Padding="24,0,24,24" MaxWidth="760" HorizontalAlignment="Left">
      <StackPanel x:Name="InputsPage" Spacing="12" />
      <StackPanel x:Name="EnglishPage" Spacing="12" Visibility="Collapsed" />
      <StackPanel x:Name="JapanesePage" Spacing="12" Visibility="Collapsed" />
      <StackPanel x:Name="GeneralPage" Spacing="12" Visibility="Collapsed" />
      <StackPanel x:Name="ModePage" Spacing="12" Visibility="Collapsed" />
      <StackPanel x:Name="GamesPage" Spacing="12" Visibility="Collapsed" />
      <StackPanel x:Name="VoicePage" Spacing="12" Visibility="Collapsed" />
      <StackPanel x:Name="OcrPage" Spacing="12" Visibility="Collapsed" />
      <StackPanel x:Name="ChoosePage" Spacing="12" Visibility="Collapsed" />
      <StackPanel x:Name="WindowPage" Spacing="12" Visibility="Collapsed" />
      <StackPanel x:Name="WordsPage" Spacing="12" Visibility="Collapsed" />
      <StackPanel x:Name="SnippetsPage" Spacing="12" Visibility="Collapsed" />
      <StackPanel x:Name="StatsPage" Spacing="12" Visibility="Collapsed" />
      <StackPanel x:Name="UpdatesPage" Spacing="12" Visibility="Collapsed" />
      <StackPanel x:Name="AboutPage" Spacing="12" Visibility="Collapsed" />
      <StackPanel x:Name="LicensesPage" Spacing="12" Visibility="Collapsed" />
    </Grid>
  </ScrollViewer>
</NavigationView>)";

// The pane's entries and their names.
constexpr std::pair<const wchar_t*, const char*> kNavigation[] = {
    {L"LanguagesHeader", "語言"}, {L"InputsItem", "中文"},     {L"EnglishItem", "英文"},     {L"JapaneseItem", "日文"},
    {L"SharedHeader", "共用設定"}, {L"GeneralItem", "一般設定"}, {L"ModeItem", "快捷鍵"},     {L"GamesItem", "遊戲模式（Alpha）"},
    {L"VoiceItem", "語音輸入"}, {L"OcrItem", "螢幕取字"},
    {L"ChooseItem", "組字與選字"}, {L"WindowItem", "外觀與顯示"}, {L"PersonalHeader", "個人化"}, {L"WordsItem", "詞庫與學習"},
    {L"SnippetsItem", "文字範本"},
    {L"StatsItem", "打字統計"},   {L"SystemHeader", "系統"},     {L"UpdatesItem", "更新"},     {L"AboutItem", "關於"},
};

// 主題色 (ThemeColor): the presets of Metrics::Colors::ThemeOf in core/engine/common/PanelMetrics.h, after
// 跟隨系統 (7) as in the design, then 自訂 (8), the color picker's CustomThemeColor.
struct ColorChoice {
  const char* name;
  int value, color;
};
constexpr ColorChoice kThemeColors[] = {
    {"跟隨系統", 7, 0},       {"青綠", 0, 0x14806f}, {"藍", 1, 0x1f6fd1}, {"紫", 2, 0x7a4fc9}, {"粉", 3, 0xb8336f},
    {"橘", 4, 0xb35509},      {"綠", 5, 0x2e7d32},   {"石墨", 6, 0x5b6670}, {"自訂", 8, 0},
};
// 切換提示色 (BadgeColor), in Metrics::Colors::BadgeColor's values: 0..6 presets (青綠..石墨), 7 跟隨系統,
// 8 自訂 (CustomBadgeColor), 9 跟隨主題色 (default), 10 白. Without BadgeColorV2, written with it, a stored
// value is in Windows' earlier numbering (CandidateWindow.cpp, BadgeColorRgb).
constexpr ColorChoice kBadgeColors[] = {
    {"跟隨主題色", 9, 0}, {"白", 10, 0xe8ecee}, {"跟隨系統", 7, 0},  {"青綠", 0, 0x14806f}, {"藍", 1, 0x1f6fd1}, {"紫", 2, 0x7a4fc9},
    {"粉", 3, 0xb8336f},  {"橘", 4, 0xb35509},  {"綠", 5, 0x2e7d32}, {"石墨", 6, 0x5b6670}, {"自訂", 8, 0},
};
constexpr int kSystemColor = 7, kCustomColor = 8, kFollowTheme = 9, kWhite = 10, kCustomFallback = 0x14806f;

Windows::UI::Color ColorOf(int rgb) {
  return {255, static_cast<uint8_t>(rgb >> 16), static_cast<uint8_t>(rgb >> 8), static_cast<uint8_t>(rgb)};
}

Brush Spectrum() {
  Media::LinearGradientBrush spectrum;
  spectrum.StartPoint({0, 0});
  spectrum.EndPoint({1, 1});
  constexpr int stops[] = {0xff5f57, 0xfebc2e, 0x28c840, 0x0a84ff, 0xbf5af2};
  for (int i = 0; i < 5; i++) {
    Media::GradientStop stop;
    stop.Color(ColorOf(stops[i]));
    stop.Offset(i / 4.0);
    spectrum.GradientStops().Append(stop);
  }
  return spectrum;
}

// The swatch 主題色 draws, for 跟隨主題色's.
Brush ThemeSwatch() {
  int choice = Read(L"ThemeColor", 0);
  if (choice == kSystemColor) return Spectrum();
  if (choice == kCustomColor) return SolidColorBrush(ColorOf(Read(L"CustomThemeColor", kCustomFallback)));
  auto found = std::find_if(std::begin(kThemeColors), std::end(kThemeColors), [&](const ColorChoice& c) { return c.value == choice; });
  return SolidColorBrush(ColorOf(found != std::end(kThemeColors) ? found->color : kThemeColors[1].color));
}

GridLength Star(double weight = 1) { return GridLengthHelper::FromValueAndType(weight, GridUnitType::Star); }

// The selected item's text shows as it was when chosen; choosing it again shows its translation.
void Reselect(ComboBox box, bool& quiet) {
  int selected = box.SelectedIndex();
  if (selected < 0) return;
  quiet = true;
  box.SelectedIndex(-1);
  box.SelectedIndex(selected);
  quiet = false;
}

}  // namespace

SettingsWindow::SettingsWindow(const wchar_t* editFile) : XamlWindow(kSettingsClass, kMarkup, 940, 708) {
  auto title = Text(L"", StyleNamed(L"Caption"));
  title.Margin({12, 0, 0, 0});
  title.VerticalAlignment(VerticalAlignment::Center);
  Find<Grid>(L"TitleBar").Children().InsertAt(0, title);
  auto pages = Find<NavigationView>(L"Pages");
  // The page's color goes on up to the window's top, beside the pane.
  auto strip = Markup::XamlReader::Load(LR"(<Border xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"
      Margin="280,0,0,0" Background="{ThemeResource ApplicationPageBackgroundThemeBrush}" />)").as<Border>();
  Find<Grid>(L"TitleBar").Children().InsertAt(0, strip);
  // As Windows 10's Settings: a narrow window folds the pane away behind ☰.
  pages.DisplayModeChanged([strip](const NavigationView& sender, const NavigationViewDisplayModeChangedEventArgs& args) {
    bool expanded = args.DisplayMode() == NavigationViewDisplayMode::Expanded;
    sender.IsPaneToggleButtonVisible(!expanded);
    strip.Margin({expanded ? sender.OpenPaneLength() : 0, 0, 0, 0});
  });
  Localize([this, title, pages] {
    title.Text(Tr("Project Key 設定"));
    SetTitle(Tr("Project Key 設定"));
    for (auto [name, source] : kNavigation) {
      auto item = root.FindName(name);
      if (auto header = item.try_as<NavigationViewItemHeader>()) header.Content(box_value(Tr(source)));
      else item.as<NavigationViewItem>().Content(box_value(Tr(source)));
    }
    if (auto show = showSubpage_) show();  // a copy, as it sets itself
    else if (auto selected = pages.SelectedItem().try_as<NavigationViewItem>()) pages.Header(selected.Content());
  });
  // The pane as the Settings app of Windows 10 draws it: rows 48 high where the template fixes 40, and the
  // group names in the normal weight, not semibold. Template parts of the system's NavigationView.
  for (auto [name, source] : kNavigation) {
    root.FindName(name).as<FrameworkElement>().Loaded([](const IInspectable& sender, auto&&) {
      std::function<void(const DependencyObject&)> restyle = [&restyle](const DependencyObject& parent) {
        for (int i = 0; i < Media::VisualTreeHelper::GetChildrenCount(parent); i++) {
          auto child = Media::VisualTreeHelper::GetChild(parent, i);
          if (auto text = child.try_as<TextBlock>()) text.FontWeight(Windows::UI::Text::FontWeights::Normal());
          if (auto grid = child.try_as<Grid>(); grid && (grid.Name() == L"LayoutRoot" || grid.Name() == L"ContentGrid")) grid.Height(48);
          if (auto icon = child.try_as<Viewbox>(); icon && icon.Name() == L"IconBox") icon.Height(16);  // else it grows with the row
          restyle(child);
        }
      };
      restyle(sender.as<DependencyObject>());
    });
  }

  pages.SelectionChanged([this](auto&&, NavigationViewSelectionChangedEventArgs const& args) {
    if (auto item = args.SelectedItem().try_as<NavigationViewItem>()) ShowPage(item);
  });
  // The pane's 關於 leads back from its sub pages too, where it is already selected.
  pages.ItemInvoked([this](NavigationView const& sender, auto&&) {
    if (auto item = sender.SelectedItem().try_as<NavigationViewItem>(); item && showSubpage_) ShowPage(item);
  });

  version_ = [] {
    auto version = VersionOf(fs::path(AppFolder()).parent_path().parent_path() / L"ProjectKey.dll");
    if (!version) return std::wstring();
    return std::to_wstring((*version)[0]) + L"." + std::to_wstring((*version)[1]) + L"." + std::to_wstring((*version)[2]);
  }();
  BuildInputs();
  BuildEnglish();
  BuildJapanese();
  BuildGeneral();
  BuildMode();
  BuildGames();
  BuildVoice();
  BuildOcr();
  BuildWindow();
  BuildChoose();
  BuildWords(editFile);
  BuildSnippets();
  BuildStats();
  BuildUpdates();
  BuildAbout();
  BindAvailability();
  BindSearch();
  pages.SelectedItem(Find<NavigationViewItem>(editFile ? L"WordsItem" : L"InputsItem"));

  activated = [this] { ShowGames(); };  // one may have been played since
  deactivated = [this] { StopKeyRecording(); };
  canClose = [this] {
    StopKeyRecording();
    return true;
  };
}

Style SettingsWindow::Resource(const wchar_t* key) const {
  return Find<NavigationView>(L"Pages").Resources().Lookup(box_value(key)).as<Style>();
}

void SettingsWindow::ShowPage(NavigationViewItem item) {
  StopKeyRecording();
  showSubpage_ = nullptr;
  hstring target = unbox_value<hstring>(item.Tag());
  for (const UIElement& child : Find<Grid>(L"PageHost").Children()) {
    auto page = child.as<StackPanel>();
    page.Visibility(page.Name() == target ? Visibility::Visible : Visibility::Collapsed);
  }
  Find<NavigationView>(L"Pages").Header(item.Content());
  Find<ScrollViewer>(L"PageScroll").ChangeView(nullptr, Windows::Foundation::IReference<double>(0.0), nullptr, true);
  if (target == L"StatsPage") LoadStats();
  if (target == L"SnippetsPage") ReloadSnippets();
}

StackPanel SettingsWindow::BeginPage(const wchar_t* item) {
  page_ = std::find_if(std::begin(kNavigation), std::end(kNavigation), [&](const auto& entry) { return std::wstring_view(entry.first) == item; });
  group_ = "";
  return Find<StackPanel>(unbox_value<hstring>(Find<NavigationViewItem>(item).Tag()).c_str());
}

void SettingsWindow::Group(StackPanel parent, const char* title) {
  TextBlock heading;
  heading.Style(StyleNamed(L"Group"));
  heading.Margin({0, parent.Children().Size() == 0 ? 8.0 : 24.0, 0, 0});
  parent.Children().Append(heading);
  group_ = title;
  Localize([heading, title] { heading.Text(Tr(title)); });
}

Card SettingsWindow::AddCard(Panel parent, const char* header, const char* description, const UIElement& control) {
  Card card;
  card.grid = Grid();
  card.grid.RowSpacing(8);
  for (int i = 0; i < 2; i++) {
    RowDefinition row;
    row.Height(GridLengthHelper::Auto());
    card.grid.RowDefinitions().Append(row);
  }
  card.text = StackPanel();
  card.header = Text(L"");
  card.description = Text(L"", StyleNamed(L"Secondary"));
  card.text.Children().Append(card.header);
  card.text.Children().Append(card.description);
  card.slot = ContentControl();
  card.slot.IsTabStop(false);
  card.slot.HorizontalAlignment(HorizontalAlignment::Left);
  card.slot.Content(control);
  Grid::SetRow(card.slot, 1);
  card.grid.Children().Append(card.text);
  card.grid.Children().Append(card.slot);
  parent.Children().Append(card.grid);
  // A button is read by its own text, which a name would replace.
  bool named = header && (control.try_as<ToggleSwitch>() || control.try_as<ComboBox>() || control.try_as<TextBox>());
  if (header) {
    settings_.push_back({header, Find<NavigationViewItem>(page_->first), card, {header, page_->second, group_, description ? description : ""}});
    if (auto element = control.try_as<FrameworkElement>()) AddOptions(card, {to_string(unbox_value_or<hstring>(element.Tag(), L""))});
  }
  Localize([card, header, description, control, named] {
    if (header) card.header.Text(Tr(header));
    if (named) Automation::AutomationProperties::SetName(control, Tr(header));
    if (description) card.description.Text(Tr(description));
    card.header.Visibility(card.header.Text().empty() ? Visibility::Collapsed : Visibility::Visible);
    card.description.Visibility(card.description.Text().empty() ? Visibility::Collapsed : Visibility::Visible);
  });
  return card;
}

void SettingsWindow::AddOptions(const Card& card, const std::vector<std::string>& options) {
  auto setting = std::find_if(settings_.begin(), settings_.end(), [&](const Setting& each) { return each.card.grid == card.grid; });
  setting->texts.insert(setting->texts.end(), options.begin(), options.end());
}

void SettingsWindow::BindSearch() {
  search_ = Find<AutoSuggestBox>(L"Search");
  Localize([this] {
    search_.PlaceholderText(Tr("搜尋"));
    Automation::AutomationProperties::SetName(search_, Tr("搜尋"));
    ShowFound();
  });
  auto submit = [this] {
    ShowFound();
    if (!found_.empty()) OpenSetting(found_[0].second);
  };
  search_.TextChanged([this](auto&&, auto&&) {
    ShowFound();
    // The list opens by itself for what is typed in the box, not in the control over it (TypeNatively).
    // shortcut: there the arrow keys do not go on to the list; pass them from EditKey if 1809 users ask.
    if (WindowsBuild() < 18362) search_.IsSuggestionListOpen(search_.Items().Size() > 0);
  });
  // The settings its pages have may have changed since. Only the text box's focus: the list's own passes here too.
  search_.GotFocus([this](auto&&, const RoutedEventArgs& args) {
    if (args.OriginalSource().try_as<TextBox>()) ShowFound();
  });
  search_.QuerySubmitted([this, submit](auto&&, const AutoSuggestBoxQuerySubmittedEventArgs& args) {
    if (!args.ChosenSuggestion()) return submit();
    hstring chosen = unbox_value<hstring>(args.ChosenSuggestion());
    for (const auto& [text, setting] : found_) {
      if (text == chosen) return OpenSetting(setting);
    }
  });
  search_.Loaded([this, submit, bound = false](auto&&, auto&&) mutable {
    if (std::exchange(bound, true)) return;
    std::function<void(const DependencyObject&)> bind = [&](const DependencyObject& parent) {
      for (int i = 0; i < Media::VisualTreeHelper::GetChildrenCount(parent); i++) {
        auto child = Media::VisualTreeHelper::GetChild(parent, i);
        if (auto box = child.try_as<TextBox>()) TypeNatively(box, submit);
        else bind(child);
      }
    };
    bind(search_);
  });
}

void SettingsWindow::ShowFound() {
  found_.clear();
  auto listed = single_threaded_observable_vector<IInspectable>();
  std::string query = to_string(search_.Text());
  // Not those their pages leave out for now: an exact match among them would leave out the near ones.
  std::vector<size_t> shown;
  std::string lines;
  const auto host = Find<Grid>(L"PageHost");
  for (size_t i = 0; i < settings_.size(); i++) {
    const Setting& setting = settings_[i];
    bool offered = setting.item.Visibility() == Visibility::Visible;
    for (FrameworkElement at = setting.card.grid; offered && at && at.Parent() != host; at = at.Parent().try_as<FrameworkElement>())
      offered = at.Visibility() == Visibility::Visible;
    if (!offered) continue;
    shown.push_back(i);
    lines += SettingLine(setting.texts);
  }
  for (size_t line : FindSettings(query, lines)) {
    const Setting& setting = settings_[shown[line]];
    found_.emplace_back(Tr(setting.title) + L"\n" + unbox_value<hstring>(setting.item.Content()), shown[line]);
    listed.Append(box_value(found_.back().first));
  }
  if (found_.empty() && query.find_first_not_of(' ') != query.npos) listed.Append(box_value(Tr("沒有符合的設定")));
  // The same ones again would flash.
  const auto items = search_.Items();
  bool same = items.Size() == listed.Size();
  for (uint32_t i = 0; same && i < listed.Size(); i++) same = unbox_value<hstring>(items.GetAt(i)) == unbox_value<hstring>(listed.GetAt(i));
  if (!same) search_.ItemsSource(listed);
}

void SettingsWindow::OpenSetting(size_t index) {
  const Setting& setting = settings_[index];
  search_.IsSuggestionListOpen(false);
  Find<NavigationView>(L"Pages").SelectedItem(setting.item);
  if (showSubpage_) ShowPage(setting.item);  // from 關於's own sub page, still selected
  // Once the page is laid out.
  Windows::System::DispatcherQueue::GetForCurrentThread().TryEnqueue(Windows::System::DispatcherQueuePriority::Low, [this, card = setting.card] {
    if (closed()) return;
    card.grid.StartBringIntoView();
    if (auto control = Input::FocusManager::FindFirstFocusableElement(card.grid).try_as<Control>()) control.Focus(FocusState::Keyboard);
    LeaveEdit();
    // A disabled setting takes no focus.
    SolidColorBrush mark(Windows::UI::ViewManagement::UISettings().GetColorValue(Windows::UI::ViewManagement::UIColorType::Accent));
    card.header.Foreground(mark);
    DispatcherTimer timer;
    timer.Interval(std::chrono::milliseconds(1500));
    timer.Tick([card, mark](const IInspectable& sender, auto&&) {
      sender.as<DispatcherTimer>().Stop();
      if (card.header.Foreground() == mark) card.header.ClearValue(TextBlock::ForegroundProperty());  // not one opened again since
    });
    timer.Start();
  });
}

ToggleSwitch SettingsWindow::Toggle() {
  ToggleSwitch toggle;
  Localize([toggle] {
    toggle.OnContent(box_value(Tr("開啟")));
    toggle.OffContent(box_value(Tr("關閉")));
  });
  return toggle;
}

ComboBox SettingsWindow::Combo(std::vector<std::string> items, double minWidth) {
  ComboBox box;
  box.MinWidth(minWidth);
  std::string options;
  for (const std::string& item : items) {
    box.Items().Append(ComboBoxItem());
    options += item + '\t';
  }
  box.Tag(box_value(to_hstring(options)));  // for the search (AddCard)
  Localize([this, box, items] {
    for (uint32_t i = 0; i < items.size(); i++) box.Items().GetAt(i).as<ComboBoxItem>().Content(box_value(Tr(items[i].c_str())));
    Reselect(box, quiet_);
  });
  return box;
}

Button SettingsWindow::TextButton(const char* text) {
  Button button;
  Localize([button, text] { button.Content(box_value(Tr(text))); });
  return button;
}

void SettingsWindow::Bind(ToggleSwitch toggle, const wchar_t* name, bool fallback) {
  toggles_[name] = toggle;
  toggle.IsOn(Read(name, fallback ? 1 : 0) != 0);
  toggle.Toggled([this, toggle, name](auto&&, auto&&) {
    if (!quiet_) Write(name, toggle.IsOn() ? 1 : 0);
  });
  showDefaults_.push_back([toggle, fallback] { toggle.IsOn(fallback); });
  reported_.emplace_back(name, [toggle, name] { return std::wstring(Read(name, toggle.IsOn()) ? L"true" : L"false"); });
}

// A value the list does not have shows as its first item.
void SettingsWindow::Bind(ComboBox box, const wchar_t* name, int fallback, std::vector<int> values) {
  auto indexOf = [box, values](int value) {
    if (values.empty()) return std::clamp(value, 0, static_cast<int>(box.Items().Size()) - 1);
    auto found = std::find(values.begin(), values.end(), value);
    return found == values.end() ? 0 : static_cast<int>(found - values.begin());
  };
  combos_[name] = box;
  box.SelectedIndex(indexOf(Read(name, fallback)));
  box.SelectionChanged([this, box, name, values](auto&&, SelectionChangedEventArgs const& args) {
    int index = box.SelectedIndex();
    if (quiet_ || index < 0) return;
    // The last language stays on.
    if (box == japanese_ && index == 0 && !traditional_.IsOn() && !simplified_.IsOn() && args.RemovedItems().Size() > 0) {
      quiet_ = true;
      box.SelectedItem(args.RemovedItems().GetAt(0));
      quiet_ = false;
      return;
    }
    Write(name, values.empty() ? index : values[index]);
  });
  showDefaults_.push_back([box, indexOf, fallback] { box.SelectedIndex(indexOf(fallback)); });
  reported_.emplace_back(name, [box, name, values] {
    int value = Read(name, values.empty() ? box.SelectedIndex() : values[box.SelectedIndex()]);
    int index = values.empty() ? value : static_cast<int>(std::find(values.begin(), values.end(), value) - values.begin());
    std::wistringstream options{std::wstring(unbox_value<hstring>(box.Tag()))};  // untranslated (Combo)
    std::wstring option;
    for (int i = 0; std::getline(options, option, L'\t'); i++) {
      if (i == index) return option;
    }
    return std::to_wstring(value);
  });
}

// 按鍵's 輸入方式 and the 鍵盤排列 or 方案 under it, which make up KeyboardLayout's one value (#12):
// a method's layouts are the values from its first on. Another method saves its first layout; a
// method with one layout, as 與繁體相同, hides the picker under it.
void SettingsWindow::BindLayout(ComboBox method, ComboBox layout, const wchar_t* name, int fallback, bool sameAsTraditional) {
  static const InputMethod kSame{"與繁體相同", "", -1, {"與繁體相同"}};
  std::vector<const InputMethod*> methods;
  if (sameAsTraditional) methods.push_back(&kSame);
  for (const InputMethod& choice : kInputMethods) methods.push_back(&choice);
  combos_[name] = method;
  auto showing = std::make_shared<bool>(false);
  auto show = [method, layout, methods, showing](int value) {
    size_t chosen = 0;
    for (size_t i = 0; i < methods.size(); i++) {
      if (methods[i]->first <= value) chosen = i;
    }
    const InputMethod& choice = *methods[chosen];
    *showing = true;
    method.SelectedIndex(-1);  // shows the item's text again, translated
    method.SelectedIndex(static_cast<int>(chosen));
    layout.Items().Clear();
    for (const char* name : choice.layouts) layout.Items().Append(box_value(Tr(name)));
    layout.SelectedIndex(std::clamp(value - choice.first, 0, static_cast<int>(choice.layouts.size()) - 1));
    *showing = false;
    Automation::AutomationProperties::SetName(layout, Tr(choice.layoutsTitle));
    layout.Visibility(choice.layouts.size() > 1 ? Visibility::Visible : Visibility::Collapsed);
  };
  for (size_t i = 0; i < methods.size(); i++) method.Items().Append(ComboBoxItem());
  Localize([method, methods, show, name, fallback] {
    for (uint32_t i = 0; i < methods.size(); i++) method.Items().GetAt(i).as<ComboBoxItem>().Content(box_value(Tr(methods[i]->name)));
    show(Read(name, fallback));
  });
  method.SelectionChanged([method, methods, show, showing, name](auto&&, auto&&) {
    if (*showing || method.SelectedIndex() < 0) return;
    int value = methods[method.SelectedIndex()]->first;
    show(value);
    Write(name, value);
  });
  layout.SelectionChanged([method, layout, methods, showing, name](auto&&, auto&&) {
    if (!*showing && layout.SelectedIndex() >= 0) Write(name, methods[method.SelectedIndex()]->first + layout.SelectedIndex());
  });
  showDefaults_.push_back([show, fallback] { show(fallback); });
  reported_.emplace_back(name, [method, layout, methods, name] {
    int value = Read(name, methods[method.SelectedIndex()]->first + layout.SelectedIndex());
    for (const InputMethod* choice : methods) {
      int index = value - choice->first;
      if (index < 0 || index >= static_cast<int>(choice->layouts.size())) continue;
      return std::wstring(to_hstring(choice->layouts[index])) + (choice->name == std::string_view("雙拼") ? L"雙拼" : L"");
    }
    return std::to_wstring(value);
  });
}

// The swatches of 主題色, or with badge 切換提示色's, the chosen one's name under them, and 自訂's color picker.
void SettingsWindow::BindSwatches(StackPanel panel, TextBlock nameText, bool badge) {
  std::span<const ColorChoice> choices = badge ? std::span<const ColorChoice>(kBadgeColors) : std::span<const ColorChoice>(kThemeColors);
  const wchar_t* key = badge ? L"BadgeColor" : L"ThemeColor";
  const wchar_t* customKey = badge ? L"CustomBadgeColor" : L"CustomThemeColor";
  int fallback = badge ? kFollowTheme : 0;
  struct State {
    int current, customColor;
    bool customSet;
    std::vector<std::tuple<ToggleButton, Ellipse, Ellipse>> swatches;
  };
  auto state = std::make_shared<State>();
  int stored = Read(key, -1);
  if (!badge) state->current = Read(key, fallback);
  else if (stored == -1) state->current = fallback;
  else if (Read(L"BadgeColorV2", 0) != 0) state->current = stored;
  else state->current = stored == 0 ? kFollowTheme : stored == 1 ? kWhite : stored <= 8 ? stored - 2 : stored == 9 ? kSystemColor : kCustomColor;
  state->customColor = Read(customKey, kCustomFallback);
  state->customSet = Read(customKey, -1) != -1;  // until then 自訂 is a + that opens the picker

  // A + drawn, whose lines a glyph's baseline would put below the circle's center.
  Grid plus;
  plus.Width(8);
  plus.Height(8);
  for (bool across : {true, false}) {
    Shapes::Rectangle line;
    line.Style(Resource(L"QuietFill"));
    line.Width(across ? 8 : 1.5);
    line.Height(across ? 1.5 : 8);
    line.RadiusX(0.75);
    line.RadiusY(0.75);
    plus.Children().Append(line);
  }
  Ellipse followDot;
  followDot.Width(8);
  followDot.Height(8);

  auto show = [this, state, choices, plus, followDot, nameText, badge] {
    auto found = std::find_if(choices.begin(), choices.end(), [&](const ColorChoice& c) { return c.value == state->current; });
    // A value the list does not have draws as the default, as ThemeOf and BadgeColor do.
    size_t index = found != choices.end() ? found - choices.begin() : badge ? 0 : 1;
    if (badge) {
      Brush theme = ThemeSwatch();
      std::get<2>(state->swatches.front()).Stroke(theme);
      followDot.Fill(theme);
    }
    auto& [customButton, customRing, customFill] = state->swatches.back();
    (void)customButton;
    if (state->customSet) {
      SolidColorBrush color(ColorOf(state->customColor));
      customFill.Fill(color);
      customFill.Stroke(nullptr);
      customRing.Stroke(color);
    } else {
      customFill.ClearValue(Shapes::Shape::FillProperty());
      customFill.ClearValue(Shapes::Shape::StrokeProperty());
      customRing.ClearValue(Shapes::Shape::StrokeProperty());
    }
    plus.Visibility(state->customSet ? Visibility::Collapsed : Visibility::Visible);
    for (size_t i = 0; i < state->swatches.size(); i++) {
      std::get<0>(state->swatches[i]).IsChecked(i == index);
      std::get<1>(state->swatches[i]).Opacity(i == index ? 1 : 0);
    }
    wchar_t hex[8];
    swprintf_s(hex, L"#%06X", state->customColor);
    nameText.Text(state->current == kCustomColor ? Tr("自訂") + L" " + hex : Tr(choices[index].name));
    if (!badge && themeColorChanged_) themeColorChanged_();
  };
  auto choose = [state, show, key, badge](int value) {
    state->current = value;
    Write(key, value);
    if (badge) Write(L"BadgeColorV2", 1);
    show();
  };
  ColorPicker picker;
  picker.IsAlphaEnabled(false);
  picker.Color(ColorOf(state->customColor));
  picker.ColorChanged([this, state, choose, customKey](auto&&, ColorChangedEventArgs const& args) {
    if (quiet_) return;
    auto color = args.NewColor();
    state->customColor = color.R << 16 | color.G << 8 | color.B;
    state->customSet = true;
    Write(customKey, state->customColor);
    choose(kCustomColor);
  });
  Flyout flyout;
  flyout.Content(picker);
  for (const ColorChoice& choice : choices) {
    // Multiples of 8 keep the rings concentric at every scale Windows has (100% to 200%).
    Ellipse ring, fill;
    ring.Style(Resource(L"QuietStroke"));
    fill.Style(Resource(L"QuietStroke"));
    ring.Width(24);
    ring.Height(24);
    ring.StrokeThickness(1.5);
    ring.Opacity(0);
    fill.Width(16);
    fill.Height(16);
    fill.StrokeThickness(1.5);
    if (choice.value == kSystemColor) {
      fill.Fill(Spectrum());  // many colors, for whichever 輔色 Windows has
    } else if (choice.value == kWhite) {
      fill.Fill(SolidColorBrush(ColorOf(choice.color)));
      fill.StrokeThickness(0.75);
    } else if (choice.value != kCustomColor && choice.value != kFollowTheme) {
      SolidColorBrush color(ColorOf(choice.color));
      fill.Fill(color);
      ring.Stroke(color);
    }
    Grid swatch;
    swatch.Width(24);
    swatch.Height(24);
    swatch.Children().Append(ring);
    swatch.Children().Append(fill);
    if (choice.value == kFollowTheme) swatch.Children().Append(followDot);
    if (choice.value == kCustomColor) swatch.Children().Append(plus);
    ToggleButton button;
    button.Style(Resource(L"Swatch"));
    button.Content(swatch);
    int value = choice.value;
    button.Click([state, choose, show, flyout, button, value](auto&&, auto&&) {
      if (value != kCustomColor) return choose(value);
      if (state->customSet) choose(kCustomColor);
      show();  // the click toggled the button itself
      flyout.ShowAt(button);
    });
    panel.Children().Append(button);
    state->swatches.emplace_back(button, ring, fill);
  }
  if (badge) themeColorChanged_ = show;
  Localize([state, choices, show] {
    for (size_t i = 0; i < choices.size(); i++) {
      auto& button = std::get<0>(state->swatches[i]);
      ToolTipService::SetToolTip(button, box_value(Tr(choices[i].name)));
      Automation::AutomationProperties::SetName(button, Tr(choices[i].name));
    }
    show();
  });
  showDefaults_.push_back([state, show, picker, fallback] {
    state->current = fallback;
    state->customColor = kCustomFallback;
    state->customSet = false;
    picker.Color(ColorOf(kCustomFallback));
    show();
  });
}

void SettingsWindow::BuildInputs() {
  StackPanel page = BeginPage(L"InputsItem");
  Group(page, "中文鍵盤");
  auto row = [](std::initializer_list<UIElement> children) {
    StackPanel panel;
    panel.Orientation(Orientation::Horizontal);
    panel.Spacing(8);
    for (const UIElement& child : children) panel.Children().Append(child);
    return panel;
  };
  // A script's 輸入方式 and layout, and its switch.
  auto script = [&](const char* header, const char* methodName, const wchar_t* layoutName, int fallback, bool same, const wchar_t* onName,
                    bool on) {
    ComboBox method, layout;
    method.MinWidth(160);
    layout.MinWidth(160);
    ToggleSwitch toggle = Toggle();
    StackPanel selectors = row({method, layout});
    StackPanel control;
    control.Spacing(8);
    control.Children().Append(toggle);
    control.Children().Append(selectors);
    std::string names;
    for (const InputMethod& choice : kInputMethods) {
      names += std::string(choice.name) + '\t' + choice.layoutsTitle + '\t';
      for (const char* layout : choice.layouts) names += std::string(layout) + '\t';
    }
    control.Tag(box_value(to_hstring(names)));
    Card card = AddCard(page, header, nullptr, control);
    BindLayout(method, layout, layoutName, fallback, same);
    Bind(toggle, onName, on);
    Localize([method, toggle, methodName, header] {
      Automation::AutomationProperties::SetName(method, Tr(methodName));
      Automation::AutomationProperties::SetName(toggle, Tr(header));
    });
    return std::tuple{card, selectors, toggle};
  };
  auto [traditionalCard, traditionalSelectors, traditional] =
      script("繁體中文", "繁體中文輸入方式", L"KeyboardLayout", 0, false, L"TraditionalChinese", true);
  auto [simplifiedCard, simplifiedSelectors, simplified] =
      script("簡體中文", "簡體中文輸入方式", L"SimplifiedKeyboardLayout", -1, true, L"Simplified", false);
  traditional_ = traditional;
  simplified_ = simplified;
  traditionalSelectors_ = traditionalSelectors;
  simplifiedSelectors_ = simplifiedSelectors;
  Localize([card = simplifiedCard] { ToolTipService::SetToolTip(card.grid, box_value(Tr("與繁體中文都開啟時預設輸出簡體，可用選單或快捷鍵切回繁體"))); });

  auto cangjie = Combo({"關閉", "倉頡（最多 5 碼）", "速成（首尾 2 碼）"});
  cards_[L"Cangjie"] = AddCard(page, "倉頡輸入（Beta）", "以倉頡字根輸入中文，啟用後可按 Shift 或 Caps Lock 切換", cangjie);
  Bind(cangjie, L"Cangjie", 0);

  Group(page, "注音");
  auto boBan = Toggle(), omitTones = Toggle();
  cards_[L"BoBan"] = AddCard(page, "ㄅ半模式", "輸入聲調後用方向鍵選字，空白鍵翻頁", boBan);
  cards_[L"OmitTones"] = AddCard(page, "省略聲調", "ㄕㄉㄜ 直接成「是的」；關閉時 ㄞㄋㄧˇ 仍為「愛你」", omitTones);
  Group(page, "拼音與雙拼");
  auto digitPicks = Toggle(), shuangpinKeys = Toggle();
  cards_[L"DigitPicks"] = AddCard(page, "數字鍵選字", "開啟後無法用數字標聲調", digitPicks);
  // Custom limits set in the registry before the picker was are kept.
  std::vector<int> limits = {0, 2, 4, 8, 16, 32};
  int savedLimit = Read(L"CompositionLimit", 0);
  if (savedLimit > 0 && std::find(limits.begin(), limits.end(), savedLimit) == limits.end()) {
    limits.insert(std::upper_bound(limits.begin(), limits.end(), savedLimit), savedLimit);
  }
  std::vector<std::string> limitNames;
  for (int limit : limits) limitNames.push_back(limit == 0 ? "不限" : std::to_string(limit) + " 個音節");
  auto compositionLimit = Combo(limitNames);
  cards_[L"CompositionLimit"] = AddCard(page, "組字音節上限", "超過上限時，自動送出前面的完整詞，保留後面的音節供修改", compositionLimit);
  cards_[L"ShuangpinKeys"] = AddCard(page, "雙拼顯示按鍵", "組字區顯示按下的雙拼鍵，不展開為漢語拼音", shuangpinKeys);
  Bind(digitPicks, L"DigitPicks", false);
  Bind(compositionLimit, L"CompositionLimit", 0, limits);
  Bind(shuangpinKeys, L"ShuangpinKeys");
  Bind(boBan, L"BoBan", false);
  Bind(omitTones, L"OmitTones", false);

  Group(page, "中文共用");
  auto abbreviated = Toggle(), fuzzySounds = Toggle(), mixedInput = Toggle(), zhuyinKeys = Toggle(), cjkSpacing = Toggle();
  cards_[L"Abbreviated"] = AddCard(page, "簡拼", "ㄨㄇ 成「我們」", abbreviated);
  cards_[L"FuzzySounds"] = AddCard(page, "近似音", "ㄓ/ㄗ、ㄣ/ㄥ 等的字也列出", fuzzySounds);
  cards_[L"MixedInput"] = AddCard(page, "中英混打", "中文模式直接輸入英文與中英混合詞，如 USB線、CP值、GitHub。關閉後不自動辨識英文", mixedInput);
  cards_[L"ZhuyinKeys"] = AddCard(page, "注音顯示按鍵", "組字區顯示按下的按鍵，注音列在候選視窗；拼不成注音的按鍵保留為英文", zhuyinKeys);
  cards_[L"CjkSpacing"] = AddCard(page, "中英間加空格", nullptr, cjkSpacing);
  Bind(abbreviated, L"Abbreviated", false);
  Bind(fuzzySounds, L"FuzzySounds", false);
  Bind(mixedInput, L"MixedInput", true);
  Bind(zhuyinKeys, L"ZhuyinKeys", false);
  auto reconversion = Toggle();
  cards_[L"ZhuyinReconversion"] = AddCard(page, "送出後重選注音詞（Shift+Backspace）", nullptr, reconversion);
  Bind(reconversion, L"ZhuyinReconversion", false);
  Bind(cjkSpacing, L"CjkSpacing", false);
}

void SettingsWindow::BuildEnglish() {
  StackPanel page = BeginPage(L"EnglishItem");
  Group(page, "英文設定");
  auto englishMode = Toggle(), capsLockToggle = Toggle(), englishPhraseFirst = Toggle();
  AddCard(page, "啟用", "關閉後，切換語言時會略過英文", englishMode);
  cards_[L"CapsLockToggle"] = AddCard(page, "Caps Lock 切換英文", "切換英文與上次使用的語言。關閉 Shift 切換時可輪流切換所有語言", capsLockToggle);
  cards_[L"EnglishPhraseFirst"] = AddCard(page, "整段英文優先", "開頭可當注音時，「up next」列在「next」前", englishPhraseFirst);
  Bind(englishMode, L"EnglishMode");
  Bind(capsLockToggle, L"CapsLockToggle", false);
  Bind(englishPhraseFirst, L"EnglishPhraseFirst", false);
}

void SettingsWindow::BuildJapanese() {
  StackPanel page = BeginPage(L"JapaneseItem");
  Group(page, "日文設定");
  japanese_ = Combo({"關閉", "羅馬字（shi：し）", "注音（ㄒㄧ：し）", "JIS かな（d：し）"});
  auto japanese = japanese_;
  auto japanesePrivate = Toggle(), japaneseTraditional = Toggle();
  AddCard(page, "日文輸入（Beta）", "以羅馬字、注音或かな輸入日文，模式錯誤時可按 Tab 轉換", japanese);
  cards_[L"JapanesePrivate"] = AddCard(page, "日文隱私模式", "停用日文選字學習、打字統計和再變換", japanesePrivate);
  cards_[L"JapaneseTraditional"] = AddCard(page, "日文傳統變換", "先顯示假名，按空白鍵才轉換漢字", japaneseTraditional);
  Bind(japanese, L"Japanese", 0);
  Bind(japanesePrivate, L"JapanesePrivate", false);
  Bind(japaneseTraditional, L"JapaneseTraditional", false);
}

void SettingsWindow::BuildGeneral() {
  StackPanel page = BeginPage(L"GeneralItem");
  ComboBox interfacePicker;
  interfacePicker.MinWidth(280);
  AddOptions(AddCard(page, "介面語言", "設定、選單和提示的顯示語言，不影響輸入方式。", interfacePicker),
             {std::begin(kLanguageNames), std::end(kLanguageNames)});
  BindLanguagePicker(*this, interfacePicker);
  Group(page, "應用程式");
  auto modePerApp = Toggle(), showModeOnFocus = Toggle();
  cards_[L"ModePerApp"] = AddCard(page, "記住各 App 的輸入狀態", "返回應用程式時，恢復原先的輸入語言、繁簡及全半形狀態", modePerApp);
  cards_[L"ShowModeOnFocus"] = AddCard(page, "聚焦時顯示輸入模式", "切換視窗或點入輸入框時，顯示目前的輸入模式", showModeOnFocus);
  Group(page, "日期");
  auto juche = Toggle();
  AddCard(page, "主體紀元", "今天、今年等日期也列出北韓紀年，如 主體115年", juche);
  Bind(modePerApp, L"ModePerApp", false);
  Bind(showModeOnFocus, L"ShowModeOnFocus", true);
  Bind(juche, L"Juche", false);
}

void SettingsWindow::BuildGames() {
  StackPanel page = BeginPage(L"GamesItem");
  auto gameMode = Toggle();
  AddCard(page, "遊戲模式（Alpha）", "在遊戲中停用輸入法，僅於聊天時恢復。此功能仍在 Alpha 測試階段，部分遊戲可能偵測有誤。", gameMode);
  Bind(gameMode, L"GameMode", false);
  TextBlock chatHint = Text(L"", StyleNamed(L"Secondary"));
  page.Children().Append(chatHint);
  Group(page, "遊戲");
  Button addGame = TextButton("加入遊戲…");
  addGame.Click([this, addGame](auto&&, auto&&) { AddGame(addGame); });
  page.Children().Append(addGame);
  noGames_ = Text(L"", StyleNamed(L"Secondary"));
  page.Children().Append(noGames_);
  games_ = StackPanel();
  games_.Spacing(4);
  page.Children().Append(games_);
  Localize([this, chatHint] {
    chatHint.Text(Tr("按下遊戲的聊天鍵後開始輸入，按 Enter 傳送或按 Esc 取消後結束。單按右 Shift 也可開始或結束輸入。"));
    noGames_.Text(Tr("執行過的遊戲會自動列於此處。若遊戲未自動列出，請按「加入遊戲…」並選擇其執行檔。"));
    shownGames_.reset();
    ShowGames();
  });
  showDefaults_.push_back([this] { ShowGames(); });
}

static void Slide(const Media::TranslateTransform& what, double to, bool animated) {
  animated = animated && winrt::Windows::UI::ViewManagement::UISettings().AnimationsEnabled();
  Media::Animation::DoubleAnimation slide;
  slide.To(to);
  slide.Duration(DurationHelper::FromTimeSpan(std::chrono::milliseconds(animated ? 167 : 0)));
  slide.EnableDependentAnimation(true);
  slide.EasingFunction(Media::Animation::CubicEase());  // out, by default
  Media::Animation::Storyboard::SetTarget(slide, what);
  Media::Animation::Storyboard::SetTargetProperty(slide, L"X");
  Media::Animation::Storyboard storyboard;
  storyboard.Children().Append(slide);
  storyboard.Begin();
}

// 自訂標點寬度: a button for each mark, filled for full-width and on the left half only for half-width, as the mode
// badge draws 全半形. HalfWidthMarks has a bit per mark (kWidthMarks).
void SettingsWindow::BindWidthMarks(StackPanel panel, ComboBox controlPunctuation) {
  const int fallback = Settings::DefaultValue(ProjectKey::Setting::kHalfWidthMarks);
  auto half = std::make_shared<int>(Read(L"HalfWidthMarks", fallback));
  auto parts = std::make_shared<std::vector<std::function<void()>>>();
  auto show = [parts] {
    for (const auto& part : *parts) part();
  };
  // The other marks stay as saved, maybe by another window.
  auto save = [half, show, fallback](int bits, bool toHalf) {
    const int saved = Read(L"HalfWidthMarks", fallback);
    *half = toHalf ? saved | bits : saved & ~bits;
    Write(L"HalfWidthMarks", *half);
    show();
  };
  auto addText = [this, parts](Panel parent, const char* source, const wchar_t* style) {
    TextBlock text;
    text.Style(StyleNamed(style));
    text.TextWrapping(TextWrapping::Wrap);
    parts->push_back([text, source] { text.Text(Tr(source)); });
    parent.Children().Append(text);
    return text;
  };
  const int count = static_cast<int>(std::size(kWidthMarks));
  for (int first : {0, kPunctuationMarks}) {
    const int last = first ? count : kPunctuationMarks, bits = (1 << last) - (1 << first);
    StackPanel line;
    line.Orientation(Orientation::Horizontal);
    line.Spacing(12);
    addText(line, first ? "符號" : "標點", L"Secondary").VerticalAlignment(VerticalAlignment::Center);
    for (bool toHalf : {false, true}) {
      HyperlinkButton all;
      all.Click([save, bits, toHalf](auto&&, auto&&) { save(bits, toHalf); });
      parts->push_back([all, half, bits, first, toHalf] {
        hstring label = Tr(toHalf ? "全部半形" : "全部全形");
        all.Content(box_value(label));
        Automation::AutomationProperties::SetName(all, Tr(first ? "符號" : "標點") + L" " + label);
        all.IsEnabled((*half & bits) != (toHalf ? bits : 0));
      });
      line.Children().Append(all);
    }
    panel.Children().Append(line);
    VariableSizedWrapGrid boxes;
    boxes.Orientation(Orientation::Horizontal);
    boxes.ItemWidth(52);
    boxes.ItemHeight(52);
    if (first) boxes.MaximumRowsOrColumns(6);  // two lines, which the page's width would leave uneven
    for (int i = first; i < last; i++) {
      const auto& mark = kWidthMarks[i];
      for (size_t n = 0; n < std::strlen(mark[1]); n++) {
        const double width = 44;
        Media::TranslateTransform filled, place;
        Media::RectangleGeometry shown;
        shown.Rect({0, 0, static_cast<float>(width), static_cast<float>(width)});
        shown.Transform(filled);
        Shapes::Rectangle fill;
        fill.Style(Resource(L"MarkFill"));
        fill.Clip(shown);
        TextBlock text;
        text.Style(Resource(L"MarkOnFill"));
        text.RenderTransform(place);
        Grid content;
        content.Children().Append(fill);
        content.Children().Append(text);
        Button button;
        button.Width(width);
        button.Height(44);
        button.Padding(ThicknessHelper::FromUniformLength(0));
        button.BorderThickness(ThicknessHelper::FromUniformLength(0));
        button.HorizontalContentAlignment(HorizontalAlignment::Stretch);
        button.VerticalContentAlignment(VerticalAlignment::Stretch);
        button.Content(content);
        auto shade = [fill](const IInspectable& sender, auto&&) {  // the fill covers the button's own shades
          auto button = sender.as<Button>();
          fill.Opacity(!button.IsEnabled() ? 0.4 : button.IsPressed() ? 0.8 : button.IsPointerOver() ? 0.9 : 1);
        };
        button.IsEnabledChanged(shade);
        button.RegisterPropertyChangedCallback(Controls::Primitives::ButtonBase::IsPressedProperty(), shade);
        button.RegisterPropertyChangedCallback(Controls::Primitives::ButtonBase::IsPointerOverProperty(), shade);
        button.HorizontalAlignment(HorizontalAlignment::Left);
        button.VerticalAlignment(VerticalAlignment::Top);
        button.Click([half, save, i](auto&&, auto&&) { save(1 << i, !(*half >> i & 1)); });
        parts->push_back([half, i, n, &mark, width, filled, place, text, button] {
          const bool isHalf = *half >> i & 1;
          text.Text(to_hstring(ProjectKey::WidthMarkCharacter(mark, isHalf, n)));
          Slide(filled, isHalf ? -width / 2 : 0, button.IsLoaded());
          Slide(place, isHalf ? -width / 4 : 0, button.IsLoaded());
          hstring name = Tr(isHalf ? "%s：半形" : "%s：全形", std::wstring(Tr(mark[2])));
          ToolTipService::SetToolTip(button, box_value(name));
          Automation::AutomationProperties::SetName(button, name);
        });
        boxes.Children().Append(button);
      }
    }
    panel.Children().Append(boxes);
  }
  addText(panel, "引號、書名號、頓號和刪節號僅支援全形。", L"Secondary");
  TextBlock control = addText(panel, "標點組合鍵設為 Ctrl 時，在注音模式按 Shift+標點鍵可輸入 < > ? : ! \"，寬度依此處的設定。", L"Secondary");
  parts->push_back([control, controlPunctuation] {
    control.Visibility(controlPunctuation.SelectedIndex() == 1 ? Visibility::Visible : Visibility::Collapsed);
  });
  controlPunctuation.SelectionChanged([show](auto&&, auto&&) { show(); });
  Localize(show);
  showDefaults_.push_back([half, show, fallback] {
    *half = fallback;
    show();
  });
}

void SettingsWindow::BuildMode() {
  StackPanel page = BeginPage(L"ModeItem");
  Group(page, "切換語言");
  auto shiftToggle = Toggle();
  cards_[L"ShiftToggle"] = AddCard(page, "單按 Shift 切換語言", "單按回到上次使用的語言，連按可輪流切換已啟用的語言", shiftToggle);
  auto shiftSide = Combo({"左右皆可", "左 Shift", "右 Shift"});
  cards_[L"ShiftSide"] = AddCard(page, "切換語言的 Shift", nullptr, shiftSide);
  Group(page, "繁簡切換");
  auto simplifiedToggle = Toggle();
  ToggleButton simplifiedKey;
  simplifiedKey.MinWidth(160);
  cards_[L"SimplifiedToggle"] = AddCard(page, "快捷鍵切換繁簡", "繁體中文與簡體中文都啟用時可用", simplifiedToggle);
  cards_[L"SimplifiedKey"] = AddCard(page, "繁簡切換鍵", "點選後按下組合鍵或功能鍵（按 Esc 取消）", simplifiedKey);
  Group(page, "全半形");
  auto fullWidthToggle = Toggle();
  AddCard(page, "Shift+Space 切換全形", "全形模式下，英數字元與符號以全形輸入", fullWidthToggle);
  Group(page, "標點符號");
  auto controlPunctuation = Combo({"Shift", "Ctrl", "微軟注音"});
  AddCard(page, "標點組合鍵", "中文模式下搭配標點鍵輸入中文標點；選 Ctrl 時，注音的 Shift+標點鍵輸入鍵面上的符號；選微軟注音時，直接按符號依全半形模式輸出、Ctrl 組合鍵出全形中文標點", controlPunctuation);
  auto halfWidthPunctuation = Combo({"全形", "半形", "自訂"});
  StackPanel widthMarks;
  cards_[L"HalfWidthPunctuation"] = AddCard(page, "標點寬度", "設定中文模式的標點寬度。選擇「自訂」可逐一設定。", halfWidthPunctuation);
  Card widthMarksCard = cards_[L"HalfWidthMarks"] = AddCard(page, "自訂標點寬度", "選取符號可切換寬度。底色填滿表示全形，僅填滿左半部表示半形。", widthMarks);
  auto backslashKey = Toggle();
  cards_[L"BackslashKey"] = AddCard(page, "\\ 鍵輸入反斜線", nullptr, backslashKey);
  auto symbolKeyboard = Toggle();
  AddCard(page, "鍵盤式符號表", "按 ` 開啟鍵盤式符號表，按 Tab 切換頁面；關閉時顯示清單式符號表", symbolKeyboard);
  Button editSymbols = TextButton("編輯…");
  Button resetSymbols = TextButton("還原預設");
  editSymbols.Click([this, editSymbols](auto&&, auto&&) { OpenSymbolKeyboardFile(editSymbols); });
  resetSymbols.Click([this, resetSymbols](auto&&, auto&&) { ResetSymbolKeyboardFile(resetSymbols); });
  StackPanel symbolButtons;
  symbolButtons.Orientation(Orientation::Horizontal);
  symbolButtons.Spacing(8);
  symbolButtons.Children().Append(editSymbols);
  symbolButtons.Children().Append(resetSymbols);
  cards_[L"SymbolKeyboardEdit"] = AddCard(page, "自訂鍵盤符號表", "編輯各鍵符號或新增分頁，存檔後下次按 ` 生效", symbolButtons);
  Group(page, "表情符號");
  auto emojiList = Toggle();
  ToggleButton emojiKey;
  emojiKey.MinWidth(160);
  Card emojiListCard = AddCard(page, "表情符號表", nullptr, emojiList);
  Card emojiKeyCard = AddCard(page, "表情符號表鍵", "點選後按下組合鍵或功能鍵（按 Esc 取消）", emojiKey);
  Group(page, "跨語言轉換（Tab）");
  auto englishToZhuyin = Toggle(), zhuyinToEnglish = Toggle(), tabSwitchesMode = Toggle();
  cards_[L"EnglishToZhuyin"] = AddCard(page, "英文轉中文或日文", "用英文輸入 ji3，按 Tab 成「我」，開日文時 kitte 成「切手」", englishToZhuyin);
  cards_[L"ZhuyinToEnglish"] = AddCard(page, "中文或日文轉英文", "中文或日文（羅馬字）模式打的 hello 按 Tab 成英文，注音也列入候選", zhuyinToEnglish);
  cards_[L"TabSwitchesMode"] = AddCard(page, "轉換後切換語言", nullptr, tabSwitchesMode);

  Bind(shiftToggle, L"ShiftToggle");
  Bind(shiftSide, L"ShiftSide", 0);
  Bind(simplifiedToggle, L"SimplifiedToggle", false);
  BindHotkey(simplifiedKey, kSimplifiedKeyValue, kSimplifiedModifiersValue, kDefaultSimplifiedVk, kDefaultSimplifiedMods, false);
  Bind(fullWidthToggle, L"FullWidthToggle", false);
  Bind(controlPunctuation, L"ControlPunctuation", 1);
  Bind(halfWidthPunctuation, L"HalfWidthPunctuation", 0);
  auto showWidthMarks = [halfWidthPunctuation, widthMarksCard] { widthMarksCard.Show(halfWidthPunctuation.SelectedIndex() == 2); };
  halfWidthPunctuation.SelectionChanged([showWidthMarks](auto&&, auto&&) { showWidthMarks(); });
  showWidthMarks();
  BindWidthMarks(widthMarks, controlPunctuation);
  Bind(backslashKey, L"BackslashKey", false);
  Bind(symbolKeyboard, L"SymbolKeyboard", false);
  Bind(emojiList, L"EmojiList", false);
  // 表情符號表's description names the key that opens it.
  auto updateEmoji = [emojiList, emojiListCard, emojiKeyCard] {
    emojiKeyCard.Enable(emojiList.IsOn());
    int vk = Read(kEmojiKeyValue, kDefaultEmojiVk);
    if (vk == 0) vk = kDefaultEmojiVk;
    int mods = Read(kEmojiModifiersValue, kDefaultEmojiMods) & kModMask;
    emojiListCard.description.Text(vk == kDefaultEmojiVk && mods == kDefaultEmojiMods ? Tr("按 ~ 開啟。停用此功能時，按 ~ 直接輸入～。")
                                                                                      : Tr("按 %s 開啟。按 ~ 直接輸入～。", FormatHotkey(vk, mods)));
    emojiListCard.description.Visibility(Visibility::Visible);
  };
  emojiList.Toggled([updateEmoji](auto&&, auto&&) { updateEmoji(); });
  BindHotkey(emojiKey, kEmojiKeyValue, kEmojiModifiersValue, kDefaultEmojiVk, kDefaultEmojiMods, false, updateEmoji);
  Localize(updateEmoji);
  Bind(englishToZhuyin, L"EnglishToZhuyin");
  Bind(zhuyinToEnglish, L"ZhuyinToEnglish");
  Bind(tabSwitchesMode, L"TabSwitchesMode");
}

// Listed when build.ps1 built the server with llama.cpp (ADVANCED_MODEL).
void SettingsWindow::BuildVoice() {
#ifdef PROJECTKEY_ADVANCED_MODEL
  Find<NavigationViewItem>(L"VoiceItem").Visibility(Visibility::Visible);
  StackPanel page = BeginPage(L"VoiceItem");
  Group(page, "錄音");
  auto dictation = Toggle();
  ToggleButton dictationKey;
  dictationKey.MinWidth(160);
  ComboBox microphone;
  microphone.MinWidth(280);
  AddCard(page, "語音輸入（Beta）", "按住語音輸入鍵說話，放開後輸入；連按兩下則持續錄音", dictation);
  cards_[L"DictationKey"] = AddCard(page, "語音輸入鍵", "點選後按下單鍵或組合鍵（按 Esc 取消）。啟用語音輸入時，此按鍵專供錄音，不會傳送至應用程式。", dictationKey);
  cards_[L"Microphone"] = AddCard(page, "麥克風", nullptr, microphone);
  Group(page, "辨識模型");
  StackPanel choice;  // hidden as one, as the page's spacing counts each hidden card
  choice.Spacing(12);
  page.Children().Append(choice);
  auto automatic = Toggle();
  AddCard(choice, "依輸入模式自動選擇", "自動選擇時，中文用台灣黑熊，英文與日文用 Qwen3-ASR。", automatic);
  int legacy = std::clamp(Read(L"SpeechModel", 2), 0, 2);
  Bind(automatic, L"AutomaticSpeech", legacy == 2);
  automatic.Toggled([this](auto&&, auto&&) {
    if (!quiet_) SendToServer(Request::kReloadSpeech);
  });
  showDefaults_.push_back([automatic] { automatic.IsOn(true); });
  auto language = [&](const wchar_t* key, const char* label, int fallback) {
    auto box = Combo({"台灣黑熊", "Qwen3-ASR"});
    cards_[key] = AddCard(choice, label, nullptr, box);
    Bind(box, key, legacy == 2 ? fallback : legacy);
    box.SelectionChanged([this, automatic](auto&&, auto&&) {
      if (!quiet_ && !automatic.IsOn()) SendToServer(Request::kReloadSpeech);
    });
    showDefaults_.push_back([box, fallback] { box.SelectedIndex(fallback); });
  };
  language(L"SpeechChinese", "中文", 0);
  language(L"SpeechEnglish", "英文", 1);
  language(L"SpeechJapanese", "日文", 1);
  Card blackBear = AddCard(page, "台灣黑熊 BlackBear-ASR", "OpenFormosa 開發，聽得懂臺灣國語；約 1.5 GB");
  Card qwen = AddCard(page, "Qwen3-ASR 0.6B", "約 1 GB");
  Bind(dictation, L"Dictation", false);
  dictation.Toggled([this](auto&&, auto&&) {
    if (!quiet_) SendToServer(Request::kReloadSpeech);  // which turns dictation on or off
  });
  BindHotkey(dictationKey, kDictationKeyValue, kDictationModifiersValue, kDefaultDictationVk, 0, true);
  // With one downloaded every mode uses it (ResolveSpeechModel), so there is a choice only with both.
  auto showChoice = [choice] {
    bool both = !AddOnVersion(kBlackBear).empty() && !AddOnVersion(kQwen).empty();
    choice.Visibility(both ? Visibility::Visible : Visibility::Collapsed);
  };
  auto blackBearRow = AddOnRow(*this, blackBear.slot, kBlackBear), qwenRow = AddOnRow(*this, qwen.slot, kQwen);
  blackBearRow->shown = qwenRow->shown = showChoice;
  CheckForReleases(blackBearRow);
  CheckForReleases(qwenRow);
  ListMicrophones(microphone, cards_[L"Microphone"]);
  showDefaults_.push_back([microphone] { microphone.SelectedIndex(0); });
#endif
}

void SettingsWindow::BuildOcr() {
  StackPanel page = BeginPage(L"OcrItem");
  Group(page, "螢幕擷取");
  auto ocr = Toggle();
  ToggleButton ocrKey;
  ocrKey.MinWidth(160);
  Button ocrKeyReset = TextButton("重設");
  StackPanel ocrKeyRow;
  ocrKeyRow.Orientation(Orientation::Horizontal);
  ocrKeyRow.Spacing(8);
  ocrKeyRow.Children().Append(ocrKey);
  ocrKeyRow.Children().Append(ocrKeyReset);
  auto action = Combo({"複製到剪貼簿", "複製並輸入至游標處", "僅輸入至游標處"});
  auto keepBreaks = Toggle();
  auto qrCode = Toggle();
  AddCard(page, "啟用螢幕取字（OCR）", "框選螢幕區域辨識文字或 QR Code，放開後自動複製到剪貼簿", ocr);
  cards_[L"OcrKey"] = AddCard(page, "螢幕取字快捷鍵", "點選後按下組合鍵或功能鍵（按 Esc 取消）", ocrKeyRow);
  cards_[L"OcrAction"] = AddCard(page, "辨識後動作", nullptr, action);
  cards_[L"OcrKeepLineBreaks"] = AddCard(page, "保留換行", "辨識多行文字時保留原有換行；仍可在結果通知中單次切換", keepBreaks);
  cards_[L"OcrQrCode"] = AddCard(page, "同時辨識 QR Code", "框選區域內含 QR Code 時自動解碼內容，網址可在通知中開啟", qrCode);
  Group(page, "辨識引擎");
  auto engine = Combo({"系統內建", "本機離線模型"});
  cards_[L"OcrEngine"] = AddCard(page, "辨識引擎", "使用作業系統內建的文字辨識，或切換為下載的本機離線模型", engine);
  Card modelCard = AddCard(page, "本機 OCR 模型", "可選下載，提供跨平台一致的中文、英文與日文辨識；約 25 MB");
  Bind(ocr, L"Ocr", false);
  Bind(action, L"OcrAction", 0);
  Bind(keepBreaks, L"OcrKeepLineBreaks", true);
  Bind(qrCode, L"OcrQrCode", true);
  Bind(engine, L"OcrEngine", 0);
  ocr.Toggled([this](auto&&, auto&&) {
    if (!quiet_) SendToServer(Request::kReloadOcr);
  });
  engine.SelectionChanged([this](auto&&, auto&&) {
    if (!quiet_) SendToServer(Request::kReloadOcr);
  });
  auto resetOcrKey = BindHotkey(ocrKey, kOcrKeyValue, kOcrModifiersValue, kDefaultOcrVk, kDefaultOcrMods, false,
                                [this] {
                                  if (!quiet_) SendToServer(Request::kReloadOcr);
                                },
                                /*allowGlobalKeys=*/true);
  ocrKeyReset.Click([resetOcrKey](auto&&, auto&&) { resetOcrKey(); });
  CheckForReleases(AddOnRow(*this, modelCard.slot, kOcrModel));
}

// 麥克風: 跟隨系統, saved as no value, then the microphones by the name the server opens them by
// (their endpoints' friendly names, core/engine/speech/Microphone.h), and the saved one while it is unplugged.
fire_and_forget SettingsWindow::ListMicrophones(ComboBox picker, Card card) {
  std::wstring saved = ReadText(L"Microphone");
  std::vector<std::wstring> names;
  try {
    using namespace winrt::Windows::Devices::Enumeration;
    auto devices = co_await DeviceInformation::FindAllAsync(winrt::Windows::Media::Devices::MediaDevice::GetAudioCaptureSelector());
    for (const DeviceInformation& device : devices) names.emplace_back(device.Name());
  } catch (const hresult_error&) {
    // 跟隨系統 alone, which still records.
  }
  if (!saved.empty() && std::find(names.begin(), names.end(), saved) == names.end()) names.push_back(saved);
  ComboBoxItem system;
  picker.Items().Append(system);
  AddOptions(card, {"跟隨系統"});
  for (const std::wstring& name : names) {
    picker.Items().Append(box_value(hstring(name)));
    AddOptions(card, {to_string(name)});
  }
  if (search_) ShowFound();  // not while the window is still being built
  // 跟隨系統 when nothing is saved; a saved one is listed.
  picker.SelectedIndex(saved.empty() ? 0 : static_cast<int>(std::find(names.begin(), names.end(), saved) - names.begin()) + 1);
  Localize([this, system, picker] {
    system.Content(box_value(Tr("跟隨系統")));
    Reselect(picker, quiet_);
  });
  picker.SelectionChanged([this, picker, names](auto&&, auto&&) {
    int index = picker.SelectedIndex();
    if (quiet_ || index < 0) return;
    if (index == 0) Forget(L"Microphone");
    else WriteText(L"Microphone", names[index - 1]);
  });
}

void SettingsWindow::BuildWindow() {
  StackPanel page = BeginPage(L"WindowItem");
  Group(page, "顯示與排列");
  auto typingCandidates = Toggle();
  auto vertical = Combo({"橫式", "直式"});
  auto gridColumns = Combo({"6", "7", "8", "9"});
  auto rowWidth = Combo({"自動", "固定"});
  cards_[L"TypingCandidates"] = AddCard(page, "輸入時顯示候選字", "關閉後可按 ↓ 選字，整句預覽仍依下方設定顯示", typingCandidates);
  AddCard(page, "候選字排列", "直式一行一個候選字，↑↓ 選字，→ 展開", vertical);
  AddCard(page, "每列欄數", nullptr, gridColumns);
  cards_[L"RowWidth"] = AddCard(page, "候選列寬度", "自動隨候選字長短排列；固定時每格等寬", rowWidth);
  Group(page, "顏色與效果");
  // Without Windows 11's Mica, 自動, 淺色, 深色 and Acrylic, in Setting::kAppearance's values.
  auto appearance = Combo({"自動", "淺色", "深色", "Acrylic"});
  AddCard(page, "外觀", "Acrylic 透出後方視窗", appearance);
  auto swatches = [](StackPanel& colors, TextBlock& name) {
    colors = StackPanel();
    colors.Orientation(Orientation::Horizontal);
    colors.Spacing(2);
    name = TextBlock();
    StackPanel panel;
    panel.Spacing(2);
    panel.Children().Append(colors);
    panel.Children().Append(name);
    return panel;
  };
  StackPanel themeColors{nullptr}, badgeColors{nullptr};
  TextBlock themeColorName{nullptr}, badgeColorName{nullptr};
  auto names = [](std::span<const ColorChoice> choices) {
    std::vector<std::string> names;
    for (const ColorChoice& choice : choices) names.push_back(choice.name);
    return names;
  };
  AddOptions(AddCard(page, "主題色", nullptr, swatches(themeColors, themeColorName)), names(kThemeColors));
  themeColorName.Style(StyleNamed(L"Caption"));
  auto showModeBadge = Toggle(), showWidthFill = Toggle();
  AddCard(page, "顯示切換提示", "切換語言、全半形或繁簡時，在游標旁顯示目前的模式", showModeBadge);
  cards_[L"BadgeColor"] = AddCard(page, "切換提示色", "切換語言或全形時的浮動提示顏色", swatches(badgeColors, badgeColorName));
  AddOptions(cards_[L"BadgeColor"], names(kBadgeColors));
  badgeColorName.Style(StyleNamed(L"Caption"));
  cards_[L"ShowWidthFill"] = AddCard(page, "顯示全半形底色", "關閉後，浮動提示只顯示語言圖示，仍可切換全半形", showWidthFill);
  Group(page, "整句預覽");
  auto proofPreview = Combo({"永遠", "有可疑字時", "關閉"});
  auto choosingProof = Combo({"永遠", "有可疑字時", "關閉"});
  auto inputWindow = Toggle();
  auto inputWindowScale = Combo({"80%", "100%", "120%", "150%", "175%", "200%"});
  cards_[L"ProofPreview"] = AddCard(page, "輸入時", "候選視窗上方列出整句，標出可疑字", proofPreview);
  cards_[L"ChoosingProof"] = AddCard(page, "選字時", nullptr, choosingProof);
  AddCard(page, "獨立輸入視窗", "整句只顯示在候選視窗，App 內先放一個空白", inputWindow);
  cards_[L"InputWindowScale"] = AddCard(page, "獨立輸入視窗縮放比例", "調整獨立輸入視窗的顯示大小，不影響候選字視窗", inputWindowScale);

  Bind(typingCandidates, L"TypingCandidates", true);
  Bind(vertical, L"Vertical", 0);
  Bind(gridColumns, L"GridColumns", 0);
  Bind(rowWidth, L"RowWidth", 0);
  Bind(appearance, L"Appearance", 5, {5, 4, 0, 1});
  // Mica and Mica Alt, chosen on Windows 11, draw as Acrylic here (Common/Win.h, MaterialOf).
  if (int stored = Read(L"Appearance", 5); stored == 2 || stored == 3) {
    quiet_ = true;
    appearance.SelectedIndex(3);
    quiet_ = false;
  }
  BindSwatches(themeColors, themeColorName, false);
  Bind(showModeBadge, L"ShowModeBadge", true);
  BindSwatches(badgeColors, badgeColorName, true);
  Bind(showWidthFill, L"ShowWidthFill", false);
  Bind(proofPreview, L"ProofPreview", 2);
  Bind(choosingProof, L"ChoosingProof", 2);
  Bind(inputWindow, L"InputWindow", false);
  Bind(inputWindowScale, L"InputWindowScale", 100, {80, 100, 120, 150, 175, 200});
}

void SettingsWindow::BuildChoose() {
  StackPanel page = BeginPage(L"ChooseItem");
  Group(page, "選字行為");
  auto candidatePosition = Combo({"游標後（Windows）", "游標前（macOS）"});
  auto nextDoubtful = Toggle();
  cards_[L"CandidatePosition"] = AddCard(page, "選字起點", "開啟選字時，先選游標前或游標後的詞", candidatePosition);
  cards_[L"NextDoubtful"] = AddCard(page, "選完跳到下一個可疑處", "選字後移到下一個可能選錯的字", nextDoubtful);
  Group(page, "操作方式");
  auto selectionKeys = Combo({"123456789", "asdfghjkl", "asdfgzxcvb", "自訂"});
  TextBox customKeys;
  customKeys.MinWidth(160);
  customKeys.MaxLength(9);
  customKeys.PlaceholderText(L"asdfghjkl");
  auto keypadPicks = Toggle(), wheel = Toggle();
  AddCard(page, "選字鍵", "使用指定按鍵選取候選字。選字期間，指定的字母鍵僅用於選字。", selectionKeys);
  Card customKeysCard = AddCard(page, "自訂選字鍵", nullptr, customKeys);
  cards_[L"KeypadPicks"] = AddCard(page, "數字鍵盤選字", "輸入時可使用數字鍵盤選取候選字", keypadPicks);
  AddCard(page, "滾輪捲動候選列", "暫不支援", wheel).Enable(false);
  Group(page, "組字與送出");
  auto spaceAction = Combo({"選字", "輸入空白", "送出整句", "無動作", "插入空白，繼續組字"});
  auto returnAction = Combo({"原樣送出", "送出整句"});
  auto addWordCursor = Combo({"移到選取尾端", "移到句尾", "停在原地"});
  cards_[L"SpaceAction"] = AddCard(page, "空白鍵", "設定組字時的空白鍵功能。注音尚未輸入完整時，空白鍵一律輸入第一聲。選擇「無動作」時，按 ↓ 選字。", spaceAction);
  cards_[L"ReturnAction"] = AddCard(page, "Enter 鍵", "組字時按 Enter 的動作；送出整句會把沒加聲調的音節也換成字", returnAction);
  cards_[L"AddWordCursor"] = AddCard(page, "加詞後游標", "組字時用 Shift+方向鍵加入自訂詞後的游標位置", addWordCursor);

  Bind(candidatePosition, L"CandidatePosition", 0);
  Bind(nextDoubtful, L"NextDoubtful");
  Bind(selectionKeys, L"SelectionKeys", 0);
  auto showCustomKeys = [selectionKeys, customKeysCard] { customKeysCard.Show(selectionKeys.SelectedIndex() == 3); };
  selectionKeys.SelectionChanged([showCustomKeys](auto&&, auto&&) { showCustomKeys(); });
  showCustomKeys();
  hstring customKeysName = to_hstring(kCustomSelectionKeys);
  customKeys.Text(ReadText(customKeysName.c_str()));
  // Saved once they can pick; until then the card says what is wrong (the engine's check, common/Settings.h).
  customKeys.TextChanged([this, customKeys, customKeysCard, customKeysName](auto&&, auto&&) {
    std::string keys = to_string(customKeys.Text());
    std::string error = keys.empty() ? std::string() : SelectionKeysError(keys);
    customKeysCard.description.Text(to_hstring(error));
    customKeysCard.description.Style(StyleNamed(error.empty() ? L"Caption" : L"Error"));
    customKeysCard.description.Visibility(error.empty() ? Visibility::Collapsed : Visibility::Visible);
    if (!keys.empty() && error.empty()) WriteText(customKeysName.c_str(), std::wstring(customKeys.Text()));
  });
  showDefaults_.push_back([customKeys] { customKeys.Text(L""); });
  Bind(keypadPicks, L"KeypadPicks", false);
  Bind(spaceAction, L"SpaceAction", 0);
  Bind(returnAction, L"ReturnAction", 0);
  Bind(addWordCursor, L"AddWordCursor", 0);
}

void SettingsWindow::BuildWords(const wchar_t* editFile) {
  StackPanel page = BeginPage(L"WordsItem");
  Group(page, "個人化學習");
  auto rememberChoices = Toggle();
  AddCard(page, "記住選過的字", "選過的字之後排在前面", rememberChoices);
  Bind(rememberChoices, L"RememberChoices");
  Button manage = TextButton("管理…");
  manage.Click([this](auto&&, auto&&) { ManageLearning(); });
  AddCard(page, "學習紀錄", nullptr, manage);
  // Edit decrypted text in memory only.
  auto file = [this, editFile](StackPanel page, const char* header, const char* description, const wchar_t* name, std::string_view fileHeader) {
    Button edit = TextButton("編輯…");
    edit.Click([this, edit, name, fileHeader, header](auto&&, auto&&) { OpenUserFile(edit, name, fileHeader, header); });
    if (editFile && std::wstring_view(editFile) == name) {
      edit.Loaded([this, name, fileHeader, header, opened = false](auto const& sender, auto&&) mutable {
        if (!std::exchange(opened, true)) OpenUserFile(sender.template as<Button>(), name, fileHeader, header);
      });
    }
    AddCard(page, header, description, edit);
  };
  Group(page, "中文詞庫");
  file(page, "自訂詞", "每行一個詞，可只寫詞或附注音／拼音，如 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ", L"phrases.txt",
       "# 自訂詞彙\n# 每行寫一個詞，輸入法會自動推算讀音。若讀音不符，可在詞後加一個空格，再寫注音或拼音。\n# 以下三種寫法擇一。使用範例時，請移除行首的 # 和空格。\n# 小鍵\n# 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ\n# 小鍵 xiao3-jian4\n#\n# 用 - 連接音節，中間不留空格。\n# 注音一聲不標，其他聲調標在音節後，輕聲也放在最後（如 ㄉㄜ˙）。\n# 漢語拼音可跨方案共用，聲調用 1 到 5 表示，5 為輕聲，省略數字則不限聲調。\n# 讀音後可加 @zhuyin 或 @pinyin 限定輸入方式。\n# 加 @nospeech 停用語音提示，或加 @ja=と-う-きょ-う 指定日文讀音。\n# 加 @key=tokyo 可自訂縮寫。按 Ctrl+Shift+; 後可用縮寫、倉頡或速成查詞。\n# 以 # 開頭的行會略過。存檔後，下次打字時生效。\n");
  file(page, "排除詞", "選字時按 Delete 也會加入", L"exclude-phrases.txt",
       "# 排除詞\n# 每行寫一個不想在候選列表看到的詞，輸入法會自動推算讀音。\n# 若要指定讀音，請在詞後加一個空格，再寫注音或拼音。\n# 以下三種寫法擇一。使用範例時，請移除行首的 # 和空格。\n# 小鍵\n# 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ\n# 小鍵 xiao3-jian4\n#\n# 用 - 連接音節，中間不留空格。\n# 注音一聲不標，其他聲調標在音節後，輕聲也放在最後（如 ㄉㄜ˙）。\n# 漢語拼音可跨方案共用，聲調用 1 到 5 表示，5 為輕聲，省略數字則不限聲調。\n# 讀音後可加 @zhuyin 或 @pinyin 限定輸入方式。\n# 選字時按 Delete 也能將候選詞加入排除詞清單。\n# 以 # 開頭的行會略過。存檔後，下次打字時生效。\n");
  Group(page, "英文詞庫");
  file(page, "英文自訂詞", "每行一個詞，中英混打時會認成英文，如 Orca", L"english-phrases.txt",
       "# 英文自訂詞\n# 每行寫一個英文詞，中英混打時會認成英文，並照這裡的大小寫輸入。\n# 使用範例時，請移除行首的 # 和空格。\n# Orca\n# Orca Slicer\n#\n# 只能用英文字母、數字、半形符號和空格，字母和數字合計至少兩個，其中要有字母。\n# 詞中的符號不必輸入，如 Node.js 輸入 nodejs 即可。\n# 按鍵同時能拼成完整注音時，以注音優先。\n# 以 # 開頭的行會略過。存檔後，下次打字時生效。\n");
  Group(page, "日文詞庫");
  file(page, "日文自訂詞", "每行一個詞和讀音，如 漢字 か-ん-じ", L"japanese-phrases.txt",
       "# 每行一個日文詞：詞、空白、平假名讀音\n# 讀音的假名以 - 連接，中間不留空白\n# 例：漢字 か-ん-じ\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n");
  file(page, "日文排除詞", "選字時按 Delete 也會加入", L"japanese-exclude-phrases.txt",
       "# 每行一個不要出現的日文詞：詞、空白、讀音，格式同日文自訂詞\n# 選字時按 Delete 也會加到這裡\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n");
  Group(page, "資料位置");
  Button show = TextButton("顯示");
  show.Click([show](auto&&, auto&&) {
    std::error_code error;
    fs::create_directories(UserData(), error);
    if (error || !Open(UserData().wstring())) show.Content(box_value(Tr("無法開啟")));
  });
  AddCard(page, "資料夾", "自訂詞、排除詞與選字紀錄存放處", show);
}

void SettingsWindow::BuildStats() {
  StackPanel page = BeginPage(L"StatsItem");
  auto typingStats = Toggle();
  statsShape_ = Combo({"ANSI", "ISO", "JIS"});
  statsLegends_ = Combo({"依鍵盤外形", "美式 QWERTY", "德文 QWERTZ", "法文 AZERTY", "日文 JIS", "隱藏字母與符號"});
  auto switchLife = Combo({"關閉", "1,000 萬次", "2,000 萬次", "5,000 萬次", "8,000 萬次", "1 億次"});
  AddCard(page, "本機打字統計", "只計算小鍵收到的按鍵和送出字數。不儲存文字、按鍵順序或上傳資料", typingStats);
  Card switchLifeCard = AddCard(page, "單鍵敲擊提醒", "各鍵累計達到指定次數時提醒，僅供估算", switchLife);
  AddCard(page, "鍵盤外形", nullptr, statsShape_);
  AddCard(page, "鍵帽配置", "只影響統計顯示，不改變輸入方式", statsLegends_);
  Group(page, "使用概況");
  statsReport_ = StackPanel();
  statsReport_.Spacing(12);
  page.Children().Append(statsReport_);
  Button refresh = TextButton("更新");
  refresh.Click([this](auto&&, auto&&) { LoadStats(); });
  clearStats_ = TextButton("清除統計…");
  clearStats_.Click([this](auto&&, auto&&) { ClearStats(); });
  StackPanel statsButtons;
  statsButtons.Orientation(Orientation::Horizontal);
  statsButtons.Spacing(8);
  statsButtons.Children().Append(refresh);
  statsButtons.Children().Append(clearStats_);
  page.Children().Append(statsButtons);

  Bind(statsShape_, L"StatsShape", 0);
  Bind(statsLegends_, L"StatsLegends", 0);
  statsShape_.SelectionChanged([this](auto&&, auto&&) { LoadStats(); });
  statsLegends_.SelectionChanged([this](auto&&, auto&&) { LoadStats(); });
  Bind(typingStats, L"TypingStats", false);
  Bind(switchLife, L"SwitchLife", 50000000, {0, 10000000, 20000000, 50000000, 80000000, 100000000});
  switchLifeCard.Enable(typingStats.IsOn());
  typingStats.Toggled([typingStats, switchLifeCard](auto&&, auto&&) { switchLifeCard.Enable(typingStats.IsOn()); });
}

void SettingsWindow::BuildUpdates() {
  StackPanel page = BeginPage(L"UpdatesItem");
  update_ = AddCard(page, nullptr, nullptr);
  updateProgress_ = ProgressBar();
  updateProgress_.Visibility(Visibility::Collapsed);
  updateProgress_.Margin({2, 4, 2, 2});
  page.Children().Append(updateProgress_);
  updateWhatsNew_ = StackPanel();
  updateWhatsNew_.Visibility(Visibility::Collapsed);
  updateWhatsNew_.Spacing(6);
  page.Children().Append(updateWhatsNew_);
  Group(page, "更新設定");
  auto checkForUpdates = Toggle();
  AddCard(page, "自動檢查更新", "每日在背景檢查新版本，有更新時於輸入法選單提示", checkForUpdates);
  Bind(checkForUpdates, L"CheckForUpdates");
  Card models = AddCard(page, "選字模型", nullptr);
  CheckForReleases(ModelsRow(*this, models.slot));
  Group(page, "第三方模型");
  auto selectionModel = Combo({"Project Key（內建）", "善解輸入法（BopoMola）"});
  AddCard(page, "選字模型來源", "切換內建選字模型或已安裝的第三方模型", selectionModel);
  Bind(selectionModel, L"SelectionModel", 0);
  selectionModel.SelectionChanged([this](auto&&, auto&&) {
    if (!quiet_) SendToServer(Request::kReloadModels);
  });
  Card shanjieCard = AddCard(page, "善解輸入法（BopoMola）",
                             "完整五檔模型（通語、辨類、承接、連文、會意，約 204 MB；CC BY-SA 4.0）");
  SetupShanjieModelRow(*this, shanjieCard.slot, [this, selectionModel](bool installed) {
    if (selectionModel.Items().Size() > 1) {
      if (auto item = selectionModel.Items().GetAt(1).try_as<ComboBoxItem>()) item.IsEnabled(installed);
    }
    if (!installed && selectionModel.SelectedIndex() == 1) selectionModel.SelectedIndex(0);
  });
  Group(page, "歷史更新紀錄");
  releaseHistory_ = StackPanel();
  releaseHistory_.Spacing(4);
  page.Children().Append(releaseHistory_);
  LoadBundledChangelog();
  CheckForUpdate();
}

void SettingsWindow::BuildAbout() {
  StackPanel page = BeginPage(L"AboutItem");
  Group(page, "專案資訊");
  TextBlock version;
  version.Text(version_);
  version.IsTextSelectionEnabled(true);
  AddCard(page, "版本", nullptr, version);
  Button openWelcome = TextButton("顯示");
  openWelcome.Click([](auto&&, auto&&) { OpenWelcome(); });
  AddCard(page, "歡迎視窗", nullptr, openWelcome);
  Button openWhatsNew = TextButton("顯示");
  openWhatsNew.Click([](auto&&, auto&&) { OpenWhatsNew(); });
  AddCard(page, "更新摘要", nullptr, openWhatsNew);
  Button diagnostics = TextButton("自我診斷");
  diagnostics.Click([this](auto&&, auto&&) { ShowDiagnostics(); });
  page.Children().Append(diagnostics);
  auto link = [](const wchar_t* text, const wchar_t* url) {
    HyperlinkButton button;
    button.Content(Text(text));  // text, not a string, which the button would underline unlike Windows 10's Settings
    button.Click([url](auto&&, auto&&) { Open(url); });
    return button;
  };
  AddCard(page, "GitHub", nullptr, link(L"KoukeNeko/Project-Key", L"https://github.com/KoukeNeko/Project-Key"));
  AddCard(page, "贊助 Project Key", nullptr, link(L"Buy Me a Coffee", L"https://buymeacoffee.com/doeshing"));
  AddCard(page, "隱私權政策", nullptr, link(L"PRIVACY.md", L"https://github.com/KoukeNeko/Project-Key/blob/main/PRIVACY.md"));
  HyperlinkButton licenses;
  licenses.Content(Text(L"MITNC-1.0"));
  licenses.Click([this, licenses](auto&&, auto&&) { OpenLicenses(licenses); });
  AddCard(page, "授權", "Project Key 與所用軟體、詞庫、模型的授權條文", licenses);
  AddCard(page, "引擎與詞庫", nullptr, link(L"McBopomofo", L"https://github.com/openvanilla/McBopomofo"));
  LoadContributors();
  Group(page, "重設");
  restore_ = TextButton("恢復…");
  restore_.Click([this](auto&&, auto&&) { Restore(); });
  AddCard(page, "恢復原廠設定", nullptr, restore_);
}

// Which rows apply to the languages and methods turned on, by the rules the macOS and Linux windows share.
void SettingsWindow::BindAvailability() {
  auto update = [this] {
    auto on = [this](const wchar_t* name) { return toggles_.at(name).IsOn(); };
    auto card = [this](const wchar_t* name) -> const Card& { return cards_.at(name); };
    bool traditionalZhuyin = combos_.at(L"KeyboardLayout").SelectedIndex() == 0;
    int simplifiedMethod = combos_.at(L"SimplifiedKeyboardLayout").SelectedIndex();  // after 與繁體相同
    bool simplifiedZhuyin = simplifiedMethod == 0 ? traditionalZhuyin : simplifiedMethod == 1;
    bool japaneseOn = japanese_.SelectedIndex() > 0, cangjieOn = combos_.at(L"Cangjie").SelectedIndex() > 0;
    bool traditional = on(L"TraditionalChinese"), simplified = on(L"Simplified");
    bool englishMode = on(L"EnglishMode"), fullWidthToggle = on(L"FullWidthToggle");
    bool boBan = on(L"BoBan"), abbreviated = on(L"Abbreviated"), omitTones = on(L"OmitTones"), mixedInput = on(L"MixedInput");
    bool typingCandidates = on(L"TypingCandidates");
    bool microsoftPunctuation = combos_.at(L"ControlPunctuation").SelectedIndex() == 2;
    // Generated by tools/settings-rules.py
    bool chinese = traditional || simplified;
    bool onlyTraditional = traditional && !simplified && !japaneseOn;
    bool onlySimplified = simplified && !traditional && !japaneseOn;
    bool canSwitchScript = traditional && simplified;
    bool canShift = englishMode || (chinese && (japaneseOn || cangjieOn));
    bool canRemember = canShift || fullWidthToggle || canSwitchScript;
    bool hasZhuyin = (traditional && traditionalZhuyin) || (simplified && simplifiedZhuyin);
    bool hasPinyin = (traditional && !traditionalZhuyin) || (simplified && !simplifiedZhuyin);
    bool canSetPunctuationWidth = chinese && (!microsoftPunctuation || hasPinyin || cangjieOn);
    bool zhuyinSentence = hasZhuyin && !boBan;
    bool canOmitTones = zhuyinSentence && !abbreviated;
    bool chineseSentence = hasPinyin || zhuyinSentence;
    bool mixedInputActive = chineseSentence && mixedInput;
    bool canShowZhuyinKeys = zhuyinSentence && mixedInput && !abbreviated && !omitTones;
    bool canZhuyinToEnglish = !mixedInputActive;
    bool doubtfulInput = zhuyinSentence || japaneseOn;
    bool sentenceInput = chineseSentence || japaneseOn;
    bool canPickByKeypad = (sentenceInput && typingCandidates) || (chinese && cangjieOn);
    bool returnActs = sentenceInput || (chinese && cangjieOn);
    // End generated rules
    traditional_.IsEnabled(!onlyTraditional);
    simplified_.IsEnabled(!onlySimplified);
    // The last language stays on; the Japanese layouts still switch.
    japanese_.Items().GetAt(0).as<ComboBoxItem>().IsEnabled(chinese);
    card(L"ShiftToggle").Enable(canShift);
    card(L"ShiftSide").Enable(canShift && on(L"ShiftToggle"));
    card(L"JapanesePrivate").Show(japaneseOn);
    card(L"JapaneseTraditional").Show(japaneseOn);
    card(L"CapsLockToggle").Show(englishMode);
    card(L"EnglishToZhuyin").Enable(englishMode);
    card(L"ZhuyinToEnglish").Enable(canZhuyinToEnglish);
    card(L"ZhuyinToEnglish").description.Text(Tr(
        mixedInputActive ? "已開啟中英混打，中文模式會直接輸入英文；關閉後可調整此項目"
                         : "中文或日文（羅馬字）模式打的 hello 按 Tab 成英文，注音也列入候選"));
    traditionalSelectors_.Visibility(traditional ? Visibility::Visible : Visibility::Collapsed);
    simplifiedSelectors_.Visibility(simplified ? Visibility::Visible : Visibility::Collapsed);
    card(L"SimplifiedToggle").Enable(canSwitchScript);
    card(L"SimplifiedKey").Enable(canSwitchScript && on(L"SimplifiedToggle"));
    card(L"ModePerApp").Enable(canRemember);
    card(L"ShowWidthFill").Enable(fullWidthToggle && on(L"ShowModeBadge"));
    card(L"BadgeColor").Enable(on(L"ShowModeBadge"));
    card(L"ShowModeOnFocus").Enable(on(L"ShowModeBadge"));
    if (toggles_.contains(L"Dictation")) {
      card(L"DictationKey").Enable(on(L"Dictation"));
      card(L"Microphone").Enable(on(L"Dictation"));
      for (auto key : {L"SpeechChinese", L"SpeechEnglish", L"SpeechJapanese"}) card(key).Enable(!on(L"AutomaticSpeech"));
    }
    bool ocrOn = on(L"Ocr");
    for (const wchar_t* name : {L"OcrAction", L"OcrKeepLineBreaks", L"OcrQrCode", L"OcrEngine"}) {
      card(name).Enable(ocrOn);
    }
    card(L"TextSnippetsInEnglish").Enable(on(L"TextSnippets"));
    card(L"FuzzySounds").Enable(chinese);
    card(L"HalfWidthPunctuation").Enable(canSetPunctuationWidth);
    card(L"HalfWidthMarks").Enable(canSetPunctuationWidth);
    card(L"BackslashKey").Enable(canSetPunctuationWidth);
    card(L"SymbolKeyboardEdit").Enable(on(L"SymbolKeyboard"));
    card(L"CjkSpacing").Enable(chinese);
    card(L"Cangjie").Enable(chinese);
    card(L"ZhuyinReconversion").Enable(chinese);
    card(L"EnglishPhraseFirst").Show(on(L"ZhuyinToEnglish") || mixedInputActive);
    card(L"TabSwitchesMode").Enable(englishMode && (on(L"ZhuyinToEnglish") || mixedInputActive || on(L"EnglishToZhuyin")));
    card(L"DigitPicks").Enable(hasPinyin && typingCandidates);
    card(L"CompositionLimit").Enable(hasPinyin);
    card(L"ShuangpinKeys").Enable(hasPinyin);
    card(L"BoBan").Enable(hasZhuyin);
    card(L"OmitTones").Enable(canOmitTones);
    for (const wchar_t* name : {L"Abbreviated", L"MixedInput"}) card(name).Enable(chineseSentence);
    card(L"ZhuyinKeys").Enable(canShowZhuyinKeys);
    card(L"SpaceAction").Enable(zhuyinSentence);
    for (const wchar_t* name : {L"CandidatePosition", L"AddWordCursor", L"TypingCandidates"}) card(name).Enable(sentenceInput);
    card(L"ReturnAction").Enable(returnActs);
    card(L"KeypadPicks").Enable(canPickByKeypad);
    card(L"NextDoubtful").Enable(doubtfulInput);
    card(L"ProofPreview").Enable(doubtfulInput && !on(L"InputWindow"));
    card(L"ChoosingProof").Enable(doubtfulInput && !on(L"InputWindow"));
    card(L"InputWindowScale").Enable(on(L"InputWindow"));
    card(L"RowWidth").Enable(combos_.at(L"Vertical").SelectedIndex() == 0);
  };
  for (const wchar_t* name : {L"TraditionalChinese", L"Simplified", L"SimplifiedToggle", L"ShiftToggle", L"EnglishMode", L"BoBan", L"Abbreviated", L"OmitTones",
                              L"MixedInput", L"FullWidthToggle", L"SymbolKeyboard", L"Dictation", L"Ocr", L"TextSnippets", L"AutomaticSpeech", L"TypingCandidates",
                              L"InputWindow", L"ZhuyinToEnglish", L"EnglishToZhuyin", L"ShowModeBadge"}) {
    if (auto toggle = toggles_.find(name); toggle != toggles_.end()) toggle->second.Toggled([update](auto&&, auto&&) { update(); });
  }
  for (const wchar_t* name : {L"Cangjie", L"Japanese", L"KeyboardLayout", L"SimplifiedKeyboardLayout", L"Vertical", L"ControlPunctuation"}) {
    combos_.at(name).SelectionChanged([update](auto&&, auto&&) { update(); });
  }
  japanese_.DropDownOpened([update](auto&&, auto&&) { update(); });
  Localize(update);
  update();
}

// 恢復原廠設定: the settings go, so the engine server reads its defaults at the next composition;
// 一併刪除資料 also removes the user's files and the choices the server holds. The downloaded models stay.
fire_and_forget SettingsWindow::Restore() {
  StopKeyRecording();
  ContentDialog dialog;
  dialog.Title(box_value(Tr("恢復原廠設定？")));
  dialog.Content(box_value(Tr("設定將改回預設值。「一併刪除資料」另刪除自訂詞、排除詞、文字範本、選字紀錄與打字統計，無法復原；下載的選字模型保留。")));
  dialog.PrimaryButtonText(Tr("恢復設定"));
  dialog.SecondaryButtonText(Tr("一併刪除資料"));
  dialog.CloseButtonText(Tr("取消"));
  dialog.DefaultButton(ContentDialogButton::Close);
  ContentDialogResult result = co_await ShowDialog(dialog, root);
  if (result == ContentDialogResult::None) co_return;
  RegDeleteTreeW(HKEY_CURRENT_USER, kSettingsKey);
  quiet_ = true;
  for (auto& showDefault : showDefaults_) showDefault();
  quiet_ = false;
  co_await SendToServer(Request::kReloadModels);  // switches back to built-in selection model on default reset
  co_await SendToServer(Request::kReloadSpeech);  // which drops dictation, off by default
  co_await SendToServer(Request::kReloadOcr);     // which drops OCR hotkey, off by default
  if (result != ContentDialogResult::Secondary) co_return;
  bool failed = false;
  std::error_code dirError;
  if (fs::exists(UserData(), dirError)) {
    LearningFile::Lock lock(Utf8(UserData() / L"snippets.txt"));
    if (!lock) {
      failed = true;
    } else {
      for (const wchar_t* name : {L"phrases.txt", L"exclude-phrases.txt", L"english-phrases.txt", L"japanese-phrases.txt",
                                  L"japanese-exclude-phrases.txt", L"snippets.txt", L"symbol-keyboard.txt", L"personal.txt", L"choices.txt", L"pinyin-choices.txt", L"typing-stats.txt"}) {
        std::error_code error;
        fs::remove(UserData() / name, error);
        failed |= static_cast<bool>(error);
      }
    }
  } else if (dirError) {
    failed = true;
  }
  if (failed) restore_.Content(box_value(Tr("無法刪除資料")));
  co_await SendToServer(Request::kClearChoices);
  ReloadSnippets();
}

void OpenSettings(const wchar_t* editFile) {
  if (!XamlWindow::OpenElsewhere(L"")) (new SettingsWindow(editFile))->Show();
}

}  // namespace ProjectKey::Settings10
