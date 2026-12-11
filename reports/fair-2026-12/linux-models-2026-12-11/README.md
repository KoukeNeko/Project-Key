# Project Key 0.16.0 搭配 models-2026-12-11（Linux，A+B 集）

本資料夾收錄 Project Key 0.16.0 的引擎搭配 `models-2026-12-11`，以及善解 1.1.0，在測試集 A、B 的逐句輸出與計分。README 與網站盲測頁上這兩套的正確率取自這裡。

## 結果

整句正確句數（A+B 共 1,629 句：口語 874 句、新聞 755 句），以 `score.py --variants` 計分：

| 條件 | 系統 | 全部 | 口語 | 新聞 | CER |
|---|---|---|---|---|---|
| 主要（只給按鍵） | Project Key 0.16.0 + models-2026-12-11 | 1,515（93.0%） | 836 | 679 | 0.93% |
| | 善解 1.1.0 | 1,465（89.9%） | 832 | 633 | 1.34% |
| 上下文（另給前文） | Project Key 0.16.0 + models-2026-12-11 | 1,534（94.2%） | 846 | 688 | 0.76% |
| | 善解 1.1.0 | 1,487（91.3%） | 837 | 650 | 1.16% |

信賴區間與成對檢定見 `ab/<條件>/scores.md`。同一個引擎搭配 `models-2026-12-10` 為 1,506 與 1,527 句（`../win-v016`）。

- 兩套都是引擎層級的結果，在同一台 Linux 電腦上執行。
- 善解以 `run.py shanjie --profile register` 執行：口語句用聊天設定、新聞句用書面設定。數字與善解維護者在 issue #21 提供的相同。

## 測試集的使用

`models-2026-12-11` 沒有用 `tests/fair` 的句子訓練，候選模型以其他評測集挑選。但訓練語料加入政府新聞稿，是看過這份測試集的結果後才決定的；發布前也有七個候選模型在這份測試集上計分，每個都是先以其他評測集選定才計分。因此 Project Key 這裡的數字不算未見過測試集的結果，需要新的測試集才能重新確認。

## 檔案

| 路徑 | 內容 |
|---|---|
| `a/<條件>/projectkey.tsv`、`b/<條件>/projectkey.tsv` | 各集的逐句輸出：`id`、`output`、`ms` |
| `a/…/projectkey.tsv.json` 等 | 執行紀錄：測試集、驅動程式與四個模型檔的 SHA-256，起訖時間 |
| `ab/<條件>/` | 合併後兩套系統的輸出，以及 `scores.md`、`scores.json` |

## 重現步驟

```sh
# Project Key：v0.16.0 的 tools/corpus-evaluator/adapters/projectkey.cpp 建出的驅動程式，
# 模型為 models-2026-12-11 發行版的四個檔案（SHA-256 見各 .tsv.json）
python3 tools/fair-eval/run.py projectkey tests/fair/fresh-2026-12.tsv a.tsv --bin <驅動程式> --models <模型資料夾> [--context]
python3 tools/fair-eval/run.py projectkey tests/fair/fresh-2026-12-b.tsv b.tsv --bin <驅動程式> --models <模型資料夾> [--context]

# 善解：1.1.0 的 checkout 與模型，tools/fair-eval/adapters/shanjie
python3 tools/fair-eval/run.py shanjie tests/fair/fresh-2026-12.tsv a.tsv --profile register [--context] …

# 合併（一行表頭，接著 A 的列、再接 B 的列）後計分；異體字對照為善解 3e7e6bf 的 eval/variants.tsv
python3 tools/fair-eval/score.py <A+B 測試集> <輸出資料夾> --variants <善解>/eval/variants.tsv
```
