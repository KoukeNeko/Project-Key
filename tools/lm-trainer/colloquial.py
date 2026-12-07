#!/usr/bin/env python3
"""Writes made-up spoken sentences for the function words the corpora get wrong.

Usage: colloquial.py [--count N] [--seed N] > text

Web and news text has 在過去 ("in the past") hundreds of times and 我等一下再過去
a dozen, so a model trained on it reads 再 before a verb as 在, 試了 as 是了 and
說得 as 說的. These frames put each word where speech puts it, and its homophone
where that one belongs, so the model learns the contrast rather than a preference.
One sentence per line, for prepare.py's sentence cutting; a model is then
fine-tuned on them beside its own corpus (train.py --init).
"""
import argparse
import random

PEOPLE = "我 你 他 她 我們 你們 他們 大家 老闆 老師 同學 我媽 我爸 朋友 同事 客戶 主管 學長 室友 弟弟".split()
LATER = "等一下 等等 晚點 晚一點 明天 下午 晚上 下次 改天 之後 回家 下班 有空 吃完飯 開完會 忙完 等一會 過幾天 下禮拜 週末".split()
# What one puts off, does again, or does in sequence: 再 comes before these.
ACTS = """過去 過來 回去 回來 出門 出發 處理 確認 討論 決定 修改 調整 更新 安裝 測試 上線 部署 重開 重跑 重試 重來 檢查 整理
打給你 打給他 跟你說 跟他說 告訴你 告訴他 告訴我 問他 問問看 回你 回覆 聯絡 通知 提醒我 看看 看一下 想想 想一下 試試 試一下 試一次
換 改 弄 買 送 寄 傳 傳給你 補 補上 加 加上 開 關 存 存檔 上傳 下載 交 繳 付 還 借 訂 訂位 預約 排 排時間 約 約時間 顯示 說明 解釋
吃 喝 睡 走 去 來 等 等我 等他 聊 講 說 寫 讀 練習 複習 準備 開始 繼續 休息 洗澡 吃飯 睡覺 上課 開會 報告 出去 進去 上去 下來""".split()
ONCE = "一次 一下 一遍 一點 幾次 兩次 一會 一陣子 五分鐘 十分鐘 半小時 一天 幾天 一個禮拜".split()
PLACES = """公司 家 學校 辦公室 教室 圖書館 車上 路上 捷運上 外面 裡面 樓下 樓上 門口 這裡 那裡 這邊 那邊 台北 台中 高雄 國外 醫院 餐廳
咖啡廳 便利商店 超商 機場 車站 房間 客廳 廚房 線上 群組裡 會議室 現場 宿舍 健身房 市場 夜市 百貨公司 銀行 郵局""".split()
DOING = """吃飯 睡覺 開會 上課 上班 工作 讀書 寫作業 寫程式 打電動 看電影 看影片 滑手機 洗澡 煮飯 開車 騎車 等車 排隊 忙 趕報告 準備考試
跟客戶講電話 回訊息 找資料 想這件事 等你 等他 等消息 處理 討論這個 測試 跑測試 修這個問題 下載 更新 聽音樂 運動 逛街 打掃 整理房間""".split()
TRIED = """還是不行 還是一樣 都沒用 沒有用 才知道 好幾次 很多次 三次 一下 幾種方法 各種方法 新的版本 這個方法 那個設定 之後覺得不錯
之後發現有問題 半天 一整天 很久 兩個禮拜""".split()
TRY_WORDS = "試試看 試一下 試一次 試過了 試了 試不出來 試不出問題 試打 試用 試吃 試穿 試聽 試玩 試看看 試著做 試到一半 試完了 試出來了".split()
IS = "學生 老師 工程師 台灣人 新來的 他朋友 我同學 對的 錯的 真的 假的 我的 你的 第一次 最後一次 這樣 那樣 這個意思 故意的 認真的".split()
WELL = """很好 很快 很慢 很清楚 很有道理 很對 很開心 很累 很晚 很早 很漂亮 很順 很仔細 不錯 不好 不對 不夠 太快 太多 太少 太晚 太誇張
比我好 比較好 比較快 沒錯 還可以 很完整 很流暢 很自然""".split()
MANNER = "說 講 寫 做 跑 走 唱 吃 睡 玩 學 教 看 聽 想 寫 畫 煮 開 打 長 過 來 弄 改 考 表現 處理 解釋 翻譯 安排 準備 整理".split()
THINGS = "這個 那個 這件事 這個問題 這份報告 這段程式 那篇文章 這張圖 這個功能 那個檔案 這個設定 東西 手機 電腦 作業 資料".split()
FIRST = "吃飯 洗澡 開會 跑測試 確認一下 問清楚 存檔 備份 寫完 做完 看完 想清楚 討論一下 休息一下 把這個弄好 回家 下班 上完課 排隊".split()
TAILS = ["", "", "", "好了", "吧", "喔", "啦", "好嗎", "可以嗎", "就好", "好不好", "比較好", "也可以", "沒關係"]


