<p align="center">
  <img src="platforms/linux/fcitx-projectkey.svg" alt="Project Key" width="128">
</p>

<h1 align="center">Project Key</h1>

<p align="center">
  <strong>整句輸入、依上下文選字的注音輸入法。</strong><br>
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
  · <a href="#功能">功能</a>
  · <a href="#常用按鍵">常用按鍵</a>
  · <a href="#更新與移除">更新與移除</a>
  · <a href="#相容性">相容性</a>
  · <a href="#從原始碼建置">從原始碼建置</a>
</p>

<p align="center">
  <img alt="候選視窗：上方整句預覽標出可疑的「程式」，下方為候選列" src=".github/assets/candidate-window.png" width="780">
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

以一般使用者執行，不加 `sudo`；需要管理員權限時，以 `sudo`（終端機）或 `pkexec`（無終端機）要求密碼。安裝程序安裝所需套件、將 Fcitx5 設為輸入法框架並啟用 Project Key。GNOME 須重新登入後生效。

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

安裝後開啟歡迎視窗，按「加入」將 Project Key 加入系統輸入法（Linux 的安裝指令已自動加入，並開啟歡迎視窗）。歡迎視窗自動下載最新的選字模型。亦可於系統的輸入法設定手動加入：macOS 為「系統設定 > 鍵盤 > 輸入方式」，Windows 為「設定 > 時間與語言 > 語言與地區 > 中文（台灣）> 語言選項 > 新增鍵盤」，Linux 為 Fcitx5 設定的「輸入法」。

<details>
<summary><strong>其他安裝方式</strong></summary>

