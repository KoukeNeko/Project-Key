# Linux 輸入法

以 Fcitx5 實作的注音與拼音輸入法，與其他平台共用 `../../core/engine`。已測試環境涵蓋 Ubuntu 24.04／22.04（GNOME 與 KDE Plasma，X11 與 Wayland）、Debian 13（GNOME Wayland）與 Pop!_OS 24.04（COSMIC）。

## 安裝與移除

以一般使用者執行（毋須加 `sudo`；需要管理員權限時由 `sudo` 或 `pkexec` 要求密碼）：

```sh
curl -fsSL https://github.com/KoukeNeko/Project-Key/releases/latest/download/install.sh | sh
```

再次執行即更新並修復設定；自套件庫安裝者亦可隨系統更新（`apt upgrade`、`dnf upgrade`）。移除：

```sh
curl -fsSL https://raw.githubusercontent.com/KoukeNeko/Project-Key/main/platforms/linux/uninstall.sh | sh
```

手動 apt／dnf 套件庫、Arch `PKGBUILD`、Homebrew（Linux）與 `install.sh` 完整步驟，見 [Wiki：Linux 桌面整合與進階安裝](https://github.com/KoukeNeko/Project-Key/wiki/Linux-Desktop-Guide)。

## 從原始碼建置

須具備 CMake、Ninja、C++20 編譯器、Python 3，以及 Fcitx5、Enchant、Cairo、Pango、Wayland（含 `wayland-scanner`）與 Qt（Plasma 6 用 Qt 6，Plasma 5 用 `qtbase5-dev`）開發檔；GNOME 版設定視窗另須 `libadwaita`（1.5+）、`libsoup 3` 與 `json-glib`。

Debian／Ubuntu 範例：

```sh
sudo apt install cmake ninja-build g++ python3 git libfcitx5core-dev libfcitx5config-dev libfcitx5utils-dev fcitx5-modules-dev libenchant-2-dev libxcb1-dev libxcb-xkb-dev libcairo2-dev libpango1.0-dev libwayland-dev qt6-base-dev libadwaita-1-dev libsoup-3.0-dev libjson-glib-dev hunspell-en-us fonts-noto-cjk
platforms/linux/build.sh                       # 編譯引擎與附加元件、產生詞庫並執行測試
sudo cmake --install platforms/linux/build     # 安裝到 /usr
```

- 納入語音輸入：`tools/fetch-llama.sh <資料夾>`，再執行 `PROJECTKEY_LLAMA=<資料夾> platforms/linux/build.sh`。
- 手動安裝後重新啟動 Fcitx5（`fcitx5 -r`），並執行 `projectkey-settings --welcome` 加入輸入法；GNOME 上須啟用「Project Key」擴充功能並重新登入。
- 移除 `cmake --install` 安裝的檔案：`sudo xargs rm < platforms/linux/build/install_manifest.txt`。

## 文件與詳細說明

- **X11／Wayland／GNOME／KDE／COSMIC 整合、模糊特效、Fcitx5 主題與手動安裝**：見 [Wiki：Linux 桌面整合與進階安裝](https://github.com/KoukeNeko/Project-Key/wiki/Linux-Desktop-Guide)
- **完整按鍵表**：見 [Wiki：完整按鍵表](https://github.com/KoukeNeko/Project-Key/wiki/Keybindings)
- **設定、自訂詞與本機資料**：見 [Wiki：設定、隱私與本機資料](https://github.com/KoukeNeko/Project-Key/wiki/Settings-and-Privacy)
- **架構與上下文模型**：見 [Wiki：架構與上下文模型](https://github.com/KoukeNeko/Project-Key/wiki/Architecture-and-Models)
