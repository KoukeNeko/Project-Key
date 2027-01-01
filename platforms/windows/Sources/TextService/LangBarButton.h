// The 中／英 button Windows shows in the taskbar next to the keyboard
// indicator: it shows 繁, 簡 or A over a half (半形) or full (全形) background;
// a click switches, and its menu opens the settings.
#pragma once

#include <ctfutb.h>
#include <msctf.h>

#include <string>
#include <vector>

#include "common/InputMenu.h"

#include "common/GameApps.h"

namespace ProjectKey {

class TextService;

class LangBarButton : public ITfLangBarItemButton, public ITfSource {
 public:
  explicit LangBarButton(TextService* service);

  // IUnknown
  STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
  STDMETHODIMP_(ULONG) AddRef() override;
  STDMETHODIMP_(ULONG) Release() override;

  // ITfLangBarItem
  STDMETHODIMP GetInfo(TF_LANGBARITEMINFO* info) override;
  STDMETHODIMP GetStatus(DWORD* status) override;
  STDMETHODIMP Show(BOOL) override { return E_NOTIMPL; }
  STDMETHODIMP GetTooltipString(BSTR* tooltip) override;

  // ITfLangBarItemButton
  STDMETHODIMP OnClick(TfLBIClick click, POINT point, const RECT* area) override;
  STDMETHODIMP InitMenu(ITfMenu* menu) override;
  STDMETHODIMP OnMenuSelect(UINT id) override;
  STDMETHODIMP GetIcon(HICON* icon) override;
  STDMETHODIMP GetText(BSTR* text) override;

  // ITfSource
  STDMETHODIMP AdviseSink(REFIID riid, IUnknown* sink, DWORD* cookie) override;
  STDMETHODIMP UnadviseSink(DWORD cookie) override;

  void update(bool englishMode, bool japanese, int cangjie, bool fullWidth, bool simplified, bool simplifiedOffered, bool widthOffered, const std::string& release, GameState game);
  void detach() { service_ = nullptr; }

 private:
  ~LangBarButton();
  std::vector<MenuItem> menuItems() const;
  LONG refs_ = 1;
  TextService* service_;
  ITfLangBarItemSink* sink_ = nullptr;
  bool englishMode_ = false;
  bool japanese_ = false;
  int cangjie_ = 0;
  bool widthOffered_ = true;
  bool fullWidth_ = false;
  bool simplified_ = false;
  bool simplifiedOffered_ = true;  // 簡體中文 is on in the settings: the menu offers 繁/簡
  std::string release_;  // a newer release to update to, which opens the settings; empty for none
  GameState game_ = GameState::kNotOffered;
};

}  // namespace ProjectKey
