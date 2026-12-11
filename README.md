<p align="center">
  <img alt="Project Key：整句「我們把舊的程式重構成模組」，可能選錯的「程式」以底線標出，下方為候選列" src=".github/assets/hero.png" width="780">
</p>

<p align="center">
  <strong>整句輸入、依上下文選字的注音與拼音輸入法。</strong><br>
  整句輸入後一併選字，並標示可能選錯之處。
  macOS、Windows、Linux（Fcitx5）與 iOS 共用同一套組字引擎。
</p>

<p align="center">
  <img alt="macOS 13+" src="https://img.shields.io/badge/MACOS-13%2B-000000?style=for-the-badge&logo=apple&logoColor=white">
  <img alt="Windows 11" src="https://img.shields.io/badge/WINDOWS-11-0078D4?style=for-the-badge">
  <img alt="Linux Fcitx5" src="https://img.shields.io/badge/LINUX-FCITX5-FCC624?style=for-the-badge&logo=linux&logoColor=black">
  <img alt="iOS 17+" src="https://img.shields.io/badge/IOS-17%2B-000000?style=for-the-badge&logo=apple&logoColor=white">
  <img alt="C++20" src="https://img.shields.io/badge/C%2B%2B-20-00599C?style=for-the-badge&logo=cplusplus&logoColor=white">
  <a href="https://github.com/KoukeNeko/Project-Key/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/KoukeNeko/Project-Key?style=for-the-badge&label=RELEASE&color=2196F3"></a>
  <a href="https://github.com/KoukeNeko/Project-Key/releases"><img alt="Downloads" src="https://img.shields.io/github/downloads/KoukeNeko/Project-Key/total?style=for-the-badge&label=DOWNLOADS&color=4CAF50"></a>
  <a href="https://github.com/KoukeNeko/Project-Key/actions/workflows/ci.yml"><img alt="CI" src="https://img.shields.io/github/actions/workflow/status/KoukeNeko/Project-Key/ci.yml?branch=main&style=for-the-badge&label=CI"></a>
</p>

<p align="center">
  <a href="#安裝"><strong>安裝</strong></a>
  · <a href="#主要功能">主要功能</a>
  · <a href="#選字正確率">選字正確率</a>
  · <a href="#常用按鍵">常用按鍵</a>
  · <a href="#更新與移除">更新與移除</a>
  · <a href="#從原始碼建置">從原始碼建置</a>
  · <a href="https://github.com/KoukeNeko/Project-Key/wiki"><strong>Wiki 文件</strong></a>
</p>

## 安裝

**macOS 13 以上，Apple 晶片**

```sh
brew install --cask koukeneko/tap/project-key
```

**Windows 11，x64 或 ARM64**

```sh
scoop bucket add koukeneko https://github.com/KoukeNeko/scoop-bucket
scoop install koukeneko/project-key
```

**Linux（Fcitx5）：Debian、Ubuntu、Fedora、Arch 及其衍生版**

```sh
curl -fsSL https://github.com/KoukeNeko/Project-Key/releases/latest/download/install.sh | sh
```

以一般使用者執行，不加 `sudo`；需要管理員權限時，以 `sudo`（終端機）或 `pkexec`（無終端機）要求密碼。GNOME 須重新登入後生效。

| 發行版 | 安裝方式 | 已測試的桌面 |
|---|---|---|
| Ubuntu 24.04、Kubuntu 24.04 | 套件庫 | GNOME、KDE Plasma（X11 與 Wayland） |
| Ubuntu 22.04、Kubuntu 22.04 | 套件庫* | GNOME 42、KDE Plasma 5.24（X11 與 Wayland） |
| Debian 13 | 套件庫 | GNOME（Wayland） |
| Pop!_OS 24.04 | 套件庫 | COSMIC |
| Fedora 43 | 套件庫 | — |
| Arch 及其衍生版、其他 Debian／Ubuntu／Fedora 版本 | 自原始碼建置（數分鐘） | — |

