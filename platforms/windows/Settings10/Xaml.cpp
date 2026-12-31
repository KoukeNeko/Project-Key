#include "Xaml.h"

#include <dwmapi.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>

#include <algorithm>
#include <cmath>
#include <cwctype>

#include "Common/Win.h"
#include "common/InterfaceMessages.h"

namespace ProjectKey::Settings10 {

namespace {

constexpr wchar_t kLanguages[][16] = {L"", L"zh-Hant-TW", L"zh-Hans-CN", L"en-US", L"ja-JP"};

constexpr double kTitleBar = 32;  // the strip WithStyles puts above the content, in DIPs

std::vector<XamlWindow*> gOpen;
int gSelection = -1;

// The language Tr shows, 1 to 4 as InterfaceSelection numbers them: the selection, or Windows' own.
int Language() {
  int selection = InterfaceSelection();
  if (selection > 0) return selection;
  wchar_t name[LOCALE_NAME_MAX_LENGTH] = L"";
  LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), name, LOCALE_NAME_MAX_LENGTH, 0);
  std::wstring_view locale(name);
  if (locale.starts_with(L"ja")) return 4;
  if (!locale.starts_with(L"zh")) return 3;
  bool simplified = locale.find(L"Hans") != locale.npos || locale.find(L"CN") != locale.npos || locale.find(L"SG") != locale.npos;
  return simplified ? 2 : 1;
}

// The styles the windows share, in Windows 10's own resources, with the content after them.
// The content goes in the second row, under the strip that stands in for the title bar (TitleBar).
std::wstring WithStyles(const wchar_t* content) {
  return std::wstring(LR"(<Grid xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"
      xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml" Background="{ThemeResource SystemControlAcrylicWindowBrush}">
  <Grid.RowDefinitions>
    <RowDefinition Height="32" />
    <RowDefinition Height="*" />
  </Grid.RowDefinitions>
  <Grid.Resources>
    <Style x:Key="Secondary" TargetType="TextBlock" BasedOn="{StaticResource BodyTextBlockStyle}">
      <Setter Property="Foreground" Value="{ThemeResource SystemControlForegroundBaseMediumBrush}" />
    </Style>
    <Style x:Key="Caption" TargetType="TextBlock" BasedOn="{StaticResource CaptionTextBlockStyle}">
      <Setter Property="Foreground" Value="{ThemeResource SystemControlForegroundBaseMediumBrush}" />
    </Style>
    <Style x:Key="Error" TargetType="TextBlock" BasedOn="{StaticResource BodyTextBlockStyle}">
      <Setter Property="Foreground" Value="{ThemeResource SystemControlErrorTextForegroundBrush}" />
    </Style>
    <Style x:Key="Group" TargetType="TextBlock" BasedOn="{StaticResource SubtitleTextBlockStyle}">
      <Setter Property="Margin" Value="0,36,0,4" />
    </Style>
    <Style x:Key="Accent" TargetType="Button" BasedOn="{StaticResource AccentButtonStyle}" />
    <Style x:Key="Keycap" TargetType="Border">
      <Setter Property="MinWidth" Value="24" />
      <Setter Property="Padding" Value="6,1,6,2" />
      <Setter Property="BorderThickness" Value="1" />
      <Setter Property="BorderBrush" Value="{ThemeResource SystemControlForegroundBaseMediumLowBrush}" />
      <Setter Property="Background" Value="{ThemeResource SystemControlBackgroundBaseLowBrush}" />
    </Style>
    <Style x:Key="AccentIcon" TargetType="FontIcon">
      <Setter Property="Foreground" Value="{ThemeResource SystemControlForegroundAccentBrush}" />
    </Style>
    <Style x:Key="QuietIcon" TargetType="FontIcon">
      <Setter Property="Foreground" Value="{ThemeResource SystemControlForegroundBaseMediumLowBrush}" />
    </Style>
    <Style x:Key="SuccessIcon" TargetType="FontIcon">
      <Setter Property="Foreground" Value="#107C10" />
    </Style>
    <!-- Windows 10's caption buttons: 46 by 32, a 10 px glyph, and red behind 關閉. -->
    <Style x:Key="CaptionButton" TargetType="Button">
      <Setter Property="Width" Value="46" />
      <Setter Property="Height" Value="32" />
      <Setter Property="IsTabStop" Value="False" />
      <Setter Property="FontFamily" Value="Segoe MDL2 Assets" />
      <Setter Property="FontSize" Value="10" />
      <Setter Property="Background" Value="Transparent" />
      <Setter Property="Foreground" Value="{ThemeResource SystemControlForegroundBaseHighBrush}" />
      <Setter Property="Template">
        <Setter.Value>
          <ControlTemplate TargetType="Button">
            <Grid x:Name="Back" Background="{TemplateBinding Background}">
              <VisualStateManager.VisualStateGroups>
                <VisualStateGroup x:Name="CommonStates">
                  <VisualState x:Name="Normal" />
                  <VisualState x:Name="PointerOver">
                    <VisualState.Setters>
                      <Setter Target="Back.Background" Value="{ThemeResource SystemControlBackgroundListLowBrush}" />
                    </VisualState.Setters>
                  </VisualState>
                  <VisualState x:Name="Pressed">
                    <VisualState.Setters>
                      <Setter Target="Back.Background" Value="{ThemeResource SystemControlBackgroundListMediumBrush}" />
                    </VisualState.Setters>
                  </VisualState>
                </VisualStateGroup>
              </VisualStateManager.VisualStateGroups>
              <ContentPresenter HorizontalAlignment="Center" VerticalAlignment="Center" />
            </Grid>
          </ControlTemplate>
        </Setter.Value>
      </Setter>
    </Style>
    <Style x:Key="CloseCaptionButton" TargetType="Button" BasedOn="{StaticResource CaptionButton}">
      <Setter Property="Template">
        <Setter.Value>
          <ControlTemplate TargetType="Button">
            <Grid x:Name="Back" Background="{TemplateBinding Background}">
              <VisualStateManager.VisualStateGroups>
                <VisualStateGroup x:Name="CommonStates">
                  <VisualState x:Name="Normal" />
                  <VisualState x:Name="PointerOver">
                    <VisualState.Setters>
                      <Setter Target="Back.Background" Value="#E81123" />
                      <Setter Target="Glyph.Foreground" Value="White" />
                    </VisualState.Setters>
                  </VisualState>
                  <VisualState x:Name="Pressed">
                    <VisualState.Setters>
                      <Setter Target="Back.Background" Value="#F1707A" />
                      <Setter Target="Glyph.Foreground" Value="White" />
                    </VisualState.Setters>
                  </VisualState>
                </VisualStateGroup>
              </VisualStateManager.VisualStateGroups>
              <ContentPresenter x:Name="Glyph" HorizontalAlignment="Center" VerticalAlignment="Center" />
            </Grid>
          </ControlTemplate>
        </Setter.Value>
      </Setter>
    </Style>
  </Grid.Resources>
)") + content + LR"(
  <Grid x:Name="TitleBar">
    <StackPanel x:Name="CaptionButtons" Orientation="Horizontal" HorizontalAlignment="Right">
      <Button x:Name="MinimizeButton" Style="{StaticResource CaptionButton}" Content="&#xE921;" />
      <Button x:Name="MaximizeButton" Style="{StaticResource CaptionButton}" Content="&#xE922;" />
      <Button x:Name="CloseButton" Style="{StaticResource CloseCaptionButton}" Content="&#xE8BB;" />
    </StackPanel>
  </Grid>
</Grid>)";
}

