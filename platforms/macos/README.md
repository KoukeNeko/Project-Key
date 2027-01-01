# macOS 輸入法

以 InputMethodKit 實作的注音與拼音輸入法，候選視窗會依游標處文字大小縮放（以 14 pt 為原尺寸，介於 0.8 至 1.25 倍），於 macOS 26 以上支援 Liquid Glass 外觀。組字與按鍵邏輯位於 `../../core/engine`，與其他平台共用；`Sources/InputController.mm` 負責將按鍵與畫面銜接至 IMK。

## App Sandbox

輸入法和設定 App 都啟用 App Sandbox，語音子程序繼承輸入法的限制。輸入法與語音子程序沒有對外網路權限。輸入法啟動時及每天透過獨立的沙盒 XPC 服務查詢更新，設定 App 可下載更新及語音模型。只有輸入法可在使用者授權後錄音。安裝套件、Homebrew Cask 與 `install.sh` 另外透過非沙盒的 `Contents/Helpers/ProjectKeyRegister` 註冊輸入法並清除過期的沙盒輸入來源快取，無須放寬主程式的沙盒權限。

兩個 App 透過沙盒例外共用 `org.projectkey.SharedSettings` 偏好設定和 `~/Library/Application Support/ProjectKey/` 下的詞庫、學習紀錄與模型。輸入法可讀取 `~/Applications/Project Key 設定.app/`，設定 App 可讀取 `~/Library/Input Methods/ProjectKey.app/`。XPC 服務使用 Sparkle 2 驗證更新清單簽章和套件版本。設定 App 依清單核對下載套件的 SHA-256，再交由 macOS 安裝程式完成安裝。

## 建置與安裝

發行版（Apple 晶片）：

```bash
brew install --cask koukeneko/tap/project-key
```

亦可自 GitHub 發行版下載 `ProjectKey-<版本>-macos.pkg`，安裝至 `~/Library/Input Methods` 與 `~/Applications`，無須管理員密碼。下載 `ProjectKey-<版本>-macos.zip` 者，解壓後打開 `ProjectKey.app` 可選擇下載同版本的 `.pkg`，再開啟套件完成安裝。發行版已以 Developer ID 簽章並經公證；自行建置為 ad-hoc 簽章。`platforms/macos/package.sh` 於 `build.sh` 之後產生 `.pkg`。

自行建置須具備 Xcode（或 Command Line Tools）與 CMake，系統須為 macOS 13 以上：

```bash
platforms/macos/build.sh     # 下載並編譯引擎、產生詞庫、輸出 build/ProjectKey.app 與 build/Project Key 設定.app
platforms/macos/test.sh      # 執行 build.sh 後跑引擎與控制器測試
platforms/macos/install.sh   # 安裝到 ~/Library/Input Methods 並向系統註冊，設定 App 裝到 ~/Applications
```

- 納入上下文模型：先執行 `tools/bigram-trainer/fetch-models.sh` 再執行 `build.sh`。
- 納入語音輸入：以 `PROJECTKEY_LLAMA=<llama.cpp 路徑> platforms/macos/build.sh` 建置。

安裝後開啟歡迎視窗，按「加入」並於「系統設定」詢問時按「允許」，即加入輸入方式；亦可於「系統設定 > 鍵盤 > 輸入方式」加入 Project Key；該清單若無 Project Key，結束「系統設定」，刪除 `$(getconf DARWIN_USER_CACHE_DIR)com.apple.Keyboard-Settings.extension/` 內的 `com.apple.IntlDataCache.le` 與 `com.apple.IntlDataCache.le.kbdx` 後重新開啟，系統即重建該清單。移除方式為刪除 `~/Library/Input Methods/ProjectKey.app` 與 `~/Applications/Project Key 設定.app`，再自輸入方式清單移除。

## 文件與詳細說明

- **按鍵、滑鼠與 VoiceOver 朗讀**：見 [Wiki：完整按鍵表](https://koukeneko.github.io/Project-Key/wiki/keybindings.html)
- **輸入方式與組字規則**：見 [Wiki：輸入方式與組字規則](https://koukeneko.github.io/Project-Key/wiki/input-methods.html)
- **設定、自訂詞、選字紀錄（`choices.txt`、`personal.txt`）與隱私保護**：見 [Wiki：設定、隱私與本機資料](https://koukeneko.github.io/Project-Key/wiki/settings-and-privacy.html)
- **設定 App、通知機制與上下文模型**：見 [Wiki：macOS 與 Windows 平台細節](https://koukeneko.github.io/Project-Key/wiki/platforms.html) 與 [Wiki：架構與上下文模型](https://koukeneko.github.io/Project-Key/wiki/engine.html)

## 開發工具與限制

- `ProjectKey --preview <資料夾>`：將候選視窗數個狀態繪製為 PNG 供設計檢查。
- `ProjectKey --selftest`：檢查模型載入與基本組字。
- 目前僅編譯本機架構（未產出 Universal binary）。

## 模型與更新發版

選字模型隨 macOS 版本發行。舊版下載的 `models/` 目錄會保留，但不再載入。黑熊及 Qwen 語音模型仍由設定 App 分別下載至 `blackbear/` 和 `speech/`，可個別移除。

首次發版前，使用建置後的 `build/sparkle/bin/generate_keys --account ProjectKey` 建立專用金鑰並安全備份。用同一帳號的 `-x` 選項匯出私鑰，將檔案內容存為 GitHub Actions secret `SPARKLE_PRIVATE_KEY`，不要提交私鑰。後續版本須沿用同一把金鑰。發版流程從私鑰導出公鑰，在公證完成後簽署套件及 `appcast.xml`，一併上傳到 GitHub Releases。背景檢查只讀取最新正式版的清單。

本機建置可將 `generate_keys --account ProjectKey -p` 的結果設為 `SPARKLE_PUBLIC_KEY`。未設定時無法驗證更新，仍可從 GitHub 手動下載。XPC 只使用 Sparkle 的資訊查詢，安裝由使用者在 macOS 安裝程式中確認，保留目前使用者的安裝位置。

### 前綴重排實驗（預設關閉）

執行 `defaults write org.projectkey.SharedSettings RefinePrefix -bool true` 後重啟輸入法。還原時改為 `false` 並重啟。此模式在按鍵後的主佇列回呼最多等 11 ms 讓背景模型保留一批前綴，可能延後下一鍵。Enter 會等完整結果，即使超過原本的 30 ms。
