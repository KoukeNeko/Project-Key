# 安裝與加入輸入法

安裝檔都在 [GitHub 的最新發行版](https://github.com/KoukeNeko/Project-Key/releases/latest)。請只從這裡或下列套件管理員取得。

| 平台 | 需求 |
|---|---|
| macOS | macOS 13 以上，Apple 晶片 |
| Windows | Windows 10 1809 以上，x64 或 ARM64 |
| Linux | Fcitx5，發行版支援見[下方](#linux) |

## macOS

1. 下載 `.pkg` 並開啟，依安裝程式的指示完成安裝。
2. 在歡迎視窗按「加入」，系統詢問時按「允許」。
3. 從選單列的輸入法選單選擇 Project Key。

也可以用 Homebrew 安裝：

```sh
brew install --cask koukeneko/tap/project-key
```

沒有看到歡迎視窗時，可在「系統設定 → 鍵盤 → 輸入方式」手動加入 Project Key。

## Windows

1. 在「設定 → 系統 → 系統資訊」查看「系統類型」，確認電腦是 x64 或 ARM。
2. 下載檔名含 `windows-x64-setup.exe` 或 `windows-arm64-setup.exe` 的安裝程式。
3. [核對檔案](#核對-windows-安裝檔)後執行，並在 Windows 要求管理員權限時同意。
4. 按 `Win`＋`空白鍵` 切換到 Project Key。安裝程式已自動加入輸入法。

已安裝 Scoop 時，可改用：

```powershell
scoop bucket add koukeneko https://github.com/KoukeNeko/scoop-bucket
scoop install koukeneko/project-key
```

### 核對 Windows 安裝檔

Windows 安裝檔目前沒有數位簽章，下載或執行時可能出現警告。執行前請在 PowerShell 計算檔案的 SHA-256：

```powershell
Get-FileHash "$HOME\Downloads\ProjectKey-*-setup*.exe" | Format-List Path, Hash
```

將 `Hash` 與發行頁「Files · 檔案」表格的 SHA-256 比對，英文大小寫不影響結果。兩者不同時請勿執行，刪除檔案後重新下載。

- **Windows 已保護您的電腦**（SmartScreen）　核對無誤後，按「其他資訊」，再按「仍要執行」。公司或學校管理的電腦可能沒有這個選項。
- **智慧型應用程式控制**（Windows 11）　這項功能可能直接封鎖未簽章的程式，而且無法為單一程式設定例外。改用 Scoop 也可能遭到封鎖。不建議為了安裝 Project Key 關閉這項保護。

## Linux

以一般使用者執行，不加 `sudo`。需要管理員權限時，安裝程式會詢問密碼。

```sh
curl -fsSL https://github.com/KoukeNeko/Project-Key/releases/latest/download/install.sh | sh
```

安裝程式會設定 Fcitx5 並加入 Project Key。**使用 GNOME 時，請登出再登入**，候選視窗才會正常顯示。

| 發行版 | 安裝方式 |
|---|---|
| Ubuntu 與 Kubuntu 22.04、24.04，Debian 13，Pop!_OS 24.04，Fedora 43（僅限 x86_64） | 透過套件庫安裝 |
| openSUSE Leap 16.0、Arch 及其衍生版、Gentoo、其他 Debian／Ubuntu／Fedora 版本，以及 ARM64 等其他架構 | 下載建置工具後從原始碼建置，通常需要數分鐘 |

手動設定套件庫、Homebrew 與各桌面的差異，見 [Linux 桌面整合與進階安裝](../wiki/linux-desktop-guide.md)。

## 下一步

切換到 Project Key 後，[打出第一句話](first-sentence.md)。
