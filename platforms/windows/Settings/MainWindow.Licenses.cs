using System;
using System.Collections.Generic;
using System.Linq;
using CommunityToolkit.WinUI.Controls;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Documents;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;

namespace ProjectKey.Settings;

// 關於 › 授權, and a page for each item of it: LicensesPage, filled again for each, under a breadcrumb.
public sealed partial class MainWindow {
  private static readonly Uri NoticesPage = new("https://github.com/KoukeNeko/Project-Key/blob/main/THIRD_PARTY_NOTICES.md");
  private Licenses? licenses;
  private Action? showSubpage;  // draws the open one again; null on the pane's own pages
  private double aboutOffset, licensesOffset;  // where 關於 and the list were left

  private static Style TextStyle(string key) => (Style)Application.Current.Resources[key];

  private static TextBlock LicenseLine(string style, IEnumerable<LicenseRun> runs, bool secondary = false) {
    var block = new TextBlock { Style = TextStyle(style), TextWrapping = TextWrapping.Wrap, IsTextSelectionEnabled = true };
    if (secondary) block.Foreground = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
    foreach (LicenseRun run in runs) {
      var text = new Run { Text = run.Text };
      if (run.Bold) text.FontWeight = FontWeights.SemiBold;
      if (Uri.TryCreate(run.Url, UriKind.Absolute, out Uri? uri)) {
        var link = new Hyperlink { NavigateUri = uri, UnderlineStyle = UnderlineStyle.None };
        link.Inlines.Add(text);
        block.Inlines.Add(link);
      } else {
        block.Inlines.Add(text);
      }
    }
    return block;
  }

  private static TextBlock LicenseLine(string style, string text, bool secondary = false) => LicenseLine(style, [new LicenseRun(text)], secondary);

  private TextBlock LicenseHeading(string text) {
    var heading = LicenseLine("BodyStrongTextBlockStyle", InterfaceLanguage.Text(text));
    heading.Margin = new Thickness(0, LicensesPage.Children.Count == 0 ? 0 : 26, 0, 2);
    return heading;
  }

  // Empties the page and names it: 關於, then these.
  private void BeginSubpage(params string[] crumbs) {
    ParkFocus();
    foreach (StackPanel panel in PageHost.Children.OfType<StackPanel>()) panel.Visibility = Visibility.Collapsed;
    LicensesPage.Children.Clear();
    LicensesPage.Visibility = Visibility.Visible;
    Breadcrumb.ItemsSource = crumbs.Prepend((string)AboutItem.Content).ToList();
    Pages.Header = Breadcrumb;
  }