// What the system menu calls a command, for the caption button doing it: 「關閉(&C)\tAlt+F4」 is 「關閉」.
hstring CommandName(HWND hwnd, UINT command) {
  wchar_t text[64] = L"";
  GetMenuStringW(GetSystemMenu(hwnd, FALSE), command, text, 64, MF_BYCOMMAND);
  std::wstring name(text, wcscspn(text, L"\t"));
  if (size_t open = name.find(L"(&"); open != name.npos) name.erase(open, name.find(L')', open) + 1 - open);
  std::erase(name, L'&');
  return hstring(name);
}

std::wstring WindowText(HWND window) {
  std::wstring text(GetWindowTextLengthW(window), L'\0');
  text.resize(GetWindowTextW(window, text.data(), static_cast<int>(text.size()) + 1));
  return text;
}

// XAML ends its lines with \r, the edit control with \r\n.
std::wstring BoxText(HWND edit) {
  std::wstring text = WindowText(edit);
  std::erase(text, L'\n');
  return text;
}

bool LightTheme() {
  DWORD light = 1, size = sizeof(light);
  RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
               RRF_RT_REG_DWORD, nullptr, &light, &size);
  return light != 0;
}

}  // namespace

int InterfaceSelection() {
  if (gSelection < 0) gSelection = std::clamp(Read(L"InterfaceLanguage", 0), 0, 4);
  return gSelection;
}

hstring Tr(const char* source) { return to_hstring(Interface::Translate(source, Language() - 1)); }

hstring Tr(const char* source, const std::wstring& value) {
  std::wstring text(Tr(source));
  if (size_t at = text.find(L"%s"); at != text.npos) text.replace(at, 2, value);
  return hstring(text);
}

