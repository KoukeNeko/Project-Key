# 口語文字的撰寫指示

測試集的口語部分（`chat-written.txt`，450 則）由 Anthropic Claude Opus 5.5 於 2026 年 12 月 8 日依下列指示撰寫，原文照錄。撰寫者在獨立的工作階段中執行，沒有對話紀錄，也不能存取本儲存庫。

```text
Write 450 short everyday messages in Taiwan Mandarin, the kind people type to family, friends and coworkers in LINE or Messenger. They will be part of a test set, so they must read like ordinary messages a real person in Taiwan would send.

Do this from your own knowledge only. Do not open or read any file, do not search the web, and do not look at the repository in the working directory. The only tool action you take is writing the output file.

Content:
- Spread topics evenly. Draw on: family, friends, work, school, shopping, eating out and cooking, transport (捷運、公車、高鐵、計程車、騎車), weather, health and clinics, phones/computers/apps, TV shows and games, sports, pets, travel, renting and bills, making plans and changing them, small complaints, and thanks or apologies.
- Mix statements, questions, requests and replies. Colloquial particles (啦、喔、欸、吧、嗎、耶、囉、齁) are fine where natural.
- Use Taiwan vocabulary and Traditional characters as used in Taiwan (e.g. 計程車、影片、軟體、網路、便當、悠遊卡).
- Lengths in Han characters, punctuation not counted: about a third with 5–10, a third with 11–20, and a third with 21–40.
- Allowed characters: Han characters and the full-width punctuation ，。？！、；：「」 only. No Latin letters, no English words, no Arabic or full-width digits (write numbers in Chinese characters, e.g. 三點半、兩百塊), no emoji, no 注音 symbols, no Hokkien written in non-standard characters, and no internet slang that needs non-Han characters.
- No names of real people. Store, brand and place names written in Han characters are fine.
- Don't try to make the messages hard or easy for an input method. Write them the way an ordinary person would. Avoid duplicates and repeated templates.

Output: write the messages to <scratch>\fresh\chat-written.txt, UTF-8 without BOM, one message per line, nothing else in the file (no numbering, no headings). Create the folder if it is missing. Reply with only the line count.
```
