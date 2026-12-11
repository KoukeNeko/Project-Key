#include "TextService/LangBarButton.h"

#include <algorithm>
#include <cstdint>
#include <d2d1.h>
#include <olectl.h>
#include <shellapi.h>
#include <string>
#include <dwrite.h>
#include <wrl/client.h>

#include "Common/Layout.h"
#include "Common/Win.h"
#include "InputMenu.h"
#include "TextService/Globals.h"
#include "TextService/TextService.h"

using Microsoft::WRL::ComPtr;

namespace ProjectKey {

namespace {

constexpr DWORD kSinkCookie = 1;
// The taskbar's input mode item; the SDK documents it but declares it in no header.
constexpr GUID kInputModeItem = {0x2c77a81e, 0x41cc, 0x4178, {0xa3, 0xa7, 0x5f, 0x8a, 0x98, 0x75, 0x68, 0xe6}};

// Opens a file of the user's words in their editor, made first with its header when missing, as
// the settings app's 編輯… does (MainWindow.xaml.cs).
void OpenUserFile(const wchar_t* name, const wchar_t* header) {
  wchar_t local[MAX_PATH];
  DWORD length = GetEnvironmentVariableW(L"PROJECTKEY_DATA_DIR", local, MAX_PATH);  // as Server.cpp UserData
  bool overridden = length > 0 && length < MAX_PATH;
  if (!overridden) length = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
  if (length == 0 || length >= MAX_PATH) return;
  std::wstring folder = std::wstring(local, length) + (overridden ? L"" : L"\\Project Key");
  std::wstring file = folder + L"\\" + name;
  if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) {
    CreateDirectoryW(folder.c_str(), nullptr);
    HANDLE handle = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return;
    std::string text = Narrow(header);  // UTF-8 without a BOM, as the engine reads it
    DWORD written;
    WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    CloseHandle(handle);
  }
  ShellExecuteW(nullptr, L"open", file.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void EditPhrases() {
  OpenUserFile(L"phrases.txt",
               L"# 每行一個詞：詞、空白、注音或拼音\n# 音節以 - 連接，中間不留空白\n# 注音一聲不標；其他聲調寫在音節後，輕聲寫 ˙（ㄉㄜ˙）\n# 拼音依目前選用的方案；聲調寫成音節後的 1 到 5（輕聲寫 5），不寫則不限聲調\n# 例：小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ，或 小鍵 xiao3-jian4\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n");
}

void EditExcluded() {
  OpenUserFile(L"exclude-phrases.txt",
               L"# 每行一個不要出現的詞：詞、空白、注音或拼音，格式同自訂詞\n# 選字時按 Delete 也會加到這裡\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n");
}

// Whether the taskbar is light, where the icon has to be dark.
bool LightTaskbar() {
  DWORD light = 0, size = sizeof(light);
  RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme",
               RRF_RT_REG_DWORD, nullptr, &light, &size);
  return light != 0;
}

// The label (繁, 簡 or A) drawn with difference blending over a pixel-snapped square whose fill
// covers the left half (半形) or the whole interior (全形), sized for the taskbar's DPI.
HICON MakeIcon(const wchar_t* label, bool fullWidth) {
  HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
  UINT dpi = taskbar ? GetDpiForWindow(taskbar) : 0;
  int side = dpi ? GetSystemMetricsForDpi(SM_CXSMICON, dpi) : GetSystemMetrics(SM_CXSMICON);
  BITMAPINFO info{};
  info.bmiHeader = {sizeof(BITMAPINFOHEADER), side, -side, 1, 32, BI_RGB};
  void* bits = nullptr;
  HBITMAP color = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  HDC dc = CreateCompatibleDC(nullptr);
  HGDIOBJ old = SelectObject(dc, color);
  ComPtr<ID2D1Factory> factory;
  ComPtr<ID2D1DCRenderTarget> target;
  ComPtr<IDWriteFactory> dwrite;
  ComPtr<IDWriteTextFormat> format;
  D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
      D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
  RECT bounds{0, 0, side, side};
  float s = static_cast<float>(side);
  bool ascii = label[0] < 128;
  if (SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())) &&
      SUCCEEDED(factory->CreateDCRenderTarget(&properties, &target)) && SUCCEEDED(target->BindDC(dc, &bounds)) &&
      SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()))) &&
      SUCCEEDED(dwrite->CreateTextFormat(Layout::kTextFont, nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL, s * (ascii ? 0.76f : 0.74f), L"zh-TW", &format))) {
    format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    ComPtr<ID2D1SolidColorBrush> brush;
    target->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 1.f), &brush);
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    target->BeginDraw();
    target->Clear(D2D1::ColorF(0, 0, 0, 0));
    target->DrawTextW(label, static_cast<UINT32>(wcslen(label)), format.Get(), D2D1::RectF(0, 0, s, s), brush.Get());
    target->EndDraw();
  }
  SelectObject(dc, old);
  DeleteDC(dc);
  if (bits) {
    bool light = LightTaskbar();
    int stroke = std::max(1, side / 16);
    int split = side / 2;
    auto* pixels = static_cast<uint32_t*>(bits);
    for (int y = 0; y < side; y++) {
      for (int x = 0; x < side; x++) {
        uint8_t fg = static_cast<uint8_t>(pixels[y * side + x] >> 24);
        bool onBorder = x < stroke || x >= side - stroke || y < stroke || y >= side - stroke;
        bool inFill = fullWidth || x < split;
        uint8_t bg = (inFill || onBorder) ? 255 : 0;
        uint8_t a = bg > fg ? static_cast<uint8_t>(bg - fg) : static_cast<uint8_t>(fg - bg);
        uint8_t c = light ? 0 : a;
        pixels[y * side + x] =
            (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(c) << 16) | (static_cast<uint32_t>(c) << 8) | c;
      }
    }
  }
  HBITMAP mask = CreateBitmap(side, side, 1, 1, nullptr);
  ICONINFO iconInfo{TRUE, 0, 0, mask, color};
  HICON icon = CreateIconIndirect(&iconInfo);
  DeleteObject(mask);
  DeleteObject(color);
  return icon;
}

}  // namespace