XamlWindow::XamlWindow(const wchar_t* className, const wchar_t* markup, double width, double height)
    : width_(width), fit_(height == 0) {
  WNDCLASSEXW windowClass{sizeof(windowClass)};
  if (!GetClassInfoExW(GetModuleHandleW(nullptr), className, &windowClass)) {
    windowClass.lpfnWndProc = Procedure;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.hIcon = LoadIconW(windowClass.hInstance, MAKEINTRESOURCEW(1));
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = className;
    RegisterClassExW(&windowClass);
  }
  // The settings window resizes as Windows 10's Settings does; the others keep their content's size.
  DWORD style = fit_ ? WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX : WS_OVERLAPPEDWINDOW;
  hwnd = CreateWindowExW(0, className, L"", style, CW_USEDEFAULT, CW_USEDEFAULT, 0, 0, nullptr, nullptr,
                         GetModuleHandleW(nullptr), this);
  auto native = source_.as<IDesktopWindowXamlSourceNative>();
  check_hresult(native->AttachToWindow(hwnd));
  check_hresult(native->get_WindowHandle(&island_));
  WNDCLASSEXW barClass{sizeof(barClass)};
  barClass.lpfnWndProc = DragBarProcedure;
  barClass.hInstance = GetModuleHandleW(nullptr);
  barClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  barClass.lpszClassName = L"ProjectKeyDragBar";
  RegisterClassExW(&barClass);  // fails harmlessly for the windows after the first
  dragBar_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP, barClass.lpszClassName, L"", WS_CHILD, 0, 0, 0, 0, hwnd,
                             nullptr, GetModuleHandleW(nullptr), nullptr);
  SetLayeredWindowAttributes(dragBar_, 0, 255, LWA_ALPHA);  // a layered window takes the mouse once it has these; it draws nothing
  root = Markup::XamlReader::Load(WithStyles(markup)).as<Grid>();
  source_.Content(root);
  gOpen.push_back(this);
  ApplyTheme();
  Localize([this] { root.Language(kLanguages[Language()]); });

  auto content = root.Children().GetAt(0).as<FrameworkElement>();
  Grid::SetRow(content, 1);
  BindTitleBar();

  double scale = Scale();
  Resize(static_cast<int>(std::ceil(width * scale)), static_cast<int>(std::ceil((fit_ ? 100 : height + kTitleBar) * scale)));
  // The window follows the content's height.
  if (fit_) content.SizeChanged([this](auto&&, auto&&) { Fit(); });
}

// The strip moves the window as a title bar does, and its buttons are the caption buttons.
void XamlWindow::BindTitleBar() {
  auto minimize = Find<Button>(L"MinimizeButton"), maximize = Find<Button>(L"MaximizeButton"), close = Find<Button>(L"CloseButton");
  minimize.Click([this](auto&&, auto&&) { ShowWindow(hwnd, SW_MINIMIZE); });
  close.Click([this](auto&&, auto&&) { Close(); });
  Automation::AutomationProperties::SetName(minimize, CommandName(hwnd, SC_MINIMIZE));
  Automation::AutomationProperties::SetName(close, CommandName(hwnd, SC_CLOSE));
  if (fit_) {
    maximize.Visibility(Visibility::Collapsed);
    return;
  }
  maximize.Click([this](auto&&, auto&&) { ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE); });
}

// Over the strip, left of the caption buttons, an invisible window above the island tells Windows
// it is the title bar, and its top edge the frame's, so moving, snapping, double-clicking and the
// system menu are Windows' own (as Windows Terminal does on Windows 10).
LRESULT CALLBACK XamlWindow::DragBarProcedure(HWND bar, UINT message, WPARAM wParam, LPARAM lParam) {
  HWND parent = GetParent(bar);
  switch (message) {
    case WM_NCHITTEST: {
      POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      ScreenToClient(parent, &point);
      UINT dpi = GetDpiForWindow(parent);
      bool resizable = GetWindowLongW(parent, GWL_STYLE) & WS_THICKFRAME;
      int border = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
      return resizable && !IsZoomed(parent) && point.y < border ? HTTOP : HTCAPTION;
    }
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
    case WM_NCLBUTTONUP:
    case WM_NCRBUTTONDOWN:
    case WM_NCRBUTTONUP:
    case WM_NCMOUSEMOVE:
      return SendMessageW(parent, message, wParam, lParam);
  }
  return DefWindowProcW(bar, message, wParam, lParam);
}

