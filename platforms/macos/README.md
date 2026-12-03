# macOS 輸入法

以 InputMethodKit 實作的注音與拼音輸入法，候選視窗會依游標處文字大小縮放（以 14 pt 為原尺寸，介於 0.8 至 1.25 倍），於 macOS 26 以上支援 Liquid Glass 外觀。組字與按鍵邏輯位於 `../../core/engine`，與其他平台共用；`Sources/InputController.mm` 負責將按鍵與畫面銜接至 IMK。

## 建置與安裝

發行版（Apple 晶片）：

```bash
brew install --cask koukeneko/tap/project-key
```

亦可自 GitHub 發行版下載 `ProjectKey-<版本>-macos.pkg`，安裝至 `~/Library/Input Methods` 與 `~/Applications`，無須管理員密碼。下載 `ProjectKey-<版本>-macos.zip` 者，解壓後打開 `ProjectKey.app` 即詢問是否安裝，與 `.pkg` 同樣裝至 `~/Library/Input Methods` 與 `~/Applications`。發行版已以 Developer ID 簽章並經公證；自行建置為 ad-hoc 簽章。`platforms/macos/package.sh` 於 `build.sh` 之後產生 `.pkg`。

自行建置須具備 Xcode（或 Command Line Tools）與 CMake，系統須為 macOS 13 以上：

```bash
platforms/macos/build.sh     # 下載並編譯引擎、產生詞庫、跑測試、輸出 build/ProjectKey.app 與 build/Project Key 設定.app
platforms/macos/install.sh   # 安裝到 ~/Library/Input Methods 並向系統註冊，設定 App 裝到 ~/Applications
```

- 納入上下文模型：先執行 `tools/bigram-trainer/fetch-models.sh` 再執行 `build.sh`。
- 納入語音輸入：以 `PROJECTKEY_LLAMA=<llama.cpp 路徑> platforms/macos/build.sh` 建置。

安裝後開啟歡迎視窗，按「加入」即加入輸入方式；亦可於「系統設定 > 鍵盤 > 輸入方式」加入 Project Key。移除方式為刪除 `~/Library/Input Methods/ProjectKey.app` 與 `~/Applications/Project Key 設定.app`，再自輸入方式清單移除。

## 文件與詳細說明

- **按鍵、滑鼠與 VoiceOver 朗讀**：見 [Wiki：完整按鍵表](https://github.com/KoukeNeko/Project-Key/wiki/Keybindings)
- **輸入方式與組字規則**：見 [Wiki：輸入方式與組字規則](https://github.com/KoukeNeko/Project-Key/wiki/Input-Methods)
- **設定、自訂詞、選字紀錄（`choices.txt`、`personal.txt`）與隱私保護**：見 [Wiki：設定、隱私與本機資料](https://github.com/KoukeNeko/Project-Key/wiki/Settings-and-Privacy)
- **設定 App、通知機制與上下文模型**：見 [Wiki：macOS 與 Windows 平台細節](https://github.com/KoukeNeko/Project-Key/wiki/Windows-and-macOS-Notes) 與 [Wiki：架構與上下文模型](https://github.com/KoukeNeko/Project-Key/wiki/Architecture-and-Models)

## 開發工具與限制

- `ProjectKey --preview <資料夾>`：將候選視窗數個狀態繪製為 PNG 供設計檢查。
- `ProjectKey --selftest`：檢查模型載入與基本組字。
- 目前僅編譯本機架構（未產出 Universal binary）。
