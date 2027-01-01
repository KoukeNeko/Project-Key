# Windows 輸入法

以 TSF（Text Services Framework）實作的注音與拼音輸入法，與其他平台共用 `../../core/engine`。

## 架構

| 元件 | 位置 | 職責 |
|---|---|---|
| `ProjectKey.dll` | 載入至每個 App | TSF 文字服務：傳送按鍵、改寫組字區、回報游標位置、提供工作列中／英按鈕；在開始選單與搜尋這類顯示層級高於桌面的介面裡，把候選視窗與中／英標記重現在 App 視窗之上 |
| `ProjectKeyServer.exe` | 每位使用者一個行程 | 持有詞庫、上下文模型、選字紀錄、語音辨識與中／英狀態；繪製候選視窗與中／英標記；讀寫登錄檔設定 |
| `Settings\ProjectKeySettings.exe` | 由輸入法或開始選單開啟 | WinUI 3 設定視窗 |

文字服務與伺服器透過 named pipe `\\.\pipe\ProjectKey-<使用者 SID>-<工作階段 ID>` 溝通，ACL 開放予 AppContainer 與低完整性層級以支援 Store App 與沙盒 App；伺服器僅對一般（非沙盒）App 啟用個人化學習與語音輸入。

### 安全桌面（UAC、登入畫面）

安全桌面上的程式以 SYSTEM 執行，連不到使用者的伺服器。文字服務在安全模式（`TF_TMF_SECUREMODE`）改載入 `ProjectKeySecure.dll`，在行程內跑同一套引擎與候選視窗。此時不學習、不錄音、不開啟設定視窗、不啟動其他程式，只使用安裝目錄的模型。

能否啟用由 Windows 決定：系統帳戶啟用著微軟鍵盤 IME（例如微軟注音）時，同語言的第三方輸入法可能無法在安全桌面打字。

## 組字內容 compartment

自行繪製輸入內容的 App（例如以 `ITfCandidateListUIElement` 收候選字者），可從 thread manager 的 compartment 讀取組字中的內容；`獨立輸入視窗` 開啟、組字區只有全形空白時也一樣。

| 項目 | 內容 |
|---|---|
| GUID | `{64B8E93C-8801-4C98-95AC-2E490DEB23D7}` |
| 取得方式 | `ITfThreadMgr` → `ITfCompartmentMgr::GetCompartment` |
| 型別 | `VT_BSTR`（UTF-16） |
| 格式 | `游標␟字母␟句子`，分隔字元為 U+001F |
| 無組字 | 空字串，或 `VT_EMPTY`（尚未寫入） |

- 游標：十進位數字，字母欄內的位置（UTF-16 單位）。
- 字母：未開啟獨立輸入視窗時組字區會顯示的內容。拼音模式為鍵入的字母（已選定的詞為中文字），注音模式為中文字與注音符號。
- 句子：校對列目前的整句。
- 之後新增的欄位只會接在最後。
- 以 `ITfCompartmentEventSink` 訂閱變更；`OnChange` 可能在輸入法的 edit session 內被呼叫，其中只讀值。

## 建置與安裝

發行版（Windows 10 1809 以上，x64 或 ARM64）：執行發行版的 `ProjectKey-<版本>-windows-<x64|arm64>-setup.exe`，或以 Scoop 安裝：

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
- 移除方式：「設定 > 應用程式」移除 Project Key，或執行 `platforms\windows\uninstall.ps1`（設定保留於 `HKCU\Software\ProjectKey`）。
- 安裝程式：`build.ps1` 另外輸出 `build\ProjectKeySetup.exe`（`Sources\Setup`），後面接上發行版 zip 即成安裝程式（見 `release.yml`）；它解壓到 `%TEMP%`，以 `--setup` 開啟其中的設定程式，由安裝視窗執行 `install.ps1 -Setup` 並加入鍵盤。
- 若啟用「智慧型應用程式控制」（Smart App Control），未簽章的本機建置可能遭到封鎖，`build.ps1` 會提示而不視為測試失敗。

以 `install.ps1` 安裝後開啟歡迎視窗按「加入」即可加入鍵盤清單（安裝程式會自動加入），以 `Win+Space` 切換；更新後已開啟的 App 不必重新開啟：選字、排序與視窗外觀隨伺服器立即更新，新版 DLL 於 App 下次開啟時載入。

### 句子模型記憶體（Windows）

Q4 神經模型（`sentence.bin`、`bidir.bin`、`pkbpe.bin` 及選用 `reward.bin`）預設以零 mmap 單緩衝區隨機讀取串流載入權重，避免整份權重檔常駐於工作集並消除軟缺頁延遲。若需將字元級模型（`sentence.bin`、`bidir.bin`）切回傳統記憶體映射模式，可在啟動引擎前設 `PROJECTKEY_READ_STREAM=0`（`pkbpe.bin` 固定維持單緩衝區串流）；於傳統映射模式下，另可透過 `PROJECTKEY_LAYER_STREAM=1` 啟用逐層歸還權重頁。

## 測試