// Sizes the window for a client area of width by height pixels: Windows' frame at the sides and
// bottom, none at the top (WM_NCCALCSIZE).
void XamlWindow::Resize(int width, int height) {
  RECT frame{0, 0, width, height};
  AdjustWindowRectExForDpi(&frame, GetWindowLongW(hwnd, GWL_STYLE), FALSE, 0, GetDpiForWindow(hwnd));
  SetWindowPos(hwnd, nullptr, 0, 0, frame.right - frame.left, frame.bottom, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

Style XamlWindow::StyleNamed(const wchar_t* key) const { return root.Resources().Lookup(box_value(key)).as<Style>(); }

void XamlWindow::TypeNatively(TextBox box, std::function<void()> submit) {
  if (WindowsBuild() >= 18362) return;
  box.GotFocus([this, submit](const IInspectable& sender, auto&&) {
    // Once XAML is done moving the focus, which may only pass through the box.
    Windows::System::DispatcherQueue::GetForCurrentThread().TryEnqueue([this, submit, box = sender.as<TextBox>()] {
      if (!closed_ && !edit_ && box.FocusState() != FocusState::Unfocused && GetForegroundWindow() == hwnd) OpenEdit(box, submit);
    });
  });
}

void XamlWindow::LeaveEdit() {
  if (edit_) SetFocus(island_);
}

void XamlWindow::PlaceEdit(HWND edit, TextBox box) {
  double scale = Scale();
  auto bounds = box.TransformToVisual(root).TransformBounds({0, 0, static_cast<float>(box.ActualWidth()), static_cast<float>(box.ActualHeight())});
  Thickness border = box.BorderThickness(), padding = box.Padding();
  auto pixels = [scale](double dips) { return static_cast<int>(std::lround(dips * scale)); };
  int left = pixels(bounds.X + border.Left + padding.Left), top = pixels(bounds.Y + border.Top + padding.Top);
  int right = pixels(bounds.X + bounds.Width - border.Right), bottom = pixels(bounds.Y + bounds.Height - border.Bottom);
  SetWindowPos(edit, nullptr, left, top, right - left, bottom - top, SWP_NOZORDER | SWP_NOACTIVATE);
}

void XamlWindow::OpenEdit(TextBox box, std::function<void()> submit) {
  DWORD style = box.AcceptsReturn() ? ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL : ES_AUTOHSCROLL;
  HWND edit = CreateWindowExW(WS_EX_LAYERED, L"EDIT", L"", WS_CHILD | style, 0, 0, 0, 0, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
  if (!edit) return;
  PlaceEdit(edit, box);
  SetLayeredWindowAttributes(edit, 0, 255, LWA_ALPHA);  // drawn apart from the island, which would show through
  HFONT font = CreateFontW(-static_cast<int>(std::lround(box.FontSize() * Scale())), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
  SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
  SendMessageW(edit, EM_SETLIMITTEXT, 0, 0);
  // What is being composed when the focus leaves is sent in time for CloseEdit.
  SendMessageW(edit, EM_SETIMESTATUS, EMSIS_COMPOSITIONSTRING, EIMES_COMPLETECOMPSTRKILLFOCUS);
  std::wstring text;
  int caret = 0, at = 0, selection = box.SelectionStart();
  for (wchar_t c : box.Text()) {
    if (at++ == selection) caret = static_cast<int>(text.size());
    text += c;
    if (c == L'\r') text += L'\n';
  }
  if (selection >= at) caret = static_cast<int>(text.size());
  SetWindowTextW(edit, text.c_str());
  edit_ = edit;
  edited_ = box;
  submitEdit_ = submit;
  // The box moves when what is around it changes size, as a dialog does with its search results.
  editMoved_ = box.LayoutUpdated(auto_revoke, [this](auto&&, auto&&) {
    if (edit_) PlaceEdit(edit_, edited_);
  });
  // The box around it looks as it does with the focus.
  COLORREF paper = GetSysColor(COLOR_WINDOW);
  box.Background(Media::SolidColorBrush({255, GetRValue(paper), GetGValue(paper), GetBValue(paper)}));
  box.BorderBrush(Media::SolidColorBrush(Windows::UI::ViewManagement::UISettings().GetColorValue(Windows::UI::ViewManagement::UIColorType::Accent)));
  SetWindowPos(edit, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
  SetFocus(edit);
  SendMessageW(edit, EM_SETSEL, caret, caret);
  SendMessageW(edit, EM_SCROLLCARET, 0, 0);
}

void XamlWindow::CloseEdit() {
  HWND edit = std::exchange(edit_, nullptr);
  if (!edit) return;
  // Not in the edit control's own message, which this is called from: what was being composed comes after it.
  Windows::System::DispatcherQueue::GetForCurrentThread().TryEnqueue([edit, box = std::exchange(edited_, nullptr)] {
    DWORD caret = 0;
    SendMessageW(edit, EM_GETSEL, 0, reinterpret_cast<LPARAM>(&caret));
    std::wstring before = WindowText(edit).substr(0, caret);
    box.Text(BoxText(edit));
    box.SelectionStart(static_cast<int>(before.size() - std::count(before.begin(), before.end(), L'\n')));
    box.ClearValue(Control::BackgroundProperty());
    box.ClearValue(Control::BorderBrushProperty());
    auto font = reinterpret_cast<HFONT>(SendMessageW(edit, WM_GETFONT, 0, 0));
    DestroyWindow(edit);
    DeleteObject(font);
  });
}

// Tab goes on to the next control and Esc closes the dialog, as from the box; the edit control leaves Ctrl+A to its window.
bool XamlWindow::EditKey(const MSG& message) {
  if (!edit_ || message.hwnd != edit_ || message.message != WM_KEYDOWN) return false;
  if (message.wParam == VK_TAB) {
    auto direction = GetKeyState(VK_SHIFT) < 0 ? Input::FocusNavigationDirection::Previous : Input::FocusNavigationDirection::Next;
    SetFocus(island_);
    Input::FocusManager::TryMoveFocus(direction);
    return true;
  }
  if (message.wParam == VK_RETURN && submitEdit_) {
    submitEdit_();
    return true;
  }
  if (message.wParam == VK_ESCAPE) {
    DependencyObject at = edited_;
    while (at && !at.try_as<ContentDialog>()) at = Media::VisualTreeHelper::GetParent(at);
    if (at) at.as<ContentDialog>().Hide();
    return true;
  }
  if (message.wParam == L'A' && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0) {
    SendMessageW(edit_, EM_SETSEL, 0, -1);
    return true;
  }
  return false;
}

void XamlWindow::Localize(std::function<void()> apply) {
  apply();
  localized_.push_back(std::move(apply));
}

void XamlWindow::SetTitle(const hstring& title) { SetWindowTextW(hwnd, title.c_str()); }

double XamlWindow::Scale() const { return GetDpiForWindow(hwnd) / 96.0; }

void XamlWindow::Show() {
  if (shown_) return;
  // A window that fits its content shows once it has. Windows 10 may lay out a window never shown only
  // minutes later, or not at all: it shows at its title bar's height then, and grows when it is (Fit).
  if (fit_ && !fitted_) {
    Fit();
    return;
  }
  shown_ = true;
  Center();
  ShowWindow(hwnd, SW_SHOW);
  SetForegroundWindow(hwnd);
}

// Centered on the screen with the mouse, which is where it was opened from.
void XamlWindow::Center() {
  RECT frame;
  GetWindowRect(hwnd, &frame);
  POINT cursor;
  GetCursorPos(&cursor);
  MONITORINFO monitor{sizeof(monitor)};
  GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY), &monitor);
  const RECT& area = monitor.rcWork;
  int width = frame.right - frame.left, height = std::min<int>(frame.bottom - frame.top, area.bottom - area.top);
  SetWindowPos(hwnd, nullptr, area.left + (area.right - area.left - width) / 2, area.top + (area.bottom - area.top - height) / 2,
               width, height, SWP_NOZORDER);
}

void XamlWindow::Close() { PostMessageW(hwnd, WM_CLOSE, 0, 0); }

void XamlWindow::Fit() {
  auto content = root.Children().GetAt(0).as<FrameworkElement>();
  RECT client;
  GetClientRect(hwnd, &client);
  int height = static_cast<int>(std::ceil((kTitleBar + content.ActualHeight()) * Scale()));
  bool unsized = client.bottom <= static_cast<int>(std::ceil(kTitleBar * Scale()));  // shown before it was laid out (Show)
  if (height != client.bottom) {
    Resize(client.right, height);
    if (shown_ && unsized) Center();
  }
  fitted_ = true;
  Show();
}

// Light or dark as the apps' mode in 設定 > 個人化 > 色彩, frame included.
void XamlWindow::ApplyTheme() {
  bool light = LightTheme();
  root.RequestedTheme(light ? ElementTheme::Light : ElementTheme::Dark);
  BOOL dark = !light;
  // DWMWA_USE_IMMERSIVE_DARK_MODE, numbered 19 before Windows 10 20H1.
  DwmSetWindowAttribute(hwnd, WindowsBuild() >= 18985 ? 20 : 19, &dark, sizeof(dark));
}

bool XamlWindow::PreTranslate(MSG* message) {
  for (XamlWindow* window : gOpen) {
    if (window->EditKey(*message)) return true;
    // Alt+F4, which the island keeps to itself.
    if (message->message == WM_SYSKEYDOWN && message->wParam == VK_F4 && GetAncestor(message->hwnd, GA_ROOT) == window->hwnd) {
      PostMessageW(window->hwnd, WM_SYSCOMMAND, SC_CLOSE, 0);
      return true;
    }
    BOOL handled = FALSE;
    auto native = window->source_.try_as<IDesktopWindowXamlSourceNative2>();  // Windows 10 1903 and later
    if (native && SUCCEEDED(native->PreTranslateMessage(message, &handled)) && handled) return true;
  }
  return false;
}

bool XamlWindow::OpenElsewhere(const wchar_t* option) {
  if (WindowsBuild() >= 18362 || gOpen.empty()) return false;
  LaunchSettings((InstallFolder() / L"").wstring(), option);
  return true;
}

void XamlWindow::RelocalizeAll() {
  for (XamlWindow* window : gOpen) {
    for (auto& apply : window->localized_) apply();
  }
}

LRESULT CALLBACK XamlWindow::Procedure(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
  if (message == WM_NCCREATE) {
    auto* window = static_cast<XamlWindow*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
    window->hwnd = hwnd;  // before CreateWindowExW returns it, for the messages it sends first
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
  }
  auto* window = reinterpret_cast<XamlWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  return window ? window->Handle(message, wParam, lParam) : DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT XamlWindow::Handle(UINT message, WPARAM wParam, LPARAM lParam) {
  switch (message) {
    case WM_NCCALCSIZE:
      if (wParam) {
        // No title bar: the content takes its place, and the frame stays at the sides and bottom.
        auto& client = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam)->rgrc[0];
        LONG top = client.top;
        DefWindowProcW(hwnd, message, wParam, lParam);
        client.top = top;
        // Maximized, the frame lies past the screen's edge, the top's too.
        if (IsZoomed(hwnd)) {
          UINT dpi = GetDpiForWindow(hwnd);
          client.top += GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        }
        return 0;
      }
      break;
    case WM_ACTIVATE:
      if (root) Find<StackPanel>(L"CaptionButtons").Opacity(LOWORD(wParam) == WA_INACTIVE ? 0.4 : 1);
      if (auto& changed = LOWORD(wParam) == WA_INACTIVE ? deactivated : activated) changed();
      break;
    case WM_COMMAND:
      if (!edit_ || reinterpret_cast<HWND>(lParam) != edit_) break;
      if (HIWORD(wParam) == EN_CHANGE) {
        edited_.Text(BoxText(edit_));
      } else if (HIWORD(wParam) == EN_KILLFOCUS) {
        CloseEdit();
      }
      return 0;
    case WM_SIZE:
      if (edit_) SetFocus(island_);  // the edit control goes, and comes again where the box is now
      if (island_) SetWindowPos(island_, nullptr, 0, 0, LOWORD(lParam), HIWORD(lParam), SWP_NOZORDER | SWP_SHOWWINDOW);
      if (dragBar_) {
        double scale = Scale();
        int buttons = static_cast<int>(std::ceil((fit_ ? 2 : 3) * 46 * scale));  // CaptionButton's width
        SetWindowPos(dragBar_, HWND_TOP, 0, 0, std::max(0, LOWORD(lParam) - buttons), static_cast<int>(std::ceil(kTitleBar * scale)),
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
      }
      if (root && !fit_) {
        auto maximize = Find<Button>(L"MaximizeButton");
        UINT command = wParam == SIZE_MAXIMIZED ? SC_RESTORE : SC_MAXIMIZE;
        maximize.Content(box_value(command == SC_RESTORE ? L"\uE923" : L"\uE922"));
        Automation::AutomationProperties::SetName(maximize, CommandName(hwnd, command));
      }
      return 0;
    case WM_SETFOCUS:
      if (island_) SetFocus(island_);
      return 0;
    case WM_GETMINMAXINFO:
      // As small as Windows 10's Settings goes, where the pane has folded away (Main.cpp).
      if (!fit_) {
        double scale = Scale();
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        info->ptMinTrackSize = {static_cast<LONG>(500 * scale), static_cast<LONG>(400 * scale)};
        return 0;
      }
      break;
    case WM_DPICHANGED: {
      const RECT* suggested = reinterpret_cast<RECT*>(lParam);
      SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                   suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
      return 0;
    }
    case WM_SETTINGCHANGE:
      if (lParam && std::wstring_view(reinterpret_cast<const wchar_t*>(lParam)) == L"ImmersiveColorSet") ApplyTheme();
      break;
    case WM_CLOSE:
      if (canClose && !canClose()) return 0;
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      closed_ = true;
      edit_ = nullptr;
      gOpen.erase(std::find(gOpen.begin(), gOpen.end(), this));
      source_.Close();
      island_ = dragBar_ = nullptr;
      if (gOpen.empty()) PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd, message, wParam, lParam);
}

int RunWindows() {
  MSG message;
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    if (XamlWindow::PreTranslate(&message)) continue;
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  return static_cast<int>(message.wParam);
}

void BindLanguagePicker(XamlWindow& window, ComboBox picker) {
  for (const char* name : kLanguageNames) picker.Items().Append(box_value(to_hstring(name)));
  picker.SelectedIndex(InterfaceSelection());
  window.Localize([picker] {
    picker.Items().SetAt(0, box_value(Tr("跟隨系統")));
    picker.SelectedIndex(InterfaceSelection());  // the item replaced, or another window's picker changed it
    Automation::AutomationProperties::SetName(picker, Tr("介面語言"));
  });
  picker.SelectionChanged([picker](auto&&, auto&&) {
    int selection = picker.SelectedIndex();
    if (selection < 0 || selection == InterfaceSelection()) return;
    gSelection = selection;
    Write(L"InterfaceLanguage", selection);
    XamlWindow::RelocalizeAll();
  });
}

int Read(const wchar_t* name, int fallback) {
  DWORD value = 0, size = sizeof(value);
  return RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS
             ? static_cast<int>(value)
             : fallback;
}

void Write(const wchar_t* name, int value) {
  DWORD data = static_cast<DWORD>(value);
  RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, name, REG_DWORD, &data, sizeof(data));
}

std::wstring ReadText(const wchar_t* name) {
  DWORD size = 0;
  if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS) return {};
  std::wstring text(size / sizeof(wchar_t), L'\0');
  if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_SZ, nullptr, text.data(), &size) != ERROR_SUCCESS) return {};
  text.resize(wcsnlen(text.c_str(), text.size()));
  return text;
}

