# 更新、移除與個人資料

## 更新

有新版本時，輸入法選單會顯示更新提示。也可以到設定的「更新」頁查看。

| 安裝方式 | 更新方式 |
|---|---|
| macOS 安裝程式 | 在「更新」頁下載並安裝 |
| macOS Homebrew | `brew upgrade --cask project-key` |
| Windows 安裝程式 | 在「更新」頁更新，或執行新版安裝程式 |
| Windows Scoop | `scoop update project-key` |
| Linux 安裝指令 | 在「更新」頁更新，或再執行一次[安裝指令](install.md#linux) |
| Linux Homebrew | 在「更新」頁更新，或執行 `brew upgrade fcitx5-projectkey` 後再執行 `projectkey-link` |

macOS 的選字模型隨程式更新。Windows 與 Linux 可以在「更新」頁單獨下載新的選字模型。

## 移除

| 安裝方式 | 移除方式 |
|---|---|
| macOS 安裝程式 | 從輸入方式清單移除 Project Key，再刪除下列兩個 App |
| macOS Homebrew | `brew uninstall --cask project-key` |
| Windows 安裝程式 | 在「設定 → 應用程式」移除 Project Key |
| Windows Scoop | `scoop uninstall project-key` |
| Linux 安裝指令 | 執行下方的移除指令 |
| Linux Homebrew | `brew uninstall fcitx5-projectkey` |

macOS 以安裝程式安裝時，兩個 App 位於 `~/Library/Input Methods/ProjectKey.app` 與 `~/Applications/Project Key 設定.app`。

以安裝指令安裝的 Linux 版，移除指令如下：

```sh
curl -fsSL https://raw.githubusercontent.com/KoukeNeko/Project-Key/main/platforms/linux/uninstall.sh | sh
```

它會保留 Fcitx5 本身。

## 刪除個人資料

更新與移除都會保留設定、自訂詞與選字紀錄。要全部刪除時，請在移除前到設定的「關於 → 恢復原廠設定」，選擇「一併刪除資料」。這個動作無法復原。

已經移除程式時，依 Wiki 的[解除安裝後移除本機資料](../wiki/settings-and-privacy.md#解除安裝後移除本機資料)手動刪除。

## 移到另一台電腦

詞庫檔案以目前帳戶的金鑰加密，複製到另一台電腦後無法讀取。請在設定中開啟「自訂詞」，複製文字後貼到新電腦的同一處。

## 隱私

輸入的文字、詞庫、學習紀錄與錄音都不會傳出裝置。桌面版只在檢查更新、開啟設定視窗與下載檔案時連線到 GitHub。詳見[網路連線](../wiki/settings-and-privacy.md#網路連線)與[隱私權政策](https://github.com/KoukeNeko/Project-Key/blob/main/PRIVACY.md)。