- **[最新發行版](https://github.com/KoukeNeko/Project-Key/releases/latest)的檔案：** macOS 的 `.pkg` 或 zip、Windows 的 zip（解壓後執行 `install.ps1`）、Arch 的 `.pkg.tar.zst`
- **Linux 的 apt、dnf 套件庫與 Homebrew：** 見 [platforms/linux](platforms/linux/README.md#建置與安裝)
- **從原始碼建置：** 見[從原始碼建置](#從原始碼建置)與各平台 README

</details>

## 功能

### 組字

- **整句組字**：整句輸入完畢後一併選字。同音詞分數相近之處於整句預覽中標為可疑，按 Tab 於可疑處之間移動。
- **輸入方式與鍵盤排列**（macOS、Windows、Linux；iOS 的注音只有大千）：設定「輸入方式」頁先選輸入方式，再選其下的鍵盤排列或方案。注音為大千（預設）、倚天、許氏、倚天 26 鍵、IBM；拼音為漢語拼音、注音二式、耶魯拼音、華羅拼音、通用拼音、威妥瑪拼音、國語羅馬字、拉丁化新文字、郵政式拼音、法式拼音、德式拼音；雙拼為微軟、搜狗、小鶴、自然碼、紫光、智能 ABC、拼音加加、國標。許氏與倚天 26 鍵的聲調鍵兼作聲母，於完整音節之後按下時為聲調。各按鍵皆依系統鍵盤配置打出的字（鍵帽上的字），注音、拼音、標點與英文模式皆同，例如 AZERTY 以 Shift 加數字鍵輸入聲調；組字中打出的其他字（如德文的 ü）照原字放入組字區；死鍵（如德文的 ^）交由系統與下一個鍵組合。以下範例皆依大千排列。
- **拼音**：拼出音節後按 2 至 5 為二聲至輕聲，按 1 為一聲；不按聲調時，無法接續拼寫的字母即開始下一個音節，例如 nihao 為「你好」，按 ' 則結束音節，例如 xi'an 為 ㄒㄧ、ㄢ 兩個音節。未加聲調、亦可拆為兩個音節的拼寫，選字時另列拆開後的詞，例如 yue 的「餘額」、xian 的「西安」；選取後即為兩個音節。組字區顯示拼寫的字母，音節以空格分隔，例如「ni hao」；自候選字選取的字詞則顯示為字，整句顯示於候選視窗的預覽列。雙拼的組字區顯示漢語拼音。Backspace 逐一刪除字母與聲調，選取的字詞則整個刪除。空白鍵送出整句，Enter 送出所打的字母（選過字後則送出組字區顯示的內容），↓ 列出候選字，選字時空白鍵同 Enter。模式標示以「拼」代替「ㄅ」，例如「拼半」。漢語拼音與威妥瑪拼音的 ü 以 v 或 ü 鍵輸入（lv 為 ㄌㄩ），威妥瑪拼音的送氣符號為 '（ch'ing 為 ㄑㄧㄥ）；德式拼音的 ä、ö、ü 以 ae、oe、ue 輸入，法式拼音的 ö 以 oe 或 e 輸入。國語羅馬字以拼寫表示聲調，例如 her 為 ㄏㄜˊ，其後不按聲調鍵；一聲的拼寫不分聲調。拼寫相同的音節一併列出，例如郵政式拼音的 king 為 ㄐㄧㄥ 或 ㄑㄧㄥ，chungking 為「重慶」。雙拼每個音節兩鍵，例如小鶴雙拼的 nihc 為「你好」；微軟雙拼的 ; 為 ing，未輸入字母時仍為標點。簡拼開啟時，單一聲母代表以其開頭的音節，兩個注音共用的拼寫除外（威妥瑪拼音的 ch 兼為 ㄐ 與 ㄓ）。標點依漢語拼音排列，例如 , 為「，」；數字鍵盤輸入數字與運算符號，開啟數字鍵盤選字時，候選列顯示中改用於選字。
- **省略聲調**：拼成完整音節後，輸入位置較前的注音即開始下一個音節，並不分聲調比對，例如 ㄖㄣㄨㄟ 為「認為」；輸入音節結尾位置的注音則取代原注音，例如 ㄋㄧ 再按 ㄨ 為 ㄋㄨ。開啟設定中的「省略聲調」（預設關閉；macOS、Windows、Linux）後，後者改為開始下一個音節，例如 ㄕㄉㄜ 為「是的」。
- **注音順序容錯**（簡拼關閉時）：未依聲母、介音、韻母順序輸入的注音，於按下聲調鍵後合併為一個音節，例如 ㄧㄚㄐ 加一聲為 ㄐㄧㄚ、ㄛㄨㄗˋ 為 ㄗㄨㄛˋ。依輸入順序已構成詞語者不合併，例如 ㄨㄗˋ 仍為「污漬」。
- **簡拼**（預設關閉；macOS、Windows、Linux）：單一注音代表以其開頭的音節，例如 ㄨㄇ 為「我們」、ㄎㄧ 為「可以」；尚未結束的音節亦先轉為字。關閉時，於拼成完整音節前輸入已有注音的位置，即取代該注音。
- **近似音**（預設關閉；macOS、Windows、Linux）：一併列出 ㄓ/ㄗ、ㄔ/ㄘ、ㄕ/ㄙ、ㄣ/ㄥ、ㄢ/ㄤ 互換後的字，排在所輸入注音的字之後，不影響預設選字。
- **聯想詞**（macOS、Windows、Linux 預設關閉，iOS 預設開啟）：以 Enter 或 Tab 送出後，候選列列出常接在最後一個詞之後的詞，例如「輸入」之後的「法」；按 Shift 加數字鍵或點選即送出該詞，按 Esc 或其他鍵即關閉。資料為 McBopomofo 的聯想詞表。
- **中英互轉**：於中文模式誤打成英文（如 hello），或於英文模式誤打成注音（如 ji3cl3）或拼音（如 ni3hao3）時，按 Tab 轉換。英文轉注音須含聲調鍵，因此不適用於許氏與倚天 26 鍵。
- **接續前文選字**：組字時參考游標前的漢字，不視為句首。
- **日期與時間**：ㄐㄧㄣㄊㄧㄢ（今天）、ㄗㄨㄛˊㄊㄧㄢ（昨天）、ㄇㄧㄥˊㄊㄧㄢ（明天）的候選詞包括當日的日期與星期，例如「2026/11/11」「民國 115年11月11日」「星期三」；ㄐㄧㄣㄋㄧㄢˊ（今年）、ㄑㄩˋㄋㄧㄢˊ（去年）、ㄇㄧㄥˊㄋㄧㄢˊ（明年）包括年份，例如「民國115年」「丙午年」；ㄒㄧㄢˋㄗㄞˋ（現在）包括目前時間。格式與 McBopomofo 相同，不含時區名稱。

### 符號與全形

以下功能適用於 macOS、Windows 與 Linux。

- **符號表**：按反引號鍵（`` ` ``）開啟符號表，按大寫字母切換至該字母的清單。
- **表情符號**：按 `~` 依分類開啟表情符號表，第一項為全形波浪號 `～`；於分類中按 Esc 返回分類清單。輸入詞語時，候選詞之後亦列出對應的表情符號；資料取自 Unicode CLDR 的繁體中文註解。
- **全形輸入**：按 Shift+Space 切換全形與半形（可於設定關閉），亦可從輸入法選單切換。
- **各 App 分開記住中英與全形**（預設關閉）：開啟後，中／英與全形／半形依 App 分別記住，切到另一個 App 時恢復該 App 上次的狀態；未曾輸入過的 App 從中文、半形開始。關閉時所有 App 共用同一個狀態。
- **簡體中文**：開啟設定「輸入方式」頁「簡體中文」的「啟用」後，送出的字即逐字轉為簡體（OpenCC 的字表），輸入法選單也出現「簡體中文」可切換繁簡；同組的切換繁簡開啟後，按 Ctrl+Shift+F（macOS 為 ⌃⇧F；Linux 可於「繁簡切換鍵」改用其他鍵）即切換，游標下方短暫顯示模式標示。同組的「輸入方式」預設「與繁體相同」，也可另選，例如繁體用大千、簡體用漢語拼音；兩者不同時，切換繁簡即一併切換排列，組字中的內容先送出。模式標示顯示語言與寬度，開啟簡體中文時另顯示繁簡，例如「ㄅ半」「Ａ全簡」「拼半簡」。關閉「簡體中文」時一律送出繁體，選單不顯示切換，同組的其他設定無法使用。

### 詞庫與學習

以下功能適用於 macOS、Windows 與 Linux。

- **自訂詞**：選字時按 `+`，將反白的候選加入 `phrases.txt`；近似音的字不可加入。組字時以 Shift+←、Shift+→ 選取兩個以上已有聲調的音節，按 Enter 即將其加入為詞。
- **排除詞**：選字時按兩次 Delete（無 Delete 鍵的鍵盤可按 Shift+Backspace），將反白的候選寫入 `exclude-phrases.txt`，此後不再列出。
- **還原**：以 `+` 加入或排除後，立即按 Backspace 即撤銷該次變更。
- **語音輸入**（選用；macOS、Windows、Linux）：開啟設定「語音輸入」頁的「語音輸入」並下載其下的語音模型（Qwen3-ASR 0.6B，約 1 GB）後，按住右 Alt（macOS 為右 Option；Linux 可於「語音輸入鍵」改用其他鍵）說話，放開後即輸入所說的話（中文為繁體字；整段說英文時照原文）；連按兩下則持續錄音，再按一次輸入，按 Esc 取消。錄音時中／英標示顯示音量，辨識在本機的 CPU 執行，錄音不離開電腦。句首與分句處的「嗯、呃、欸」不輸入；自訂詞一併提供給模型，使其採用相同寫法。macOS 第一次使用時須允許麥克風。
- **記住選過的字**：相同上下文下優先選取曾選過的字，並自送出的文字學習常用說法；學習結果隨輸入量增加逐步淡化。資料僅存於本機，詳見各平台 README。

## 常用按鍵

| 狀態 | 按鍵 | 動作 |
|---|---|---|
| 組字中 | Space | 結束一聲音節；無未完成的注音時開啟候選 |
| | ↓ | 開啟候選 |
| | Tab | 依整句預覽送出整句 |
| | Enter | 送出整句 |
| | Shift+←、Shift+→ | 選取音節；選取後按 Enter 加入自訂詞 |
| | `` ` ``、`~` | 開啟符號表、表情符號表 |
| 選字中 | 1–9 | 選取該列的字（每列欄數可設為 6 至 9，預設 6） |
| | Tab | 移至下一個可疑處 |
| | `+` | 將反白的候選加入自訂詞 |
| | Delete 或 Shift+Backspace | 排除反白的候選（按兩次） |
| | Backspace | 加入或排除後立即按下時撤銷；其餘情況關閉候選 |
| 送出後 | Shift+1–9 | 開啟聯想詞時，送出常接在後面的詞 |
| 任何時候 | 單按 Shift | 切換中文與英文 |
| | Caps Lock | 開啟設定中的「Caps Lock 切換中英」（預設關閉）時，切換中文與英文；未開啟時，大寫鎖定亮起亦不影響中文模式，字母仍為注音 |
| | Shift+Space | 切換全形與半形 |
| | 按住右 Alt（macOS 為右 ⌥；Linux 為設定的語音輸入鍵） | 開啟「語音輸入」並下載語音模型時錄音，放開後輸入所說的話；連按兩下則持續錄音，再按一次輸入 |
| 候選視窗 | 滑鼠點選候選字 | 選取該字（iOS 為觸控，並送出整句） |
| | 滑鼠點選列尾的頁碼或箭頭 | 展開或收合候選格線（macOS、Windows、Linux） |

完整按鍵表見各平台 README。

## 更新與移除

| | 更新 | 移除 |
|---|---|---|
| macOS | `brew upgrade --cask project-key` | `brew uninstall --cask project-key` |
| Windows | `scoop update project-key` | `scoop uninstall project-key` |
| Linux | 再執行一次安裝指令；自套件庫安裝者亦可 `apt upgrade`、`dnf upgrade` | `curl -fsSL https://raw.githubusercontent.com/KoukeNeko/Project-Key/main/platforms/linux/uninstall.sh \| sh` |

有新版本時，輸入法選單會顯示「更新到 X」，選取後開啟設定進行更新；可於設定的「關於 > 自動檢查更新」關閉。自訂詞、排除詞、選字紀錄與設定於更新與移除後皆保留。新的選字模型可於 macOS、Windows、Linux 設定的「關於 > 選字模型」下載，無須重新安裝。Windows 上正在使用舊版的 App 須重新開啟才會改用新版；Linux 的 GNOME 須重新登入，才會載入新版擴充功能。

## 相容性

- **macOS** 13 以上，Apple 晶片；候選視窗於 macOS 26 以上可採用 Liquid Glass
- **Windows** 11，x64 或 ARM64；設定視窗使用 Windows 11 內建的 Windows App Runtime 2
- **Linux** 上的 Fcitx5：發行版與桌面見[安裝](#安裝)的表格
- **iOS** 17 以上的鍵盤擴充，採大千排列或拼音；不含整句模型
- **鍵盤排列**（macOS、Windows、Linux）：大千、倚天、許氏、倚天 26 鍵、IBM，以及十九種拼音（含八種雙拼）；iOS 為大千與十九種拼音

## 從原始碼建置

| 平台 | 指令 | 需要 |
|---|---|---|
| macOS | `platforms/macos/build.sh`，再 `platforms/macos/install.sh` | Xcode 或 Command Line Tools、CMake，macOS 13 以上 |
| Windows | `platforms\windows\build.ps1`，再 `platforms\windows\install.ps1` | Visual Studio 2026（C++ 桌面開發）、.NET 10 SDK、uv |
| Linux | `platforms/linux/build.sh`，再 `sudo cmake --install platforms/linux/build` | CMake、Ninja、Fcitx5 與 Qt 等開發檔 |
| iOS | `platforms/ios/build.sh` | Xcode、XcodeGen |

建置腳本下載 [MCBOPOMOFO_COMMIT](MCBOPOMOFO_COMMIT) 指定版本的 McBopomofo，產生詞庫，編譯並執行引擎測試，產出位於各平台的 `build/`。

## 專案結構

```
core/engine/        組字、選字與按鍵邏輯，各平台共用；測試在 Tests/
platforms/macos/    InputMethodKit 輸入法
platforms/windows/  TSF 文字服務（ProjectKey.dll）與引擎伺服器（ProjectKeyServer.exe）
platforms/linux/    Fcitx5 附加元件、候選視窗、設定視窗與 GNOME Shell 擴充功能
platforms/ios/      鍵盤擴充
tools/              上下文模型訓練、選字評測與圖示產生
tests/corpus/       評測語料
distribution/       發行說明，由發行流程讀取
```

輸入法邏輯集中於共用引擎：各平台將按鍵交由 Controller 處理，再依 Controller 產生的 `PanelContent` 繪製候選視窗。

```mermaid
flowchart TB
  subgraph platforms["各平台：接收按鍵、送出文字、繪製候選視窗"]
    direction LR
    mac["macOS<br>InputMethodKit 輸入法<br>CandidatePanel"]
    subgraph win["Windows"]
      direction LR
      tsf["TSF 文字服務<br>ProjectKey.dll<br>（載入每個 App）"] <-- "named pipe" --> server["引擎伺服器<br>ProjectKeyServer.exe<br>（每位使用者一個）"]
    end
    linux["Linux<br>Fcitx5 附加元件<br>Panel（Cairo、Pango）"]
    ios["iOS<br>鍵盤擴充"]
  end

  subgraph core["core/engine（C++，各平台共用）"]
    direction LR
    controller["Controller<br>按鍵狀態機"] --> composer["Composer<br>注音組字、整句與候選"]
    composer --> ranking["Bigram、CharModel<br>依上下文排序、標出可疑處"]
    composer --> sentence["SentenceModel<br>整句候選重新排序（選用）"]
    composer --> personal["PersonalModel<br>記住選過與送出過的字"]
  end

  subgraph data["資料"]
    direction LR
    mcb["McBopomofo 詞庫"]
    models["上下文模型與補詞詞庫<br>（tools/bigram-trainer）"]
  end

  mac & server & linux & ios -- "按鍵" --> controller
  controller -- "PanelContent" --> platforms
  mcb --> composer
  models --> ranking

  subgraph screens["Linux 候選視窗的顯示方式"]
    direction LR
    x11["X11Screen<br>X11 視窗（含 XWayland）"]
    wayland["WaylandScreen<br>input-method-v2 popup"]
    gnome["GnomeScreen<br>經 D-Bus 交給 GNOME Shell 擴充功能"]
  end
  linux --> screens
```

## 上下文模型

`tools/bigram-trainer` 本機腳本以維基百科與立法院公報訓練下列兩個模型；發行版所附的模型另納入臺灣正體網頁、問答、維基新聞與 Common Voice 等混合語料（詳見 [MODELS-NOTICE.txt](tools/bigram-trainer/MODELS-NOTICE.txt)）。建置時若模型檔存在即一併納入，發行版亦附有這兩個模型。

- `bigram.bin`：詞 bigram 與 trigram，依前兩個詞選字（約 190 MB）。
- `chars.bin`：字 trigram，補足詞模型未收錄的詞對（約 126 MB）。

```bash
platforms/macos/build.sh            # 先建置一次，取得 McBopomofo 的詞庫
tools/bigram-trainer/train.sh       # 下載訓練文字並訓練，約 10 分鐘
platforms/macos/build.sh            # 再建置一次，將模型納入 App
```

`tools/bigram-trainer/fetch-models.sh` 下載發行版所用的同一組檔案，無須自行訓練。

選字評測工具位於 [tools/corpus-evaluator](tools/corpus-evaluator/)。

### 資料處理流程

```mermaid
flowchart LR
  subgraph src["來源"]
    direction TB
    wiki["中文維基百科<br>20231101 第一個分片"]
    gazette["立法院公報<br>第 11 屆"]
    chewing["新酷音詞庫<br>libchewing-data"]
    mcb["McBopomofo data.txt"]
  end

  wiki & gazette --> extract["extract.py<br>取出段落"]
  extract --> opencc["OpenCC s2twp<br>轉臺灣正體，布、台、帳改回"]
  opencc --> text[("訓練文字<br>text-N.txt")]

  chewing & mcb & text --> supplement["supplement.py、mine.cpp<br>補詞：新酷音獨有的詞、<br>常相連的詞＋單字"]
  supplement --> lexicon[("data.txt<br>補詞後的詞庫")]

  lexicon & text --> train["train.cpp<br>依詞庫斷詞，數詞對"]
  text --> chars["chars.cpp<br>數單字、字對、三字組"]
  train --> bigram[("bigram.bin<br>詞 bigram、trigram")]
  chars --> charbin[("chars.bin<br>字 trigram")]

  text --> lm["prepare.py、train.py、export.py<br>字元級 GPT-2（需 CUDA）"]
  lm --> sentence[("sentence.bin<br>選用")]

  lexicon & bigram & charbin & sentence --> release["gh release models-YYYY-MM-DD<br>fetch-models.sh 下載並核對 SHA-256"]
  release --> app["建置進輸入法<br>或在設定下載"]
```

### 整句模型（選用）

詞模型僅依據前兩個詞評分，出現次數極少的詞對可能取得過高的分數，例如將「網頁太單調了」選為「網液態單調了」。`sentence.bin` 為約 1,400 萬參數的字元級 GPT-2；組字器依字面去重後取分數最高的 10 個整句候選，連同游標前最多 16 個漢字的前文交由模型評估整句的語言機率並重新排序。此檔案與上述兩個模型置於同一資料夾，建置時若存在即一併納入，發行版與 `fetch-models.sh` 亦包含此檔案；未提供時不重新排序。

```bash
tools/bigram-trainer/train.sh                                               # 產生訓練文字
python3 -I tools/lm-trainer/prepare.py <資料目錄> < tools/bigram-trainer/.cache/text-200000000.txt
python tools/lm-trainer/train.py <資料目錄> <模型目錄> --size small            # 需要 CUDA，約 20 分鐘
python tools/lm-trainer/export.py <模型目錄> tools/bigram-trainer/.cache/sentence.bin
```

以維基百科第一個分片共 8,100 萬字訓練後，評測語料的整句正確數由 224/240 提升至 229/240；另以 2,000 句未參與訓練的維基百科句子評測，由 1,353 句提升至 1,448 句。於 Intel Core i7-12700K 上，每鍵處理時間的 P95 由約 1 毫秒增加至約 20 毫秒。執行時權重維持半精度（FP16）存放，並搭配快取上限（512 節點）以壓低常駐記憶體，但整體用量仍超出 iOS 鍵盤擴充功能的限制，故 iOS 建置不納入此模型。

---

## 授權

Project Key 以 [MIT](LICENSE) 授權發布。詞庫與選字引擎源自 [McBopomofo](https://github.com/openvanilla/McBopomofo)（MIT）。發行版所附的上下文模型以 CC BY-SA 4.0 授權，補充詞彙後的詞庫以 LGPL-2.1-or-later 授權；上述資料檔、其他第三方內容及訓練文字的授權，詳見 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

### 商標

macOS、iOS 為 Apple Inc. 的商標，Windows 為 Microsoft Corporation 的商標，Linux 為 Linus Torvalds 的註冊商標。Project Key 與上述公司無任何關聯，名稱僅用於說明支援的系統。