void WriteText(const wchar_t* name, const std::wstring& value) {
  RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, name, REG_SZ, value.c_str(), static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
}

void Forget(const wchar_t* name) { RegDeleteKeyValueW(HKEY_CURRENT_USER, kSettingsKey, name); }

IAsyncAction SendToServer(Request request) {
  co_await resume_background();
  std::wstring name = PipeName();
  HANDLE pipe = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
  if (pipe == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY && WaitNamedPipeW(name.c_str(), 1000)) {
    pipe = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                       FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
  }
  if (pipe == INVALID_HANDLE_VALUE) co_return;  // no server: it reads the settings when it starts
  DWORD mode = PIPE_READMODE_MESSAGE;
  SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr);
  OVERLAPPED overlapped{};
  overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  // Whether the I/O finished within the two seconds; more says a message has more to read.
  auto finished = [&](BOOL started, bool* more) {
    if (!started && GetLastError() != ERROR_IO_PENDING) return GetLastError() == ERROR_MORE_DATA && (*more = true);
    if (WaitForSingleObject(overlapped.hEvent, 2000) != WAIT_OBJECT_0) {
      CancelIoEx(pipe, &overlapped);
      WaitForSingleObject(overlapped.hEvent, INFINITE);
      return false;
    }
    DWORD bytes;
    if (GetOverlappedResult(pipe, &overlapped, &bytes, FALSE)) return true;
    return GetLastError() == ERROR_MORE_DATA && (*more = true);
  };
  Protocol::Message message;
  message.type = request;
  std::string bytes = Protocol::WriteMessage(message);
  bool more = false;
  // The reply has nothing the window needs; it is read so the server finishes the request.
  if (finished(WriteFile(pipe, bytes.data(), static_cast<DWORD>(bytes.size()), nullptr, &overlapped), &more)) {
    char reply[4096];
    do {
      more = false;
      ResetEvent(overlapped.hEvent);
    } while (finished(ReadFile(pipe, reply, sizeof(reply), nullptr, &overlapped), &more) && more);
  }
  CloseHandle(overlapped.hEvent);
  CloseHandle(pipe);
}

