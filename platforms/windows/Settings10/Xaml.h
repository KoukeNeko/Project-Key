// The Windows 10 settings app: the setup, welcome and settings windows of Settings\ (WinUI 3, for
// Windows 11) drawn with the system's own XAML, hosted in Win32 windows (XAML Islands, Windows 10
// 1809 and later), so they look as Windows 10 does and need neither .NET nor the Windows App
// Runtime. This header has what the windows share.
#pragma once

#include <windows.h>
#include <unknwn.h>  // before C++/WinRT, so it can hand out the classic COM interface below
#undef GetCurrentTime  // a macro of windows.h that a XAML method shares its name with

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Input.h>
#include <winrt/Windows.UI.Text.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Input.h>
#include <winrt/Windows.UI.Xaml.Markup.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Media.Animation.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>

#include <array>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "Common/Protocol.h"
#include "Common/Win.h"

namespace ProjectKey::Settings10 {

using namespace winrt;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using winrt::Windows::Foundation::IAsyncAction;
using winrt::Windows::Foundation::IInspectable;
using Protocol::Request;

// The interface language: 0 follows Windows, then 繁體中文, 简体中文, English, 日本語 (the
// InterfaceLanguage value the WinUI 3 window and the text service's menu read too).
int InterfaceSelection();
// The source text in the interface language (common/InterfaceMessages.h).
hstring Tr(const char* source);
// For "%s 次" and its like.
hstring Tr(const char* source, const std::wstring& value);

// A top-level window with XAML content: markup is the content's elements, inside a Grid that
// has the styles below as resources (Load). There is no title bar: a strip above the content moves
// the window and has the caption buttons, as an app of Windows 10's own; the title is the taskbar's.
class XamlWindow {
 public:
  // className tells the kinds apart, for FindWindow. width is in DIPs; with fit, the window keeps
  // the content's height (the content is the Grid's first child), else it opens at height.
  XamlWindow(const wchar_t* className, const wchar_t* markup, double width, double height = 0);
  virtual ~XamlWindow() = default;

  Grid root{nullptr};
  HWND hwnd = nullptr;

  template <class T> T Find(const wchar_t* name) const { return root.FindName(name).as<T>(); }
  Style StyleNamed(const wchar_t* key) const;
  // Runs apply now and again whenever the interface language changes.
  void Localize(std::function<void()> apply);
  void SetTitle(const hstring& title);
  // For a box that takes Chinese. Before Windows 10 1903 no input method types into XAML in a Win32 window:
  // an edit control of Windows' own lies over the box while it has the focus.
  // submit answers Enter there, which the control does not pass on.
  void TypeNatively(TextBox box, std::function<void()> submit = nullptr);
  // Gives the focus from that control back to XAML.
  void LeaveEdit();
  void Show();
  void Close();
  bool closed() const { return closed_; }

  // false keeps the window open (WM_CLOSE).
  std::function<bool()> canClose;
  // The window took the foreground, or another one did.
  std::function<void()> activated, deactivated;

  // For the message loop.
  static bool PreTranslate(MSG* message);
  // Before Windows 10 1903 a thread has XAML in one window only: true when one is open and another was
  // left to the installed settings app, started with `option`.
  static bool OpenElsewhere(const wchar_t* option);
  static void RelocalizeAll();

 private:
  static LRESULT CALLBACK Procedure(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
  static LRESULT CALLBACK DragBarProcedure(HWND bar, UINT message, WPARAM wParam, LPARAM lParam);
  LRESULT Handle(UINT message, WPARAM wParam, LPARAM lParam);
  void ApplyTheme();
  void BindTitleBar();
  void PlaceEdit(HWND edit, TextBox box);
  void OpenEdit(TextBox box, std::function<void()> submit);
  void CloseEdit();
  bool EditKey(const MSG& message);
  void Resize(int width, int height);
  void Fit();
  void Center();
  double Scale() const;

  Hosting::DesktopWindowXamlSource source_;
  HWND island_ = nullptr, dragBar_ = nullptr;
  HWND edit_ = nullptr;  // over edited_ (TypeNatively)
  TextBox edited_{nullptr};
  std::function<void()> submitEdit_;
  FrameworkElement::LayoutUpdated_revoker editMoved_;
  double width_;
  bool fit_, fitted_ = false, shown_ = false, closed_ = false;
  std::vector<std::function<void()>> localized_;
};

// Runs the message loop until the last window closes.
int RunWindows();

// A picker of the interface language, shared by the windows that have one.
inline constexpr const char* kLanguageNames[] = {"跟隨系統", "繁體中文", "简体中文", "English", "日本語"};
void BindLanguagePicker(XamlWindow& window, ComboBox picker);

// HKCU\Software\ProjectKey, as the engine server reads it (core/engine/common/Settings.cpp).
int Read(const wchar_t* name, int fallback);
void Write(const wchar_t* name, int value);
std::wstring ReadText(const wchar_t* name);
void WriteText(const wchar_t* name, const std::wstring& value);
void Forget(const wchar_t* name);

// One request to the engine server, off the UI thread; a server that does not answer within two
// seconds is left alone.
IAsyncAction SendToServer(Request request);

// This program's folder, with a trailing backslash; the installed text service is one folder up.
std::wstring AppFolder();
// Where install.ps1 puts Project Key.
std::filesystem::path InstallFolder();
// PROJECTKEY_DATA_DIR, or %LOCALAPPDATA%\Project Key, as for the engine server.
std::filesystem::path UserData();

// Opens a file, folder or URL as Explorer would; false when nothing opened it.
bool Open(const std::wstring& target);
bool CopyText(HWND owner, const std::wstring& text);

struct PickedFile {
  std::optional<std::wstring> path;  // none when canceled
  bool failed = false;
};
// Asks for a file of the kind, such as *.csv: one to open or, with saveAs, the name offered, one to save.
PickedFile PickFile(HWND owner, const hstring& label, const wchar_t* kind, const wchar_t* saveAs = nullptr);

TextBlock Text(const hstring& text, const Style& style = nullptr);

// Shows the dialog in the window `owner` is in.
Windows::Foundation::IAsyncOperation<ContentDialogResult> ShowDialog(ContentDialog dialog, UIElement owner);

// A file's version (VS_FIXEDFILEINFO), major, minor and patch.
using Version = std::array<WORD, 3>;
std::optional<Version> VersionOf(const std::filesystem::path& file);

// One argument as CommandLineToArgvW reads it back.
std::wstring Quoted(const std::wstring& argument);

struct ScriptResult {
  DWORD code = static_cast<DWORD>(-1);
  std::wstring output;  // all it printed
};
// Runs a script with Windows PowerShell, off the UI thread, as install.ps1 and uninstall.ps1 are run.
IAsyncAction RunScript(std::filesystem::path script, std::vector<std::wstring> arguments, ScriptResult* result);

}  // namespace ProjectKey::Settings10
