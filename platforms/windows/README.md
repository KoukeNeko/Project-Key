# Windows 輸入法

以 TSF（Text Services Framework）實作的注音與拼音輸入法，與其他平台共用 `../../core/engine`。

## 架構

| 元件 | 位置 | 職責 |
|---|---|---|
| `ProjectKey.dll` | 載入至每個 App | TSF 文字服務：傳送按鍵、改寫組字區、回報游標位置、提供工作列中／英按鈕 |
| `ProjectKeyServer.exe` | 每位使用者一個行程 | 持有詞庫、上下文模型、選字紀錄、語音辨識與中／英狀態；繪製候選視窗與中／英標記；讀寫登錄檔設定 |
| `Settings\ProjectKeySettings.exe` | 由輸入法或開始選單開啟 | WinUI 3 設定視窗 |

文字服務與伺服器透過 named pipe `\\.\pipe\ProjectKey-<使用者 SID>` 溝通，ACL 開放予 AppContainer 與低完整性層級以支援 Store App 與沙盒 App；伺服器僅對一般（非沙盒）App 啟用個人化學習與語音輸入。

## 建置與安裝

發行版（Windows 11，x64 或 ARM64）：

```powershell
scoop bucket add koukeneko https://github.com/KoukeNeko/scoop-bucket
scoop install koukeneko/project-key
```

自行建置須具備 Visual Studio 2026（「使用 C++ 的桌面開發」，含 Windows SDK）、.NET 10 SDK 與 [uv](https://docs.astral.sh/uv/)（設定視窗使用 Windows 11 內建的 Windows App Runtime 2）：

```powershell
platforms\windows\build.ps1      # 下載並編譯引擎、產生詞庫、跑測試，輸出到 build\out
platforms\windows\install.ps1    # 安裝到 C:\Program Files\Project Key 並註冊（須管理員權限）
```

- 納入上下文模型：先以 Git Bash 執行 `tools/bigram-trainer/fetch-models.sh` 再建置。
- 納入語音輸入：以 `-Llama <llama.cpp 路徑>` 或環境變數 `PROJECTKEY_LLAMA` 執行 `build.ps1`。
- 移除方式：執行 `platforms\windows\uninstall.ps1`（設定保留於 `HKCU\Software\ProjectKey`）。
- 若啟用「智慧型應用程式控制」（Smart App Control），未簽章的本機建置可能遭到封鎖，`build.ps1` 會提示而不視為測試失敗。

安裝後開啟歡迎視窗按「加入」即可加入鍵盤清單，以 `Win+Space` 切換；更新後已開啟的 App 不必重新開啟：選字、排序與視窗外觀隨伺服器立即更新，新版 DLL 於 App 下次開啟時載入。

## 測試

`build.ps1` 自動執行 `ComposerTest`、`ControllerTest` 與 `ProtocolTest`。安裝後於已解鎖桌面可執行 `Tests\ServerTest.ps1`、`Tests\TypingTest.ps1`、`Tests\BrowserTest.ps1` 與 `Tests\RestoreKeyboard.ps1`，詳見 [Wiki：macOS 與 Windows 平台細節](https://github.com/KoukeNeko/Project-Key/wiki/Windows-and-macOS-Notes)。

## 文件與詳細說明

- **完整按鍵表與朗讀程式**：見 [Wiki：完整按鍵表](https://github.com/KoukeNeko/Project-Key/wiki/Keybindings)
- **設定、自訂詞、選字紀錄（`choices.txt`、`personal.txt`）與隱私保護**：見 [Wiki：設定、隱私與本機資料](https://github.com/KoukeNeko/Project-Key/wiki/Settings-and-Privacy)
- **Windows 11 外觀材質、TSF／IMM32 差異與測試腳本**：見 [Wiki：macOS 與 Windows 平台細節](https://github.com/KoukeNeko/Project-Key/wiki/Windows-and-macOS-Notes)
- **上下文模型與架構**：見 [Wiki：架構與上下文模型](https://github.com/KoukeNeko/Project-Key/wiki/Architecture-and-Models)
