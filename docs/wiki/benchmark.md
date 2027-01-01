# 選字評測

選字品質以凍結的題組衡量，題組、規則與指標都在執行前寫定。儲存庫內有三套正式評測工具，以及兩組用來診斷特定修改的回放資料。

## 工具與題組

| 工具或資料 | 用途 | 題數 |
|---|---|---|
| `tools/fair-eval`、`tests/fair` | 與其他注音輸入法比較的盲測 | 第一批 1,341、第二批 288、第三批 5,700 |
| `tools/japanese-eval`、`tests/fair-ja` | 日文讀音轉換的盲測 | 600 |
| `tools/corpus-evaluator`、`tests/corpus` | 開發期間比較不同引擎或版本 | 243 與 798 |
| `tests/rerank-900` | 整句重排修正的前後比較 | 900 |
| `tests/polyphone-300` | 多音字分數調整的前後比較 | 300 |

前兩項的題組不得用於訓練、調校或模型選擇。後三項可用於開發，因此不能當作獨立的正確率。

來源：[tests/fair/README.md:1-24]() [tools/japanese-eval/PROTOCOL.md:9-44]() [tests/rerank-900/verification.md:1-12]() [tests/polyphone-300/run.py:1-37]()

## 注音盲測的流程

```mermaid
flowchart TD
  SRC["蒐集或撰寫文字"]
  FILTER["切分、篩選、去污染"]
  READ["兩位校對者標音"]
  JUDGE["第三位判定分歧"]
  FREEZE["寫入 MANIFEST"]
  RUN["逐鍵輸入受測系統"]
  SCORE["score.py 計分"]
  SRC --> FILTER
  FILTER --> READ
  READ --> JUDGE
  JUDGE --> FREEZE
  FREEZE -->|"雜湊相符"| RUN
  RUN --> SCORE
```

**資料**　句子長度為 4 到 40 字。10 字以上的句子若原文出現在 Project Key 的訓練文字中就會刪除，與保留文字重複的來源文件則整份排除。讀音依教育部辭典，由兩位校對者獨立檢查，不一致的音節交給第三位判定。校對者與判定者都是語言模型，分屬不同廠商，且不讀取儲存庫或受測系統的輸出。

**第三批**　共 19 個分類，各 300 句。新聞、醫療衛教、立法院發言與維基百科這 4 類取自真實文字，其餘 15 類由三家廠商的語言模型撰寫。生成文字可能比真實文字規整，因此兩類的平均必須分開看。

**執行**　macOS 評測使用實際安裝的輸入法。驅動程式切換輸入來源，以鍵盤事件逐鍵送入大千鍵位，中途不選字，最後按 Enter 並讀取送出的文字。執行前會關閉可關閉的自動學習，並移走使用者資料。

來源：[tools/fair-eval/PROTOCOL.md:19-31]() [tools/fair-eval/PROTOCOL.md:50-61]() [tools/fair-eval/PROTOCOL.md:86-125]() [tools/fair-eval/run.py:57-63]()

## 條件與指標

| 條件 | 內容 |
|---|---|
| 主要條件 | 辭典讀音，欄位內沒有前文 |
| 帶前文 | 以同一段落中該句之前最多 64 字作為游標前文字 |
| 打字習慣 | 輕聲音節改用一般打字習慣的聲調 |

主要指標是整句正確率。比對前會先統一教育部辭典認可的異體寫法，例如「臺」與「台」，但不會統一人稱代名詞。第三批以 19 個分類等權平均。次要指標包括不統一寫法的嚴格正確率、字元錯誤率與盲評接受率。

`score.py` 對單一比例計算 Wilson 95% 信賴區間，對系統間的差異使用 10,000 次配對 bootstrap。成對比較使用精確 McNemar 檢定，並以 Holm 法校正多重比較。校正後 p 值小於 0.05 才稱為顯著，這個門檻在執行前就已寫入協定。

來源：[tools/fair-eval/PROTOCOL.md:56-84]() [tools/fair-eval/PROTOCOL.md:140-141]() [tools/fair-eval/score.py:1-71]() [tools/corpus-evaluator/evaluate.py:114-145]()

## 注音盲測結果