LangBarButton::LangBarButton(TextService* service) : service_(service) {
  AddRefDll();
}

LangBarButton::~LangBarButton() {
  if (sink_) sink_->Release();
  ReleaseDll();
}

STDMETHODIMP LangBarButton::QueryInterface(REFIID riid, void** ppv) {
  if (!ppv) return E_INVALIDARG;
  if (riid == IID_IUnknown || riid == IID_ITfLangBarItem || riid == IID_ITfLangBarItemButton) {
    *ppv = static_cast<ITfLangBarItemButton*>(this);
  } else if (riid == IID_ITfSource) {
    *ppv = static_cast<ITfSource*>(this);
  } else {
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  AddRef();
  return S_OK;
}

STDMETHODIMP_(ULONG) LangBarButton::AddRef() {
  return InterlockedIncrement(&refs_);
}

STDMETHODIMP_(ULONG) LangBarButton::Release() {
  LONG refs = InterlockedDecrement(&refs_);
  if (!refs) delete this;
  return refs;
}

STDMETHODIMP LangBarButton::GetInfo(TF_LANGBARITEMINFO* info) {
  info->clsidService = kClsid;
  info->guidItem = kInputModeItem;
  info->dwStyle = TF_LBI_STYLE_BTN_BUTTON | TF_LBI_STYLE_SHOWNINTRAY;
  info->ulSort = 0;
  wcscpy_s(info->szDescription, L"中／英");
  return S_OK;
}

STDMETHODIMP LangBarButton::GetStatus(DWORD* status) {
  *status = 0;
  return S_OK;
}

STDMETHODIMP LangBarButton::GetTooltipString(BSTR* tooltip) {
  *tooltip = SysAllocString(
      (std::wstring(englishMode_ ? L"英文" : japanese_ ? L"日文" : simplified_ ? L"簡體中文" : L"繁體中文") + (fullWidth_ ? L"，全形" : L"，半形") + L"（按 Shift 切換）")
          .c_str());
  return *tooltip ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP LangBarButton::OnClick(TfLBIClick click, POINT point, const RECT*) {
  if (click == TF_LBI_CLK_LEFT) {
    if (service_) service_->toggleMode();
    return S_OK;
  }
  HMENU menu = CreatePopupMenu();
  for (const MenuItem& item : InputMenu(simplifiedOffered_, simplified_, fullWidth_, release_)) {
    if (item.command == MenuCommand::kSeparator) {
      AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    } else {
      AppendMenuW(menu, MF_STRING | (item.checked ? MF_CHECKED : 0), static_cast<UINT>(item.command), Widen(item.title).c_str());
    }
  }
  HWND owner = GetForegroundWindow();
  UINT chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, point.x, point.y, 0, owner, nullptr);
  DestroyMenu(menu);
  if (chosen) OnMenuSelect(chosen);
  return S_OK;
}

STDMETHODIMP LangBarButton::InitMenu(ITfMenu* menu) {
  for (const MenuItem& item : InputMenu(simplifiedOffered_, simplified_, fullWidth_, release_)) {
    if (item.command == MenuCommand::kSeparator) {
      menu->AddMenuItem(0, TF_LBMENUF_SEPARATOR, nullptr, nullptr, nullptr, 0, nullptr);
      continue;
    }
    std::wstring title = Widen(item.title);
    menu->AddMenuItem(static_cast<UINT>(item.command), item.checked ? TF_LBMENUF_CHECKED : 0, nullptr, nullptr, title.c_str(),
                      static_cast<ULONG>(title.size()), nullptr);
  }
  return S_OK;
}

// The id is the item's MenuCommand (InputMenu.h).
STDMETHODIMP LangBarButton::OnMenuSelect(UINT id) {
  switch (static_cast<MenuCommand>(id)) {
    case MenuCommand::kEditPhrases:
      EditPhrases();
      break;
    case MenuCommand::kEditExcluded:
      EditExcluded();
      break;
    case MenuCommand::kUpdate:  // the settings window's 關於 installs it
    case MenuCommand::kSettings:
      if (service_) service_->showSettings();
      break;
    case MenuCommand::kSimplified:
      if (service_) service_->toggleSimplified();
      break;
    case MenuCommand::kFullWidth:
      if (service_) service_->toggleFullWidth();
      break;
    case MenuCommand::kSeparator:
      break;
  }
  return S_OK;
}

STDMETHODIMP LangBarButton::GetIcon(HICON* icon) {
  *icon = MakeIcon(englishMode_ ? L"A" : japanese_ ? L"あ" : simplified_ ? L"簡" : L"繁", fullWidth_);
  return *icon ? S_OK : E_FAIL;
}

STDMETHODIMP LangBarButton::GetText(BSTR* text) {
  *text = SysAllocString(englishMode_ ? L"英" : japanese_ ? L"日" : L"中");
  return *text ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP LangBarButton::AdviseSink(REFIID riid, IUnknown* sink, DWORD* cookie) {
  if (riid != IID_ITfLangBarItemSink) return CONNECT_E_CANNOTCONNECT;
  if (sink_) return CONNECT_E_ADVISELIMIT;
  if (FAILED(sink->QueryInterface(IID_ITfLangBarItemSink, reinterpret_cast<void**>(&sink_)))) {
    sink_ = nullptr;
    return E_NOINTERFACE;
  }
  *cookie = kSinkCookie;
  return S_OK;
}

STDMETHODIMP LangBarButton::UnadviseSink(DWORD cookie) {
  if (cookie != kSinkCookie || !sink_) return CONNECT_E_NOCONNECTION;
  sink_->Release();
  sink_ = nullptr;
  return S_OK;
}

void LangBarButton::update(bool englishMode, bool japanese, bool fullWidth, bool simplified, bool simplifiedOffered, const std::string& release) {
  englishMode_ = englishMode;
  japanese_ = japanese;
  fullWidth_ = fullWidth;
  simplified_ = simplified;
  simplifiedOffered_ = simplifiedOffered;
  release_ = release;
  if (sink_) sink_->OnUpdate(TF_LBI_ICON | TF_LBI_TEXT | TF_LBI_TOOLTIP);
}

}  // namespace ProjectKey
