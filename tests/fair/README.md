# 盲測集

本資料夾是 [tools/fair-eval](../../tools/fair-eval/) 評測所用的盲測集。**不得用於任何輸入法的訓練、調校或模型選擇**；若有系統以其調校，該系統新版本在此的結果即不再具代表性。

| 檔案 | 內容 |
|---|---|
| `fresh-2026-12.tsv` | 第一批，1,341 句（新聞 467、口語 874），讀音依教育部辭典（主要條件） |
| `fresh-2026-12-typed.tsv` | 同一批句子，輕聲音節改為打字習慣的全調（敏感度分析） |
| `fresh-2026-12-b.tsv` | 第二批，288 句（全為新聞，取自 2026 年 12 月 9 日的新聞稿），讀音依教育部辭典 |
| `fresh-2026-12-b-typed.tsv` | 第二批的打字習慣版本；第二批沒有輕聲音節，內容與上一份相同 |
| `MANIFEST` | 各測試集的 SHA-256；`run.py` 執行前核對 |
| `annotation-a/` | 第一批的建置紀錄：篩選統計、自動提議、兩位校對者的更正、分歧、判定與辭典讀音更動 |
| `annotation-b/` | 第二批的建置紀錄：篩選統計、因保留文字而刪除的新聞稿所命中的子句（`heldout-hits.jsonl`）、自動提議、兩位校對者的更正（兩者完全一致，沒有交付判定）與來源授權（`news-sources.md`） |

欄位：`id`、`register`（news／chat）、`source`（新聞稿網址或訊息行號）、`text_before`（同段落中該句之前的文字，最多 64 字）、`sentence`、`zhuyin`。

## 來源與授權

- 新聞句取自中央政府機關 2026 年 12 月 7 日至 8 日（第一批）與 9 日（第二批）發布的新聞稿，每列的 `source` 為原始網址。各機關的授權依據逐一記錄於 [collect/news-sources.md](../../tools/fair-eval/collect/news-sources.md)（第二批見 `annotation-b/news-sources.md`）：多數採政府資料開放授權條款第 1 版或同內容的網站資料開放宣告，環境部與國家發展委員會採 CC BY 4.0。本資料夾的新聞文字依各該授權使用，出處為各發布機關。
- 口語句由語言模型 Claude Opus 5.5 撰寫（`annotation-a/chat-written.txt`），撰寫指示見 [collect/chat-brief.md](../../tools/fair-eval/collect/chat-brief.md)。
- 讀音依據教育部《國語辭典簡編本》與《重編國語辭典修訂本》（CC BY-ND 3.0 TW），標註程序見 [ANNOTATION.md](../../tools/fair-eval/ANNOTATION.md)。