def frames(pick):
    """One sentence from each kind of frame, as often as speech has it."""
    person, later, act, act2 = pick(PEOPLE), pick(LATER), pick(ACTS), pick(ACTS)
    place, doing, thing = pick(PLACES), pick(DOING), pick(THINGS)
    return [
        # 再: later, again, and then.
        f"{person}{later}再{act}{pick(TAILS)}",
        f"{later}再{act}{pick(TAILS)}",
        f"{person}再{act}{pick(ONCE)}{pick(TAILS)}",
        f"再{act}{pick(ONCE)}",
        f"你再{act}{pick(ONCE)}{pick(TAILS)}",
        f"先{pick(FIRST)}再{act}{pick(TAILS)}",
        f"{person}先{pick(FIRST)}再{act}",
        f"{person}們先{act}再{act2}" if len(person) == 1 else f"{person}先{act}再{act2}",
        f"跟我說我再{act}",
        f"你{pick(FIRST)}我再{act}",
        f"{act}完再{act2}{pick(TAILS)}",
        f"再等我{pick(ONCE)}",
        f"再給我{pick(ONCE)}",
        f"不要再{act}了",
        f"別再{act}了",
        f"{person}不會再{act}了",
        f"{person}想再{act}{pick(ONCE)}",
        f"可以再{act}{pick(ONCE)}嗎",
        f"要不要再{act}{pick(ONCE)}",
        f"有問題再{act}",
        f"到時候再{act}{pick(TAILS)}",
        f"{thing}{later}再{act}",
        f"再{act}{person}",
        # 在: where, and in the middle of.
        f"{person}在{place}{pick(TAILS[:4])}",
        f"{person}現在在{place}",
        f"{person}在{doing}",
        f"{person}還在{doing}",
        f"{person}正在{doing}",
        f"{person}在{place}{doing}",
        f"{person}{later}在{place}等你",
        f"你在哪裡",
        f"你在幹嘛",
        f"{person}不在{place}",
        f"{thing}放在{place}",
        f"{person}住在{place}",
        f"{person}在{place}再{act}{pick(ONCE)}",
        f"你在{place}再這樣的話{person}會生氣",
        # 試, beside 是.
        f"{person}{pick(TRY_WORDS)}",
        f"{person}試了{pick(TRIED)}",
        f"試了{pick(TRIED)}",
        f"{person}試不出{pick(['問題', '來', '結果', '差別', '原因'])}",
        f"{person}想試{pick(['試看', '一下', '一次', thing])}",
        f"你試{pick(['試看', '一下', '一次', '過了嗎', '了嗎'])}",
        f"{thing}{person}試過了",
        f"要不要試{pick(['試看', '一下', '打看看', '用看看'])}",
        f"{pick(['下面', '這裡', '旁邊', '上面', '最後'])}要有{pick(['試打', '試用', '試吃', '試聽'])}",
        f"{person}是{pick(IS)}",
        f"{thing}是{pick(IS)}",
        f"是不是{person}{pick(['弄的', '說的', '改的', '的問題'])}",
        f"{person}還是{pick(['不懂', '覺得怪怪的', '想去', '會去', '不行'])}",
        # 得 after a verb, 的 before a noun.
        f"{person}{pick(MANNER)}得{pick(WELL)}",
        f"{thing}{pick(MANNER)}得{pick(WELL)}",
        f"{person}說得{pick(WELL)}",
        f"{person}{pick(MANNER)}的{thing[1:] if thing[0] in '這那' else thing}{pick(WELL)}",
        f"{person}的{thing[1:] if thing[0] in '這那' else thing}",
    ]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--count", type=int, default=400_000)
    parser.add_argument("--seed", type=int, default=0)
    args = parser.parse_args()
    random.seed(args.seed)
    for _ in range(args.count):
        print(random.choice(frames(random.choice)))  # a fresh draw of words for each sentence


if __name__ == "__main__":
    main()
