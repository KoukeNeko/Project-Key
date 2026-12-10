# Project Key 0.16.0 盲測結果（Windows，A+B 集）

本資料夾收錄 Project Key 0.16.0 在盲測集 A、B 的逐句輸出、計分與記憶體紀錄，以及重跑所需的指令。macOS 實裝版的執行見「macOS 實裝版」一節。網站盲測頁與 README 上 0.16.0 的正確率（1,629 句中 1,506 句）出自這裡。測試集與協定見 `tests/fair/` 與 `tools/fair-eval/PROTOCOL.md`；測試集不得用於任何訓練或調校。

## 結果

整句正確句數（A+B 共 1,629 句：口語 874 句、新聞 755 句），以 `score.py --variants` 計分：

| 條件 | 系統 | 全部 | 口語 | 新聞 | CER |
|---|---|---|---|---|---|
| 主要（只給按鍵） | Project Key 0.16.0 | 1,506（92.4%） | 837 | 669 | 1.04% |
| | 0c 0.2.17 | 1,480（90.9%） | 807 | 673 | 1.16% |
| | 善解 b180ac9 | 1,452（89.1%） | 832 | 620 | 1.50% |
| 上下文（另給前文） | Project Key 0.16.0 | 1,527（93.7%） | 846 | 681 | 0.85% |
| | 0c 0.2.17 | 1,497（91.9%） | 815 | 682 | 0.99% |
| | 善解 b180ac9 | 1,478（90.7%） | 837 | 641 | 1.23% |

信賴區間與成對檢定見 `ab/<條件>/scores.md`。

- 善解與 0c 的輸出沿用同一台 Windows 先前的執行（A 集 2026-12-08、B 集 2026-12-09），本次未重跑；各次執行的驅動程式雜湊與時間記於 `systems.json`。
- 網站比較表中其他輸入法的數字來自 macOS 實裝版（`../mac`、`../mac-b`）。善解在兩個平台的結果不同：macOS 的 BopoMola 1.1.0 為 1,471 句，此處的 Windows 驅動程式為 1,452 句。Project Key 0.16.0 在 macOS 實裝版的逐句輸出與此處相同，所以網站上 Project Key 與其他輸入法的比較也就是 macOS 實裝版之間的比較。

## 檔案

| 路徑 | 內容 |
|---|---|
| `a/<條件>/projectkey.tsv`、`b/<條件>/projectkey.tsv` | 各集的逐句輸出：`id`、`output`、`ms`（該列耗時，每次執行都不同） |
| `a/…/projectkey.tsv.json` 等 | 執行紀錄：測試集、驅動程式與四個模型檔的 SHA-256，起訖時間 |
| `ab/<條件>/` | 合併後三套系統的輸出，以及 `scores.md`、`scores.json` |
| `memory.tsv` | 以 `tools/fair-eval/memrun.py` 量得的峰值工作集 |
| `systems.json` | 版本、雜湊、合併方式與計分設定 |
| `run.ps1` | 重跑、合併與計分 |

## 重現步驟（Windows）

需要：Python 3.11 以上、`uv`（`platforms\windows\build.ps1` 產生詞庫用）、含 C++ 桌面開發工作負載的 Visual Studio（MSVC 與 Windows SDK），以及本分支的 checkout（含 `tests/fair` 與 `tools/fair-eval`）。

```powershell
# 1. Project Key v0.16.0 與評測驅動程式
git clone https://github.com/KoukeNeko/Project-Key pk
git -C pk checkout v0.16.0
pk\platforms\windows\build.ps1                       # 產生驅動程式需要的 McBopomofo 物件檔
pk\tools\fair-eval\adapters\projectkey\build.ps1 -Checkout pk -Out bin

# 2. 模型：models-2026-12-10 發行版的 data.txt、bigram.bin、chars.bin、sentence.bin 放進 models\
#    SHA-256 須與 systems.json 的 projectkey.models_sha256 相同
#    https://github.com/KoukeNeko/Project-Key/releases/tag/models-2026-12-10

# 3. 計分用的異體字對照：善解的 eval\variants.tsv（3e7e6bf）
git clone https://github.com/Nanako0129/shanjie sj
git -C sj checkout 3e7e6bf

# 4. 執行、合併與計分（在本分支的根目錄）
reports\fair-2026-12\win-v016\run.ps1 -Bin bin -Models models -Variants sj\eval\variants.tsv -Out out
```

`run.ps1` 對 A、B 兩集各跑主要與上下文兩種條件，每次都包在 `memrun.py` 之下記錄峰值記憶體，再把兩集合併（一行表頭，接著 A 的列、再接 B 的列），與 `ab\` 中善解、0c 的輸出一起計分。

預期結果：

- `out\ab\testset.tsv` 的 SHA-256 與 `systems.json` 的 `pooled_testset_sha256` 相同。
- `out\a`、`out\b` 的逐句輸出與本資料夾相同，只有 `ms` 欄不同。
- `out\ab\<條件>\scores.md` 與 `ab\<條件>\scores.md` 相同。
- 驅動程式的 SHA-256 會隨編譯器版本改變，與 `systems.json` 不同不影響結果。

若要連善解與 0c 一起重跑，步驟見 `tools/fair-eval/README.md`；0c 的驅動程式在本分支的 `tools/fair-eval/adapters/zeroc`。

## 記憶體

`memrun.py` 每 20 ms 讀取驅動程式行程的工作集與峰值（`GetProcessMemoryInfo`），記錄最大值：

| 集 | 峰值工作集 | 峰值私有記憶體 |
|---|---|---|
| A | 74.1 MB | 39.7 MB |
| B | 72.9 MB | 37.6 MB |

這是評測驅動程式的數字，不含輸入法介面。網站上的記憶體是 macOS 實裝版的數字，見下節。

## macOS 實裝版

2026-12-10 在 macOS 27.3（Apple M1 Pro，16 GB）安裝發行版 `ProjectKey-0.16.0-macos.zip`（0.16.0 build 25），以 `tools/fair-eval/mac/imedrive.swift` 逐鍵輸入 A、B 兩集，主要與上下文兩種條件各跑一次，作法同 `../mac-v014`。逐句輸出、記憶體紀錄與各檔雜湊在 `../mac-v016`。

- 四次執行的逐句輸出與本資料夾的 Windows 驅動程式輸出逐列相同（A 集 1,341 句、B 集 288 句），計分結果因此也相同：主要條件 1,506 句，上下文條件 1,527 句。
- 輸入法執行時開啟的四個模型檔，SHA-256 與 `systems.json` 的 `projectkey.models_sha256` 相同。

`ProjectKey` 行程的記憶體，每秒取樣一次：

| 集 | 條件 | 峰值 footprint | 峰值 RSS |
|---|---|---|---|
| A | 主要 | 76.7 MB | 167.4 MB |
| B | 主要 | 69.6 MB | 176.3 MB |
| A | 上下文 | 76.1 MB | 167.9 MB |
| B | 上下文 | 92.9 MB | 179.2 MB |

footprint 即活動監視器顯示的記憶體。網站採用主要條件兩集中較高的 76.7 MB，並註明上下文條件最高為 92.9 MB。0.14.0 以同樣作法量得 132.0–144.3 MB（`../mac-v014`）。網站先前的「約 72 MB」取自 0.15.0 開發版的量測（`../../rss-2026-12/RESULTS.md`），已改為上述 0.16.0 的實測值。