`build.ps1` 自動執行 `ComposerTest`、`ControllerTest`、`ProtocolTest` 與 `EngineClientTest`。安裝後於已解鎖桌面可執行 `Tests\ServerTest.ps1`、`Tests\TypingTest.ps1`、`Tests\BrowserTest.ps1` 與 `Tests\RestoreKeyboard.ps1`，詳見 [Wiki：macOS 與 Windows 平台細節](https://koukeneko.github.io/Project-Key/wiki/platforms.html)。

## 文件與詳細說明

- **完整按鍵表與朗讀程式**：見 [Wiki：完整按鍵表](https://koukeneko.github.io/Project-Key/wiki/keybindings.html)
- **本機資料保護**：Windows 版使用目前帳戶的 DPAPI 加密中英日文自訂詞、中日文排除詞、選字學習紀錄及打字統計。請透過「設定 → 詞庫與學習」編輯詞彙，直接以文字編輯器覆寫加密檔會造成資料遺失。加密檔通常無法直接移至其他帳戶或電腦使用。詳見[隱私權政策](../../PRIVACY.md)。
- **Windows 11 外觀材質、TSF／IMM32 差異與測試腳本**：見 [Wiki：macOS 與 Windows 平台細節](https://koukeneko.github.io/Project-Key/wiki/platforms.html)
- **上下文模型與架構**：見 [Wiki：架構與上下文模型](https://koukeneko.github.io/Project-Key/wiki/engine.html)

## #101 背景重排實驗

`BackgroundRefine` 現已預設開啟（DWORD 設為 `0` 可退回同步重排）；`TraceRefine` 預設關閉（DWORD 設為 `1` 開啟）。請用同一版 TextService 與 ProjectKeyServer，在 PowerShell 設定目前使用者的 DWORD。先測同步基準（`BackgroundRefine=0`），再測背景模式（`BackgroundRefine=1` 或移除該值）。每次切換後，先完成組字、關閉測試程式，再重啟 ProjectKeyServer 和測試程式。

```powershell
reg.exe add HKCU\Software\ProjectKey /v TraceRefine /t REG_DWORD /d 1 /f
reg.exe add HKCU\Software\ProjectKey /v BackgroundRefine /t REG_DWORD /d 0 /f
```

啟用後，伺服器共用一條重排執行緒，只保留最新工作。TSF 仍優先處理佇列中的按鍵，再用計時器取回該連線的結果。其他連線搶先送出新工作時，舊連線可能要等下一鍵或送出時才重排。送出時若等了 30 ms 仍未完成，會繼續等候有效結果，只有取不到結果才同步重排，因此送出可能超過 30 ms。

用 DebugView 擷取 Win32 OutputDebugString，每種設定各存一份 UTF-8 記錄。只保留含 PK101 的行，避免收集其他程式的除錯資訊。從專案根目錄執行 `python platforms/windows/Tests/RefineTrace.py run.log`。實驗記錄不含按鍵字元或組字內容。量測本身會增加負擔，兩組都要開啟 TraceRefine。

- `PK101` 記錄連線、事件、收到請求的單調時間、等待全域鎖和取得鎖後到準備寫回的微秒數（含鎖外前綴等待）、回覆是否要求重排、實驗模式。背景模式的 refine 包含提交與輪詢，不能當成模型推論耗時。
- `PK101TSF` 記錄執行緒、事件、按鍵 IPC 往返微秒數，以及按鍵訊息時間與上一輪重排請求重疊的毫秒估計值。GetMessageTime 與 GetTickCount 解析度有限，部分 TSF 事件也沒有對應的佇列訊息。零值無法排除短暫等待。IPC 不含 TSF 套用及繪製時間。
- until_last_poll_ms 從伺服器收到按鍵算到同連線最後一筆重排回覆準備完成，包含計時器等待。interrupted 表示下一鍵先到的比例，不能視為模型取消次數。未配對的尾筆不計入。
- 同機同模型暖機後交錯回放，分別測連打、停頓、快速退格、切換視窗、末鍵立刻按 Enter、Tab 或數字選字。比對候選順序及送出文字。另以畫面錄製與效能追蹤核對畫面穩定時間、CPU 和記憶體。

結束時將 `TraceRefine` 設回 0、刪除 `BackgroundRefine`（恢復預設開啟）並重啟。啟用 BackgroundRefine 時，至少有 8 個實體核心的機器會在背景推論批次達 4 列時使用最多 8 條執行緒，含呼叫者，雙向模型則不論列數。較小批次仍上限 4 條。更多執行緒可能增加 CPU 用量。

啟用後，延後的 refine 請求最多等 3.5 ms，讓較長組字的第一批模型前綴留在快取中。這段時間計入 service_ms，可能增加下一鍵的排隊時間。初次按鍵回覆和後續輪詢都不等這批前綴。

核心回放工具 RefineReplay 的 `sync` 是同步基準，`strict` 是原本最多 4 條執行緒的背景模式，`wide` 是本實驗。三者都不涵蓋 TSF 訊息佇列與繪製。每行輸入一串標準注音鍵，保留代表一聲的行尾空白。混打回放將 MixedInput.tsv 第一欄的分段記號 `|` 移除，略過註解，另傳 `core/data` 載入英文與混打詞庫並關閉簡拼。加上候選記錄檔名時，會等重排完成再記錄末鍵的候選列，該輪不計入立即送出延遲。

```sh
RefineReplay data.txt bigram.bin wide < keys
RefineReplay data.txt bigram.bin wide core/data < mixed.keys
RefineReplay data.txt bigram.bin wide core/data candidates.txt < mixed.keys
```

有完整模型時，可從專案根目錄執行 `platforms/windows/build.ps1 -RefineReplay`。這會用原生 MSVC 執行檔依序回放三種模式，從固定的 5,700 句每隔 19 句抽一筆。任一模式送出文字不同就會失敗。各模式另列出 Enter、聲調鍵、峰值工作集與峰值認可記憶體。CI 主機負載不固定，延遲只記錄供比較。
