# 個人化與學習紀錄

個人化讓選字逐漸貼近使用者的習慣。學習分成短期選字、長期選字與個人用字三部分，全部在裝置上處理；使用者詞彙則由使用者明確編輯，不屬於自動學習。

## 三種學習資料

| 資料 | 記錄內容 | 衰減 | 儲存 |
|---|---|---|---|
| 短期選字 | 前一詞、讀音與選定的詞 | 半衰期 1.5 小時，容量 500 筆 | 只在記憶體 |
| `UserChoices` | 前文、讀音、詞與權重 | 半衰期 14 天，上限 4,096 筆 | `choices.txt`、`pinyin-choices.txt` |
| `PersonalModel` | 三字序列的次數 | 每學習 100,000 組後減半 | `personal.txt` |

短期選字處理同一段寫作中的重複改字，長期選字保留明確的更正，`PersonalModel` 則從送出的漢字學習常用搭配。`PersonalModel` 不保存原句，但三字片段仍屬個人資料。

```mermaid
flowchart TD
  A["使用者改選候選字"] --> B["短期選字"]
  A --> C["UserChoices"]
  D["送出漢字"] --> E["PersonalModel"]
  B --> F["LatticeDecoder"]
  C --> F
  E --> F
  C --> G["choices.txt"]
  E --> H["personal.txt"]
  F --> I["下一次選字"]
```

來源：[core/engine/controller/Environment.h:54-58]() [core/engine/model/UserChoices.h:16-30]() [core/engine/model/PersonalModel.h:1-57]() [core/engine/engines/GridComposer.cpp:89-107]()

## 記錄選字

改選候選字後，注音與拼音引擎把讀音、詞、前後文和被取代的詞交給 `UserChoices::observe()`。注音與日文引擎共用 `GridComposer::learnChoice()`，拼音引擎依自己的音節位置記錄。選擇解碼器原本就採用的詞不算更正，不會記錄。日文引擎只使用短期選字紀錄。

單字的同音字多，若全域記錄容易影響無關句子。因此單字必須有兩個漢字的前文，或位於句首且知道下一音節，才會記錄。多字詞除了特定前文，也留下較弱的全域權重。

若新詞取代了之前的選擇，舊詞在同一情境中的權重減半。這讓使用者改變習慣後，排序能在幾次選字內轉換。

開啟「送出後重選注音詞」時，可重選的句子送出後先不學習，等重選結束或作廢才交給 `PersonalModel`：套用更正就學更正後的文字，否則學原文。這項更正不寫入 `UserChoices`。操作方式見[候選字、顯示與送出後重選](candidates.md)。

來源：[core/engine/controller/Controller.cpp:153-164]() [core/engine/model/UserChoices.cpp:91-97]() [core/engine/model/UserChoices.cpp:233-255]() [core/engine/engines/GridComposer.cpp:89-107]() [core/engine/engines/zhuyin/ZhuyinComposer.cpp:1431-1440]() [core/engine/engines/pinyin/PinyinComposer.cpp:1254-1277]() [core/engine/controller/Controller.cpp:243-254]() [core/engine/controller/CommitReview.h:57-68]()

## 自動學習新詞

使用者連續為相鄰位置逐字選字時，注音與拼音引擎把最近二到四個字組成新詞。下列情況不會學習：

- 不是二到四個漢字。
- 含有常見虛詞，例如「的」「了」「在」。
- 注音引擎的詞庫中，同讀音已有分數很高的詞。

學到的詞存放在 `UserChoices` 的特殊鍵 `#` 下，不寫入使用者詞彙檔。注音引擎建立詞格時把它們加入對應讀音，因此下次可以整詞選出。

來源：[core/engine/engines/zhuyin/ZhuyinComposer.cpp:1442-1466]() [core/engine/engines/pinyin/PinyinComposer.cpp:1279-1296]() [core/engine/model/UserChoices.cpp:77-89]() [core/engine/model/UserChoices.cpp:257-267]() [core/engine/engines/zhuyin/ZhuyinModel.h:151-162]()

## 對分數的影響

`UserChoices::boost()` 合計相符的情境、全域與新詞權重，再取對數並限制在 2 分以內。權重依天數衰減，低於下限就不加分。

注音與拼音各有一份選字紀錄。查詢多字詞時，會以一半權重參考另一份紀錄；單字與特定前文不共用，避免不同輸入法的歧義互相影響。

`PersonalModel::blend()` 調整[字元 n-gram](decoder.md)的機率。使用者累積某個上下文的次數越多，個人統計占的比重越高；上下文出現 32 次時，兩邊比重相同。

來源：[core/engine/model/UserChoices.cpp:269-308]() [core/engine/controller/Environment.cpp:31-42]() [core/engine/model/PersonalModel.h:24-50]() [core/engine/model/PersonalModel.cpp:122-134]()

## 儲存與同步

學習檔由 `LearningStore.h` 控制寫入。連續變更以 5 秒為間隔合併，失去焦點或刪除紀錄時則強制寫入。寫入前若發現檔案已被設定程式改動，就重新載入檔案，不以記憶體內容覆蓋。

載入檔案會改變背景重排正在讀取的資料，因此先取消重排並等它停止。送出文字後學習時也會取消重排；個人統計另以互斥鎖保護，讓即將停止的工作能安全讀完。

來源：[core/engine/controller/LearningStore.h:7-51]() [core/engine/controller/Controller.cpp:212-218]() [core/engine/controller/Environment.cpp:166-197]() [core/engine/model/PersonalModel.h:59-66]()

## 檔案保護

`LearningFile` 統一處理學習紀錄、使用者詞彙與打字統計的讀寫。Windows 使用 DPAPI；其他平台可由桌面端安裝 AES-GCM 編碼器。沒有安裝編碼器的進入點以純文字儲存。

讀取時會檢查格式並轉換舊檔。設定程式修改詞彙時，先確認磁碟內容仍是它讀到的版本，避免兩個行程互相覆蓋。

來源：[core/engine/common/LearningFile.h:23-56]() [core/engine/common/LearningFile.h:91-209]()

## 查看與刪除

設定程式透過 `LearningRecords` 列出選字與個人用字，也能刪除單筆或全部紀錄。在候選視窗刪除學到的選字時，`UserChoices::forget()` 會移除該讀音與詞在所有前文下的紀錄。

清除選字紀錄時，記憶體中的短期選字也一併重設，否則剛刪除的詞仍會影響選字。安全輸入等情況可停用個人學習與排序，控制器以 `setPersonalEnabled()` 切換。

設定介面的位置見[設定與儲存](settings.md)。

來源：[core/engine/model/LearningRecords.h:1-43]() [core/engine/model/UserChoices.cpp:367-376]() [core/engine/controller/Environment.cpp:53-66]() [core/engine/controller/Controller.h:101-103]()

## 打字統計

`TypingStats` 是另一項可選功能，預設關閉。它保存各實體按鍵的累計次數，以及最近七天每日的按鍵、送出字數與退格次數，不接受文字或按鍵順序，也不影響選字。設定程式若刪除統計檔，輸入法會重新開始計數，不把舊資料寫回。

來源：[core/engine/common/Settings.h:74]() [core/engine/common/TypingStats.h:17-56]() [core/engine/common/TypingStats.h:96-136]()