std::wstring AppFolder() { return ModuleDirectory(nullptr); }

std::filesystem::path InstallFolder() {
  PWSTR programs = nullptr;
  std::filesystem::path folder;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &programs))) folder = std::filesystem::path(programs) / L"Project Key";
  CoTaskMemFree(programs);
  return folder;
}

std::filesystem::path UserData() {
  wchar_t override[MAX_PATH];
  DWORD length = GetEnvironmentVariableW(L"PROJECTKEY_DATA_DIR", override, MAX_PATH);
  if (length > 0 && length < MAX_PATH) return override;
  PWSTR local = nullptr;
  std::filesystem::path folder;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) folder = std::filesystem::path(local) / L"Project Key";
  CoTaskMemFree(local);
  return folder;
}

bool Open(const std::wstring& target) {
  return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
}

bool CopyText(HWND owner, const std::wstring& text) {
  if (text.size() >= SIZE_MAX / sizeof(wchar_t) || !OpenClipboard(owner)) return false;
  size_t bytes = (text.size() + 1) * sizeof(wchar_t);
  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
  bool copied = false;
  if (memory) {
    if (void* target = GlobalLock(memory)) {
      std::copy_n(text.c_str(), text.size() + 1, static_cast<wchar_t*>(target));
      GlobalUnlock(memory);
      copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
    }
    if (!copied) GlobalFree(memory);
  }
  CloseClipboard();
  return copied;
}