下表為第三批 5,700 句的整句正確率。測試環境為 macOS 27.3 與 Apple M1 Pro，記憶體是主要條件下的峰值 footprint。各分類與句長的成績見[注音輸入法盲測](https://koukeneko.github.io/Project-Key/benchmark.html)。

| 輸入法 | 全部 | 真實 4 類 | 生成 15 類 | 帶前文 | 記憶體 |
|---|---:|---:|---:|---:|---:|
| Project Key 0.22.0（引擎加測） | 92.6% | 90.2% | 93.3% | 94.4% | 34.9 MiB¶ |
| 善解輸入法 1.4.0（開發者自測） | 92.2% | 91.2% | 92.5% | 93.3% | 60.6 MiB§ |
| Project Key 0.21.5（引擎加測） | 88.6% | 87.1% | 89.1% | 90.3% | 28.2 MB† |
| Project Key 0.19.3（加測） | 88.4% | 86.6% | 88.9% | 90.3% | 28.1 MB |
| Project Key 0.17.4（主批次） | 88.1% | 86.2% | 88.5% | 90.0% | 71.9 MB |
| 靈犀注音（0c）0.2.19 | 84.1% | 84.6% | 84.0% | 84.1% | 280.9 MB |
| macOS 內建注音 | 74.9% | 72.4% | 75.6% | 74.8% | 22.4 MB |
| 小麥注音 3.1.1 | 52.2% | 56.2% | 51.1% | 52.2% | 13.7 MB |

解讀時要注意以下條件：

- ¶ 0.22.0 搭配 `modelsv3-2027-01-01` 三模型包（`PKSM0003` 16L + `PKBM0003` 24L + `PKBP0002` 20L 雙頭），以跨平台共用之 C++20 核心引擎（句末重排回放 `PK_FINAL_ONLY=1`，模型權重與門檻採正式預設值、關閉學習）於同批 5,700 句補測：主要條件 5,280 句（92.6%，CER 0.81%，嚴格 5,210）、打字習慣 5,308 句（93.1%，CER 0.77%）、帶前文 5,379 句（94.4%，CER 0.61%，嚴格 5,308），與前代 `modelsv2-2026-12-29` 配對檢定皆達極高顯著（McNemar p ≤ 3.93×10⁻¹¹，降錯 20%–27%）。另於 215 句跨平台基準實測三平台核心引擎（不含輸入法前端），該 215 句輸出完全一致：macOS 27.3（Apple M1 Pro）主要條件峰值 `lifetime_max_phys_footprint` 34.9 MiB、Active RSS 28.5 MiB（帶前文 36.5 MiB / Active RSS 30.6 MiB）、Windows 11 Pro Education x64（AMD Ryzen 9 9900X）峰值工作集 30.0–31.2 MiB、Debian 13 x86_64（Intel Core Ultra 9 285）峰值 `VmHWM` 24.2–25.8 MiB。
- 0.21.5 搭配 `models-2026-12-25`，由跨平台共用之 C++20 核心引擎（Windows x64 `projectkey.exe`）同集補測（Windows 峰值工作集 31.5 MB／提交記憶體 21.9 MB）；表列 macOS footprint † 沿用同架構含日文資源版實測值 28.2 MB，未於 macOS 重測。
- 0.19.3 搭配 `models-2026-12-18`，在主批次完成後以相同題組補測，不是同一輪的結果。
- § [善解輸入法 1.4.0](https://bopomola.dev/how) 為開發者於 2026-12-29 以本專案的評測工具（commit `63b25fed`、`score.py` 預設規則）自測，使用預設的「記憶體優先」模式、起始無選字記憶，環境為 Apple M6、4 GB、macOS 26.6.2 虛擬機。主要條件答對 5,255 句、帶前文 5,318 句。記憶體是單一行程連打三種條件共 10,370 句的峰值，機器與量測範圍與其他各列不同。本專案尚未複測。
- 除開發者自測的列以外，評測由專案自己設計與執行。去污染只能確認 Project Key 的訓練文字，其他系統是否學過這些文字無法查核。
- 表中只列部分輸入法，完整名單在 `docs/benchmark.md`。原始輸出放在另一個分支，不在目前的原始碼中。

拉風輸入法 0.14.0 另以引擎介面測試，在相同 5,700 句答對 4,875 句，為 85.5%（未列入上方實裝版主表）。唯音輸入法 5.2.3 則以內建 `vChewingDebuggable` 無頭掛具同集加測，詳見 `docs/benchmark.md`：原廠辭典 55.8%（3,179 句，52.1 MB），外掛善解 1.3.0 DOTF 為 70.7%（250.6 MB；解除 2 秒逾時上限為 71.7%），外掛 Project Key DOTF 為 68.8%（242.3 MB；解除逾時上限為 72.6%）。

Project Key 0.22.0 三模型重排（`modelsv3-2027-01-01`：`PKSM0003` 16L 單向 Q4 + `PKBM0003` 24L 注音條件雙向 Q4 + `PKBP0002` 20L 雙頭 BPE 因果暨獎勵模型）在 Windows 11 Pro Education x64（AMD Ryzen 9 9900X）、Debian GNU/Linux 13 x86_64（Intel Core Ultra 9 285）與 macOS 27.3 arm64（Apple M1 Pro）三平台均完成獨立編譯與核心引擎實測（句末重排回放 `PK_FINAL_ONLY=1`，不含輸入法前端）：215 句基準（2,458 次聲調鍵）輸出 100% 一致，句末重排回放下的聲調鍵走訪延遲 P50 為 `0.14–0.75 ms`。透過 INT8 KV-Cache 與零 mmap 逐矩陣 Q4 串流，Windows 與 Debian 峰值記憶體壓低至 `24.2–31.2 MiB`（Windows 峰值工作集 `30.0–31.2 MiB`、Debian 峰值 `VmHWM` `24.2–25.8 MiB`）；macOS Active RSS 降至 `28.5–30.6 MiB`，峰值 `lifetime_max_phys_footprint` 為 `34.9–36.5 MiB`（較 `modelsv2` 的 `31.2–31.8 MiB` 小幅上升）。詳細 19 領域分數、McNemar 檢定與跨平台延遲記憶體對照見 `docs/benchmark.md`、`docs/engine-performance.md` 與 `reports/evaluation-2027-01-0.22.0.md`。

來源：[docs/benchmark.md:5-28]() [docs/benchmark.md:30-44]() [tools/fair-eval/PROTOCOL.md:92-96]()

## 日文盲測

題組共 600 句，一半取自日文維基百科，一半由語言模型撰寫。評測比較同一引擎的兩種設定：`base` 不使用日文整句模型，`neural` 使用。主要指標是字元正確率，協定的目標為 `neural` 達到 95%。

| 條件 | 整句正確率 | 字元正確率 |
|---|---:|---:|
| `base` | 71.2%（67.4%–74.6%） | 95.21%（94.36%–95.99%） |
| `neural` | 79.2%（75.7%–82.2%） | 96.32%（95.59%–97.03%） |

這是 2026-12-18 第一次執行的結果，括號內為 95% 信賴區間。整句模型改對 70 句，改錯 22 句，McNemar 精確檢定 p 值為 5.3×10⁻⁷。漢字與假名寫法不同時一律算錯，因此整句正確率包含表記差異造成的錯誤。

來源：[tools/japanese-eval/PROTOCOL.md:9-44]() [tests/fair-ja/RESULTS.md:5-29]() [core/engine/Tests/JapaneseEval.cpp:1-55]()

## 開發用語料評測

`evaluate.py` 透過各引擎的 adapter 送入整句大千按鍵，支援 Project Key、McBopomofo、新酷音與 RIME。每列輸出包含每鍵延遲、結果文字，以及 Project Key 的疑似錯字標記。

| 指標 | 計算方式 |
|---|---|
| 整句正確 | 統一異體寫法後完全相同 |
| 字正確率 | 1 減去錯誤字數除以總字數 |
| 需修正處 | 連續錯誤區段的數量，接近使用者要更正的次數 |
| 每鍵延遲 | P50、P95 與最大值，不計每句第一鍵 |
| 疑似錯字覆蓋率 | 錯字中被標記的比例，另列標記占全部文字的比例 |

提供先前輸出的 JSON 時，工具會逐句配對，計算 McNemar 檢定與 2,000 次 bootstrap 的信賴區間。它也能在每句放入一個相鄰鍵的誤擊，用來測試容錯。

來源：[tools/corpus-evaluator/evaluate.py:1-111]() [tools/corpus-evaluator/evaluate.py:148-243]() [tools/corpus-evaluator/evaluate.py:270-316]() [tests/corpus]()

## 特定修改的回放

**`rerank-900`** 由三個語言模型各寫 300 句，每句分別以無聲調拼音與帶聲調注音回放，不經過平台前端。前兩列使用 2026-12-11 模型與 Linux 核心引擎；第三列使用 Windows x64 核心引擎與最終雙模型（`v7orth-a0.50` + `bidir-s11a2-a0.20`）。

| 比較 | 拼音 | 注音 |
|---|---:|---:|
| `625d6fe`，修正前（2026-12-11、Linux） | 686/900 | 809/900 |
| 修正整句解碼器後（2026-12-11、Linux） | 693/900 | 819/900 |
| 雙模型最終版（`v7orth-a0.50` + `bidir-s11a2-a0.20`，Windows） | 698/900（嚴格 696） | 828/900（嚴格 826） |

1,800 筆回放中有 17 筆改對，其餘首選文字不變。這批題組參與了診斷，所以數字只代表這次修正的影響。

**`polyphone-300`** 比較正式模型與修改多音字分數後的模型。A 組 150 句是目標案例，B、C 兩組各 75 句用來確認其他用法沒有改變。儲存的結果中，A 組拼音改對 4 句、改錯 1 句，注音改對 10 句、改錯 1 句。B 組完全不變，C 組只有注音 1 句改錯。

來源：[tests/rerank-900/README.md:1-33]() [tests/rerank-900/verification.md:1-12]() [tests/rerank-900/replay.cpp:1-48]() [tests/polyphone-300/run.py:19-71]() [tests/polyphone-300/results.tsv]()