\* 0.12.2 起；更早的版本須自原始碼建置。sway、Hyprland、niri 等其他 Wayland 合成器與 X11 視窗管理員亦可使用，尚未逐一測試。

**iOS 17 以上：** 從原始碼建置，見 [platforms/ios](platforms/ios/README.md)。

安裝後開啟歡迎視窗，按「加入」即可加入系統輸入法並自動下載最新的選字模型（Linux 安裝指令已自動加入）。

<details>
<summary><strong>其他安裝方式</strong></summary>

- **[最新發行版](https://github.com/KoukeNeko/Project-Key/releases/latest)的檔案：** macOS 的 `.pkg` 或 zip、Windows 的 zip（解壓後執行 `install.ps1`）、Arch 的 `.pkg.tar.zst`
- **Linux 的手動 apt／dnf 套件庫與 Homebrew：** 見 [Linux 桌面整合與進階安裝](https://github.com/KoukeNeko/Project-Key/wiki/Linux-Desktop-Guide)
- **從原始碼建置：** 見[從原始碼建置](#從原始碼建置)與各平台 README

</details>

## 主要功能

- **整句組字與上下文選字**：依前文詞語、字元三元組與字元級 GPT-2 整句模型排序，於整句預覽標出可疑字並以 `Tab` 跳轉。
- **多種輸入方式與鍵盤配置**：支援 5 種注音排列（大千、倚天、許氏、倚天 26 鍵、IBM）與 19 種拼音／雙拼方案；各鍵依系統鍵帽判讀，相容 QWERTZ、AZERTY 等非美式鍵盤。
- **彈性輸入輔助**：省略聲調、注音順序容錯、簡拼、近似音、聯想詞、中英互轉（含正式大小寫如 `ChatGPT`、`iPhone`）、數字鍵盤直接輸入數字／選字，以及日期時間巨集。
- **符號、表情、全形與簡體中文**：內建符號表（`` ` ``）、分類表情符號（`~`）、`Shift+Space` 全半形切換、各 App 獨立狀態記憶，以及可另選專用鍵盤排列的繁簡切換。
- **自訂詞、個人化學習與隱私保護**：支援自訂詞（`+` 或 `Shift+←/→`）、排除詞（按兩次 `Delete`）、即時還原（`Backspace`）、永久選字記憶（`Alt+Backspace` 忘記單筆），並於密碼管理器與安全輸入下自動暫停學習。
- **日文假名輸入（Beta）**：開啟「日文輸入」後，`Shift` 與 `Caps Lock` 也可切換到「日」，以羅馬字或注音輸入假名，再以日文詞彙轉換為漢字。
- **本機語音輸入（選用）**：可於設定下載台灣黑熊 BlackBear-ASR（預設，聽得懂臺灣國語）或 Qwen3-ASR 0.6B 模型並隨時切換，於本機 CPU 進行按住或免持語音辨識，錄音不離開電腦。

詳細說明見 Wiki：[輸入方式與組字規則](https://github.com/KoukeNeko/Project-Key/wiki/Input-Methods)、[設定、隱私與本機資料](https://github.com/KoukeNeko/Project-Key/wiki/Settings-and-Privacy)。

## 選字正確率

盲測集 1,629 句（口語 874 句、新聞 755 句），以注音連續輸入整句、不手動選字，計算整句完全正確的比例。測試集與評測工具見 [tests/fair](tests/fair/README.md) 與 [tools/fair-eval](tools/fair-eval/README.md)；圖表與各語體排名見[盲測頁面](https://koukeneko.github.io/Project-Key/benchmark.html)。

| 輸入法 | 全部 | 口語 | 新聞 | 記憶體 |
|---|---:|---:|---:|---:|
| **Project Key 0.16.0** | **93.0%** | **95.7%** | **89.9%** | **約 72 MB** |
| 0c（靈犀注音）0.2.17 | 90.9% | 92.3% | 89.1% | 543.2 MB |
| 善解（BopoMola）1.1.0 | 89.9% | 95.2% | 83.8% | 254.9 MB |
| macOS 內建注音（macOS 27.3） | 82.1% | 92.4% | 70.1% | 21.3 MB |
| 唯音 5.1.4 | 64.6% | 72.5% | 55.4% | 51.5 MB |
| 小麥注音 3.1.1 | 64.1% | 70.7% | 56.4% | 13.2 MB |
| 簡單注音 3.1.1 | 2.8% | 4.5% | 0.8% | 29.9 MB |
| ㄅ半注音 1.0 | 2.5% | 4.0% | 0.8% | 28.1 MB |

另提供游標前的文字時：

| 輸入法 | 全部 | 口語 | 新聞 |
|---|---:|---:|---:|
| **Project Key 0.16.0** | **94.2%** | **96.8%** | **91.1%** |
| 善解（BopoMola）1.1.0 | 91.3% | 95.8% | 86.1% |

- Project Key 與善解為引擎層級結果：Project Key 0.16.0 搭配 `models-2026-12-11`（舊安裝可於設定視窗更新）；善解依語體選設定，口語句用聊天設定、新聞句用書面設定。其餘為 macOS 安裝版實測（macOS 27.3，Apple M1 Pro）。
- `models-2026-12-11` 沒有用測試集的句子訓練，候選模型以其他評測集挑選。但訓練語料加入政府新聞稿，是看過這份測試集的結果後才決定的，發布前也對候選模型在這份測試集上計分七次，所以 Project Key 這一列不算未見過測試集的結果；`models-2026-12-10` 為 92.4%（另提供前文時 93.7%）。
- 記憶體為 macOS 峰值 footprint；0c 為常駐的三個行程合計（27.4 + 192.9 + 322.9 MB）。Project Key 的記憶體以 `models-2026-12-10` 量得。

## 常用按鍵

| 狀態 | 按鍵 | 動作 |
|---|---|---|
| 組字中 | `Space` | 注音：結束一聲音節，無未完成注音時開啟候選；拼音：送出整句 |
| | `↓` | 開啟候選 |
| | 句尾 `→` | 開啟候選並移到第 2 個 |
| | `Tab` / `Enter` | 依整句預覽送出整句（或轉換中英文）／送出組字 |
| | `Shift+←`、`Shift+→` | 選取音節，按 `Enter` 加入自訂詞 |
| | `` ` ``、`~` | 開啟符號表、表情符號表 |
| | 數字鍵盤 `0–9`、`+ - * / .` | 直接輸入數字與運算符號；開啟「數字鍵盤選字」且候選列顯示中以 `1–9` 選字 |
| 選字中 | `1–9` | 選取該列的字（每列 6–9 欄，預設 6） |
| | `Tab` | 移至下一個可疑處 |
| | `+` | 將反白的候選加入自訂詞 |
| | `Delete` 或 `Shift+Backspace` | 排除反白的候選（按兩次） |
| | `Alt+Backspace` | 忘記反白候選的學習紀錄 |
| | `Backspace` | 加入或排除後立即按下時撤銷；其餘情況關閉候選 |
| 送出後 | `Shift+1–9` | 開啟聯想詞時，送出常接在後面的詞 |
| 任何時候 | 單按 `Shift` / `Caps Lock` | 切換中文與英文，開啟「日文輸入」時也可切到日文（`Caps Lock` 切換須於設定開啟） |
| | `Shift+Space` | 切換全形與半形 |
| | 右 `Alt`（macOS 右 `⌥`） | 按住錄音、放開辨識；連按兩下免持錄音（須開啟語音輸入並下載模型） |

完整按鍵表（含 iOS、滑鼠與朗讀程式操作）見 Wiki：[完整按鍵表](https://github.com/KoukeNeko/Project-Key/wiki/Keybindings)。

## 更新與移除

| | 更新 | 移除 |
|---|---|---|
| macOS | `brew upgrade --cask project-key` | `brew uninstall --cask project-key` |
| Windows | `scoop update project-key` | `scoop uninstall project-key` |
| Linux | 再執行一次安裝指令（或 `apt`／`dnf upgrade`） | `curl -fsSL https://raw.githubusercontent.com/KoukeNeko/Project-Key/main/platforms/linux/uninstall.sh \| sh` |

有新版本時輸入法選單會提示更新；選字模型可於設定的「關於 > 選字模型」直接更新。自訂詞、排除詞、選字紀錄與設定於更新與移除後皆保留。

## 相容性與從原始碼建置

| 平台 | 系統需求 | 建置指令 | 需要工具 |
|---|---|---|---|
| **macOS** | macOS 13+（Apple 晶片） | `platforms/macos/build.sh`，再 `platforms/macos/install.sh` | Xcode / Command Line Tools、CMake |
| **Windows** | Windows 11（x64 / ARM64） | `platforms\windows\build.ps1`，再 `platforms\windows\install.ps1` | Visual Studio 2026、.NET 10 SDK、uv |
| **Linux** | Fcitx5（見上方表格） | `platforms/linux/build.sh`，再 `sudo cmake --install platforms/linux/build` | CMake、Ninja、Fcitx5／Qt／GTK 開發檔 |
| **iOS** | iOS 17+（大千與拼音） | `platforms/ios/build.sh` | Xcode、XcodeGen |

建置腳本會下載 [MCBOPOMOFO_COMMIT](MCBOPOMOFO_COMMIT) 指定的 McBopomofo、產生詞庫並執行引擎測試。下載發行版同款模型可執行 `tools/bigram-trainer/fetch-models.sh`。

## 專案結構與 Wiki

```text
core/engine/        組字、選字與按鍵邏輯（C++20，各平台共用）；測試在 Tests/
platforms/macos/    InputMethodKit 輸入法與設定 App
platforms/windows/  TSF 文字服務（ProjectKey.dll）與引擎伺服器（ProjectKeyServer.exe）
platforms/linux/    Fcitx5 附加元件、候選視窗、Qt/GTK 設定視窗與 GNOME Shell 擴充功能
platforms/ios/      iOS 鍵盤擴充
tools/              上下文模型訓練、選字評測與圖示產生
tests/corpus/       評測語料
distribution/       發行說明
```

更多技術細節請見 **[Project Key Wiki](https://github.com/KoukeNeko/Project-Key/wiki)**：
- [輸入方式與組字規則](https://github.com/KoukeNeko/Project-Key/wiki/Input-Methods)
- [完整按鍵表](https://github.com/KoukeNeko/Project-Key/wiki/Keybindings)
- [設定、隱私與本機資料](https://github.com/KoukeNeko/Project-Key/wiki/Settings-and-Privacy)
- [架構與上下文模型](https://github.com/KoukeNeko/Project-Key/wiki/Architecture-and-Models)
- [Linux 桌面整合與進階安裝](https://github.com/KoukeNeko/Project-Key/wiki/Linux-Desktop-Guide)
- [macOS 與 Windows 平台細節](https://github.com/KoukeNeko/Project-Key/wiki/Windows-and-macOS-Notes)

---

## 授權

Project Key 以 [MIT](LICENSE) 授權發布。詞庫與選字引擎源自 [McBopomofo](https://github.com/openvanilla/McBopomofo)（MIT）。發行版所附上下文模型以 CC BY-SA 4.0 授權，補充詞彙後的詞庫以 LGPL-2.1-or-later 授權；詳見 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

### 商標

macOS、iOS 為 Apple Inc. 的商標，Windows 為 Microsoft Corporation 的商標，Linux 為 Linus Torvalds 的註冊商標。Project Key 與上述公司無任何關聯，名稱僅用於說明支援的系統。
