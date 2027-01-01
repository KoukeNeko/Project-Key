# iOS 鍵盤（開發中）

> iOS 版尚無可用版本。以下建置與安裝步驟僅供開發測試。

以自訂鍵盤擴充（Keyboard Extension）實作的大千注音與拼音鍵盤（不納入整句 GPT-2 模型），外觀沿用系統鍵盤配色與深淺色切換，組字與選字邏輯位於 `../../core/engine`，`Keyboard/KeyboardViewController.mm` 負責畫面與 `UITextDocumentProxy`。

## 建置與安裝

須具備 Xcode、XcodeGen（`brew install xcodegen`）與 iOS 17 以上裝置或模擬器：

```bash
platforms/ios/build.sh   # 下載 McBopomofo、產生詞庫、產生 Xcode 專案並編譯模擬器版本
xcrun simctl install booted platforms/ios/build/derived/Build/Products/Release-iphonesimulator/ProjectKey.app
```

安裝至實機（先執行 `build.sh`，並確認 `project.yml` 的 `APP_GROUP` 未與其他開發者衝突）：

```bash
cd platforms/ios
xcodebuild -project ProjectKey.xcodeproj -scheme ProjectKey -destination 'id=<裝置 UDID>' -configuration Release \
  -derivedDataPath build/derived DEVELOPMENT_TEAM=<團隊 ID> -allowProvisioningUpdates -quiet build
xcrun devicectl device install app --device <裝置 UDID> build/derived/Build/Products/Release-iphoneos/ProjectKey.app
```

裝置 UDID 可用 `xcrun devicectl list devices` 查詢。安裝後於「設定 > 一般 > 鍵盤 > 鍵盤 > 新增鍵盤 > Project Key」啟用，並開啟「允許完整取用」（用於 App Group 設定讀寫與 GIPHY GIF 面板；僅打開 GIF 面板時連網）。

## 與桌面版的差異

- 上下文排序使用 `tools/bigram-trainer` 的 `bigram.bin` 與 `chars.bin`（以記憶體映射讀取，不佔用鍵盤擴充記憶體上限）；因記憶體限制不納入 `sentence.bin`。
- 沒有英文輸入頁（暫時隱藏 ABC 鍵）；點選候選字即連同整句送出，無法回頭修改句中較前的字。
- 日文輸入（Beta）於 App 設定開啟後，鍵盤多一個「あ」鍵切換中文與日文：羅馬字在字母頁輸入，注音沿用注音鍵盤，`ㄦ` 鍵為「ー」。沒有 `F6`–`F10` 轉換、日文自訂詞與 JIS かな。
- 選字紀錄（`choices.txt`）與個人化統計（`personal.txt`）存於鍵盤擴充容器的 `Library/Application Support/`，刪除 App 時一併刪除；主程式的「清除選字紀錄」於鍵盤下次出現時清空。
- iOS 26／27 自 Apple 英文鍵盤切換過來時鍵盤上方會有約 17pt 空白（FB21449121），預設以該間距對齊候選列，可於設定切換「iOS 18 樣式」。

## 已知問題

- 剛安裝或更新後首次叫出鍵盤時，模擬器常改用系統注音鍵盤，以地球鍵切回即可。
- 尚未於實機量測記憶體用量與冷啟動時間。

完整按鍵與設定說明見 [Wiki：完整按鍵表](https://koukeneko.github.io/Project-Key/wiki/keybindings.html) 與 [Wiki：輸入方式與組字規則](https://koukeneko.github.io/Project-Key/wiki/input-methods.html)。