  // Once the page is laid out: where it was left, with the focus on what opened the page left.
  private void Return(double offset, Control from) =>
    DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, () => {
      from.Focus(FocusState.Programmatic);
      PageScroll.UpdateLayout();
      PageScroll.ChangeView(null, offset, null, true);
    });

  private void OnCrumb(BreadcrumbBar sender, BreadcrumbBarItemClickedEventArgs args) {
    ParkFocus();
    if (args.Index == 0) {
      ShowPage(AboutItem);
      Return(aboutOffset, LicensesCard);
    } else if (args.Index == 1 && ((List<string>)sender.ItemsSource).Count > 2) {
      string from = ((List<string>)sender.ItemsSource)[2];
      // Once the breadcrumb hears it lost the focus: else it takes it again as its items change, and the search box after it.
      DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, () => ShowLicenses(from));
    }
  }

  // The pane's 關於 leads back from its sub pages too, where it is already selected.
  private void OnPageInvoked(NavigationView sender, NavigationViewItemInvokedEventArgs args) {
    if (args.InvokedItemContainer == AboutItem && showSubpage != null) ShowPage(AboutItem);
  }

  private void OnOpenLicenses(object sender, RoutedEventArgs e) {
    aboutOffset = PageScroll.VerticalOffset;
    licensesOffset = 0;
    ShowLicenses();
    PageScroll.ChangeView(null, 0, null, true);
  }

  // from: the item whose page is left for the list.
  private void ShowLicenses(string? from = null) {
    licenses ??= Licenses.Bundled();
    showSubpage = () => ShowLicenses();
    BeginSubpage(InterfaceLanguage.Text("授權"));
    var source = new HyperlinkButton { Content = InterfaceLanguage.Text("在 GitHub 查看原始檔案"), NavigateUri = NoticesPage };
    if (licenses == null) {
      LicensesPage.Children.Add(new SettingsCard {
        Header = InterfaceLanguage.Text("無法讀取授權內容"),
        Description = InterfaceLanguage.Text("檔案可能已損壞，請重新安裝 Project Key"),
        Content = source,
      });
      FocusSubpage();
      return;
    }
    SettingsCard? left = null;
    foreach (LicenseGroup group in licenses.Groups) {
      if (group.Title.Length > 0) LicensesPage.Children.Add(LicenseHeading(group.Title));
      foreach (LicenseItem item in group.Items) {
        var card = new SettingsCard {
          Header = item.Name, Description = InterfaceLanguage.Text(item.Use), IsClickEnabled = true,
          Content = LicenseLine("BodyTextBlockStyle", item.License, secondary: true),
        };
        ((TextBlock)card.Content).IsTextSelectionEnabled = false;  // a click there opens the page
        card.Click += (_, _) => {
          licensesOffset = PageScroll.VerticalOffset;
          ShowLicense(item);
          PageScroll.ChangeView(null, 0, null, true);
        };
        LicensesPage.Children.Add(card);
        if (item.Name == from) left = card;
      }
    }
    var trademarks = LicenseLine("CaptionTextBlockStyle", licenses.Trademarks, secondary: true);
    trademarks.Margin = new Thickness(0, 26, 0, 4);
    LicensesPage.Children.Add(trademarks);
    source.Padding = new Thickness(0, 4, 0, 4);
    LicensesPage.Children.Add(source);
    if (left != null) Return(licensesOffset, left);
    else FocusSubpage();
  }

  private void ShowLicense(LicenseItem item) {
    showSubpage = () => ShowLicense(item);
    BeginSubpage(InterfaceLanguage.Text("授權"), item.Name);
    var page = LicensesPage.Children;
    page.Add(LicenseLine("BodyTextBlockStyle", InterfaceLanguage.Text(item.Use), secondary: true));

    var facts = new Grid { ColumnSpacing = 16, RowSpacing = 8, Margin = new Thickness(0, 12, 0, 0) };
    facts.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto, MinWidth = 88 });
    facts.ColumnDefinitions.Add(new ColumnDefinition());
    foreach (LicenseFact fact in item.Facts) {
      var label = LicenseLine("BodyTextBlockStyle", InterfaceLanguage.Text(fact.Label), secondary: true);
      var value = LicenseLine("BodyTextBlockStyle", fact.Value);
      Grid.SetRow(label, facts.RowDefinitions.Count);
      Grid.SetRow(value, facts.RowDefinitions.Count);
      Grid.SetColumn(value, 1);
      facts.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
      facts.Children.Add(label);
      facts.Children.Add(value);
    }
    if (item.Facts.Count > 0) page.Add(facts);

    if (item.Texts.Count > 0) page.Add(LicenseHeading("授權條文"));
    foreach (LicenseText text in item.Texts) page.Add(LicenseTextView(text, licenses!.Texts.GetValueOrDefault(text.Id, "")));

    if (item.Notes.Count > 0) page.Add(LicenseHeading("說明"));
    foreach (LicenseNote note in item.Notes) {
      var line = LicenseLine("BodyTextBlockStyle", note.Value);
      if (!note.Bullet) {
        line.Margin = new Thickness(0, 0, 0, 4);
        page.Add(line);
        continue;
      }
      var bullet = new Grid { ColumnSpacing = 8, Margin = new Thickness(4, 0, 0, 2) };
      bullet.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
      bullet.ColumnDefinitions.Add(new ColumnDefinition());
      bullet.Children.Add(new TextBlock { Text = "•" });
      Grid.SetColumn(line, 1);
      bullet.Children.Add(line);
      page.Add(bullet);
    }

    if (item.Records.Count > 0) page.Add(LicenseHeading(item.Texts.Count > 0 ? "來源" : "項目"));
    string group = "";
    foreach (LicenseRecord record in item.Records) {
      if (record.Group != group) {
        var heading = LicenseLine("CaptionTextBlockStyle", group = record.Group, secondary: true);
        heading.Margin = new Thickness(0, 8, 0, 4);
        page.Add(heading);
      }
      var lines = new StackPanel { Margin = new Thickness(0, 0, 0, 12) };
      lines.Children.Add(LicenseLine("BodyStrongTextBlockStyle", record.Name));
      foreach (List<LicenseRun> line in record.Lines) lines.Children.Add(LicenseLine("CaptionTextBlockStyle", line, secondary: true));
      page.Add(lines);
    }
    FocusSubpage();
  }

  private static Expander LicenseTextView(LicenseText text, string body) {
    var copy = new Button { Content = InterfaceLanguage.Text("複製"), VerticalAlignment = VerticalAlignment.Top };
    AutomationProperties.SetHelpText(copy, text.Title);
    copy.Click += (_, _) => {
      try {
        var package = new Windows.ApplicationModel.DataTransfer.DataPackage();
        package.SetText(body.Replace("\n", "\r\n"));
        Windows.ApplicationModel.DataTransfer.Clipboard.SetContent(package);
        copy.Content = InterfaceLanguage.Text("已複製");
      } catch (Exception) {
        copy.Content = InterfaceLanguage.Text("無法複製");
      }
    };
    // As the file has it, line for line.
    var legal = LicenseLine("CaptionTextBlockStyle", body);
    legal.FontFamily = new FontFamily("Consolas");
    var content = new Grid { ColumnSpacing = 12 };
    content.ColumnDefinitions.Add(new ColumnDefinition());
    content.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
    Grid.SetColumn(copy, 1);
    content.Children.Add(legal);
    content.Children.Add(copy);
    return new Expander {
      Header = text.Title, Content = content, IsExpanded = text.Open,
      HorizontalAlignment = HorizontalAlignment.Stretch, HorizontalContentAlignment = HorizontalAlignment.Stretch,
    };
  }

  // Before what has the focus goes: else it passes to the search box, which opens its list.
  private void ParkFocus() => AboutItem.Focus(FocusState.Programmatic);

  // Once the page is laid out: its new cards take no focus before.
  private void FocusSubpage() =>
    DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, () =>
      (FocusManager.FindFirstFocusableElement(LicensesPage) as Control)?.Focus(FocusState.Programmatic));
}
