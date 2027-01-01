# 疑難排解

## 安裝與切換

### macOS 的輸入方式清單沒有 Project Key

結束「系統設定」，在終端機執行下列指令清除清單的快取，再重新開啟「系統設定 → 鍵盤 → 輸入方式」。系統會重建這份清單。

```sh
cd "$(getconf DARWIN_USER_CACHE_DIR)com.apple.Keyboard-Settings.extension" &&
  rm -f com.apple.IntlDataCache.le com.apple.IntlDataCache.le.kbdx
```

### Windows 封鎖安裝程式

見[核對 Windows 安裝檔](install.md#核對-windows-安裝檔)。

### Linux 安裝後沒有候選視窗

1. 登出再登入。GNOME 在登入時才載入擴充功能，首次安裝與每次更新後都需要。
2. 在 Fcitx5 的 Project Key 選單執行「檢查 Project Key 安裝」，依通知處理。
3. 仍無法顯示時，再執行一次[安裝指令](install.md#linux)，它會修復設定。

各桌面的支援情形見 [Linux 桌面整合與進階安裝](../wiki/linux-desktop-guide.md)。

## 輸入

### 打出來的是英文

單按 `Shift` 切換回中文。經常誤觸時，可在「快捷鍵」頁將「切換語言的 Shift」限定為左側或右側，或關閉「單按 Shift 切換語言」。

### 英文或數字變得很寬

目前是全形。按 `Shift+Space` 或從輸入法選單切換回半形。不需要全形時，可在「快捷鍵」頁關閉「Shift+Space 切換全形」。

### 按逗號出現注音 ㄝ

注音鍵盤的標點要搭配 `Shift` 或 `Ctrl`，見[注音模式的標點](punctuation.md#注音模式的標點)。

### 數字變成中文

按鍵正好拼成注音時以中文優先，例如 `284` 為「大」。從候選字的最後選取數字，或使用數字鍵盤。見[輸入數字](english.md#輸入數字)。

### 按 Tab 沒有轉換語言

英文轉中文需要程式提供游標前的文字，部分終端機與舊式視窗無法使用。也請確認「快捷鍵」頁的「英文轉中文或日文」已開啟。

### Windows 遊戲中無法輸入

Project Key 可能正在使用遊戲模式，工作列圖示會顯示 X。按聊天鍵後再按右 `Shift`，或關閉[遊戲模式](games.md)。

## 詞庫與學習

### 選過的字沒有被記住

確認「詞庫與學習」頁的「記住選過的字」已開啟。單字需要有上下文才會記錄。

macOS 與 Windows 的密碼管理員等敏感程式不會學習，Windows 上在沙盒中執行的市集 App 也不會。Linux 上標示為密碼或敏感內容的輸入欄不會學習。

### macOS 無法讀取詞庫

詞庫以鑰匙圈中的金鑰加密。在「詞庫與學習」頁按「授權存取鑰匙圈…」重新授權。請勿刪除鑰匙圈中的 `Project Key Local Storage`，刪除後無法再讀取既有的詞庫。

### Linux 出現鑰匙圈通知

桌面必須提供 Secret Service，例如 GNOME Keyring。鑰匙圈無法使用時，新的紀錄可能無法儲存。

## 回報問題

1. 開啟設定的「關於 → 自我診斷」。
2. 確認內容後，按「複製診斷資訊」。
3. 到 [GitHub Issues](https://github.com/KoukeNeko/Project-Key/issues/new/choose) 貼上，並寫下重現步驟、使用的程式，以及預期與實際的結果。

診斷資訊包含版本、執行環境與輸入設定，不含輸入內容、詞庫、學習紀錄或檔案路徑。
