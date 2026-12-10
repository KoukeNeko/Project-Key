# fair-eval：三套注音輸入法的盲測工具

本資料夾的工具用來在三套系統都未接觸過的測試集上，比較 Project Key、善解與 0c 的選字正確率。協定見 [PROTOCOL.md](PROTOCOL.md)；macOS 各輸入法的實測輸出、版本與記憶體紀錄見 [`fair-eval-2026-12` 分支的 reports/fair-2026-12](https://github.com/KoukeNeko/Project-Key/tree/fair-eval-2026-12/reports/fair-2026-12)。測試集位於 [tests/fair/](../../tests/fair/)，**不得用於任何訓練或調校**。

## 檔案

| 檔案 | 用途 |
|---|---|
| `collect/` | 測試文字的來源：抓取政府新聞稿的腳本（`scrape.py` 產生上一層的 `news.jsonl`，快取存於 `raw/`；遵守 robots.txt，同一主機每次請求間隔至少 1.1 秒）、各機關的授權紀錄（`news-sources.md`）與口語文字的撰寫指示（`chat-brief.md`） |
| `make_testset.py` | 切分、篩選、去污染與抽樣，產生不含讀音的列 |
| `moe.py` | 讀取教育部辭典的字頭與讀音 |
| `ANNOTATION.md` | 讀音標註規範（校對者與判定者依此作業） |
| `readings.py` | 讀音：`propose` 產生自動提議，`agree` 比較兩位校對者，`apply` 寫出兩份測試集與 `MANIFEST` |
| `run.py` | 對凍結的測試集執行一套系統，輸出每列送出的文字 |
| `score.py` | 計算正確率、CER、信賴區間與成對檢定；輸出盲評用的錯誤清單 |
| `adapters/projectkey/build.ps1` | 以 MSVC 建置 Project Key 的評測介面程式 |
| `adapters/shanjie/` | 善解的逐鍵驅動程式（Rust，呼叫善解自身的 `cli::replay`）；第二個參數選聊天或書面設定 |
| `mac/` | macOS 安裝版的驅動程式：`imedrive.swift` 與建出兩個 App 的 `build.sh`，見下方「macOS 安裝版」 |
| `adapters/zeroc/` | 0c 的驅動程式（Go，以 `-overlay` 編入 0c 模組，授權為 AGPL-3.0-only），不收錄於 main；見 [`fair-eval-2026-12` 分支](https://github.com/KoukeNeko/Project-Key/tree/fair-eval-2026-12/tools/fair-eval/adapters/zeroc) |

## 重現步驟（Windows）

需要：Python 3.11 以上（`uv`）、Visual Studio 2022 以上的 MSVC、Rust、Go，以及執行過 `platforms/windows/build.ps1` 的 McBopomofo 物件檔。

```powershell
# 1. 取得各系統
git worktree add --detach <pk> f154da3                   # Project Key
git clone https://github.com/Nanako0129/shanjie <sj>; git -C <sj> checkout b180ac9
#    善解的模型依 <sj>\data\*.sha256 自其發行版下載到 <sj>\data\lm
git clone https://github.com/0c-biggo/0c-ime <zc>; git -C <zc> checkout v0.2.17
#    0c 的發行包 0c-ime-0.2.17（assets\data、models\select），以及裝有 numpy、onnxruntime 的 Python
#    Project Key 的模型：models-2026-12-08 發行版的 data.txt、bigram.bin、chars.bin、sentence.bin

# 2. 建置驅動程式
adapters\projectkey\build.ps1 -Checkout <pk> -Out <bin>
adapters\shanjie\build.ps1    -Checkout <sj> -Out <bin>
adapters\zeroc\build.ps1      -Source <zc>   -Out <bin>

# 3. 執行（每套系統、每種條件一次；--context 為有上下文的次要條件）
python -I run.py projectkey ..\..\tests\fair\fresh-2026-12.tsv out\projectkey.tsv --bin <bin>\projectkey.exe --models <models>
python -I run.py shanjie    ..\..\tests\fair\fresh-2026-12.tsv out\shanjie.tsv    --bin <bin>\sj-commit.exe
python -I run.py zeroc      ..\..\tests\fair\fresh-2026-12.tsv out\zeroc.tsv      --bin <bin>\zc-eval.exe `
  --release <0c-ime-0.2.17> --python <python> --worker <zc>\platforms\neural\runtime\sequence_runtime.py

#    善解依 App 切換聊天／書面設定；run.py shanjie 預設 --profile register，口語列用聊天設定、新聞列用書面設定
#    （--profile chat 為每列都用聊天設定）。這需要依步驟 2 重新建置的 sj-commit：舊版會忽略設定參數，一律用聊天設定
#    次要條件：同樣三行，加 --context 輸出到 out-context\；或改用 fresh-2026-12-typed.tsv 輸出到 out-typed\

# 4. 計分（每個輸出資料夾各一次；--sheet 產生盲評用的錯誤清單）
python -I score.py ..\..\tests\fair\fresh-2026-12.tsv out --variants <sj>\eval\variants.tsv --sheet out\sheet.jsonl
```

## macOS 安裝版

`mac/imedrive.swift` 把每一列的按鍵送進一個已安裝的輸入法，記下它送出的文字。`mac/build.sh` 從同一次編譯建出兩個 App，只差在 bundle ID 與名稱：

| App | bundle ID | `run.py` 參數 | 打哪些列 |
|---|---|---|---|
| `imedrive.app` | `org.projectkey.fair-eval.imedrive` | `--bin` | 新聞（不給 `--chat-bin` 時是全部） |
| `imedrive-chat.app` | `org.projectkey.fair-eval.imedrive.chat` | `--chat-bin` | 口語 |

`--list` 列出已啟用的輸入來源；`run.py` 的 `--source` 用這裡的 id。

```sh
mac/build.sh
mac/imedrive.app/Contents/MacOS/imedrive --list
python3 -I run.py mac ../../tests/fair/fresh-2026-12.tsv out-context/<系統>.tsv \
  --bin mac/imedrive.app --chat-bin mac/imedrive-chat.app --source <輸入來源 id> --context
```

- **為什麼要包成 App**：輸入法看得到使用者正在打字的 App 的 bundle ID。用 `swiftc -o imedrive` 編出的單一執行檔沒有 bundle ID；善解遇到沒有 bundle ID 的 client 會暫停學習，也不讀游標前的文字，所以 `--context` 對它沒有作用（善解 `docs/spec/learning.md` §2.2、§3.1）。
- **為什麼口語列另用一個 App**：有的輸入法依 App 換設定。善解預設在聊天 App 用聊天設定、其他 App 用書面設定，使用者也能在輸入選單逐一 App 切換（善解 `docs/spec/macos-shell.md` §5）。口語列從 `imedrive-chat.app` 打、新聞列從 `imedrive.app` 打，就能把它們分別設成使用者在聊天 App 和一般寫作 App 裡的樣子。

善解的設定：把 `imedrive-chat.app` 設成聊天設定（和在輸入選單勾「這個 App 用聊天設定」相同），`imedrive.app` 不必設定，預設就是書面設定。善解只在啟動時讀這份設定，所以先結束它再寫入，然後**重新開機**再開始跑：

```sh
P=~/Library/Containers/com.nyanako.inputmethod.shanjie/Data/Library/Preferences/com.nyanako.inputmethod.shanjie.plist
pkill -U "$(id -u)" -f '/Input Methods/善解輸入法\.app/Contents/MacOS/shanjie( |$)'
defaults write "$P" appProfiles -dict org.projectkey.fair-eval.imedrive.chat chat
sleep 2; killall cfprefsd; sleep 1
defaults read "$P" appProfiles
sync; sudo shutdown -r now
```

`defaults read` 應印出 `"org.projectkey.fair-eval.imedrive.chat" = chat;`。不要在結束善解之後直接開跑：善解由系統重新啟動的頭十幾秒，按 Return 可能還不會送出組字，前幾列的輸出會是空的或不完整，之後一列會帶著前面累積的文字（`run.py` 檢查不到）。重新開機後由系統照常啟動善解，就沒有這個問題。

`-dict` 會取代整份個別 App 設定；已經在選單切換過其他 App 的話，改用 `-dict-add`。

測試集的建立（步驟 0，已完成，記錄於此以供查核）：

```powershell
uv run --no-project --with pyahocorasick --with openpyxl python -I make_testset.py --news news.jsonl --chat chat-written.txt `
  --corpora <Project Key 訓練語料> --moe <重編國語辭典修訂本.xlsx> <國語辭典簡編本.xlsx> --out rows.tsv
python -I -X utf8 readings.py propose rows.tsv --proposal proposal.jsonl --moe <修訂本.xlsx> <簡編本.xlsx>
#    兩位校對者依 ANNOTATION.md 各自寫出更正檔（v1\*.jsonl、v2\*.jsonl）
python -I -X utf8 readings.py agree rows.tsv --proposal proposal.jsonl --v1 v1\*.jsonl --v2 v2\*.jsonl --disagreements disagreements.jsonl --moe ...
#    判定者對 disagreements.jsonl 逐一擇定讀音（adjudication.jsonl）
python -I -X utf8 readings.py apply rows.tsv --proposal proposal.jsonl --v1 ... --v2 ... --adjudication adjudication.jsonl `
  --out ..\..\tests\fair\fresh-2026-12.tsv --typed ..\..\tests\fair\fresh-2026-12-typed.tsv --moe ...
```