PickedFile PickFile(HWND owner, const hstring& label, const wchar_t* kind, const wchar_t* saveAs) {
  com_ptr<IFileDialog> dialog;
  HRESULT hr = CoCreateInstance(saveAs ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                saveAs ? IID_IFileSaveDialog : IID_IFileOpenDialog, dialog.put_void());
  if (FAILED(hr) || !dialog) return {std::nullopt, true};
  COMDLG_FILTERSPEC filter{label.c_str(), kind};
  dialog->SetFileTypes(1, &filter);
  dialog->SetDefaultExtension(kind + 2);  // after *.
  if (saveAs) dialog->SetFileName(saveAs);
  hr = dialog->Show(owner);
  if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {std::nullopt, false};
  if (FAILED(hr)) return {std::nullopt, true};
  com_ptr<IShellItem> item;
  if (FAILED(dialog->GetResult(item.put())) || !item) return {std::nullopt, true};
  PWSTR path = nullptr;
  if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) || !path) return {std::nullopt, true};
  std::wstring result(path);
  CoTaskMemFree(path);
  return {std::move(result), false};
}

std::optional<Version> VersionOf(const std::filesystem::path& dll) {
  DWORD size = GetFileVersionInfoSizeW(dll.c_str(), nullptr);
  if (!size) return std::nullopt;
  std::vector<BYTE> data(size);
  VS_FIXEDFILEINFO* info = nullptr;
  UINT length = 0;
  if (!GetFileVersionInfoW(dll.c_str(), 0, size, data.data()) || !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &length)) {
    return std::nullopt;
  }
  return Version{HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS), HIWORD(info->dwFileVersionLS)};
}

