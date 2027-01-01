using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using CommunityToolkit.WinUI.Controls;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;

namespace ProjectKey.Settings;

public sealed partial class MainWindow {
  // The search over the pages: the settings, and what each says as the XAML has it, its title first.
  private sealed record Setting(string Title, NavigationViewItem Item, SettingsCard Card, List<string> Texts, List<string> Options);
  private readonly List<Setting> settings = new();

  // What a result shows, by the XAML's bindings.
  private sealed record Found(string Title, string Page, Setting? Setting);

  // Before InterfaceLanguage.Bind translates the text.
  private void ListSettings() {
    foreach (StackPanel page in PageHost.Children.OfType<StackPanel>().Where(page => page != LicensesPage)) {
      NavigationViewItem item = Pages.MenuItems.OfType<NavigationViewItem>().First(i => (string)i.Tag == page.Name);
      string group = "";
      void Add(Panel panel) {
        foreach (UIElement child in panel.Children) {
          if (child is Panel inner) Add(inner);
          else if (child is TextBlock heading) group = heading.Text;
          else if (child is SettingsCard { Header: string title } card && card != Update) {
            settings.Add(new Setting(title, item, card, [title, (string)item.Content, group, card.Description as string ?? ""], []));
            if (card.Content is ComboBox box) AddOptions(card, box.Items.Select(option => (option is ComboBoxItem entry ? entry.Content : option) as string ?? ""));
          }
        }
      }
      Add(page);
    }
    foreach (SettingsCard card in new[] { TraditionalCard, SimplifiedCard })
      AddOptions(card, InputMethods.SelectMany(method => method.Layouts.Prepend(method.LayoutsTitle).Prepend(method.Name)));
    AddOptions(InterfaceCard, InterfaceLanguage.Names);
    AddOptions(ThemeColorCard, ThemeColorChoices.Select(choice => choice.Name));
    AddOptions(BadgeColorCard, BadgeColorChoices.Select(choice => choice.Name));
  }

  // Options the XAML does not have, untranslated.
  private void AddOptions(SettingsCard card, IEnumerable<string> options) => settings.First(setting => setting.Card == card).Options.AddRange(options);

  // Not one its page leaves out for now.
  private bool Offered(Setting setting) {
    if (setting.Item.Visibility == Visibility.Collapsed) return false;
    // No parent until the pages load, and Bind searches before, as it translates the window.
    for (FrameworkElement? at = setting.Card; at != null && at.Parent != PageHost; at = at.Parent as FrameworkElement)
      if (at.Visibility == Visibility.Collapsed) return false;
    return true;
  }

  private void ShowFound() {
    // Only those offered: an exact match among the others would leave out the near ones.
    List<Setting> offered = settings.Where(Offered).ToList();
    // A line break within a text would make it two settings.
    string lines = string.Concat(offered.Select(setting => string.Join('\t', setting.Texts.Concat(setting.Options)).Replace('\n', '\t') + '\n'));
    string numbers = FindSettings(SearchBox.Text, lines) ?? "";
    List<Found> found = numbers.Split(',', StringSplitOptions.RemoveEmptyEntries).Select(number => offered[int.Parse(number)])
      .Select(s => new Found(InterfaceLanguage.Text(s.Title), (string)s.Item.Content, s)).ToList();
    if (found.Count == 0 && !string.IsNullOrWhiteSpace(SearchBox.Text)) found.Add(new Found(InterfaceLanguage.Text("沒有符合的設定"), "", null));
    if (SearchBox.ItemsSource is List<Found> listed && listed.SequenceEqual(found)) return;  // the same ones again would flash
    SearchBox.ItemsSource = found;
  }

  private void OnSearch(AutoSuggestBox sender, AutoSuggestBoxTextChangedEventArgs args) => ShowFound();

  // The settings its pages have may have changed since. Only the text box's focus: the list's own passes here too.
  private void OnSearchFocus(object sender, RoutedEventArgs args) {
    if (args.OriginalSource is TextBox) ShowFound();
  }

  // The card marked last, and which opening marked it.
  private (SettingsCard? Card, int Opening) marked;

  private void OpenSetting(AutoSuggestBox sender, AutoSuggestBoxQuerySubmittedEventArgs args) {
    if (args.ChosenSuggestion == null) ShowFound();
    var found = args.ChosenSuggestion as Found ?? (sender.ItemsSource as List<Found>)?.FirstOrDefault();
    if (found?.Setting is not { } setting) return;
    sender.IsSuggestionListOpen = false;
    Pages.SelectedItem = setting.Item;
    if (showSubpage != null) ShowPage(setting.Item);  // from 關於's own sub page, still selected
    // Once the page is laid out.
    DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, async () => {
      SettingsCard card = setting.Card;
      card.StartBringIntoView(new BringIntoViewOptions { AnimationDesired = false, VerticalAlignmentRatio = 0.3 });
      (Microsoft.UI.Xaml.Input.FocusManager.FindFirstFocusableElement(card) as Control)?.Focus(FocusState.Keyboard);
      card.BorderBrush = (Brush)Application.Current.Resources["AccentFillColorDefaultBrush"];  // a disabled card takes no focus
      int opening = marked.Opening + 1;
      marked = (card, opening);
      await Task.Delay(1500);
      if (marked.Card != card || marked.Opening == opening) card.ClearValue(Control.BorderBrushProperty);  // not one opened again since
    });
  }

  // The settings a query means, best first, as their lines' numbers: "3,7" (Settings/SettingsSearch.cpp).
  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  [return: MarshalAs(UnmanagedType.LPUTF8Str)]
  private static extern string? FindSettings([MarshalAs(UnmanagedType.LPUTF8Str)] string query,
                                             [MarshalAs(UnmanagedType.LPUTF8Str)] string settings);
}