// One argument as CommandLineToArgvW reads it back.
std::wstring Quoted(const std::wstring& argument) {
  std::wstring quoted = L"\"";
  size_t slashes = 0;
  for (wchar_t c : argument) {
    if (c == L'\\') {
      slashes++;
      continue;
    }
    quoted.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
    slashes = 0;
    quoted += c;
  }
  return quoted.append(slashes * 2, L'\\') + L"\"";
}

IAsyncAction RunScript(std::filesystem::path script, std::vector<std::wstring> arguments, ScriptResult* result) {
  co_await resume_background();
  wchar_t system[MAX_PATH];
  GetSystemDirectoryW(system, MAX_PATH);
  std::wstring powershell = std::wstring(system) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
  std::wstring command = Quoted(powershell) + L" -NoProfile -ExecutionPolicy Bypass -File " + Quoted(script.wstring());
  for (const std::wstring& argument : arguments) command += L" " + Quoted(argument);
  SECURITY_ATTRIBUTES inherited{sizeof(inherited), nullptr, TRUE};
  HANDLE read = nullptr, write = nullptr;
  if (!CreatePipe(&read, &write, &inherited, 0)) {
    result->output = L"CreatePipe failed";
    co_return;
  }
  SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
  STARTUPINFOW startup{sizeof(startup)};
  startup.dwFlags = STARTF_USESTDHANDLES;
  startup.hStdOutput = startup.hStdError = write;
  PROCESS_INFORMATION process{};
  bool started = CreateProcessW(powershell.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
  CloseHandle(write);
  if (!started) {
    result->output = L"PowerShell did not start (" + std::to_wstring(GetLastError()) + L")";
    CloseHandle(read);
    co_return;
  }
  std::string bytes;
  char buffer[4096];
  DWORD got;
  while (ReadFile(read, buffer, sizeof(buffer), &got, nullptr) && got) bytes.append(buffer, got);
  CloseHandle(read);
  WaitForSingleObject(process.hProcess, INFINITE);
  GetExitCodeProcess(process.hProcess, &result->code);
  CloseHandle(process.hProcess);
  CloseHandle(process.hThread);
  // Windows PowerShell writes redirected output in the console's code page, CP950 on Taiwanese Windows.
  int length = MultiByteToWideChar(CP_OEMCP, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
  result->output.resize(length);
  MultiByteToWideChar(CP_OEMCP, 0, bytes.data(), static_cast<int>(bytes.size()), result->output.data(), length);
  while (!result->output.empty() && iswspace(result->output.back())) result->output.pop_back();
}

TextBlock Text(const hstring& text, const Style& style) {
  TextBlock block;
  if (style) block.Style(style);
  block.Text(text);
  block.TextWrapping(TextWrapping::Wrap);
  return block;
}

Windows::Foundation::IAsyncOperation<ContentDialogResult> ShowDialog(ContentDialog dialog, UIElement owner) {
  if (auto element = owner.try_as<IUIElement10>()) {
    dialog.XamlRoot(element.XamlRoot());
    co_return co_await dialog.ShowAsync();
  }
  // Before Windows 10 1903 a dialog shows only among the content of the window, the one there is (OpenElsewhere).
  Grid root = gOpen.front()->root;
  Grid::SetRowSpan(dialog, 2);
  root.Children().Append(dialog);
  ContentDialogResult result = co_await dialog.ShowAsync(ContentDialogPlacement::InPlace);
  if (uint32_t index; root.Children().IndexOf(dialog, index)) root.Children().RemoveAt(index);
  co_return result;
}

}  // namespace ProjectKey::Settings10
