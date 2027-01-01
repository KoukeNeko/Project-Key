using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Pipes;
using System.Linq;
using System.Net.Http;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Security.Principal;
using System.Text;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Microsoft.Win32;
using Windows.Foundation;
using Windows.Graphics;
using Ellipse = Microsoft.UI.Xaml.Shapes.Ellipse;  // the Shapes namespace has a Path of its own, which System.IO.Path would clash with
using Rectangle = Microsoft.UI.Xaml.Shapes.Rectangle;

namespace ProjectKey.Settings;

// Edits the settings the engine server reads: DWORDs under
// HKCU\Software\ProjectKey, named and defaulted as in core/engine/common/Settings.cpp (tools/settings-rules.py --check).
// Changes are written at once, as on macOS; there is no Apply button.
public sealed partial class MainWindow : Window {
  private const string Key = @"Software\ProjectKey";
  private readonly List<Action> languageRefresh = new();
  private const double Width = 940;

  private void LoadContributors() {
    string list = Path.Combine(AppContext.BaseDirectory, "contributors", "people.tsv");
    if (!File.Exists(list)) return;
    foreach (string line in File.ReadLines(list)) {
      string[] fields = line.Split('\t');
      if (fields.Length < 2) continue;
      string role = fields.Length >= 3 ? fields[2] : "code";
      string login = Path.GetFileNameWithoutExtension(fields[0]);
      var content = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 10 };
      content.Children.Add(new PersonPicture {
        Width = 32, Height = 32, DisplayName = fields[1],
        ProfilePicture = new Microsoft.UI.Xaml.Media.Imaging.BitmapImage(new Uri($"ms-appx:///contributors/{fields[0]}"))
      });
      content.Children.Add(new TextBlock { Text = fields[1], VerticalAlignment = VerticalAlignment.Center });
      var link = new HyperlinkButton { Content = content, NavigateUri = new Uri($"https://github.com/{login}") };
      AutomationProperties.SetName(link, fields[1]);
      var grid = role == "extra" ? ExtraHelpGrid : role == "issue" ? IssueReporterGrid : ContributorGrid;
      var group = role == "extra" ? ExtraHelpGroup : role == "issue" ? IssueReporterGroup : CodeContributorGroup;
      int index = grid.Children.Count;
      if (index % 2 == 0) grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
      Grid.SetRow(link, index / 2);
      Grid.SetColumn(link, index % 2);
      grid.Children.Add(link);
      group.Visibility = Visibility.Visible;
      ContributorSection.Visibility = Visibility.Visible;
    }
  }

  public MainWindow() {
    InitializeComponent();
    var command = Environment.GetCommandLineArgs();
    if (command.Contains("--edit-phrases") || command.Contains("--edit-excluded")) {
      Root.Loaded += OpenRequestedEditor;
      void OpenRequestedEditor(object sender, RoutedEventArgs e) {
        Root.Loaded -= OpenRequestedEditor;
        Pages.SelectedItem = Localized12;
        if (command.Contains("--edit-phrases")) OnEditPhrases(sender, e);
        else OnEditExcluded(sender, e);
      }
    }
    InterfaceLanguage.Bind(this, InterfacePicker, tr => {
      Translated0.Content = tr("關閉");
      Translated1.Content = tr("羅馬字（shi：し）");
      Translated2.Content = tr("注音（ㄒㄧ：し）");
      Translated3.Content = tr("JIS かな（d：し）");
      SimplifiedKeyCard.Description = tr("點擊後按下想設定的組合鍵或功能鍵（Esc 取消）");
      EmojiListCard.Description = tr("按 ~ 開啟；關閉時直接打出～");
      EmojiKeyCard.Description = tr("點擊後按下想設定的組合鍵或功能鍵（Esc 取消）");
      DictationKeyCard.Description = tr("點擊後按下想設定的單鍵或組合鍵（Esc 取消）；開啟語音輸入時，這個鍵只用來錄音，App 收不到");
      AutomaticSpeech.OnContent = tr("開啟");
      AutomaticSpeech.OffContent = tr("關閉");
      SpeechChineseCard.Header = tr("中文");
      SpeechChineseBear.Content = tr("台灣黑熊");
      SpeechEnglishCard.Header = tr("英文");
      SpeechEnglishBear.Content = tr("台灣黑熊");
      SpeechJapaneseCard.Header = tr("日文");
      SpeechJapaneseBear.Content = tr("台灣黑熊");
      BlackBearSpeech.Header = tr("台灣黑熊 BlackBear-ASR");
      BlackBearSpeech.Description = tr("OpenFormosa 開發，聽得懂臺灣國語；約 1.5 GB");
      QwenSpeech.Description = tr("約 1 GB");
      Translated12.Content = tr("橫式");
      Translated13.Content = tr("直式");
      Translated14.Content = tr("自動");
      Translated15.Content = tr("固定");
      Localized125.Description = tr("Acrylic 透出後方視窗；Mica 與 Mica Alt 帶入桌布色調");
      Translated17.Content = tr("自動");
      Translated18.Content = tr("淺色");
      Translated19.Content = tr("深色");
      Translated20.Content = tr("永遠");
      Translated21.Content = tr("有可疑字時");
      Translated22.Content = tr("關閉");
      Translated23.Content = tr("永遠");
      Translated24.Content = tr("有可疑字時");
      Translated25.Content = tr("關閉");
      Translated26.Content = tr("游標後（Windows）");
      Translated27.Content = tr("游標前（macOS）");
      Translated28.Content = tr("自訂");
      CustomSelectionKeysCard.Header = tr("自訂選字鍵");
      Localized153.Description = tr("暫不支援");
      Translated31.Content = tr("選字");
      Translated32.Content = tr("輸入空白");
      Translated33.Content = tr("送出整句");
      Translated34.Content = tr("無動作");
      Translated35.Content = tr("原樣送出");
      Translated36.Content = tr("送出整句");
      Translated37.Content = tr("移到選取尾端");
      Translated38.Content = tr("移到句尾");
      Translated39.Content = tr("停在原地");
      LearningCard.Header = tr("學習紀錄");
      ManageLearning.Content = tr("管理…");
      EditPhrases.Content = tr("編輯…");
      EditExcluded.Content = tr("編輯…");
      EditJapanesePhrases.Content = tr("編輯…");
      EditJapaneseExcluded.Content = tr("編輯…");
      ShowFolder.Content = tr("顯示");
      Localized172.Description = tr("只計算小鍵收到的按鍵和送出字數。不儲存文字、按鍵順序或上傳資料");
      SwitchLifeCard.Description = tr("各鍵累計達到指定次數時提醒，僅供估算");
      Translated48.Content = tr("關閉");
      Translated49.Content = tr("1,000 萬次");
      Translated50.Content = tr("2,000 萬次");
      Translated51.Content = tr("5,000 萬次");
      Translated52.Content = tr("8,000 萬次");
      Translated53.Content = tr("1 億次");
      Localized177.Description = tr("只影響統計顯示，不改變輸入方式");
      Translated55.Content = tr("依鍵盤外形");
      Translated56.Content = tr("美式 QWERTY");
      Translated57.Content = tr("德文 QWERTZ");
      Translated58.Content = tr("法文 AZERTY");
      Translated59.Content = tr("日文 JIS");
      Translated60.Content = tr("隱藏字母與符號");
      ClearStatsButton.Content = tr("清除統計…");
      Update.Header = tr("正在檢查更新…");
      Translated63.Text = tr("檢查中…");
      Localized181.Description = tr("每日在背景檢查新版本，有更新時於輸入法選單提示");
      Translated65.Text = tr("歷史更新紀錄");
      Translated66.Text = tr("專案資訊");
      Translated67.Header = tr("版本");
      SponsorCard.Header = tr("贊助 Project Key");
      PrivacyPolicyCard.Header = tr("隱私權政策");
      Translated68.Header = tr("授權");
      Translated69.Header = tr("引擎與詞庫");
      Translated70.Text = tr("貢獻者");
      Translated71.Text = tr("程式碼貢獻");
      Translated72.Text = tr("問題回報與建議");
      ExtraHelpTitle.Text = tr("額外協助");
      Translated73.Text = tr("重設");
      ExtraHelpTitle.Text = tr("額外協助");
      Restore.Content = tr("恢復…");
      foreach (var refresh in languageRefresh) refresh();
      Localized0.Text = tr("Project Key 設定");
      Localized1.Content = tr("語言");
      Localized2.Content = tr("中文");
      Localized3.Content = tr("英文");
      Localized4.Content = tr("日文");
      Localized5.Content = tr("共用設定");
      Localized6.Content = tr("一般設定");
      Localized7.Content = tr("快捷鍵");
      VoiceItem.Content = tr("語音輸入");
      Localized9.Content = tr("組字與選字");
      Localized10.Content = tr("外觀與顯示");
      Localized11.Content = tr("個人化");
      Localized12.Content = tr("詞庫與學習");
      Localized13.Content = tr("打字統計");
      Localized14.Content = tr("系統");
      Localized15.Content = tr("更新");
      Localized16.Content = tr("關於");
      DiagnosticsButton.Content = tr("自我診斷");
      Localized17.Header = tr("介面語言");
      Localized17.Description = tr("設定、選單和提示的顯示語言，不影響輸入方式。");
      Localized19.Text = tr("應用程式");
      ModePerAppCard.Header = tr("記住各 App 的輸入狀態");
      ModePerAppCard.Description = tr("切回 App 時恢復輸入語言、繁簡及全半形狀態");
      ModePerApp.OffContent = tr("關閉");
      ModePerApp.OnContent = tr("開啟");
      ShowModeOnFocusCard.Header = tr("聚焦時顯示輸入模式");
      ShowModeOnFocusCard.Description = tr("切換視窗或點入輸入框時，顯示目前的輸入模式");
      ShowModeOnFocus.OffContent = tr("關閉");
      ShowModeOnFocus.OnContent = tr("開啟");
      Localized28.Text = tr("日期");
      Localized29.Header = tr("主體紀元");
      Localized29.Description = tr("今天、今年等日期也列出北韓紀年，如 主體115年");
      Juche.OffContent = tr("關閉");
      Juche.OnContent = tr("開啟");
      Localized33.Text = tr("中文鍵盤");
      Localized34.Header = tr("繁體中文");
      Localized35.Header = tr("簡體中文");
      Localized36.Text = tr("注音");
      BoBanCard.Header = tr("ㄅ半模式");
      BoBanCard.Description = tr("輸入聲調後用方向鍵選字，空白鍵翻頁");
      OmitTonesCard.Header = tr("省略聲調");
      OmitTonesCard.Description = tr("ㄕㄉㄜ 直接成「是的」");
      Localized41.Text = tr("拼音與雙拼");
      DigitPicksCard.Header = tr("數字鍵選字");
      DigitPicksCard.Description = tr("開啟後無法用數字標聲調");
      CompositionLimitCard.Header = tr("組字音節上限");
      CompositionLimitCard.Description = tr("超過上限時，自動送出前面的完整詞，保留後面的音節供修改");
      ShuangpinKeysCard.Header = tr("雙拼顯示按鍵");
      ShuangpinKeysCard.Description = tr("組字區顯示按下的雙拼鍵，不展開為漢語拼音");
      Localized48.Text = tr("中文共用");
      AbbreviatedCard.Header = tr("簡拼");
      AbbreviatedCard.Description = tr("ㄨㄇ 成「我們」");
      Abbreviated.OffContent = tr("關閉");
      Abbreviated.OnContent = tr("開啟");
      FuzzySoundsCard.Header = tr("近似音");
      FuzzySoundsCard.Description = tr("ㄓ/ㄗ、ㄣ/ㄥ 等的字也列出");
      FuzzySounds.OffContent = tr("關閉");
      FuzzySounds.OnContent = tr("開啟");
      MixedInputCard.Header = tr("中英混打");
      MixedInputCard.Description = tr("中文模式直接輸入英文與中英混合詞，如 USB線、CP值、GitHub");
      MixedInput.OffContent = tr("關閉");
      MixedInput.OnContent = tr("開啟");
      ZhuyinReconversionCard.Header = tr("送出後重選注音詞（Shift+Backspace）");
      ZhuyinReconversion.OffContent = tr("關閉");
      ZhuyinReconversion.OnContent = tr("開啟");
      CjkSpacingCard.Header = tr("中英間加空格");
      CjkSpacing.OffContent = tr("關閉");
      CjkSpacing.OnContent = tr("開啟");
      Localized61.Text = tr("英文設定");
      Localized62.Header = tr("啟用");
      Localized62.Description = tr("關閉後，切換語言時會略過英文");
      EnglishMode.OffContent = tr("關閉");
      EnglishMode.OnContent = tr("開啟");
      CapsLockToggleCard.Description = tr("切換英文與上次使用的語言。關閉 Shift 切換時可輪流切換所有語言");
      CapsLockToggleCard.Header = tr("Caps Lock 切換英文");
      CapsLockToggle.OffContent = tr("關閉");
      CapsLockToggle.OnContent = tr("開啟");
      EnglishPhraseFirstCard.Description = tr("開頭可當注音時，「up next」列在「next」前");
      EnglishPhraseFirstCard.Header = tr("整段英文優先");
      EnglishPhraseFirst.OffContent = tr("關閉");
      EnglishPhraseFirst.OnContent = tr("開啟");
      CangjieCard.Header = tr("倉頡輸入");
      CangjieCard.Description = tr("多一個倉頡模式，以字根輸入中文，用單按 Shift 或 Caps Lock 切換");
      CangjieOff.Content = tr("關閉");
      CangjieFull.Content = tr("倉頡（最多 5 碼）");
      CangjieQuick.Content = tr("速成（首尾 2 碼）");
      Localized72.Text = tr("日文設定");
      Localized73.Description = tr("多一個「あ」模式：打羅馬字、注音或かな成假名與漢字，打錯中、日模式時按 Tab 轉換");
      Localized73.Header = tr("日文輸入（Beta）");
      JapanesePrivateCard.Description = tr("停用日文選字學習、打字統計和再變換");
      JapanesePrivateCard.Header = tr("日文隱私模式");
      JapanesePrivate.OffContent = tr("關閉");
      JapanesePrivate.OnContent = tr("開啟");
      JapaneseTraditionalCard.Description = tr("先顯示假名，按空白鍵才轉換漢字");
      JapaneseTraditionalCard.Header = tr("日文傳統變換");
      JapaneseTraditional.OffContent = tr("關閉");
      JapaneseTraditional.OnContent = tr("開啟");
      Localized80.Text = tr("切換語言");
      ShiftToggleCard.Description = tr("單按回到上次使用的語言，連按可輪流切換已啟用的語言");
      ShiftToggleCard.Header = tr("單按 Shift 切換語言");
      ShiftToggle.OffContent = tr("關閉");
      ShiftToggle.OnContent = tr("開啟");
      ShiftSideCard.Header = tr("切換語言的 Shift");
      ShiftSideEither.Content = tr("左右皆可");
      ShiftSideLeft.Content = tr("左 Shift");
      ShiftSideRight.Content = tr("右 Shift");
      Localized84.Text = tr("繁簡切換");
      SimplifiedToggleCard.Description = tr("繁體中文與簡體中文都啟用時可用");
      SimplifiedToggleCard.Header = tr("快捷鍵切換繁簡");
      SimplifiedToggle.OffContent = tr("關閉");
      SimplifiedToggle.OnContent = tr("開啟");
      SimplifiedKeyCard.Header = tr("繁簡切換鍵");
      Localized89.Text = tr("全半形");
      Localized90.Description = tr("全形時英數與符號打成全形");
      Localized90.Header = tr("Shift+Space 切換全形");
      FullWidthToggle.OffContent = tr("關閉");
      FullWidthToggle.OnContent = tr("開啟");
      Localized93.Text = tr("標點符號");
      Localized94.Description = tr("中文模式下搭配標點鍵輸入全形標點；選 Ctrl 時，Shift+標點鍵輸入半形");
      Localized94.Header = tr("標點組合鍵");
      HalfWidthPunctuationCard.Header = tr("半形標點");
      HalfWidthPunctuation.OffContent = tr("關閉");
      HalfWidthPunctuation.OnContent = tr("開啟");
      Localized95.Text = tr("表情符號");
      EmojiListCard.Header = tr("表情符號表");
      EmojiList.OffContent = tr("關閉");
      EmojiList.OnContent = tr("開啟");
      EmojiKeyCard.Header = tr("表情符號表鍵");
      Localized100.Text = tr("跨語言轉換（Tab）");
      EnglishToZhuyinCard.Description = tr("用英文輸入 ji3，按 Tab 成「我」，開日文時 kitte 成「切手」");
      EnglishToZhuyinCard.Header = tr("英文轉中文或日文");
      EnglishToZhuyin.OffContent = tr("關閉");
      EnglishToZhuyin.OnContent = tr("開啟");
      Localized104.Description = tr("中文或日文（羅馬字）模式打的 hello 按 Tab 成英文，注音也列入候選");
      Localized104.Header = tr("中文或日文轉英文");
      ZhuyinToEnglish.OffContent = tr("關閉");
      ZhuyinToEnglish.OnContent = tr("開啟");
      TabSwitchesModeCard.Header = tr("轉換後切換語言");
      TabSwitchesMode.OffContent = tr("關閉");
      TabSwitchesMode.OnContent = tr("開啟");
      Localized110.Text = tr("錄音");
      DictationCard.Description = tr("按住語音輸入鍵說話，放開後輸入；連按兩下則持續錄音");
      DictationCard.Header = tr("語音輸入（Beta）");
      Dictation.OffContent = tr("關閉");
      Dictation.OnContent = tr("開啟");
      DictationKeyCard.Header = tr("語音輸入鍵");
      MicrophoneCard.Header = tr("麥克風");
      Localized115.Text = tr("辨識模型");
      Localized116.Description = tr("自動選擇時，中文用台灣黑熊，英文與日文用 Qwen3-ASR。只下載一個時，各模式都用該模型。");
      Localized116.Header = tr("依輸入模式自動選擇");
      Localized117.Text = tr("顯示與排列");
      TypingCandidatesCard.Description = tr("關閉後可按 ↓ 選字，整句預覽仍依下方設定顯示");
      TypingCandidatesCard.Header = tr("輸入時顯示候選字");
      TypingCandidates.OffContent = tr("關閉");
      TypingCandidates.OnContent = tr("開啟");
      Localized121.Description = tr("直式一行一個候選字，↑↓ 選字，←→ 換頁");
      Localized121.Header = tr("候選字排列");
      Localized122.Header = tr("每列欄數");
      RowWidthCard.Description = tr("自動隨候選字長短排列；固定時每格等寬");
      RowWidthCard.Header = tr("候選列寬度");
      Localized124.Text = tr("顏色與效果");
      Localized125.Header = tr("外觀");
      Localized126.Header = tr("主題色");
      Localized127.Description = tr("切換語言、全半形或繁簡時，在游標旁顯示目前的模式");
      Localized127.Header = tr("顯示切換提示");
      ShowModeBadge.OffContent = tr("關閉");
      ShowModeBadge.OnContent = tr("開啟");
      BadgeColorCard.Description = tr("切換語言或全形時的浮動提示顏色");
      BadgeColorCard.Header = tr("切換提示色");
      ShowWidthFillCard.Description = tr("關閉後，浮動提示只顯示語言圖示，仍可切換全半形");
      ShowWidthFillCard.Header = tr("顯示全半形底色");
      ShowWidthFill.OffContent = tr("關閉");
      ShowWidthFill.OnContent = tr("開啟");
      Localized134.Text = tr("整句預覽");
      ProofPreviewCard.Description = tr("候選視窗上方列出整句，標出可疑字");
      ProofPreviewCard.Header = tr("輸入時");
      ChoosingProofCard.Header = tr("選字時");
      Localized137.Description = tr("整句只顯示在候選視窗，App 內先放一個空白");
      Localized137.Header = tr("獨立輸入視窗");
      InputWindow.OffContent = tr("關閉");
      InputWindow.OnContent = tr("開啟");
      Localized140.Text = tr("選字行為");
      CandidatePositionCard.Description = tr("開啟選字時，先選游標前或游標後的詞");
      CandidatePositionCard.Header = tr("選字起點");
      NextDoubtfulCard.Description = tr("選字後移到下一個可能選錯的字");
      NextDoubtfulCard.Header = tr("選完跳到下一個可疑處");
      NextDoubtful.OffContent = tr("關閉");
      NextDoubtful.OnContent = tr("開啟");
      AssociatedPhrasesCard.Description = tr("送出後列出常接的詞，Shift 加數字選取");
      AssociatedPhrasesCard.Header = tr("聯想詞");
      AssociatedPhrases.OffContent = tr("關閉");
      AssociatedPhrases.OnContent = tr("開啟");
      Localized148.Text = tr("操作方式");
      Localized149.Description = tr("選字時用這些鍵選取；設為字母時，選字中按這些字母不會接著打字");
      Localized149.Header = tr("選字鍵");
      KeypadPicksCard.Description = tr("打字時用數字鍵盤選候選列的字");
      KeypadPicksCard.Header = tr("數字鍵盤選字");
      KeypadPicks.OffContent = tr("關閉");
      KeypadPicks.OnContent = tr("開啟");
      Localized153.Header = tr("滾輪捲動候選列");
      Localized154.OffContent = tr("關閉");
      Localized154.OnContent = tr("開啟");
      Localized156.Text = tr("組字與送出");
      SpaceActionCard.Description = tr("組字時按空白鍵的動作；注音還沒打完時一律當作一聲，選「無動作」時按 ↓ 選字");
      SpaceActionCard.Header = tr("空白鍵");
      ReturnActionCard.Description = tr("組字時按 Enter 的動作；送出整句會把沒加聲調的音節也換成字");
      ReturnActionCard.Header = tr("Enter 鍵");
      AddWordCursorCard.Description = tr("組字時用 Shift+方向鍵加入自訂詞後的游標位置");
      AddWordCursorCard.Header = tr("加詞後游標");
      Localized160.Text = tr("個人化學習");
      Localized161.Description = tr("選過的字之後排在前面");
      Localized161.Header = tr("記住選過的字");
      RememberChoices.OffContent = tr("關閉");
      RememberChoices.OnContent = tr("開啟");
      Localized164.Text = tr("中文詞庫");
      Localized165.Description = tr("每行一個詞，可只寫詞或附注音／拼音，如 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ");
      Localized165.Header = tr("自訂詞");
      Localized166.Description = tr("選字時按 Delete 也會加入");
      Localized166.Header = tr("排除詞");
      Localized167.Text = tr("日文詞庫");
      Localized168.Description = tr("每行一個詞和讀音，如 漢字 か-ん-じ");
      Localized168.Header = tr("日文自訂詞");
      Localized169.Description = tr("選字時按 Delete 也會加入");
      Localized169.Header = tr("日文排除詞");
      Localized170.Text = tr("資料位置");
      Localized171.Description = tr("自訂詞、排除詞與選字紀錄存放處");
      Localized171.Header = tr("資料夾");
      Localized172.Header = tr("本機打字統計");
      TypingStats.OffContent = tr("關閉");
      TypingStats.OnContent = tr("開啟");
      SwitchLifeCard.Header = tr("單鍵敲擊提醒");
      Localized176.Header = tr("鍵盤外形");
      Localized177.Header = tr("鍵帽配置");
      Localized178.Text = tr("使用概況");
      Localized179.Content = tr("更新");
      Localized180.Text = tr("更新設定");
      Localized181.Header = tr("自動檢查更新");
      CheckForUpdates.OffContent = tr("關閉");
      CheckForUpdates.OnContent = tr("開啟");
      Models.Header = tr("選字模型");
      Localized185.Header = tr("恢復原廠設定");
      AutomationProperties.SetName(InputMethod, tr("繁體中文輸入方式"));
      AutomationProperties.SetName(SimplifiedInputMethod, tr("簡體中文輸入方式"));
      Title = tr("Project Key 設定");
      if (Pages.SelectedItem is NavigationViewItem selected) Pages.Header = selected.Content;
    });
    LoadContributors();
    AppWindow.SetIcon(System.IO.Path.Combine(AppContext.BaseDirectory, "ProjectKey.ico"));
    ExtendsContentIntoTitleBar = true;
    SetTitleBar(TitleBar);
    if (AppWindow.Presenter is OverlappedPresenter presenter) {
      presenter.IsResizable = false;
      presenter.IsMaximizable = false;
    }

    Bind(NextDoubtful, "NextDoubtful");
    Bind(StatsShape, "StatsShape", 0);
    Bind(StatsLegends, "StatsLegends", 0);
    StatsShape.SelectionChanged += (_, _) => LoadStats();
    StatsLegends.SelectionChanged += (_, _) => LoadStats();
    Bind(TypingStats, "TypingStats", false);
    Bind(SwitchLife, "SwitchLife", 50000000, [0, 10000000, 20000000, 50000000, 80000000, 100000000]);
    SwitchLifeCard.IsEnabled = TypingStats.IsOn;
    TypingStats.Toggled += (_, _) => SwitchLifeCard.IsEnabled = TypingStats.IsOn;
    Bind(DigitPicks, "DigitPicks", false);
    Bind(Juche, "Juche", false);
    // Keep custom limits set in the registry before the picker was available.
    int[] limits = [0, 2, 4, 8, 16, 32];
    int savedLimit = Read("CompositionLimit", 0);
    if (savedLimit > 0 && !limits.Contains(savedLimit)) limits = [.. limits.Append(savedLimit).OrderBy(n => n)];
    foreach (int limit in limits) {
      string source = limit == 0 ? "不限" : $"{limit} 個音節";
      var item = new ComboBoxItem { Content = InterfaceLanguage.Text(source) };
      CompositionLimit.Items.Add(item);
      languageRefresh.Add(() => item.Content = InterfaceLanguage.Text(source));
    }
    Bind(CompositionLimit, "CompositionLimit", 0, limits);
    Bind(ShuangpinKeys, "ShuangpinKeys");
    Bind(BoBan, "BoBan", false);
    Bind(OmitTones, "OmitTones", false);
    Bind(Abbreviated, "Abbreviated", false);
    Bind(FuzzySounds, "FuzzySounds", false);
    Bind(EmojiList, "EmojiList", false);
    void UpdateEmojiUi() {
      EmojiKeyCard.IsEnabled = EmojiList.IsOn;
      int emojiVk = Read("EmojiKey", DefaultEmojiVk);
      if (emojiVk == 0) emojiVk = DefaultEmojiVk;
      int emojiMods = Read("EmojiModifiers", DefaultEmojiMods) & (ModControl | ModAlt | ModShift);
      EmojiListCard.Description = (emojiVk == DefaultEmojiVk && emojiMods == DefaultEmojiMods)
          ? InterfaceLanguage.Text("按 ~ 開啟；關閉時直接打出～")
          : InterfaceLanguage.Text("按 %s 開啟；~ 直接打出～").Replace("%s", FormatHotkey(emojiVk, emojiMods));
    }
    EmojiList.Toggled += (_, _) => UpdateEmojiUi();
    BindHotkey(EmojiKeyButton, "EmojiKey", "EmojiModifiers", DefaultEmojiVk, DefaultEmojiMods,
               allowLoneModifier: false, onChanged: UpdateEmojiUi);
    UpdateEmojiUi();
    Bind(AssociatedPhrases, "AssociatedPhrases", false);
    Bind(SelectionKeys, "SelectionKeys", 0);
    void ShowCustomKeys() => CustomSelectionKeysCard.Visibility = SelectionKeys.SelectedIndex == 3 ? Visibility.Visible : Visibility.Collapsed;
    SelectionKeys.SelectionChanged += (_, _) => ShowCustomKeys();
    ShowCustomKeys();
    using (RegistryKey? key = Registry.CurrentUser.OpenSubKey(Key)) CustomSelectionKeys.Text = key?.GetValue("CustomSelectionKeys") as string ?? "";
    // Saved once they can pick; until then the card says what is wrong.
    CustomSelectionKeys.TextChanged += (_, _) => {
      string keys = CustomSelectionKeys.Text;
      string? error = keys.Length == 0 ? null : SelectionKeysError(keys);
      if (error is null) CustomSelectionKeysCard.ClearValue(CommunityToolkit.WinUI.Controls.SettingsCard.DescriptionProperty);
      else CustomSelectionKeysCard.Description = new TextBlock { Text = error, Foreground = (Brush)Application.Current.Resources["SystemFillColorCriticalBrush"] };
      if (keys.Length == 0 || error is not null) return;
      using RegistryKey key = Registry.CurrentUser.CreateSubKey(Key);
      key.SetValue("CustomSelectionKeys", keys, RegistryValueKind.String);
    };
    showDefaults.Add(() => CustomSelectionKeys.Text = "");
    Bind(KeypadPicks, "KeypadPicks");
    Bind(SpaceAction, "SpaceAction", 0);
    Bind(ReturnAction, "ReturnAction", 0);
    Bind(AddWordCursor, "AddWordCursor", 0);
    Bind(RememberChoices, "RememberChoices");
    Bind(EnglishMode, "EnglishMode");
    Bind(CapsLockToggle, "CapsLockToggle", false);
    Bind(ShiftToggle, "ShiftToggle");
    Bind(ShiftSide, "ShiftSide", 0);
    Bind(FullWidthToggle, "FullWidthToggle");
    Bind(ControlPunctuation, "ControlPunctuation", 1);
    Bind(HalfWidthPunctuation, "HalfWidthPunctuation", false);
    Bind(ModePerApp, "ModePerApp", false);
    Bind(ShowModeOnFocus, "ShowModeOnFocus", true);
    Bind(ShowWidthFill, "ShowWidthFill", true);
    Bind(ShowModeBadge, "ShowModeBadge", true);
    Bind(Cangjie, "Cangjie", 0);
    Bind(Japanese, "Japanese", 0);
    Bind(JapanesePrivate, "JapanesePrivate", false);
    Bind(JapaneseTraditional, "JapaneseTraditional", false);
    Bind(EnglishToZhuyin, "EnglishToZhuyin");
    Bind(ZhuyinToEnglish, "ZhuyinToEnglish");
    Bind(EnglishPhraseFirst, "EnglishPhraseFirst", false);
    Bind(MixedInput, "MixedInput", true);
    Bind(ZhuyinReconversion, "ZhuyinReconversion", false);
    Bind(CjkSpacing, "CjkSpacing", false);
    Bind(TabSwitchesMode, "TabSwitchesMode");
    Bind(Dictation, "Dictation", false);
    Bind(TraditionalChinese, "TraditionalChinese");
    Bind(Simplified, "Simplified", false);
    Bind(SimplifiedToggle, "SimplifiedToggle", false);
    BindHotkey(SimplifiedKeyButton, "SimplifiedKey", "SimplifiedModifiers", DefaultSimplifiedVk, DefaultSimplifiedMods,
               allowLoneModifier: false);
    Bind(CheckForUpdates, "CheckForUpdates");
    // 自動, 淺色, 深色, Acrylic, Mica, Mica Alt: 淺色 and 自動 came after the others, which keep their values.
    Bind(Appearance, "Appearance", 5, [5, 4, 0, 1, 2, 3]);
    BindThemeColor();
    BindBadgeColor();
    Bind(ProofPreview, "ProofPreview", 2);
    Bind(ChoosingProof, "ChoosingProof", 2);
    Bind(InputWindow, "InputWindow", false);
    Bind(CandidatePosition, "CandidatePosition", 0);
    Bind(TypingCandidates, "TypingCandidates", true);
    Bind(Vertical, "Vertical", 0);
    Bind(GridColumns, "GridColumns", 0);
    Bind(RowWidth, "RowWidth", 0);
    BindLayout(InputMethod, KeyboardLayout, "KeyboardLayout", 0, InputMethods);
    BindLayout(SimplifiedInputMethod, SimplifiedKeyboardLayout, "SimplifiedKeyboardLayout", -1,
               [new("與繁體相同", "", -1, ["與繁體相同"]), .. InputMethods]);
    void UpdateAvailability() {
      bool traditionalZhuyin = InputMethod.SelectedIndex == 0;
      bool simplifiedZhuyin = SimplifiedInputMethod.SelectedIndex == 0 ? traditionalZhuyin : SimplifiedInputMethod.SelectedIndex == 1;
      bool japaneseOn = Japanese.SelectedIndex > 0, cangjieOn = Cangjie.SelectedIndex > 0;
      bool traditional = TraditionalChinese.IsOn, simplified = Simplified.IsOn;
      bool englishMode = EnglishMode.IsOn, fullWidthToggle = FullWidthToggle.IsOn;
      bool boBan = BoBan.IsOn, abbreviated = Abbreviated.IsOn;
      bool typingCandidates = TypingCandidates.IsOn, associatedPhrases = AssociatedPhrases.IsOn;
      // Generated by tools/settings-rules.py
      bool chinese = traditional || simplified;
      bool onlyTraditional = traditional && !simplified && !japaneseOn;
      bool onlySimplified = simplified && !traditional && !japaneseOn;
      bool canSwitchScript = traditional && simplified;
      bool canShift = englishMode || (chinese && (japaneseOn || cangjieOn));
      bool canRemember = canShift || fullWidthToggle || canSwitchScript;
      bool hasZhuyin = (traditional && traditionalZhuyin) || (simplified && simplifiedZhuyin);
      bool hasPinyin = (traditional && !traditionalZhuyin) || (simplified && !simplifiedZhuyin);
      bool zhuyinSentence = hasZhuyin && !boBan;
      bool canOmitTones = zhuyinSentence && !abbreviated;
      bool chineseSentence = hasPinyin || zhuyinSentence;
      bool doubtfulInput = zhuyinSentence || japaneseOn;
      bool sentenceInput = chineseSentence || japaneseOn;
      bool canPickByKeypad = (sentenceInput && typingCandidates) || (chineseSentence && associatedPhrases) || (chinese && cangjieOn);
      bool returnActs = sentenceInput || (chinese && cangjieOn);
      // End generated rules
      TraditionalChinese.IsEnabled = !onlyTraditional;
      Simplified.IsEnabled = !onlySimplified;
      // Keep the last language on, but allow switching between Japanese layouts.
      if (Japanese.Items.Count > 0 && Japanese.ContainerFromIndex(0) is ComboBoxItem off) off.IsEnabled = chinese;
      ShiftToggleCard.IsEnabled = canShift;
      ShiftSideCard.IsEnabled = canShift && ShiftToggle.IsOn;
      HalfWidthPunctuationCard.IsEnabled = CjkSpacingCard.IsEnabled = CangjieCard.IsEnabled = chinese;
      ZhuyinReconversionCard.IsEnabled = chinese;
      JapanesePrivateCard.Visibility = JapaneseTraditionalCard.Visibility = japaneseOn ? Visibility.Visible : Visibility.Collapsed;
      CapsLockToggleCard.Visibility = englishMode ? Visibility.Visible : Visibility.Collapsed;
      EnglishToZhuyinCard.IsEnabled = englishMode;
      Selectors.Visibility = traditional ? Visibility.Visible : Visibility.Collapsed;
      SimplifiedSelectors.Visibility = simplified ? Visibility.Visible : Visibility.Collapsed;
      SimplifiedToggleCard.IsEnabled = canSwitchScript;
      SimplifiedKeyCard.IsEnabled = SimplifiedToggleCard.IsEnabled && SimplifiedToggle.IsOn;
      ModePerAppCard.IsEnabled = canRemember;
      ShowWidthFillCard.IsEnabled = fullWidthToggle && ShowModeBadge.IsOn;
      BadgeColorCard.IsEnabled = ShowModeOnFocusCard.IsEnabled = ShowModeBadge.IsOn;
      DictationKeyCard.IsEnabled = MicrophoneCard.IsEnabled = Dictation.IsOn;
      FuzzySoundsCard.IsEnabled = chinese;
      EnglishPhraseFirstCard.Visibility = ZhuyinToEnglish.IsOn ? Visibility.Visible : Visibility.Collapsed;
      TabSwitchesModeCard.IsEnabled = EnglishMode.IsOn && (ZhuyinToEnglish.IsOn || EnglishToZhuyin.IsOn);
      DigitPicksCard.IsEnabled = hasPinyin && typingCandidates;
      CompositionLimitCard.IsEnabled = ShuangpinKeysCard.IsEnabled = hasPinyin;
      BoBanCard.IsEnabled = hasZhuyin;
      OmitTonesCard.IsEnabled = canOmitTones;
      AbbreviatedCard.IsEnabled = AssociatedPhrasesCard.IsEnabled = MixedInputCard.IsEnabled = chineseSentence;
      SpaceActionCard.IsEnabled = zhuyinSentence;
      CandidatePositionCard.IsEnabled = AddWordCursorCard.IsEnabled = TypingCandidatesCard.IsEnabled = sentenceInput;
      ReturnActionCard.IsEnabled = returnActs;
      KeypadPicksCard.IsEnabled = canPickByKeypad;
      NextDoubtfulCard.IsEnabled = doubtfulInput;
      ProofPreviewCard.IsEnabled = ChoosingProofCard.IsEnabled = doubtfulInput && !InputWindow.IsOn;
      RowWidthCard.IsEnabled = Vertical.SelectedIndex == 0;
    }
    foreach (var toggle in new[] { TraditionalChinese, Simplified, SimplifiedToggle, ShiftToggle, EnglishMode, BoBan, Abbreviated, FullWidthToggle,
                                 Dictation, TypingCandidates, AssociatedPhrases, InputWindow, ZhuyinToEnglish, EnglishToZhuyin, ShowModeBadge })
      toggle.Toggled += (_, _) => UpdateAvailability();
    foreach (var box in new[] { Cangjie, Japanese, InputMethod, SimplifiedInputMethod, Vertical })
      box.SelectionChanged += (_, _) => UpdateAvailability();
    Japanese.DropDownOpened += (_, _) => UpdateAvailability();
    UpdateAvailability();
    // The text service's version (ProjectKey.rc); build.ps1 puts this app in Settings\ beside it.
    Version.Text = FileVersionInfo.GetVersionInfo(Path.Combine(AppContext.BaseDirectory, "..", "ProjectKey.dll")).ProductVersion ?? "";
    CheckForReleases(ModelsReleases(Models));
#if ADVANCED_MODEL
    VoiceItem.Visibility = Visibility.Visible;
    Dictation.Toggled += (_, _) => {
      if (!restoring) SendToServer(11);  // Protocol.h: Request::kReloadModels syncs dictation on/off
    };
    BindHotkey(DictationKeyButton, "DictationKey", "DictationModifiers", DefaultDictationVk, 0,
               allowLoneModifier: true);
    // An older fixed model remains the default for all three languages until reset.
    int legacy = Math.Clamp(Read("SpeechModel", 2), 0, 2);
    Bind(AutomaticSpeech, "AutomaticSpeech", legacy == 2);
    Bind(SpeechChinese, "SpeechChinese", legacy == 2 ? 0 : legacy);
    Bind(SpeechEnglish, "SpeechEnglish", legacy == 2 ? 1 : legacy);
    Bind(SpeechJapanese, "SpeechJapanese", legacy == 2 ? 1 : legacy);
    void UpdateSpeechChoices() {
      SpeechChineseCard.IsEnabled = SpeechEnglishCard.IsEnabled = SpeechJapaneseCard.IsEnabled = !AutomaticSpeech.IsOn;
    }
    UpdateSpeechChoices();
    AutomaticSpeech.Toggled += (_, _) => {
      UpdateSpeechChoices();
      if (!restoring) SendToServer(11);
    };
    foreach (var box in new[] { SpeechChinese, SpeechEnglish, SpeechJapanese })
      box.SelectionChanged += (_, _) => { if (!restoring && !AutomaticSpeech.IsOn) SendToServer(11); };
    showDefaults.Add(() => {
      AutomaticSpeech.IsOn = true;
      SpeechChinese.SelectedIndex = 0;
      SpeechEnglish.SelectedIndex = SpeechJapanese.SelectedIndex = 1;
    });
    CheckForReleases(AddOnReleases(BlackBearSpeech, BlackBearModel));
    CheckForReleases(AddOnReleases(QwenSpeech, QwenModel));
    ListMicrophones();
    showDefaults.Add(() => MicrophoneChoice.SelectedIndex = 0);
#endif
    LoadBundledChangelog();
    CheckForUpdate();

    Activated += (_, args) => {
      if (args.WindowActivationState == WindowActivationState.Deactivated) StopKeyRecording();
    };
    Closed += (_, _) => StopKeyRecording();
    WindowFit.Follow(this, Root, Width, fitWorkArea: true);
  }

  // 麥克風: 跟隨系統, saved as no value, then the microphones by the name the server opens them by
  // (their endpoints' friendly names, core/engine/speech/Microphone.h), and the saved one while it is
  // unplugged.
  private async void ListMicrophones() {
    string saved;
    using (RegistryKey? key = Registry.CurrentUser.OpenSubKey(Key)) saved = key?.GetValue("Microphone") as string ?? "";
    var names = new List<string>();
    try {
      var devices = await Windows.Devices.Enumeration.DeviceInformation.FindAllAsync(Windows.Media.Devices.MediaDevice.GetAudioCaptureSelector());
      names.AddRange(devices.Select(device => device.Name));
    } catch (COMException ex) {
      Debug.WriteLine($"cannot list the microphones: {ex.Message}");  // 跟隨系統 alone, which still records
    }
    if (saved != "" && !names.Contains(saved)) names.Add(saved);
    var system = new ComboBoxItem { Content = InterfaceLanguage.Text("跟隨系統") };
    languageRefresh.Add(() => system.Content = InterfaceLanguage.Text("跟隨系統"));
    MicrophoneChoice.Items.Add(system);
    foreach (string name in names) MicrophoneChoice.Items.Add(name);
    MicrophoneChoice.SelectedIndex = names.IndexOf(saved) + 1;  // 跟隨系統 when nothing is saved
    MicrophoneChoice.SelectionChanged += (_, _) => {
      if (restoring || MicrophoneChoice.SelectedIndex < 0) return;
      using RegistryKey key = Registry.CurrentUser.CreateSubKey(Key);
      if (MicrophoneChoice.SelectedItem is string name) key.SetValue("Microphone", name, RegistryValueKind.String);
      else key.DeleteValue("Microphone", throwOnMissingValue: false);
    };
  }

  private void StopKeyRecording() {
    stopRecording?.Invoke();
  }

  private void ArrangeInputGroups(object sender, SizeChangedEventArgs args) {
    bool narrow = args.NewSize.Width < 650;
    Grid.SetColumnSpan(ZhuyinSettings, narrow ? 2 : 1);
    Grid.SetColumnSpan(PinyinSettings, narrow ? 2 : 1);
    Grid.SetColumn(PinyinSettings, narrow ? 0 : 1);
    Grid.SetRow(PinyinSettings, narrow ? 1 : 0);
  }

  private void OnPage(NavigationView sender, NavigationViewSelectionChangedEventArgs args) {
    if (args.SelectedItem is not NavigationViewItem item || item.Tag is not string target) return;
    StopKeyRecording();
    if (PageHost == null) return;
    foreach (StackPanel panel in PageHost.Children.OfType<StackPanel>())
      panel.Visibility = panel.Name == target ? Visibility.Visible : Visibility.Collapsed;
    sender.Header = item.Content;
    PageScroll.ChangeView(null, 0, null, true);
    if (target == nameof(StatsPage)) LoadStats();
  }

  private void RefreshStats(object sender, RoutedEventArgs args) => LoadStats();

  private static Grid StatsRow(StackPanel parent, double gap = 0) {
    var row = new Grid { ColumnSpacing = gap };
    parent.Children.Add(row);
    return row;
  }

  private static void StatsCell(Grid row, FrameworkElement child, int weight = 1) {
    Grid.SetColumn(child, row.ColumnDefinitions.Count);
    row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(weight, GridUnitType.Star) });
    row.Children.Add(child);
  }

  private static TextBlock StatText(string text, double size = 13) =>
      new() { Text = text, FontSize = size, TextWrapping = TextWrapping.Wrap };

  private static SolidColorBrush StatsColor(int color) => new(ColorOf(color));

  private void ShowStats(JsonElement data) {
    var totals = StatsRow(StatsReport, 8);
    string[] titles = ["累計擊鍵", "送出字數", "退格率"];
    for (int i = 0; i < titles.Length; i++) {
      var cell = new StackPanel { Spacing = 2 };
      cell.Children.Add(StatText(InterfaceLanguage.Text(titles[i])));
      cell.Children.Add(StatText(data.GetProperty("totals")[i].ToString(), 20));
      StatsCell(totals, cell);
    }
    int[] colors = [0x303b42, 0x294d50, 0x236561, 0x148575, 0x18a892, 0x65dfbd];
    var heading = StatsRow(StatsReport);
    StatsCell(heading, StatText(InterfaceLanguage.Text("鍵盤熱力圖"), 15));
    var scale = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 3, HorizontalAlignment = HorizontalAlignment.Right };
    scale.Children.Add(StatText(InterfaceLanguage.Text("少")));
    foreach (int color in colors) scale.Children.Add(new Border { Width = 11, Height = 8, Background = StatsColor(color), CornerRadius = new CornerRadius(2) });
    scale.Children.Add(StatText(InterfaceLanguage.Text("多")));
    StatsCell(heading, scale);
    var board = new StackPanel { Background = StatsColor(0x151d21), CornerRadius = new CornerRadius(9), Padding = new Thickness(5) };
    StatsReport.Children.Add(board);
    var detail = StatText(InterfaceLanguage.Text("點選按鍵查看次數"));
    Button? selected = null;
    foreach (var keys in data.GetProperty("rows").EnumerateArray()) {
      var row = StatsRow(board);
      foreach (var key in keys.EnumerateArray()) {
        int heat = key.GetProperty("heat").GetInt32(), width = key.GetProperty("width").GetInt32();
        string label = key.GetProperty("label").ToString(), text = key.GetProperty("detail").ToString();
        var cap = new Button {
          Content = label, Padding = new Thickness(0), Margin = new Thickness(1), MinWidth = 0, MinHeight = 0, Height = 28,
          FontSize = width > 4 ? 9 : 11, CornerRadius = new CornerRadius(4), HorizontalAlignment = HorizontalAlignment.Stretch,
          Background = StatsColor(heat < 0 ? 0x20292f : colors[heat]), Foreground = StatsColor(heat >= 4 ? 0x062f29 : 0xffffff),
          IsEnabled = heat >= 0, BorderBrush = StatsColor(0x151d21)
        };
        int join = key.GetProperty("join").GetInt32();
        if (join != 0) {
          cap.Margin = new Thickness(1, join > 0 ? 1 : 0, 1, join < 0 ? 1 : 0);
          cap.Height = 29;
          cap.CornerRadius = join > 0 ? new CornerRadius(4, 4, 0, 4) : new CornerRadius(0, 0, 4, 4);
          cap.BorderThickness = new Thickness(1, join > 0 ? 1 : 0, 1, join < 0 ? 1 : 0);
        }
        void SelectKey() {
          if (selected != null) selected.BorderBrush = StatsColor(0x151d21);
          selected = cap;
          cap.BorderBrush = StatsColor(0xffffff);
          detail.Text = text;
        }
        if (key.GetProperty("selected").GetBoolean()) SelectKey();
        cap.Click += (_, _) => SelectKey();
        ToolTipService.SetToolTip(cap, text);
        StatsCell(row, cap, width);
      }
    }
    StatsReport.Children.Add(detail);
    string other = data.GetProperty("other").ToString();
    if (other.Length > 0) StatsReport.Children.Add(StatText("其他按鍵　" + other, 12));
    StatsReport.Children.Add(StatText(InterfaceLanguage.Text("手指負荷估算（主鍵區，不含空白鍵）"), 15));
    var hands = new StackPanel { Spacing = 6 };
    StatsReport.Children.Add(hands);
    foreach (var hand in data.GetProperty("hands").EnumerateArray()) {
      var pair = StatsRow(hands, 24);
      string finger = hand[0].ToString();
      for (int i = 1; i <= 2; i++) {
        var group = new Grid();
        StatsCell(group, StatText(finger.Length == 0 ? (i == 1 ? InterfaceLanguage.Text("左手") : InterfaceLanguage.Text("右手")) : finger));
        var value = StatText(hand[i].ToString());
        value.HorizontalAlignment = HorizontalAlignment.Right;
        StatsCell(group, value);
        StatsCell(pair, group);
      }
      int left = data.GetProperty("left").GetInt32();
      if (finger.Length == 0 && left >= 0) {
        var bar = StatsRow(hands);
        StatsCell(bar, new Border { Height = 7, Background = StatsColor(0x189987) }, left);
        StatsCell(bar, new Border { Height = 7, Background = StatsColor(0x8597ab) }, 1000 - left);
      }
    }
    StatsReport.Children.Add(StatText(InterfaceLanguage.Text("最近 7 個使用日 · 擊鍵數"), 15));
    var chart = StatsRow(StatsReport, 4);
    foreach (var day in data.GetProperty("days").EnumerateArray()) {
      var column = new StackPanel { Spacing = 4, VerticalAlignment = VerticalAlignment.Bottom };
      var count = StatText(day.GetProperty("count").ToString(), 11);
      var date = StatText(day.GetProperty("date").ToString(), 11);
      count.TextAlignment = date.TextAlignment = TextAlignment.Center;
      column.Children.Add(count);
      column.Children.Add(new Border { Height = Math.Max(1, day.GetProperty("height").GetInt32()),
          Background = StatsColor(0x189987), Margin = new Thickness(4, 0, 4, 0), CornerRadius = new CornerRadius(3) });
      column.Children.Add(date);
      ToolTipService.SetToolTip(column, day.GetProperty("detail").ToString());
      StatsCell(chart, column);
    }
  }

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  [return: MarshalAs(UnmanagedType.LPUTF8Str)]
  private static extern string? TypingReport(string path, int shape, int legends);

  // What is wrong with 自訂選字鍵, null when they can pick: the engine's check (Settings/SelectionKeys.cpp).
  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  [return: MarshalAs(UnmanagedType.LPUTF8Str)]
  private static extern string? SelectionKeysError([MarshalAs(UnmanagedType.LPUTF8Str)] string keys);

  [DllImport("ProjectKeyStats.dll", ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern IntPtr StorageFailure();

  private static string StorageMessage(string fallback) {
    try {
      return InterfaceLanguage.Text(Marshal.PtrToStringUTF8(StorageFailure()) ?? fallback);
    } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
      return InterfaceLanguage.Text(fallback);
    }
  }

  private void LoadStats() {
    StatsReport.Children.Clear();
    string path = UserFolder("typing-stats.txt");
    ClearStatsButton.IsEnabled = false;
    void showFailure(string message) {
      StatsReport.Children.Clear();
      StatsReport.Children.Add(StatText(message));
      var retry = new Button { Content = InterfaceLanguage.Text("重試") };
      retry.Click += (_, _) => LoadStats();
      StatsReport.Children.Add(retry);
    }
    try {
      File.GetAttributes(path);
      ClearStatsButton.IsEnabled = true;
    } catch (Exception e) when (e is FileNotFoundException or DirectoryNotFoundException) {
      StatsReport.Children.Add(StatText(InterfaceLanguage.Text("尚無統計。開啟後打字，再切回這裡更新。")));
      return;
    } catch (Exception e) when (e is IOException or UnauthorizedAccessException) {
      showFailure(InterfaceLanguage.Text("無法讀取檔案。請確認存取權限，關閉占用檔案的程式後重試。"));
      return;
    }
    try {
      var body = TypingReport(path, StatsShape.SelectedIndex, StatsLegends.SelectedIndex);
      using var json = JsonDocument.Parse(body ?? throw new InvalidDataException());
      ShowStats(json.RootElement);
    } catch (Exception e) when (e is DllNotFoundException or EntryPointNotFoundException or JsonException or InvalidDataException
                                or InvalidOperationException or KeyNotFoundException or IndexOutOfRangeException or FormatException or ArgumentException) {
      showFailure(StorageMessage("無法讀取統計"));
    }
  }

  private async void ClearStats(object sender, RoutedEventArgs args) {
    var dialog = new ContentDialog {
      XamlRoot = Root.XamlRoot, Title = InterfaceLanguage.Text("清除所有打字統計？"), Content = InterfaceLanguage.Text("此操作無法復原。"),
      PrimaryButtonText = InterfaceLanguage.Text("清除"), CloseButtonText = InterfaceLanguage.Text("取消"), DefaultButton = ContentDialogButton.Close
    };
    if (await dialog.ShowAsync() != ContentDialogResult.Primary) return;
    try {
      File.Delete(UserFolder("typing-stats.txt"));
      LoadStats();
    } catch (Exception e) when (e is IOException or UnauthorizedAccessException) {
      StatsReport.Children.Add(StatText(InterfaceLanguage.Text("無法清除統計")));
    }
  }

  // Use only fixed labels and typed values. Registry strings may contain personal data.
  private string DiagnosticsReport() {
    var lines = new List<string> {
      "Project Key Diagnostics v1", $"Version: {Version.Text}",
      $"Platform: Windows {Environment.OSVersion.Version} {RuntimeInformation.OSArchitecture}",
      "Framework: TSF", "", "[Settings]"
    };
    void Choice(string key, int fallback, string[] options) {
      int index = Read(key, fallback);
      lines.Add(key + ": " + ((uint)index < options.Length ? options[index] : "unknown"));
    }
    var layouts = InputMethods.SelectMany(method => method.Layouts.Select(
        layout => method.First == 16 ? layout + "雙拼" : layout)).ToArray();
    Choice("KeyboardLayout", 0, layouts);
    if (Read("SimplifiedKeyboardLayout", -1) == -1) lines.Add("SimplifiedKeyboardLayout: 與繁體相同");
    else Choice("SimplifiedKeyboardLayout", -1, layouts);
    lines.Add("CompositionLimit: " + Read("CompositionLimit", 0));
    (string Key, int Default)[] flags = [
      ("TraditionalChinese", 1),
      ("Simplified", 0),
      ("EnglishMode", 1),
      ("BoBan", 0),
      ("OmitTones", 0),
      ("DigitPicks", 0),
      ("ShuangpinKeys", 1),
      ("Abbreviated", 0),
      ("FuzzySounds", 0),
      ("MixedInput", 1),
      ("CjkSpacing", 0),
      ("ZhuyinReconversion", 0),
      ("CapsLockToggle", 0),
      ("EnglishPhraseFirst", 0),
      ("JapanesePrivate", 0),
      ("JapaneseTraditional", 0),
      ("ModePerApp", 0),
      ("ShowModeOnFocus", 1),
      ("Juche", 0),
      ("ShiftToggle", 1),
      ("SimplifiedToggle", 0),
      ("FullWidthToggle", 1),
      ("HalfWidthPunctuation", 0),
      ("EmojiList", 0),
      ("EnglishToZhuyin", 1),
      ("ZhuyinToEnglish", 1),
      ("TabSwitchesMode", 1),
      ("Dictation", 0),
      ("NextDoubtful", 1),
      ("AssociatedPhrases", 0),
      ("KeypadPicks", 1),
      ("TypingCandidates", 1),
      ("ShowModeBadge", 1),
      ("ShowWidthFill", 1),
      ("InputWindow", 0),
      ("RememberChoices", 1),
    ];
    foreach (var (key, fallback) in flags) lines.Add(key + ": " + (Read(key, fallback) != 0 ? "true" : "false"));
    Choice("Cangjie", 0, ["關閉", "倉頡", "速成"]);
    Choice("Japanese", 0, ["關閉", "羅馬字", "注音", "かな"]);
    Choice("ShiftSide", 0, ["左右皆可", "左 Shift", "右 Shift"]);
    Choice("ControlPunctuation", 1, ["Shift", "Ctrl"]);
    int legacySpeech = Math.Clamp(Read("SpeechModel", 2), 0, 2);
    Choice("AutomaticSpeech", legacySpeech == 2 ? 1 : 0, ["關閉", "開啟"]);
    Choice("SpeechChinese", legacySpeech == 2 ? 0 : legacySpeech, ["台灣黑熊", "Qwen3-ASR"]);
    Choice("SpeechEnglish", legacySpeech == 2 ? 1 : legacySpeech, ["台灣黑熊", "Qwen3-ASR"]);
    Choice("SpeechJapanese", legacySpeech == 2 ? 1 : legacySpeech, ["台灣黑熊", "Qwen3-ASR"]);
    Choice("CandidatePosition", 0, ["游標後", "游標前"]);
    Choice("SelectionKeys", 0, ["123456789", "asdfghjkl", "asdfgzxcvb", "自訂"]);
    Choice("SpaceAction", 0, ["選字", "輸入空白", "送出整句", "無動作"]);
    Choice("ReturnAction", 0, ["原樣送出", "送出整句"]);
    Choice("AddWordCursor", 0, ["移到選取尾端", "移到句尾", "停在原地"]);
    Choice("Vertical", 0, ["橫式", "直式"]);
    Choice("GridColumns", 0, ["6", "7", "8", "9"]);
    Choice("RowWidth", 0, ["自動", "固定"]);
    Choice("ProofPreview", 2, ["永遠", "有可疑字時", "關閉"]);
    Choice("ChoosingProof", 2, ["永遠", "有可疑字時", "關閉"]);
    Choice("Appearance", 5, ["深色", "Acrylic", "Mica", "MicaAlt", "淺色", "自動"]);
    lines.Add("");
    lines.Add("[Speech]");
    static string Installed(AddOn model) {
      try { return AddOnVersion(model) == "" ? "false" : "true"; }
      catch (IOException) { return "unknown"; }
      catch (UnauthorizedAccessException) { return "unknown"; }
    }
    lines.Add("BlackBearInstalled: " + Installed(BlackBearModel));
    lines.Add("QwenInstalled: " + Installed(QwenModel));
    return string.Join("\r\n", lines);
  }

  private async void ShowDiagnostics(object sender, RoutedEventArgs args) {
    string report = DiagnosticsReport();
    var preview = new TextBox { Text = report, IsReadOnly = true, MaxHeight = 340, AcceptsReturn = true,
                                TextWrapping = TextWrapping.Wrap, FontFamily = new FontFamily("Consolas") };
    var content = new StackPanel { Spacing = 12 };
    content.Children.Add(new TextBlock { Text = InterfaceLanguage.Text("僅在本機產生。分享前請確認內容。"), TextWrapping = TextWrapping.Wrap });
    content.Children.Add(preview);
    var dialog = new ContentDialog {
      XamlRoot = Root.XamlRoot, Title = InterfaceLanguage.Text("自我診斷"), Content = content,
      PrimaryButtonText = InterfaceLanguage.Text("複製診斷資訊"), CloseButtonText = InterfaceLanguage.Text("完成"),
      DefaultButton = ContentDialogButton.Close
    };
    dialog.PrimaryButtonClick += (_, e) => {
      e.Cancel = true;
      try {
        var pkg = new Windows.ApplicationModel.DataTransfer.DataPackage();
        pkg.SetText(report);
        Windows.ApplicationModel.DataTransfer.Clipboard.SetContent(pkg);
        dialog.PrimaryButtonText = InterfaceLanguage.Text("已複製");
      } catch (Exception) {
        dialog.PrimaryButtonText = InterfaceLanguage.Text("無法複製");
      }
    };
    await dialog.ShowAsync();
  }

  private static int Read(string name, int fallback) {
    using RegistryKey? key = Registry.CurrentUser.OpenSubKey(Key);
    return key?.GetValue(name) is int value ? value : fallback;
  }

  private static void Write(string name, int value) {
    using RegistryKey key = Registry.CurrentUser.CreateSubKey(Key);
    key.SetValue(name, value, RegistryValueKind.DWord);
  }

  // The models build.ps1 installed beside the text service, and newer releases this window downloads
  // beside personal.txt; the engine uses the newest, as core/engine/model/Models.h chooses.
  private static readonly string InstalledModels = Path.Combine(AppContext.BaseDirectory, "..");
  private static readonly string DownloadedModels = Path.Combine(UserDataFolder(), "models");

  // models-version.txt, from fetch-models.sh or train.sh; empty without it.
  private static string ModelsVersion(string dir) {
    string file = Path.Combine(dir, "models-version.txt");
    return File.Exists(file) ? File.ReadAllText(file).Trim() : "";
  }

  // ModelsDirectory in Models.h: a downloaded folder counts once it is named after its version.
  private static string ModelsInUse() {
    string newest = InstalledModels;
    foreach (string dir in Directory.Exists(DownloadedModels) ? Directory.GetDirectories(DownloadedModels) : []) {
      string version = ModelsVersion(dir);
      if (version != "" && version == Path.GetFileName(dir) && string.CompareOrdinal(version, ModelsVersion(newest)) > 0) newest = dir;
    }
    return newest;
  }

  private static TextBlock InstalledModelsText() {
    string dir = ModelsInUse();
    string version = ModelsVersion(dir);
    bool installed = File.Exists(Path.Combine(dir, "bigram.bin")) && File.Exists(Path.Combine(dir, "chars.bin"));
    return new TextBlock { Text = !installed ? InterfaceLanguage.Text("未安裝") : version != "" ? version : InterfaceLanguage.Text("已安裝") };
  }

  // A model downloaded apart from the models that nothing installs: a speech model
  // (core/engine/speech/SpeechModel.h), in a folder of its own, from <Prefix>YYYY-MM-DD releases with all its files.
  internal sealed record AddOn(string Folder, string Prefix, string[] Files, string RemoveTitle, string RemoveBody);

  private static string UserFolder(string name) => Path.Combine(UserDataFolder(), name);

  // The speech models Setting::kSpeechModel chooses between, in SpeechFolder's folders (core/engine/controller/Controller.h).
  internal static readonly AddOn BlackBearModel =
      new(UserFolder("blackbear"), "blackbear-", ["speech.gguf", "speech-encoder.gguf"], "移除台灣黑熊？", "將刪除此模型的所有版本與未完成的下載。重新下載後即可再次使用。");
  internal static readonly AddOn QwenModel =
      new(UserFolder("speech"), "speech-", ["speech.gguf", "speech-encoder.gguf"], "移除 Qwen3-ASR？", "將刪除此模型的所有版本與未完成的下載。重新下載後即可再次使用。");

  private const int ModControl = 1;
  private const int ModAlt = 2;
  private const int ModShift = 4;
  private const int DefaultDictationVk = 0xA5;
  private const int DefaultSimplifiedVk = 'F';
  private const int DefaultSimplifiedMods = ModControl | ModShift;
  private const int DefaultEmojiVk = 0xC0;
  private const int DefaultEmojiMods = ModShift;
  private const string RecordingKeyProp = "ProjectKeyRecordingKey";
  private delegate IntPtr HookProc(int code, IntPtr wParam, IntPtr lParam);
  private HookProc? keyHookProc;
  private IntPtr keyHook;
  private Action? stopRecording;

  private void BindHotkey(ToggleButton button, string keyValue, string modsValue, int defaultVk, int defaultMods,
                          bool allowLoneModifier, Action? onChanged = null) {
    int savedVk = Read(keyValue, defaultVk);
    if (savedVk == 0) savedVk = defaultVk;
    int savedMods = Read(modsValue, defaultMods) & (ModControl | ModAlt | ModShift);
    bool recording = false;
    bool updatingButton = false;
    IntPtr recordedHwnd = IntPtr.Zero;
    var heldModVks = new HashSet<int>();
    int pendingModifierVk = 0;
    Action? stopAction = null;

    void SetButton(bool isChecked, string text) {
      updatingButton = true;
      button.IsChecked = isChecked;
      button.Content = text;
      updatingButton = false;
    }

    void Unhook() {
      if (keyHook != IntPtr.Zero) {
        UnhookWindowsHookEx(keyHook);
        keyHook = IntPtr.Zero;
      }
      keyHookProc = null;
      if (recordedHwnd != IntPtr.Zero) {
        RemovePropW(recordedHwnd, RecordingKeyProp);
        recordedHwnd = IntPtr.Zero;
      }
      if (ReferenceEquals(stopRecording, stopAction)) stopRecording = null;
      recording = false;
      heldModVks.Clear();
      pendingModifierVk = 0;
    }

    void StopRecording() {
      if (!recording && keyHook == IntPtr.Zero) return;
      Unhook();
      SetButton(false, FormatHotkey(savedVk, savedMods));
    }
    stopAction = StopRecording;

    void FinishCapture(int vk, int mods) {
      Unhook();
      Write(keyValue, vk);
      Write(modsValue, mods);
      savedVk = vk;
      savedMods = mods;
      DispatcherQueue.TryEnqueue(() => {
        SetButton(false, FormatHotkey(savedVk, savedMods));
        onChanged?.Invoke();
      });
    }

    void CancelCapture() {
      Unhook();
      DispatcherQueue.TryEnqueue(() => SetButton(false, FormatHotkey(savedVk, savedMods)));
    }

    IntPtr OnRecordHook(int code, IntPtr wParam, IntPtr lParam) {
      if (code != 0) return CallNextHookEx(IntPtr.Zero, code, wParam, lParam);  // HC_ACTION = 0
      int rawVk = wParam.ToInt32();
      if (rawVk == 0xFF) return CallNextHookEx(IntPtr.Zero, code, wParam, lParam);
      if (rawVk is 0x5B or 0x5C) return CallNextHookEx(IntPtr.Zero, code, wParam, lParam);  // let OS handle Win key

      long lp = lParam.ToInt64();
      bool up = (lp & (1L << 31)) != 0;
      bool repeat = !up && (lp & (1L << 30)) != 0;
      bool extended = (lp & (1L << 24)) != 0;
      uint scan = (uint)((lp >> 16) & 0xFF);
      int vk = ResolveRecordedVk(rawVk, scan, extended);

      if (!up) {
        if (repeat) return (IntPtr)1;
        if (vk is >= 0xA0 and <= 0xA5) {
          heldModVks.Add(vk);
          if (allowLoneModifier && heldModVks.Count == 1) {
            pendingModifierVk = vk;
            string preview = FormatKeyName(vk) + "…";
            DispatcherQueue.TryEnqueue(() => { if (recording) button.Content = preview; });
          } else {
            pendingModifierVk = 0;
            string preview = FormatModifiersPrefix(ModifiersFrom(heldModVks)) + "…";
            DispatcherQueue.TryEnqueue(() => { if (recording) button.Content = preview; });
          }
          return (IntPtr)1;
        }
        pendingModifierVk = 0;
        int mods = ModifiersFrom(heldModVks) | CurrentModifiers();
        if (vk == 0x1B && mods == 0) {
          CancelCapture();
          return (IntPtr)1;
        }
        if (IsAcceptableHotkey(vk, mods, allowLoneModifier)) {
          FinishCapture(vk, mods);
        } else {
          string msg = allowLoneModifier ? InterfaceLanguage.Text("請改用功能鍵、修飾鍵或組合鍵") : InterfaceLanguage.Text("請改用功能鍵或組合鍵");
          DispatcherQueue.TryEnqueue(() => { if (recording) button.Content = msg; });
        }
        return (IntPtr)1;
      }

      if (vk is >= 0xA0 and <= 0xA5) {
        heldModVks.Remove(vk);
        if (allowLoneModifier && pendingModifierVk == vk && heldModVks.Count == 0) {
          FinishCapture(vk, 0);
        } else {
          string preview = heldModVks.Count > 0 ? FormatModifiersPrefix(ModifiersFrom(heldModVks)) + "…" : InterfaceLanguage.Text("請按壓組合鍵");
          DispatcherQueue.TryEnqueue(() => { if (recording) button.Content = preview; });
        }
        return (IntPtr)1;
      }
      return (IntPtr)1;
    }

    SetButton(false, FormatHotkey(savedVk, savedMods));

    button.Checked += (_, _) => {
      if (updatingButton) return;
      stopRecording?.Invoke();
      recordedHwnd = Microsoft.UI.Win32Interop.GetWindowFromWindowId(AppWindow.Id);
      if (recordedHwnd != IntPtr.Zero) SetPropW(recordedHwnd, RecordingKeyProp, (IntPtr)1);
      heldModVks.Clear();
      pendingModifierVk = 0;
      recording = true;
      stopRecording = stopAction;
      keyHookProc = OnRecordHook;
      keyHook = SetWindowsHookExW(2, keyHookProc, IntPtr.Zero, GetCurrentThreadId());  // WH_KEYBOARD = 2
      if (keyHook == IntPtr.Zero) {
        Unhook();
        SetButton(false, FormatHotkey(savedVk, savedMods));
        return;
      }
      button.Content = InterfaceLanguage.Text("請按壓組合鍵");
    };

    button.Unchecked += (_, _) => {
      if (updatingButton) return;
      StopRecording();
    };

    showDefaults.Add(() => {
      StopRecording();
      savedVk = defaultVk;
      savedMods = defaultMods;
      SetButton(false, FormatHotkey(savedVk, savedMods));
      onChanged?.Invoke();
    });
  }

  private static int ResolveRecordedVk(int vk, uint scan, bool extended) => vk switch {
    0x12 => extended ? 0xA5 : 0xA4,
    0x11 => extended ? 0xA3 : 0xA2,
    0x10 => MapVirtualKeyW(scan, 3) is uint mapped and (0xA0 or 0xA1) ? (int)mapped : (scan == 0x36 ? 0xA1 : 0xA0),
    _ => vk,
  };

  private static int ModifiersFrom(HashSet<int> heldModVks) {
    int mods = 0;
    if (heldModVks.Contains(0xA2) || heldModVks.Contains(0xA3)) mods |= ModControl;
    if (heldModVks.Contains(0xA4) || heldModVks.Contains(0xA5)) mods |= ModAlt;
    if (heldModVks.Contains(0xA0) || heldModVks.Contains(0xA1)) mods |= ModShift;
    return mods;
  }

  private static int CurrentModifiers() {
    int mods = 0;
    if ((GetKeyState(0x11) & 0x8000) != 0) mods |= ModControl;
    if ((GetKeyState(0x12) & 0x8000) != 0) mods |= ModAlt;
    if ((GetKeyState(0x10) & 0x8000) != 0) mods |= ModShift;
    return mods;
  }

  private static bool IsAcceptableHotkey(int vk, int mods, bool allowLoneModifier) {
    if (vk is 0x00 or 0x2C or 0xE7 or 0xFF) return false;
    if (vk is >= 0x10 and <= 0x12 or 0x5B or 0x5C or (>= 0xA0 and <= 0xA5)) return false;
    if (mods == ModAlt && vk is 0x73 or 0x09 or 0x1B) return false;  // Alt+F4, Alt+Tab, Alt+Esc
    if ((mods & (ModControl | ModAlt)) != 0) return true;
    if (!allowLoneModifier && mods == ModShift && vk is (>= 0xBA and <= 0xC0) or (>= 0xDB and <= 0xDF) or 0xE2) return true;
    return vk is (>= 0x70 and <= 0x87) or 0x5D or 0x2D or 0x2E or 0x24 or 0x23 or 0x21 or 0x22 or 0x91 or 0x13 or 0x90 or 0x14
        or (>= 0xA6 and <= 0xB7);
  }

  private static string FormatModifiersPrefix(int mods) {
    var parts = new List<string>();
    if ((mods & ModControl) != 0) parts.Add("Ctrl");
    if ((mods & ModAlt) != 0) parts.Add("Alt");
    if ((mods & ModShift) != 0) parts.Add("Shift");
    return parts.Count > 0 ? string.Join("+", parts) + "+" : "";
  }

  private static string FormatHotkey(int vk, int mods) =>
      (vk == 0xC0 && mods == ModShift) ? "~" :
      (mods == 0 ? FormatKeyName(vk) : FormatModifiersPrefix(mods) + FormatKeyName(vk));

  private static string FormatKeyName(int vk) {
    switch (vk) {
      case 0xA5: return InterfaceLanguage.Text("右 ") + "Alt";
      case 0xA4: return InterfaceLanguage.Text("左 ") + "Alt";
      case 0x12: return "Alt";
      case 0xA3: return InterfaceLanguage.Text("右 ") + "Ctrl";
      case 0xA2: return InterfaceLanguage.Text("左 ") + "Ctrl";
      case 0x11: return "Ctrl";
      case 0xA1: return InterfaceLanguage.Text("右 ") + "Shift";
      case 0xA0: return InterfaceLanguage.Text("左 ") + "Shift";
      case 0x10: return "Shift";
      case 0x5D: return InterfaceLanguage.Text("選單鍵");
      case 0x2D: return "Insert";
      case 0x2E: return "Delete";
      case 0x24: return "Home";
      case 0x23: return "End";
      case 0x21: return "Page Up";
      case 0x22: return "Page Down";
      case 0x91: return "Scroll Lock";
      case 0x13: return "Pause";
      case 0x14: return "Caps Lock";
      case 0x90: return "Num Lock";
      case 0x20: return "Space";
      case 0x09: return "Tab";
      case 0x0D: return "Enter";
      case 0x08: return "Backspace";
      case 0x1B: return "Esc";
      case 0x25: return "←";
      case 0x26: return "↑";
      case 0x27: return "→";
      case 0x28: return "↓";
      case >= 0x70 and <= 0x87: return $"F{vk - 0x6F}";
      case >= 0x30 and <= 0x39: return ((char)vk).ToString();
      case >= 0x41 and <= 0x5A: return ((char)vk).ToString();
      case >= 0x60 and <= 0x69: return $"Num {vk - 0x60}";
      case 0x6A: return "Num *";
      case 0x6B: return "Num +";
      case 0x6D: return "Num -";
      case 0x6E: return "Num .";
      case 0x6F: return "Num /";
    }
    uint ch = MapVirtualKeyW((uint)vk, 2);  // MAPVK_VK_TO_CHAR
    char c = (char)(ch & 0x7FFF);
    if (ch > 0 && !char.IsControl(c) && !char.IsWhiteSpace(c)) return c.ToString();
    uint scan = MapVirtualKeyW((uint)vk, 0);
    if (scan != 0) {
      int lParam = (int)(scan << 16);
      if (vk is >= 0x21 and <= 0x2E or 0x5D or 0x6F or 0x90 or 0xA3 or 0xA5 or (>= 0xA6 and <= 0xB7)) lParam |= 1 << 24;
      var buf = new StringBuilder(64);
      if (GetKeyNameTextW(lParam, buf, buf.Capacity) > 0) return buf.ToString();
    }
    return $"0x{vk:X2}";
  }

  [DllImport("user32.dll", SetLastError = true)]
  private static extern IntPtr SetWindowsHookExW(int idHook, HookProc lpfn, IntPtr hMod, uint dwThreadId);

  [DllImport("user32.dll", SetLastError = true)]
  private static extern bool UnhookWindowsHookEx(IntPtr hhk);

  [DllImport("user32.dll")]
  private static extern IntPtr CallNextHookEx(IntPtr hhk, int nCode, IntPtr wParam, IntPtr lParam);

  [DllImport("kernel32.dll")]
  private static extern uint GetCurrentThreadId();

  [DllImport("user32.dll")]
  private static extern short GetKeyState(int nVirtKey);

  [DllImport("user32.dll")]
  private static extern uint MapVirtualKeyW(uint uCode, uint uMapType);

  [DllImport("user32.dll", CharSet = CharSet.Unicode)]
  private static extern int GetKeyNameTextW(int lParam, StringBuilder lpString, int cchSize);

  [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
  private static extern bool SetPropW(IntPtr hWnd, string lpString, IntPtr hData);

  [DllImport("user32.dll", CharSet = CharSet.Unicode)]
  private static extern IntPtr RemovePropW(IntPtr hWnd, string lpString);

  // The newest release of it this window downloaded, chosen as for the models; empty when there is none.
  private static string AddOnVersion(AddOn addOn) {
    string newest = "";
    foreach (string dir in Directory.Exists(addOn.Folder) ? Directory.GetDirectories(addOn.Folder) : []) {
      string version = ModelsVersion(dir);
      if (version != "" && version == Path.GetFileName(dir) && string.CompareOrdinal(version, newest) > 0) newest = version;
    }
    return newest;
  }

  private static bool IsModelPartial(string dir) =>
      System.Text.RegularExpressions.Regex.IsMatch(Path.GetFileName(dir), @"^\d{4}-\d{2}-\d{2}\.partial$");

  private static bool HasPartialDownload(string folder) {
    try {
      return Directory.Exists(folder) && Directory.EnumerateDirectories(folder, "*.partial").Any(IsModelPartial);
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { return false; }
  }

  private static string AddOnStatus(AddOn addOn) {
    string version = AddOnVersion(addOn);
    if (version != "") return InterfaceLanguage.Text("已下載 ") + version;
    return InterfaceLanguage.Text(HasPartialDownload(addOn.Folder) ? "下載未完成" : "未下載");
  }

  private record ModelsFile(string Name, long Size, string Digest, string Url);

  // A card offering downloads from GitHub releases named <prefix>YYYY-MM-DD with all the required files:
  // the models, or the advanced model, in this window or the welcome window. Around puts what the
  // card shows beside the rest of it.
  internal sealed record Releases(CommunityToolkit.WinUI.Controls.SettingsCard Card, string Prefix, string[] Required, string Folder, Func<string> InUse,
                                 Func<UIElement> Installed, Func<UIElement, UIElement> Around);

  internal static Releases ModelsReleases(CommunityToolkit.WinUI.Controls.SettingsCard card) =>
      new(card, "models-", ["data.txt", "bigram.bin", "chars.bin"], DownloadedModels, () => ModelsVersion(ModelsInUse()),
          InstalledModelsText, shown => shown);

  // Its version or the newer one offered, and 移除 once one is downloaded.
  internal static Releases AddOnReleases(CommunityToolkit.WinUI.Controls.SettingsCard card, AddOn addOn) =>
      new(card, addOn.Prefix, addOn.Files, addOn.Folder, () => AddOnVersion(addOn),
          () => new TextBlock { Text = AddOnStatus(addOn) }, shown => WithRemove(card, addOn, shown));

  private static UIElement WithRemove(CommunityToolkit.WinUI.Controls.SettingsCard card, AddOn addOn, UIElement shown) {
    if (AddOnVersion(addOn) == "" && !HasPartialDownload(addOn.Folder)) return shown;
    var remove = new Button { Content = InterfaceLanguage.Text("移除") };
    remove.Click += (_, _) => RemoveAddOn(card, addOn);
    var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 12 };
    row.Children.Add(shown);
    row.Children.Add(remove);
    return row;
  }

  // Removes every one of it downloaded and has the server drop it, then offers the newest again.
  private static async void RemoveAddOn(CommunityToolkit.WinUI.Controls.SettingsCard card, AddOn addOn) {
    var dialog = new ContentDialog {
      XamlRoot = card.XamlRoot,
      Title = InterfaceLanguage.Text(addOn.RemoveTitle),
      Content = InterfaceLanguage.Text(addOn.RemoveBody),
      PrimaryButtonText = InterfaceLanguage.Text("移除"),
      CloseButtonText = InterfaceLanguage.Text("取消"),
      DefaultButton = ContentDialogButton.Close,
    };
    if (await dialog.ShowAsync() != ContentDialogResult.Primary) return;
    try {
      // The server keeps the model's file open. Without its version file a folder is no longer one to
      // load (core/engine/model/Models.h), so the server lets go of it on Request::kReloadModels, and then it can go.
      using var lease = LockModels(addOn.Folder);
      foreach (string dir in Directory.Exists(addOn.Folder) ? Directory.GetDirectories(addOn.Folder) : []) {
        File.Delete(Path.Combine(dir, "models-version.txt"));
      }
      await SendToServer(11);  // Protocol.h: Request::kReloadModels, which reloads the advanced and speech models too
      for (int attempt = 0; ; attempt++) {
        try {
          if (Directory.Exists(addOn.Folder)) Directory.Delete(addOn.Folder, true);
          break;
        } catch (Exception ex) when ((ex is IOException or UnauthorizedAccessException) && attempt < 20) {
          await Task.Delay(250);  // the server unloads it on a thread of its own
        }
      }
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) {
      card.Content = WithRemove(card, addOn, new TextBlock { Text = InterfaceLanguage.Text("無法移除") });
      return;
    }
    CheckForReleases(AddOnReleases(card, addOn));
  }

  private static void ShowRetry(Releases release, bool checking) {
    if (checking && (release.Prefix == "models-" || release.InUse() != "")) return;
    var panel = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
    if (checking) panel.Children.Add(release.Installed());
    var retry = new Button { Content = InterfaceLanguage.Text(checking ? "檢查失敗，重試" : "下載失敗，重試") };
    retry.Click += (_, _) => CheckForReleases(release);
    panel.Children.Add(retry);
    release.Card.Content = release.Around(panel);
  }

  // The newest such release, offered when newer than the one in use, or with download downloaded at
  // once. GitHub gives each file's SHA-256.
  internal static async void CheckForReleases(Releases releasesOf, bool download = false) {
    releasesOf.Card.Content = releasesOf.Around(releasesOf.Installed());
      // shortcut: add-on releases are found only within the newest 100, GitHub's page limit; page through once one falls further back.
    try {
      using var client = new HttpClient();
      client.DefaultRequestHeaders.UserAgent.ParseAdd("ProjectKey");
      using JsonDocument releases = JsonDocument.Parse(
          await client.GetStringAsync("https://api.github.com/repos/KoukeNeko/Project-Key/releases?per_page=100"));
      string newestTag = "";
      List<ModelsFile> newestFiles = [];
      foreach (JsonElement release in releases.RootElement.EnumerateArray()) {
        string tag = release.GetProperty("tag_name").GetString()!;
        if (!tag.StartsWith(releasesOf.Prefix) || release.GetProperty("draft").GetBoolean() || string.CompareOrdinal(tag, newestTag) <= 0) continue;
        // The metadata is fetched: the date and file names become paths, so they must stay inside the folder.
        if (!System.Text.RegularExpressions.Regex.IsMatch(tag[releasesOf.Prefix.Length..], @"^\d{4}-\d{2}-\d{2}$")) continue;
        var files = new List<ModelsFile>();
        foreach (JsonElement asset in release.GetProperty("assets").EnumerateArray()) {
          if (asset.TryGetProperty("digest", out JsonElement digest) && digest.ValueKind == JsonValueKind.String) {
            string name = asset.GetProperty("name").GetString()!, url = asset.GetProperty("browser_download_url").GetString()!;
            if (name.IndexOfAny(['/', '\\', ':']) >= 0 || name.Contains("..") || !url.StartsWith("https://")) continue;
            files.Add(new ModelsFile(name, asset.GetProperty("size").GetInt64(), digest.GetString()!, url));
          }
        }
        if (releasesOf.Required.All(name => files.Any(file => file.Name == name))) {
          newestTag = tag;
          newestFiles = files;
        }
      }
      string date = newestTag.Length > 0 ? newestTag[releasesOf.Prefix.Length..] : "";
      if (date == "") { ShowRetry(releasesOf, true); return; }
      if (string.CompareOrdinal(date, releasesOf.InUse()) <= 0) return;
      if (download) {
        DownloadRelease(releasesOf, date, newestFiles);
        return;
      }
      string action = InterfaceLanguage.Text(HasPartialDownload(releasesOf.Folder) ? "重新下載" : "下載");
      var button = new Button { Content = $"{action} {date}（{newestFiles.Sum(file => file.Size) / 1_000_000} MB）" };
      button.Click += (_, _) => DownloadRelease(releasesOf, date, newestFiles);
      releasesOf.Card.Content = releasesOf.Around(button);
    } catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or JsonException
                                    or KeyNotFoundException or InvalidOperationException) {
      ShowRetry(releasesOf, true);
    }
  }

  private static FileStream LockModels(string root) {
    Directory.CreateDirectory(Path.GetDirectoryName(root)!);
    return new FileStream(root + ".lock", FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None);
  }

  private static async void DownloadRelease(Releases releasesOf, string date, List<ModelsFile> files) {
    var status = new TextBlock { Text = InterfaceLanguage.Text("下載中 0%") };
    releasesOf.Card.Content = status;
    long total = Math.Max(1, files.Sum(file => file.Size));  // a file without a size must not divide by zero
    var progress = new Progress<long>(done => status.Text = InterfaceLanguage.Text("下載中 ") + $"{done * 100 / total}%");
    string partial = Path.Combine(releasesOf.Folder, date + ".partial");
    FileStream? lease = null;
    try {
      lease = LockModels(releasesOf.Folder);
      Directory.CreateDirectory(releasesOf.Folder);
      string folder = Path.Combine(releasesOf.Folder, date);
      string previous = folder + ".previous";
      if (Directory.Exists(previous)) {
        if (!Directory.Exists(folder)) Directory.Move(previous, folder);
        else Directory.Delete(previous, true);
      }
      foreach (string left in Directory.GetDirectories(releasesOf.Folder, "*.partial")) {
        if (IsModelPartial(left)) Directory.Delete(left, true);
      }
      // Off the UI thread: a continuation there for every read slows the download to a crawl.
      await Task.Run(() => Download(files, partial, progress));
      // Written last: a folder with it is complete.
      File.WriteAllText(Path.Combine(partial, "models-version.txt"), date + "\n");
      if (Directory.Exists(folder)) Directory.Move(folder, previous);
      try {
        Directory.Move(partial, folder);
      } catch {
        if (Directory.Exists(previous)) Directory.Move(previous, folder);
        throw;
      }
      if (Directory.Exists(previous)) Directory.Delete(previous, true);
      await SendToServer(11);  // Protocol.h: Request::kReloadModels
      releasesOf.Card.Content = releasesOf.Around(releasesOf.Installed());
    } catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or IOException
                                    or UnauthorizedAccessException or InvalidDataException) {
      try { if (lease != null) Directory.Delete(partial, true); } catch (Exception cleanup) when (cleanup is IOException or UnauthorizedAccessException) { }
      ShowRetry(releasesOf, false);
    } finally { lease?.Dispose(); }
  }

  // Each file into partial, checked against GitHub's SHA-256, reporting the bytes so far at each whole percent.
  private static async Task Download(List<ModelsFile> files, string partial, IProgress<long> progress) {
    Directory.CreateDirectory(partial);
    using var client = new HttpClient { Timeout = Timeout.InfiniteTimeSpan };
    long total = Math.Max(1, files.Sum(file => file.Size)), done = 0;
    var buffer = new byte[1 << 20];
    foreach (ModelsFile file in files) {
      using HttpResponseMessage response = await client.GetAsync(file.Url, HttpCompletionOption.ResponseHeadersRead);
      response.EnsureSuccessStatusCode();
      using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
      await using (Stream source = await response.Content.ReadAsStreamAsync())
      await using (FileStream target = File.Create(Path.Combine(partial, file.Name))) {
        int read;
        while ((read = await source.ReadAsync(buffer)) > 0) {
          await target.WriteAsync(buffer.AsMemory(0, read));
          hash.AppendData(buffer, 0, read);
          long before = done * 100 / total;
          done += read;
          if (done * 100 / total != before) progress.Report(done);
        }
      }
      if ("sha256:" + Convert.ToHexStringLower(hash.GetHashAndReset()) != file.Digest) throw new InvalidDataException(file.Name);
    }
  }

  // Puts each bound control back to its default once the settings are gone, without writing it.
  private readonly List<Action> showDefaults = [];
  private bool restoring;

  private void Bind(ToggleSwitch toggle, string name, bool fallback = true) {
    toggle.IsOn = Read(name, fallback ? 1 : 0) != 0;
    toggle.Toggled += (_, _) => {
      if (!restoring) Write(name, toggle.IsOn ? 1 : 0);
    };
    showDefaults.Add(() => toggle.IsOn = fallback);
  }

  // values: what each item stores, in the list's order; without them, its index. A value the
  // list does not have shows as its first item.
  private void Bind(ComboBox box, string name, int fallback, int[]? values = null) {
    int IndexOf(int value) => values is null ? Math.Clamp(value, 0, box.Items.Count - 1) : Math.Max(0, Array.IndexOf(values, value));
    box.SelectedIndex = IndexOf(Read(name, fallback));
    box.SelectionChanged += (_, e) => {
      if (!restoring && box == Japanese && box.SelectedIndex == 0 && !TraditionalChinese.IsOn && !Simplified.IsOn) {
        box.SelectedItem = e.RemovedItems[0];
        return;
      }
      if (!restoring) Write(name, values is null ? box.SelectedIndex : values[box.SelectedIndex]);
    };
    showDefaults.Add(() => box.SelectedIndex = IndexOf(fallback));
  }

  // 主題色 (ThemeColor): the presets of Metrics::Colors::ThemeOf in core/engine/common/PanelMetrics.h, shown in
  // their accents, after 跟隨系統 (7) as in the design, then 自訂 (8), the color picker's CustomThemeColor.
  private static readonly (string Name, int Value, int Color)[] ThemeColorChoices = [
    ("跟隨系統", 7, 0), ("青綠", 0, 0x14806f), ("藍", 1, 0x1f6fd1), ("紫", 2, 0x7a4fc9), ("粉", 3, 0xb8336f),
    ("橘", 4, 0xb35509), ("綠", 5, 0x2e7d32), ("石墨", 6, 0x5b6670), ("自訂", 8, 0),
  ];

  private static Windows.UI.Color ColorOf(int rgb) => Windows.UI.Color.FromArgb(255, (byte)(rgb >> 16), (byte)(rgb >> 8), (byte)rgb);

  // Vector + instead of a TextBlock, whose baseline sits below the circle's geometric center.
  private static Grid MakePlusIcon(Brush brush) {
    var plus = new Grid { Width = 8, Height = 8, HorizontalAlignment = HorizontalAlignment.Center,
                          VerticalAlignment = VerticalAlignment.Center };
    plus.Children.Add(new Rectangle { Width = 8, Height = 1.5, Fill = brush, RadiusX = 0.75, RadiusY = 0.75,
                                      HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center });
    plus.Children.Add(new Rectangle { Width = 1.5, Height = 8, Fill = brush, RadiusX = 0.75, RadiusY = 0.75,
                                      HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center });
    return plus;
  }

  private static LinearGradientBrush MakeSpectrumBrush() {
    var spectrum = new LinearGradientBrush { StartPoint = new Point(0, 0), EndPoint = new Point(1, 1) };
    int[] stops = [0xff5f57, 0xfebc2e, 0x28c840, 0x0a84ff, 0xbf5af2];
    for (int i = 0; i < stops.Length; i++) spectrum.GradientStops.Add(new GradientStop { Color = ColorOf(stops[i]), Offset = i / 4.0 });
    return spectrum;
  }

  private Action? themeColorChanged;

  private Brush CurrentThemeSwatchBrush() {
    int choice = Read("ThemeColor", 0);
    if (choice == 7) return MakeSpectrumBrush();
    if (choice == 8) return new SolidColorBrush(ColorOf(Read("CustomThemeColor", 0x14806f)));
    int index = Array.FindIndex(ThemeColorChoices, c => c.Value == choice) is int found and >= 0 ? found : 1;
    return new SolidColorBrush(ColorOf(ThemeColorChoices[index].Color));
  }

  private void BindThemeColor() {
    const int fallback = 0, custom = 8, customFallback = 0x14806f;
    int current = Read("ThemeColor", fallback);
    int customColor = Read("CustomThemeColor", customFallback);
    bool customSet = Read("CustomThemeColor", -1) != -1;  // until then 自訂 is a + that opens the picker
    var secondary = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
    var swatches = new List<(ToggleButton Button, Ellipse Ring, Ellipse Fill)>();
    var plus = MakePlusIcon(secondary);
    void Show() {
      // A value the list does not have draws as 青綠, as ThemeOf does.
      int index = Array.FindIndex(ThemeColorChoices, c => c.Value == current) is int found and >= 0 ? found : 1;
      var (_, customRing, customFill) = swatches[^1];
      customFill.Fill = customSet ? new SolidColorBrush(ColorOf(customColor)) : null;
      customFill.Stroke = customSet ? null : secondary;
      customRing.Stroke = customSet ? customFill.Fill : secondary;
      plus.Visibility = customSet ? Visibility.Collapsed : Visibility.Visible;
      for (int i = 0; i < swatches.Count; i++) {
        swatches[i].Button.IsChecked = i == index;
        swatches[i].Ring.Opacity = i == index ? 1 : 0;
      }
      ThemeColorName.Text = current == custom ? InterfaceLanguage.Text("自訂") + $" #{customColor:X6}" : InterfaceLanguage.Text(ThemeColorChoices[index].Name);
      themeColorChanged?.Invoke();
    }
    void Choose(int value) {
      current = value;
      Write("ThemeColor", value);
      Show();
    }
    var picker = new ColorPicker { IsAlphaEnabled = false, Color = ColorOf(customColor) };
    picker.ColorChanged += (_, args) => {
      if (restoring) return;
      customColor = args.NewColor.R << 16 | args.NewColor.G << 8 | args.NewColor.B;
      customSet = true;
      Write("CustomThemeColor", customColor);
      Choose(custom);
    };
    var flyout = new Flyout { Content = picker };
    foreach (var choice in ThemeColorChoices) {
      // Multiples of 8 (24/16/8) keep concentric rings centered at every Windows DPI (100/125/150/175/200%).
      var ring = new Ellipse { Width = 24, Height = 24, StrokeThickness = 1.5, Opacity = 0,
                               HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
      var fill = new Ellipse { Width = 16, Height = 16, StrokeThickness = 1.5,
                               HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
      if (choice.Value == 7) {
        // Many colors, for whichever 輔色 Windows has.
        fill.Fill = MakeSpectrumBrush();
        ring.Stroke = secondary;
      } else if (choice.Value != custom) {
        fill.Fill = ring.Stroke = new SolidColorBrush(ColorOf(choice.Color));
      }
      var swatch = new Grid { Width = 24, Height = 24 };
      swatch.Children.Add(ring);
      swatch.Children.Add(fill);
      if (choice.Value == custom) swatch.Children.Add(plus);
      var button = new ToggleButton { Content = swatch };
      ToolTipService.SetToolTip(button, InterfaceLanguage.Text(choice.Name));
      AutomationProperties.SetName(button, InterfaceLanguage.Text(choice.Name));
      int value = choice.Value;
      button.Click += (_, _) => {
        if (value != custom) {
          Choose(value);
          return;
        }
        if (customSet) Choose(custom);
        Show();  // the click toggled the button itself
        flyout.ShowAt(button);
      };
      ThemeColors.Children.Add(button);
      swatches.Add((button, ring, fill));
    }
    Show();
    showDefaults.Add(() => {
      current = fallback;
      customColor = customFallback;
      customSet = false;
      picker.Color = ColorOf(customFallback);
      Show();
    });
  }

  // 切換提示色 (BadgeColor), in Metrics::Colors::BadgeColor's values: 0..6 presets (青綠..石墨), 7 跟隨系統,
  // 8 自訂 (CustomBadgeColor), 9 跟隨主題色 (default), 10 白. Without BadgeColorV2, written with it, a stored
  // value is in Windows' earlier numbering (CandidateWindow.cpp, BadgeColorRgb).
  private static readonly (string Name, int Value, int Color)[] BadgeColorChoices = [
    ("跟隨主題色", 9, 0), ("白", 10, 0xe8ecee), ("跟隨系統", 7, 0),
    ("青綠", 0, 0x14806f), ("藍", 1, 0x1f6fd1), ("紫", 2, 0x7a4fc9), ("粉", 3, 0xb8336f),
    ("橘", 4, 0xb35509), ("綠", 5, 0x2e7d32), ("石墨", 6, 0x5b6670), ("自訂", 8, 0),
  ];

  private void BindBadgeColor() {
    const int fallback = 9, followTheme = 9, white = 10, system = 7, custom = 8, customFallback = 0x14806f;
    int stored = Read("BadgeColor", -1);
    int current = stored == -1 ? fallback : Read("BadgeColorV2", 0) != 0 ? stored
        : stored switch { 0 => followTheme, 1 => white, <= 8 => stored - 2, 9 => system, _ => custom };
    int customColor = Read("CustomBadgeColor", customFallback);
    bool customSet = Read("CustomBadgeColor", -1) != -1;
    var secondary = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];
    var swatches = new List<(ToggleButton Button, Ellipse Ring, Ellipse Fill)>();
    var followDot = new Ellipse { Width = 8, Height = 8, HorizontalAlignment = HorizontalAlignment.Center,
                                  VerticalAlignment = VerticalAlignment.Center };
    var plus = MakePlusIcon(secondary);
    void Show() {
      int index = Array.FindIndex(BadgeColorChoices, c => c.Value == current) is int found and >= 0 ? found : 0;
      Brush themeBrush = CurrentThemeSwatchBrush();
      var (_, followRing, followFill) = swatches[0];
      followFill.Stroke = themeBrush;
      followDot.Fill = themeBrush;
      followRing.Stroke = secondary;
      var (_, customRing, customFill) = swatches[^1];
      customFill.Fill = customSet ? new SolidColorBrush(ColorOf(customColor)) : null;
      customFill.Stroke = customSet ? null : secondary;
      customRing.Stroke = customSet ? customFill.Fill : secondary;
      plus.Visibility = customSet ? Visibility.Collapsed : Visibility.Visible;
      for (int i = 0; i < swatches.Count; i++) {
        swatches[i].Button.IsChecked = i == index;
        swatches[i].Ring.Opacity = i == index ? 1 : 0;
      }
      BadgeColorName.Text = current == custom ? InterfaceLanguage.Text("自訂") + $" #{customColor:X6}" : InterfaceLanguage.Text(BadgeColorChoices[index].Name);
    }
    void Choose(int value) {
      current = value;
      Write("BadgeColor", value);
      Write("BadgeColorV2", 1);
      Show();
    }
    var picker = new ColorPicker { IsAlphaEnabled = false, Color = ColorOf(customColor) };
    picker.ColorChanged += (_, args) => {
      if (restoring) return;
      customColor = args.NewColor.R << 16 | args.NewColor.G << 8 | args.NewColor.B;
      customSet = true;
      Write("CustomBadgeColor", customColor);
      Choose(custom);
    };
    var flyout = new Flyout { Content = picker };
    foreach (var choice in BadgeColorChoices) {
      var ring = new Ellipse { Width = 24, Height = 24, StrokeThickness = 1.5, Opacity = 0,
                               HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
      var fill = new Ellipse { Width = 16, Height = 16, StrokeThickness = 1.5,
                               HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
      if (choice.Value == followTheme) {
        fill.Fill = null;
      } else if (choice.Value == white) {
        fill.Fill = new SolidColorBrush(ColorOf(choice.Color));
        fill.Stroke = secondary;
        fill.StrokeThickness = 0.75;
        ring.Stroke = secondary;
      } else if (choice.Value == system) {
        fill.Fill = MakeSpectrumBrush();
        ring.Stroke = secondary;
      } else if (choice.Value != custom) {
        fill.Fill = ring.Stroke = new SolidColorBrush(ColorOf(choice.Color));
      }
      var swatch = new Grid { Width = 24, Height = 24 };
      swatch.Children.Add(ring);
      swatch.Children.Add(fill);
      if (choice.Value == followTheme) swatch.Children.Add(followDot);
      if (choice.Value == custom) swatch.Children.Add(plus);
      var button = new ToggleButton { Content = swatch };
      ToolTipService.SetToolTip(button, InterfaceLanguage.Text(choice.Name));
      AutomationProperties.SetName(button, InterfaceLanguage.Text(choice.Name));
      int value = choice.Value;
      button.Click += (_, _) => {
        if (value != custom) {
          Choose(value);
          return;
        }
        if (customSet) Choose(custom);
        Show();
        flyout.ShowAt(button);
      };
      BadgeColors.Children.Add(button);
      swatches.Add((button, ring, fill));
    }
    themeColorChanged = Show;
    Show();
    showDefaults.Add(() => {
      current = fallback;
      customColor = customFallback;
      customSet = false;
      picker.Color = ColorOf(customFallback);
      Show();
    });
  }

  // 按鍵's 輸入方式 and the 鍵盤排列 or 方案 under it, which make up KeyboardLayout's one value (#12):
  // a method's layouts are the values from its first on.
  private sealed record InputMethodChoice(string Name, string LayoutsTitle, int First, string[] Layouts);
  private static readonly InputMethodChoice[] InputMethods = [
    new("注音", "鍵盤排列", 0, ["大千", "倚天", "許氏", "倚天 26 鍵", "IBM"]),
    new("拼音（Beta）", "方案", 5, ["漢語拼音", "注音二式", "耶魯拼音", "華羅拼音", "通用拼音", "威妥瑪拼音", "國語羅馬字", "拉丁化新文字", "郵政式拼音", "法式拼音", "德式拼音"]),
    new("雙拼", "方案", 16, ["微軟", "搜狗", "小鶴", "自然碼", "紫光", "智能 ABC", "拼音加加", "國標"]),
  ];

  // The setting as a method and its layout; another method saves its first layout. A method with one
  // layout, as 與繁體相同, collapses the card under it.
  private void BindLayout(ComboBox method, ComboBox layout, string name,
                          int fallback, InputMethodChoice[] methods) {
    bool showing = false;
    void Show(int value) {
      InputMethodChoice chosen = methods.LastOrDefault(m => m.First <= value) ?? methods[0];
      showing = true;
      method.SelectedIndex = Array.IndexOf(methods, chosen);
      layout.ItemsSource = chosen.Layouts.Select(InterfaceLanguage.Text).ToArray();
      layout.SelectedIndex = Math.Clamp(value - chosen.First, 0, chosen.Layouts.Length - 1);
      showing = false;
      AutomationProperties.SetName(layout, InterfaceLanguage.Text(chosen.LayoutsTitle));
      layout.Visibility = chosen.Layouts.Length > 1 ? Visibility.Visible : Visibility.Collapsed;
    }
    foreach (InputMethodChoice choice in methods) {
      var item = new ComboBoxItem { Content = InterfaceLanguage.Text(choice.Name) };
      method.Items.Add(item);
      languageRefresh.Add(() => item.Content = InterfaceLanguage.Text(choice.Name));
    }
    languageRefresh.Add(() => Show(Read(name, fallback)));
    Show(Read(name, fallback));
    method.SelectionChanged += (_, _) => {
      if (showing || method.SelectedIndex < 0) return;
      int value = methods[method.SelectedIndex].First;
      Show(value);
      Write(name, value);
    };
    layout.SelectionChanged += (_, _) => {
      if (!showing && layout.SelectedIndex >= 0) Write(name, methods[method.SelectedIndex].First + layout.SelectedIndex);
    };
    showDefaults.Add(() => Show(fallback));
  }

  // 恢復原廠設定: the settings go, so the engine server reads its defaults at the next composition;
  // 一併刪除資料 also removes the user's files and the choices the server holds. The downloaded
  // models stay.
  private async void OnRestore(object sender, RoutedEventArgs e) {
    StopKeyRecording();
    var dialog = new ContentDialog {
      XamlRoot = Content.XamlRoot,
      Title = InterfaceLanguage.Text("恢復原廠設定？"),
      Content = InterfaceLanguage.Text("設定將改回預設值。「一併刪除資料」另刪除自訂詞、排除詞、選字紀錄與打字統計，無法復原；下載的選字模型保留。"),
      PrimaryButtonText = InterfaceLanguage.Text("恢復設定"),
      SecondaryButtonText = InterfaceLanguage.Text("一併刪除資料"),
      CloseButtonText = InterfaceLanguage.Text("取消"),
      DefaultButton = ContentDialogButton.Close,
    };
    ContentDialogResult result = await dialog.ShowAsync();
    if (result == ContentDialogResult.None) return;
    Registry.CurrentUser.DeleteSubKeyTree(Key, throwOnMissingSubKey: false);
    restoring = true;
    foreach (Action showDefault in showDefaults) showDefault();
    restoring = false;
    await SendToServer(11);  // Protocol.h: Request::kReloadModels drops/reloads dictation on default reset
    if (result != ContentDialogResult.Secondary) return;
    try {
      foreach (string name in new[] { "phrases.txt", "exclude-phrases.txt", "japanese-phrases.txt", "japanese-exclude-phrases.txt", "personal.txt", "choices.txt", "pinyin-choices.txt", "typing-stats.txt" }) {
        // File.Delete does nothing for a file that is not there, but throws for a folder that is not.
        if (Directory.Exists(UserDataFolder())) File.Delete(Path.Combine(UserDataFolder(), name));
      }
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) {
      Restore.Content = InterfaceLanguage.Text("無法刪除資料");
    }
    await SendToServer(7);  // Protocol.h: Request::kClearChoices
  }

  private record ChangelogSection(string Title, List<string> Items);
  private record ChangelogRelease(string Version, string Date, string Summary, string Url, List<ChangelogSection> Sections);

  private static bool IsScoopInstalled() {
    string scoopDir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "scoop", "apps", "project-key");
    return Directory.Exists(scoopDir);
  }

  private static List<ChangelogRelease> ParseChangelogReleases(JsonElement root) {
    var list = new List<ChangelogRelease>();
    if (!root.TryGetProperty("releases", out JsonElement rels) || rels.ValueKind != JsonValueKind.Array) return list;
    foreach (JsonElement r in rels.EnumerateArray()) {
      string version = r.TryGetProperty("version", out JsonElement ve) ? ve.GetString() ?? "" : "";
      if (string.IsNullOrEmpty(version)) continue;
      string date = r.TryGetProperty("date", out JsonElement de) ? de.GetString() ?? "" : "";
      string summary = r.TryGetProperty("summary", out JsonElement se) ? se.GetString() ?? "" : "";
      string url = r.TryGetProperty("url", out JsonElement ue) ? ue.GetString() ?? "" : "";
      var sections = new List<ChangelogSection>();
      if (r.TryGetProperty("sections", out JsonElement secArr) && secArr.ValueKind == JsonValueKind.Array) {
        foreach (JsonElement s in secArr.EnumerateArray()) {
          string title = s.TryGetProperty("title", out JsonElement te) ? te.GetString() ?? "" : "";
          var items = new List<string>();
          if (s.TryGetProperty("items", out JsonElement itemArr) && itemArr.ValueKind == JsonValueKind.Array) {
            foreach (JsonElement it in itemArr.EnumerateArray()) {
              string? text = it.GetString();
              if (!string.IsNullOrEmpty(text)) items.Add(text);
            }
          }
          if (items.Count > 0) sections.Add(new ChangelogSection(title, items));
        }
      }
      list.Add(new ChangelogRelease(version, date, summary, url, sections));
    }
    return list;
  }

  private void LoadBundledChangelog() {
    try {
      string path = Path.Combine(AppContext.BaseDirectory, "changelog.json");
      if (!File.Exists(path)) return;
      using JsonDocument doc = JsonDocument.Parse(File.ReadAllText(path));
      PopulateReleaseHistory(ParseChangelogReleases(doc.RootElement));
    } catch (Exception ex) when (ex is IOException or JsonException) {
    }
  }

  private static StackPanel BuildReleaseBody(ChangelogRelease rel) {
    var panel = new StackPanel { Spacing = 6 };
    foreach (ChangelogSection sec in rel.Sections) {
      if (!string.IsNullOrEmpty(sec.Title)) {
        panel.Children.Add(new TextBlock {
          Text = sec.Title,
          FontWeight = Microsoft.UI.Text.FontWeights.SemiBold,
          Margin = new Thickness(0, 4, 0, 0),
        });
      }
      foreach (string item in sec.Items) {
        panel.Children.Add(new TextBlock {
          Text = "• " + item,
          TextWrapping = TextWrapping.Wrap,
          Opacity = 0.82,
        });
      }
    }
    if (Uri.TryCreate(rel.Url, UriKind.Absolute, out Uri? uri) && uri.Scheme == Uri.UriSchemeHttps) {
      panel.Children.Add(new HyperlinkButton {
        Content = InterfaceLanguage.Text("在 GitHub 查看完整發行說明"),
        NavigateUri = uri,
        Padding = new Thickness(0, 4, 0, 0),
      });
    }
    return panel;
  }

  private void PopulateReleaseHistory(List<ChangelogRelease> releases) {
    if (releases.Count == 0) return;
    ReleaseHistory.Children.Clear();
    foreach (ChangelogRelease rel in releases) {
      string header = $"v{rel.Version}";
      if (rel.Version == Version.Text) header += InterfaceLanguage.Text("（目前版本）");
      if (!string.IsNullOrEmpty(rel.Date)) header += $"  ·  {rel.Date}";
      var expander = new CommunityToolkit.WinUI.Controls.SettingsExpander {
        Header = header,
        Description = rel.Summary,
      };
      expander.Items.Add(new CommunityToolkit.WinUI.Controls.SettingsCard {
        Content = BuildReleaseBody(rel),
        // Left gives Content the card's full width; the default right slot sizes to content, so text never wraps.
        ContentAlignment = CommunityToolkit.WinUI.Controls.ContentAlignment.Left,
        HorizontalContentAlignment = HorizontalAlignment.Stretch,
      });
      ReleaseHistory.Children.Add(expander);
    }
  }

  private static string CleanMarkdownInline(string input) {
    string text = System.Text.RegularExpressions.Regex.Replace(input, @"\[`[0-9a-f]{7,40}`\]\([^)]+\)", "");
    text = System.Text.RegularExpressions.Regex.Replace(text, @"\[([^\]]+)\]\([^)]+\)", "$1");
    text = text.Replace("**", "").Replace("`", "");
    text = System.Text.RegularExpressions.Regex.Replace(text, @"(\s*·\s*)+$", "");
    return text.Trim();
  }

  private static ChangelogRelease? ParseZhHantReleaseBody(string body, string version, string date, string url) {
    string[] lines = body.Replace("\r\n", "\n").Split('\n');
    int start = Array.FindIndex(lines, l => l.Trim() == "## 繁體中文");
    if (start < 0) return null;
    string intro = "", subHeading = "", currentTitle = InterfaceLanguage.Text("更新內容");
    var sections = new List<ChangelogSection>();
    void AddItem(string item) {
      if (sections.Count > 0 && sections[^1].Title == currentTitle) sections[^1].Items.Add(item);
      else sections.Add(new ChangelogSection(currentTitle, [item]));
    }
    for (int i = start + 1; i < lines.Length; i++) {
      string s = lines[i].Trim();
      if (s.Length == 0) continue;
      if (s == "---" || s.StartsWith("## English") || s.StartsWith("## 貢獻者") || s.StartsWith("## ❤️") || s.StartsWith("## Files")) break;
      if (s.StartsWith('|') || s.StartsWith('>') || s.StartsWith("**完整變更紀錄**") || s.StartsWith("完整變更紀錄")) continue;
      if (s.StartsWith("####")) { subHeading = CleanMarkdownInline(s.TrimStart('#')); continue; }
      if (s.StartsWith("##")) {
        string t = CleanMarkdownInline(s.TrimStart('#'));
        if (t.Length > 0) currentTitle = t;
        subHeading = "";
        continue;
      }
      if (s.StartsWith("- ") || s.StartsWith("* ")) {
        string text = CleanMarkdownInline(s[2..]);
        if (text.Length == 0) continue;
        if (subHeading.Length > 0 && !text.StartsWith(subHeading)) text = $"{subHeading}：{text}";
        AddItem(text);
        continue;
      }
      string plain = CleanMarkdownInline(s);
      if (plain.Length == 0) continue;
      if (sections.Count == 0 && currentTitle == "更新內容") {
        if (intro.Length == 0) intro = plain;
      } else {
        if (subHeading.Length > 0) { plain = $"{subHeading} — {plain}"; subHeading = ""; }
        AddItem(plain);
      }
    }
    if (sections.Count == 0 && intro.Length > 0) sections.Add(new ChangelogSection("更新內容", [intro]));
    if (sections.Count == 0) return null;
    return new ChangelogRelease(version, date, intro.Length > 0 ? intro : sections[0].Items[0], url, sections);
  }

  // Checks GitHub releases directly (with User-Agent: ProjectKey) for both the latest release
  // and Traditional Chinese release notes. Non-Scoop users update via install.ps1 -Zip -Digest -Update.
  private async void CheckForUpdate() {
    Update.Header = InterfaceLanguage.Text("正在檢查更新…");
    Update.Description = InterfaceLanguage.Text("目前版本 v") + $"{Version.Text}";
    Update.Content = new TextBlock { Text = InterfaceLanguage.Text("檢查中…") };
    UpdateWhatsNew.Visibility = Visibility.Collapsed;
    UpdateWhatsNew.Children.Clear();
    try {
      using var client = new HttpClient();
      client.DefaultRequestHeaders.UserAgent.ParseAdd("ProjectKey");  // GitHub rejects requests without one
      string payload = await client.GetStringAsync("https://api.github.com/repos/KoukeNeko/Project-Key/releases?per_page=30");
      using JsonDocument doc = JsonDocument.Parse(payload);
      JsonElement? newestEl = null;
      string latest = "";
      var history = new List<ChangelogRelease>();
      foreach (JsonElement r in doc.RootElement.EnumerateArray()) {
        if (r.TryGetProperty("draft", out JsonElement dr) && dr.GetBoolean()) continue;
        if (r.TryGetProperty("prerelease", out JsonElement pr) && pr.GetBoolean()) continue;
        string tag = r.TryGetProperty("tag_name", out JsonElement tg) ? tg.GetString() ?? "" : "";
        if (!tag.StartsWith('v') || tag.Contains('-')) continue;
        string ver = tag[1..];
        if (!System.Version.TryParse(ver, out _)) continue;
        if (newestEl is null) { newestEl = r; latest = ver; }
        string date = r.TryGetProperty("published_at", out JsonElement pe) && pe.GetString() is string ps && ps.Length >= 10 ? ps[..10] : "";
        string url = r.TryGetProperty("html_url", out JsonElement ue) ? ue.GetString() ?? "" : "";
        string body = r.TryGetProperty("body", out JsonElement be) ? be.GetString() ?? "" : "";
        ChangelogRelease? parsed = ParseZhHantReleaseBody(body, ver, date, url);
        if (parsed is not null) history.Add(parsed);
      }
      if (newestEl is null || string.IsNullOrEmpty(latest)) throw new FormatException("No release found");
      PopulateReleaseHistory(history);
      if (System.Version.Parse(latest) <= System.Version.Parse(Version.Text)) {
        Update.Header = InterfaceLanguage.Text("已是最新版本 v") + $"{Version.Text}";
        Update.Description = InterfaceLanguage.Text("目前沒有可用的更新");
        var recheck = new Button { Content = InterfaceLanguage.Text("檢查更新") };
        recheck.Click += (_, _) => CheckForUpdate();
        Update.Content = recheck;
        return;
      }
      Update.Header = InterfaceLanguage.Text("有新版本可更新 v") + $"{latest}";
      bool scoop = IsScoopInstalled();
      Update.Description = InterfaceLanguage.Text("目前版本 v") + $"{Version.Text} · {(InterfaceLanguage.Text(scoop ? "由 Scoop 管理" : "直接安裝（install.ps1 自動升級）"))}";
      ChangelogRelease? newer = history.Find(r => r.Version == latest);
      if (newer is not null) {
        UpdateWhatsNew.Children.Add(new TextBlock {
          Text = $"v{newer.Version} " + InterfaceLanguage.Text("新版有什麼"),
          Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"],
        });
        UpdateWhatsNew.Children.Add(BuildReleaseBody(newer));
        UpdateWhatsNew.Visibility = Visibility.Visible;
      }
      // The machine's, not this process's: an x64 copy on ARM64 moves to the native build.
      string arch = RuntimeInformation.OSArchitecture == Architecture.Arm64 ? "arm64" : "x64";
      string name = $"ProjectKey-{latest}-windows-{arch}.zip";
      ModelsFile? zip = null;
      if (newestEl.Value.TryGetProperty("assets", out JsonElement assetsEl) && assetsEl.ValueKind == JsonValueKind.Array) {
        foreach (JsonElement asset in assetsEl.EnumerateArray()) {
          if (asset.GetProperty("name").GetString() == name && asset.TryGetProperty("digest", out JsonElement digest) &&
              digest.ValueKind == JsonValueKind.String) {
            string dlUrl = asset.GetProperty("browser_download_url").GetString()!;
            if (dlUrl.StartsWith("https://")) {
              zip = new ModelsFile(name, asset.GetProperty("size").GetInt64(), digest.GetString()!, dlUrl);
            }
          }
        }
      }
      var actions = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
      if (scoop) {
        var copyScoop = new Button { Content = InterfaceLanguage.Text("複製 scoop 指令") };
        copyScoop.Click += (_, _) => {
          var pkg = new Windows.ApplicationModel.DataTransfer.DataPackage();
          pkg.SetText("scoop update project-key");
          Windows.ApplicationModel.DataTransfer.Clipboard.SetContent(pkg);
          copyScoop.Content = InterfaceLanguage.Text("已複製");
        };
        actions.Children.Add(copyScoop);
      }
      if (zip is null) {  // a release without the zip, or without GitHub's digest for it: the page to download from
        string htmlUrl = newestEl.Value.TryGetProperty("html_url", out JsonElement urlEl) && urlEl.ValueKind == JsonValueKind.String
            ? urlEl.GetString()!
            : $"https://github.com/KoukeNeko/Project-Key/releases/tag/v{latest}";
        if (!Uri.TryCreate(htmlUrl, UriKind.Absolute, out Uri? safeHtml) || safeHtml.Scheme != Uri.UriSchemeHttps) {
          safeHtml = new Uri($"https://github.com/KoukeNeko/Project-Key/releases/tag/v{latest}");
        }
        actions.Children.Add(new HyperlinkButton {
          Content = InterfaceLanguage.Text("下載") + " " + latest,
          NavigateUri = safeHtml,
        });
      } else {
        var button = new Button { Content = InterfaceLanguage.Text("更新到 ") + latest };
        button.Click += (_, _) => InstallUpdate(zip);
        actions.Children.Add(button);
      }
      Update.Content = actions;
    } catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or JsonException
                                    or KeyNotFoundException or ArgumentException or FormatException) {
      Update.Header = InterfaceLanguage.Text("無法檢查更新");
      Update.Description = InterfaceLanguage.Text("無法連線至更新伺服器或達到查詢上限");
      var actions = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
      var retry = new Button { Content = InterfaceLanguage.Text("重試") };
      retry.Click += (_, _) => CheckForUpdate();
      actions.Children.Add(retry);
      actions.Children.Add(new HyperlinkButton {
        Content = InterfaceLanguage.Text("下載頁"),
        NavigateUri = new Uri("https://github.com/KoukeNeko/Project-Key/releases"),
      });
      Update.Content = actions;
    }
  }

  private static readonly string UpdateFolder = Path.Combine(Path.GetTempPath(), "ProjectKey-update");

  // Downloads the release, then runs the installed install.ps1 on its zip: elevated, that copies the
  // zip where only administrators can write, checks its SHA-256 again and installs from there, so
  // nothing in the user's writable %TEMP% runs elevated. It stops this window and the engine server,
  // installs, and starts both again.
  private async void InstallUpdate(ModelsFile zip) {
    var status = new TextBlock { Text = InterfaceLanguage.Text("下載中 0%") };
    Update.Header = InterfaceLanguage.Text("正在更新…");
    Update.Description = InterfaceLanguage.Text("正在下載更新檔案…");
    Update.Content = status;
    UpdateWhatsNew.Visibility = Visibility.Collapsed;
    UpdateProgress.IsIndeterminate = false;
    UpdateProgress.Value = 0;
    UpdateProgress.Visibility = Visibility.Visible;
    var progress = new Progress<long>(done => {
      long pct = zip.Size > 0 ? Math.Min(100, done * 100 / zip.Size) : 0;
      status.Text = InterfaceLanguage.Text("下載中 ") + $"{pct}%";
      UpdateProgress.Value = pct;
    });
    try {
      if (Directory.Exists(UpdateFolder)) Directory.Delete(UpdateFolder, true);
      await Task.Run(() => Download([zip], UpdateFolder, progress));
      status.Text = InterfaceLanguage.Text("安裝中…");
      Update.Description = InterfaceLanguage.Text("正在驗證 SHA-256 並安裝更新（可能需要系統管理員權限）…");
      UpdateProgress.IsIndeterminate = true;
      // Program Files, which build.ps1 and install.ps1 put this app under; only administrators change it.
      string installer = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "install.ps1"));
      var start = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe")) {
        UseShellExecute = false, CreateNoWindow = true,
      };
      foreach (string argument in new[] { "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", installer,
                                          "-Zip", Path.Combine(UpdateFolder, zip.Name), "-Digest", zip.Digest, "-Update" }) {
        start.ArgumentList.Add(argument);
      }
      using Process install = Process.Start(start)!;
      await install.WaitForExitAsync();
      // Still running: install.ps1 stopped before it replaced anything, as when the administrator prompt is declined.
      UpdateProgress.Visibility = Visibility.Collapsed;
      Update.Header = InterfaceLanguage.Text("無法完成更新");
      Update.Description = InterfaceLanguage.Text("安裝已取消或失敗，請重試");
      Update.Content = new TextBlock { Text = InterfaceLanguage.Text("無法更新") };
    } catch (Exception ex) when (ex is HttpRequestException or TaskCanceledException or IOException or UnauthorizedAccessException
                                    or InvalidDataException or System.ComponentModel.Win32Exception) {
      UpdateProgress.Visibility = Visibility.Collapsed;
      Update.Header = InterfaceLanguage.Text("無法完成更新");
      Update.Description = InterfaceLanguage.Text("下載或安裝失敗，請重試");
      Update.Content = new TextBlock { Text = InterfaceLanguage.Text("無法更新") };
    }
  }

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  [return: MarshalAs(UnmanagedType.LPUTF8Str)]
  private static extern string? LearningReport(string folder);

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int ForgetChoices(string folder, [MarshalAs(UnmanagedType.LPUTF8Str)] string lines);

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int ForgetTyped(string folder, [MarshalAs(UnmanagedType.LPUTF8Str)] string lines);

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int ClearLearning(string folder);

  private record LearnedChoice(string Word, string Reading, bool Pinyin, bool NewWord);
  private record LearnedTyped(string Triple, string Text, bool Start, bool End, int Count);

  // Of the most typed, only so many are listed; the search finds the rest.
  private const int TypedListed = 200;

  // 學習紀錄: what the engine learned, listed from its files and deleted from them by the engine's
  // own code (LearningReport.cpp); the engine reads a changed file again on its own.
  private async void OnManageLearning(object sender, RoutedEventArgs e) {
    string folder = UserDataFolder();
    var choices = new List<LearnedChoice>();
    var typed = new List<LearnedTyped>();
    var tabs = new SelectorBar();
    tabs.Items.Add(new SelectorBarItem { Text = InterfaceLanguage.Text("選字紀錄"), IsSelected = true });
    tabs.Items.Add(new SelectorBarItem { Text = InterfaceLanguage.Text("常用字串") });
    var search = new TextBox { PlaceholderText = InterfaceLanguage.Text("搜尋") };
    var list = new StackPanel { Spacing = 2 };
    var scroll = new ScrollViewer { Content = list, Height = 380 };
    var message = new TextBlock { HorizontalAlignment = HorizontalAlignment.Center, Margin = new Thickness(0, 24, 0, 24) };
    var deleteMatches = new Button { Content = InterfaceLanguage.Text("刪除符合項目…") };
    var clear = new Button { Content = InterfaceLanguage.Text("全部清除…") };
    var actions = new Grid();
    actions.Children.Add(deleteMatches);
    clear.HorizontalAlignment = HorizontalAlignment.Right;
    actions.Children.Add(clear);
    var secondary = (Brush)Application.Current.Resources["TextFillColorSecondaryBrush"];

    bool showingTyped() => tabs.SelectedItem == tabs.Items[1];
    string readingText(string reading) => reading.Replace('-', ' ');
    bool choiceMatches(LearnedChoice choice, string query) => choice.Word.Contains(query) || readingText(choice.Reading).Contains(query);
    bool typedMatches(LearnedTyped item, string query) => item.Text.Contains(query);
    void showMessage(string text) {
      message.Text = text;
      bool rows = list.Children.Count > 0;
      scroll.Visibility = rows ? Visibility.Visible : Visibility.Collapsed;
      message.Visibility = rows ? Visibility.Collapsed : Visibility.Visible;
    }
    var warning = new InfoBar {
      Severity = InfoBarSeverity.Warning, IsClosable = false, Title = InterfaceLanguage.Text("無法讀取紀錄")
    };
    var retry = new Button { Content = InterfaceLanguage.Text("重試") };
    warning.ActionButton = retry;
    retry.Click += (_, _) => { reload(); fill(); };
    bool reload() {
      warning.IsOpen = false;
      try {
        using var json = JsonDocument.Parse(LearningReport(folder) ?? throw new InvalidDataException());
        choices = json.RootElement.GetProperty("choices").EnumerateArray().Select(c => new LearnedChoice(
            c.GetProperty("word").GetString()!, c.GetProperty("reading").GetString()!, c.GetProperty("pinyin").GetBoolean(), c.GetProperty("newWord").GetBoolean())).ToList();
        typed = json.RootElement.GetProperty("typed").EnumerateArray().Select(t => new LearnedTyped(
            t.GetProperty("triple").GetString()!, t.GetProperty("text").GetString()!, t.GetProperty("start").GetBoolean(),
            t.GetProperty("end").GetBoolean(), t.GetProperty("count").GetInt32())).ToList();
        return true;
      } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException or JsonException or InvalidDataException
                                   or InvalidOperationException or KeyNotFoundException) {
        warning.Message = StorageMessage("無法讀取紀錄");
        warning.IsOpen = true;
        choices = [];
        typed = [];
        return false;
      }
    }
    // Deletions go through the engine's code; false, with the message shown, when a file could not be written.
    bool forget(List<LearnedChoice> forgotten, List<LearnedTyped> forgottenTyped) {
      string choiceLines = string.Join("\n", forgotten.Select(c => $"{(c.Pinyin ? 1 : 0)}\t{c.Reading}\t{c.Word}"));
      string typedLines = string.Join("\n", forgottenTyped.Select(t => t.Triple));
      bool done;
      try {
        done = (choiceLines.Length == 0 || ForgetChoices(folder, choiceLines) != 0) && (typedLines.Length == 0 || ForgetTyped(folder, typedLines) != 0);
      } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
        done = false;
      }
      reload();
      return done;
    }
    UIElement row(string title, string subtitle, string? tag, Func<bool> forgetRow) {
      var grid = new Grid {
        Padding = new Thickness(12, 6, 4, 6), CornerRadius = new CornerRadius(4),
        Background = (Brush)Application.Current.Resources["CardBackgroundFillColorDefaultBrush"]
      };
      grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
      grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
      grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
      var text = new StackPanel();
      text.Children.Add(new TextBlock { Text = title });
      text.Children.Add(new TextBlock { Text = subtitle, Foreground = secondary, Style = (Style)Application.Current.Resources["CaptionTextBlockStyle"] });
      grid.Children.Add(text);
      if (tag != null) {
        var label = new TextBlock { Text = tag, Foreground = secondary, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(8, 0, 8, 0) };
        Grid.SetColumn(label, 1);
        grid.Children.Add(label);
      }
      var remove = new Button { Content = new SymbolIcon(Symbol.Delete), Background = new SolidColorBrush(Microsoft.UI.Colors.Transparent), BorderThickness = new Thickness(0) };
      ToolTipService.SetToolTip(remove, InterfaceLanguage.Text("刪除"));
      AutomationProperties.SetName(remove, InterfaceLanguage.Text("刪除"));
      // Only the row goes, so the list keeps its scroll position.
      remove.Click += (_, _) => {
        if (!forgetRow()) {
          showMessage(InterfaceLanguage.Text("無法刪除"));
          message.Visibility = Visibility.Visible;
          return;
        }
        list.Children.Remove(grid);
        showMessage(InterfaceLanguage.Text("沒有紀錄"));
      };
      Grid.SetColumn(remove, 2);
      grid.Children.Add(remove);
      return grid;
    }
    void fill() {
      string query = search.Text;
      list.Children.Clear();
      search.IsEnabled = tabs.IsEnabled = clear.IsEnabled = !warning.IsOpen;
      if (warning.IsOpen) {
        deleteMatches.IsEnabled = false;
        scroll.Visibility = message.Visibility = Visibility.Collapsed;
        return;
      }
      int matches = 0;
      if (!showingTyped()) {
        foreach (var choice in choices.Where(c => choiceMatches(c, query))) {
          matches++;
          list.Children.Add(row(choice.Word, readingText(choice.Reading), choice.NewWord ? InterfaceLanguage.Text("新詞") : null, () => forget([choice], [])));
        }
      } else {
        foreach (var item in typed.Where(t => typedMatches(t, query))) {
          if (matches++ >= TypedListed) continue;
          string? tag = item.Start ? InterfaceLanguage.Text("句首") : item.End ? InterfaceLanguage.Text("句尾") : null;
          list.Children.Add(row(item.Text, InterfaceLanguage.Text("%s 次").Replace("%s", item.Count.ToString()), tag, () => forget([], [item])));
        }
      }
      showMessage(InterfaceLanguage.Text("沒有紀錄"));
      deleteMatches.IsEnabled = query.Length > 0 && matches > 0;
    }
    // A dialog cannot open over this one, so the confirmations are flyouts on their buttons.
    void confirm(Button button, string title, string action, Action confirmed) {
      var flyout = new Flyout();
      var panel = new StackPanel { Spacing = 12, MaxWidth = 280 };
      panel.Children.Add(new TextBlock { Text = title, TextWrapping = TextWrapping.Wrap, Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"] });
      panel.Children.Add(new TextBlock { Text = InterfaceLanguage.Text("此操作無法復原。"), TextWrapping = TextWrapping.Wrap });
      var go = new Button { Content = action };
      go.Click += (_, _) => {
        flyout.Hide();
        confirmed();
      };
      panel.Children.Add(go);
      flyout.Content = panel;
      flyout.ShowAt(button);
    }
    deleteMatches.Click += (_, _) => {
      string query = search.Text;
      List<LearnedChoice> matchedChoices = showingTyped() ? [] : choices.Where(c => choiceMatches(c, query)).ToList();
      List<LearnedTyped> matchedTyped = showingTyped() ? typed.Where(t => typedMatches(t, query)).ToList() : [];
      string title = InterfaceLanguage.Text("刪除 %s 筆項目？").Replace("%s", (matchedChoices.Count + matchedTyped.Count).ToString());
      confirm(deleteMatches, title, InterfaceLanguage.Text("刪除"), () => {
        bool done = forget(matchedChoices, matchedTyped);
        fill();
        if (!done) showMessage(InterfaceLanguage.Text("無法刪除"));
      });
    };
    clear.Click += (_, _) => confirm(clear, InterfaceLanguage.Text("清除所有學習紀錄？"), InterfaceLanguage.Text("清除"), () => {
      bool done;
      try {
        done = ClearLearning(folder) != 0;
      } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
        done = false;
      }
      reload();
      fill();
      if (!done) showMessage(InterfaceLanguage.Text("無法刪除"));
    });
    search.TextChanged += (_, _) => fill();
    tabs.SelectionChanged += (_, _) => fill();

    var content = new StackPanel { Spacing = 12, Width = 480 };
    content.Children.Add(tabs);
    content.Children.Add(search);
    content.Children.Add(scroll);
    content.Children.Add(message);
    content.Children.Add(actions);
    content.Children.Insert(0, warning);
    reload();
    fill();
    var dialog = new ContentDialog {
      XamlRoot = Root.XamlRoot, Title = InterfaceLanguage.Text("學習紀錄"), Content = content,
      CloseButtonText = InterfaceLanguage.Text("完成"), DefaultButton = ContentDialogButton.Close
    };
    await dialog.ShowAsync();
  }

  private void OnEditPhrases(object sender, RoutedEventArgs e) {
    OpenUserFile(EditPhrases, "phrases.txt", "# 自訂詞彙\n# 每行寫一個詞，輸入法會自動推算讀音。若讀音不符，可在詞後加一個空格，再寫注音或拼音。\n# 以下三種寫法擇一。使用範例時，請移除行首的 # 和空格。\n# 小鍵\n# 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ\n# 小鍵 xiao3-jian4\n#\n# 用 - 連接音節，中間不留空格。\n# 注音一聲不標，其他聲調標在音節後，輕聲也放在最後（如 ㄉㄜ˙）。\n# 漢語拼音可跨方案共用，聲調用 1 到 5 表示，5 為輕聲，省略數字則不限聲調。\n# 讀音後可加 @zhuyin 或 @pinyin 限定輸入方式。\n# 加 @nospeech 停用語音提示，或加 @ja=と-う-きょ-う 指定日文讀音。\n# 加 @key=tokyo 可自訂縮寫。按 Ctrl+Shift+; 後可用縮寫、倉頡或速成查詞。\n# 以 # 開頭的行會略過。存檔後，下次打字時生效。\n", "自訂詞");
  }

  // The same for the words that are never offered (exclude-phrases.txt).
  private void OnEditExcluded(object sender, RoutedEventArgs e) {
    OpenUserFile(EditExcluded, "exclude-phrases.txt", "# 排除詞\n# 每行寫一個不想在候選列表看到的詞，輸入法會自動推算讀音。\n# 若要指定讀音，請在詞後加一個空格，再寫注音或拼音。\n# 以下三種寫法擇一。使用範例時，請移除行首的 # 和空格。\n# 小鍵\n# 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ\n# 小鍵 xiao3-jian4\n#\n# 用 - 連接音節，中間不留空格。\n# 注音一聲不標，其他聲調標在音節後，輕聲也放在最後（如 ㄉㄜ˙）。\n# 漢語拼音可跨方案共用，聲調用 1 到 5 表示，5 為輕聲，省略數字則不限聲調。\n# 讀音後可加 @zhuyin 或 @pinyin 限定輸入方式。\n# 選字時按 Delete 也能將候選詞加入排除詞清單。\n# 以 # 開頭的行會略過。存檔後，下次打字時生效。\n", "排除詞");
  }

  // 日's, with kana readings (core/engine JapanesePhrasesPath).
  private void OnEditJapanesePhrases(object sender, RoutedEventArgs e) {
    OpenUserFile(EditJapanesePhrases, "japanese-phrases.txt", "# 每行一個日文詞：詞、空白、平假名讀音\n# 讀音的假名以 - 連接，中間不留空白\n# 例：漢字 か-ん-じ\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n", "日文自訂詞");
  }

  private void OnEditJapaneseExcluded(object sender, RoutedEventArgs e) {
    OpenUserFile(EditJapaneseExcluded, "japanese-exclude-phrases.txt", "# 每行一個不要出現的日文詞：詞、空白、讀音，格式同日文自訂詞\n# 選字時按 Delete 也會加到這裡\n# 存檔後，下一次打字就會用到；# 開頭的行不會讀入\n", "日文排除詞");
  }

  // PROJECTKEY_DATA_DIR overrides it, as for the engine server (Server.cpp UserData).
  private static string UserDataFolder() =>
      Environment.GetEnvironmentVariable("PROJECTKEY_DATA_DIR") is { Length: > 0 } dir ? dir
          : Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Project Key");

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  [return: MarshalAs(UnmanagedType.LPUTF8Str)]
  private static extern string? ReadPhraseText(string file);

  [DllImport("ProjectKeyStats.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
  [DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory)]
  private static extern int SavePhraseText(string file, [MarshalAs(UnmanagedType.LPUTF8Str)] string original,
                                          [MarshalAs(UnmanagedType.LPUTF8Str)] string text);

  private async void OpenUserFile(Button button, string name, string header, string title) {
    string file = Path.Combine(UserDataFolder(), name);
    string? original;
    while (true) {
      try {
        original = ReadPhraseText(file);
      } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
        original = null;
      }
      if (original != null) break;
      var error = new ContentDialog {
        XamlRoot = Root.XamlRoot, Title = InterfaceLanguage.Text(title),
        Content = StorageMessage("無法開啟"), PrimaryButtonText = InterfaceLanguage.Text("重試"),
        CloseButtonText = InterfaceLanguage.Text("取消")
      };
      if (await error.ShowAsync() != ContentDialogResult.Primary) return;
    }
    var editor = new TextBox {
      AcceptsReturn = true, TextWrapping = TextWrapping.Wrap, Height = 340,
      IsSpellCheckEnabled = false, IsTextPredictionEnabled = false,
      Text = original.Length == 0 ? header : original
    };
    var warning = new InfoBar { Severity = InfoBarSeverity.Error, IsClosable = false };
    var content = new StackPanel { Spacing = 8 };
    content.Children.Add(warning);
    content.Children.Add(editor);
    var dialog = new ContentDialog {
      XamlRoot = Root.XamlRoot, Title = InterfaceLanguage.Text(title), Content = content,
      PrimaryButtonText = InterfaceLanguage.Text("儲存"), CloseButtonText = InterfaceLanguage.Text("取消")
    };
    dialog.PrimaryButtonClick += (_, e) => {
      string text = editor.Text.ReplaceLineEndings("\n");
      try {
        if (!text.Contains('\0') && SavePhraseText(file, original, text) != 0) return;
        warning.Message = StorageMessage("無法儲存");
      } catch (Exception ex) when (ex is DllNotFoundException or EntryPointNotFoundException) {
        warning.Message = InterfaceLanguage.Text("無法儲存");
      }
      e.Cancel = true;
      warning.IsOpen = true;
      dialog.PrimaryButtonText = InterfaceLanguage.Text("重試");
    };
    await dialog.ShowAsync();
  }

  // Shows the folder of the user's files (phrases.txt, exclude-phrases.txt, personal.txt) in Explorer.
  private void OnShowFolder(object sender, RoutedEventArgs e) {
    try {
      Directory.CreateDirectory(UserDataFolder());
      Process.Start(new ProcessStartInfo(UserDataFolder()) { UseShellExecute = true });
    } catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or System.ComponentModel.Win32Exception) {
      ShowFolder.Content = InterfaceLanguage.Text("無法開啟");
    }
  }

  // One request to the engine server, run off the UI thread with bounded timeout so a stalled
  // server never freezes the settings window.
  private static Task SendToServer(byte request) {
    return Task.Run(async () => {
      try {
        string sid = WindowsIdentity.GetCurrent().User!.Value;
        using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(2));
        using var pipe = new NamedPipeClientStream(".", "ProjectKey-" + sid, PipeDirection.InOut, PipeOptions.Asynchronous);
        await pipe.ConnectAsync(1000, cts.Token);
        pipe.ReadMode = PipeTransmissionMode.Message;
        // Protocol.h: kVersion (4), the request, an empty key event, no context. A server of another
        // version drops the message, so this follows kVersion.
        var message = new MemoryStream();
        var writer = new BinaryWriter(message);
        writer.Write(4u);
        writer.Write(request);
        writer.Write((byte)0);
        writer.Write(0u);
        writer.Write((byte)0);
        writer.Write((byte)0);
        writer.Write(0u);
        byte[] bytes = message.ToArray();
        await pipe.WriteAsync(bytes, cts.Token);
        // The reply carries nothing the window needs; read it to complete the request.
        var reply = new byte[4096];
        while (await pipe.ReadAsync(reply, cts.Token) > 0 && !pipe.IsMessageComplete) {
        }
      } catch (Exception ex) when (ex is IOException or TimeoutException or UnauthorizedAccessException or OperationCanceledException) {
      }
    });
  }
}

internal static class InterfaceLanguage {
  private const string Path = @"Software\ProjectKey";
  internal static Func<string, string> Text { get; private set; } = text => text;
  private static event Action<int>? Changed;
  internal static void Bind(Window owner, ComboBox picker, Action<Func<string, string>> apply) {
    using var key = Registry.CurrentUser.CreateSubKey(Path);
    int selected = key.GetValue("InterfaceLanguage") is int value && value is >= 0 and <= 4 ? value : 0;
    void Refresh(int index) {
      string locale = System.Globalization.CultureInfo.CurrentUICulture.Name;
      int system = locale.StartsWith("ja") ? 4 : !locale.StartsWith("zh") ? 3 :
        locale.Contains("Hans") || locale.Contains("CN") || locale.Contains("SG") ? 2 : 1;
      int language = index == 0 ? system : index;
      string Tr(string text) => language > 1 && Messages.TryGetValue(text, out var translations)
        ? translations[language - 2] : text;
      ((ComboBoxItem)picker.Items[0]).Content = Tr("跟隨系統");
      AutomationProperties.SetName(picker, Tr("介面語言"));
      Text = Tr;
      apply(Tr);
    }
    foreach (string label in new[] { "跟隨系統", "繁體中文", "简体中文", "English", "日本語" })
      picker.Items.Add(new ComboBoxItem { Content = label });
    void Receive(int index) {
      selected = index;
      picker.SelectedIndex = index;
      Refresh(index);
    }
    Receive(selected);
    Changed += Receive;
    owner.Closed += (_, _) => Changed -= Receive;
    picker.SelectionChanged += (_, _) => {
      if (picker.SelectedIndex < 0 || picker.SelectedIndex == selected) return;
      using var settings = Registry.CurrentUser.CreateSubKey(Path);
      settings.SetValue("InterfaceLanguage", picker.SelectedIndex, RegistryValueKind.DWord);
      Changed?.Invoke(picker.SelectedIndex);
    };
  }
  private static readonly Dictionary<string, string[]> Messages = new() {
// Generated by tools/ui/generate.py
    ["介面語言"] = new[] { "界面语言", "Interface language", "表示言語" },
    ["跟隨系統"] = new[] { "跟随系统", "System default", "システムに合わせる" },
    ["設定、選單和提示的顯示語言，不影響輸入方式。"] = new[] { "更改设置、菜单和提示的显示语言，不影响输入方式。", "Changes the interface language, leaving your input method unchanged.", "入力方式を変えずに表示言語だけを変更します。" },
    ["Project Key 設定"] = new[] { "Project Key 设置", "Project Key Settings", "Project Key 設定" },
    ["語言"] = new[] { "输入语言", "Input Languages", "入力言語" },
    ["中文"] = new[] { "中文", "Chinese", "中国語" },
    ["英文"] = new[] { "英语", "English", "英語" },
    ["日文"] = new[] { "日语", "Japanese", "日本語" },
    ["共用設定"] = new[] { "通用设置", "Shared Settings", "共通設定" },
    ["一般設定"] = new[] { "常规设置", "General", "一般設定" },
    ["快捷鍵"] = new[] { "快捷键", "Shortcuts", "ショートカット" },
    ["語音輸入"] = new[] { "语音输入", "Voice Input", "音声入力" },
    ["組字與選字"] = new[] { "组字与选字", "Composition", "変換と候補" },
    ["外觀與顯示"] = new[] { "外观与显示", "Appearance", "外観と表示" },
    ["個人化"] = new[] { "个性化", "Personalization", "個人設定" },
    ["詞庫與學習"] = new[] { "词库与学习", "Dictionary", "辞書と学習" },
    ["打字統計"] = new[] { "打字统计", "Typing Statistics", "入力統計" },
    ["系統"] = new[] { "系统", "System", "システム" },
    ["更新"] = new[] { "更新", "Updates", "更新" },
    ["關於"] = new[] { "关于", "About", "このアプリについて" },
    ["加入鍵盤"] = new[] { "添加键盘", "Add keyboard", "キーボードを追加" },
    ["加入輸入方式"] = new[] { "添加输入法", "Add input source", "入力ソースを追加" },
    ["加入輸入法"] = new[] { "添加输入法", "Add input method", "入力メソッドを追加" },
    ["加入"] = new[] { "添加", "Add", "追加" },
    ["已加入"] = new[] { "已添加", "Added", "追加済み" },
    ["切換到 Project Key"] = new[] { "切换到 Project Key", "Switch to Project Key", "Project Key に切り替える" },
    ["使用中"] = new[] { "使用中", "Active", "使用中" },
    ["試打"] = new[] { "试打", "Try typing", "入力テスト" },
    ["選字"] = new[] { "选字", "Choose", "候補選択" },
    ["送出"] = new[] { "提交", "Commit", "確定" },
    ["單按切換語言"] = new[] { "轻按切换语言", "Tap to switch languages", "押して言語を切り替え" },
    ["選字模型"] = new[] { "选字模型", "Candidate model", "変換モデル" },
    ["設定…"] = new[] { "设置…", "Settings…", "設定…" },
    ["完成"] = new[] { "完成", "Done", "完了" },
    ["Fcitx5 沒有執行"] = new[] { "Fcitx5 未运行", "Fcitx5 is not running", "Fcitx5 が起動していません" },
    ["請重新啟動 Fcitx5"] = new[] { "请重启 Fcitx5", "Restart Fcitx5", "Fcitx5 を再起動してください" },
    ["應用程式"] = new[] { "应用", "Applications", "アプリ" },
    ["記住各 App 的輸入狀態"] = new[] { "记住各应用的输入状态", "Remember input settings per app", "アプリごとに入力状態を記憶" },
    ["切回 App 時恢復輸入語言、繁簡及全半形狀態"] = new[] { "切回应用时恢复输入语言、繁简及全角/半角状态", "Restore language, Chinese script and character width when returning to an app", "アプリに戻ると入力言語、繁体字・簡体字、全角・半角を復元します" },
    ["聚焦時顯示輸入模式"] = new[] { "获得焦点时显示输入模式", "Show input mode on focus", "フォーカス時に入力モードを表示" },
    ["切換視窗或點入輸入框時，顯示目前的輸入模式"] = new[] { "切换窗口或点击输入框时，显示当前的输入模式", "Show the current mode when switching windows or entering a text field", "ウィンドウや入力欄を切り替えるときに現在のモードを表示します" },
    ["日期"] = new[] { "日期", "Dates", "日付" },
    ["主體紀元"] = new[] { "主体纪元", "Juche calendar", "主体暦" },
    ["今天、今年等日期也列出北韓紀年，如 主體115年"] = new[] { "今天、今年等日期也显示朝鲜纪年，如 主体115年", "Include Juche years in date suggestions, such as Juche 115", "日付の候補に主体暦も表示します（例：主体115年）" },
    ["開啟"] = new[] { "开启", "On", "オン" },
    ["關閉"] = new[] { "关闭", "Off", "オフ" },
    ["中文鍵盤"] = new[] { "中文键盘", "Chinese keyboards", "中国語キーボード" },
    ["中文共用"] = new[] { "中文通用设置", "Shared Chinese settings", "中国語の共通設定" },
    ["繁體中文"] = new[] { "繁体中文", "Traditional Chinese", "繁体字中国語" },
    ["簡體中文"] = new[] { "简体中文", "Simplified Chinese", "簡体字中国語" },
    ["輸入方式"] = new[] { "输入方式", "Input method", "入力方式" },
    ["注音"] = new[] { "注音", "Zhuyin", "注音" },
    ["拼音"] = new[] { "拼音", "Pinyin", "ピンイン" },
    ["雙拼"] = new[] { "双拼", "Shuangpin", "双拼" },
    ["省略聲調"] = new[] { "省略声调", "Omit tones", "声調を省略" },
    ["數字鍵選字"] = new[] { "数字键选字", "Select with number keys", "数字キーで候補を選択" },
    ["組字音節上限"] = new[] { "组字音节上限", "Syllable limit", "音節数の上限" },
    ["雙拼顯示按鍵"] = new[] { "双拼显示按键", "Show Shuangpin keys", "双拼のキーを表示" },
    ["簡拼"] = new[] { "简拼", "Initials", "簡拼" },
    ["近似音"] = new[] { "模糊音", "Fuzzy matching", "あいまい入力" },
    ["中英混打"] = new[] { "中英混打", "Mixed Chinese and English", "中国語と英語の混在入力" },
    ["英文設定"] = new[] { "英语设置", "English settings", "英語設定" },
    ["啟用"] = new[] { "启用", "Enable", "有効にする" },
    ["Caps Lock 切換英文"] = new[] { "Caps Lock 切换英语", "Switch to English with Caps Lock", "Caps Lock で英語に切り替え" },
    ["整段英文優先"] = new[] { "整段英语优先", "Prefer English phrases", "英語フレーズを優先" },
    ["倉頡輸入"] = new[] { "仓颉输入", "Cangjie input", "倉頡入力" },
    ["倉頡"] = new[] { "仓颉", "Cangjie", "倉頡" },
    ["速成"] = new[] { "速成", "Quick", "速成" },
    ["倉頡（最多 5 碼）"] = new[] { "仓颉（最多 5 码）", "Cangjie (up to 5 keys)", "倉頡（最大 5 キー）" },
    ["速成（首尾 2 碼）"] = new[] { "速成（首尾 2 码）", "Quick (first and last keys)", "速成（最初と最後の 2 キー）" },
    ["日文設定"] = new[] { "日语设置", "Japanese settings", "日本語設定" },
    ["日文輸入（Beta）"] = new[] { "日语输入（Beta）", "Japanese input (Beta)", "日本語入力（ベータ）" },
    ["日文隱私模式"] = new[] { "日语隐私模式", "Private mode", "プライベートモード" },
    ["日文傳統變換"] = new[] { "日语传统变换", "Traditional conversion", "従来の変換" },
    ["切換語言"] = new[] { "切换语言", "Switch languages", "言語切り替え" },
    ["單按 Shift 切換語言"] = new[] { "轻按 Shift 切换语言", "Tap Shift to switch languages", "Shift で言語を切り替え" },
    ["切換語言的 Shift"] = new[] { "切换语言的 Shift", "Shift key for switching", "切り替えに使う Shift" },
    ["左右皆可"] = new[] { "左右皆可", "Either", "左右どちらでも" },
    ["左 Shift"] = new[] { "左 Shift", "Left Shift", "左 Shift" },
    ["右 Shift"] = new[] { "右 Shift", "Right Shift", "右 Shift" },
    ["繁簡切換"] = new[] { "繁简切换", "Chinese script", "繁体字・簡体字" },
    ["快捷鍵切換繁簡"] = new[] { "快捷键切换繁简", "Switch scripts with a shortcut", "ショートカットで字体を切り替え" },
    ["繁簡切換鍵"] = new[] { "繁简切换键", "Script shortcut", "字体切り替えキー" },
    ["全半形"] = new[] { "全角/半角", "Character width", "全角・半角" },
    ["Shift+Space 切換全形"] = new[] { "Shift+Space 切换全角", "Toggle width with Shift+Space", "Shift+Space で全角・半角を切り替え" },
    ["標點符號"] = new[] { "标点符号", "Punctuation", "句読点" },
    ["標點組合鍵"] = new[] { "标点组合键", "Punctuation modifier", "句読点の修飾キー" },
    ["表情符號"] = new[] { "表情符号", "Emoji", "絵文字" },
    ["表情符號表"] = new[] { "表情面板", "Emoji picker", "絵文字一覧" },
    ["表情符號表鍵"] = new[] { "表情面板键", "Emoji shortcut", "絵文字キー" },
    ["跨語言轉換（Tab）"] = new[] { "跨语言转换（Tab）", "Language conversion (Tab)", "言語変換（Tab）" },
    ["英文轉中文或日文"] = new[] { "英语转中文或日语", "English to Chinese or Japanese", "英語から中国語・日本語へ" },
    ["中文或日文轉英文"] = new[] { "中文或日语转英语", "Chinese or Japanese to English", "中国語・日本語から英語へ" },
    ["轉換後切換語言"] = new[] { "转换后切换语言", "Switch language after conversion", "変換後に言語を切り替え" },
    ["錄音"] = new[] { "录音", "Recording", "録音" },
    ["語音輸入（Beta）"] = new[] { "语音输入（Beta）", "Voice input (Beta)", "音声入力（ベータ）" },
    ["語音輸入鍵"] = new[] { "语音输入键", "Voice input shortcut", "音声入力キー" },
    ["辨識模型"] = new[] { "识别模型", "Recognition model", "認識モデル" },
    ["語音模型"] = new[] { "语音模型", "Speech model", "音声モデル" },
    ["選字行為"] = new[] { "选字行为", "Candidate selection", "候補選択" },
    ["選字起點"] = new[] { "选字起点", "Selection starts at", "選択開始位置" },
    ["選完跳到下一個可疑處"] = new[] { "选完跳到下一个可疑处", "Jump to next possible error", "次の誤り候補へ移動" },
    ["聯想詞"] = new[] { "联想词", "Predictions", "予測候補" },
    ["操作方式"] = new[] { "操作方式", "Controls", "操作" },
    ["選字鍵"] = new[] { "选字键", "Selection keys", "選択キー" },
    ["數字鍵盤選字"] = new[] { "数字键盘选字", "Select with keypad", "テンキーで選択" },
    ["滾輪捲動候選列"] = new[] { "滚轮滚动候选栏", "Scroll candidates with mouse wheel", "ホイールで候補をスクロール" },
    ["組字與送出"] = new[] { "组字与提交", "Composition and commit", "入力と確定" },
    ["空白鍵"] = new[] { "空格键", "Space", "スペースキー" },
    ["Enter 鍵"] = new[] { "Enter 键", "Enter", "Enter キー" },
    ["加詞後游標"] = new[] { "加词后光标", "Cursor after adding a word", "単語追加後のカーソル" },
    ["顯示與排列"] = new[] { "显示与排列", "Layout", "表示と配置" },
    ["輸入時顯示候選字"] = new[] { "输入时显示候选字", "Show candidates while typing", "入力中に候補を表示" },
    ["候選字排列"] = new[] { "候选字排列", "Candidate layout", "候補の配置" },
    ["每列欄數"] = new[] { "每行列数", "Columns per row", "列数" },
    ["候選列寬度"] = new[] { "候选栏宽度", "Candidate width", "候補の幅" },
    ["顏色與效果"] = new[] { "颜色与效果", "Colors and effects", "色と効果" },
    ["外觀"] = new[] { "外观", "Appearance", "外観" },
    ["主題色"] = new[] { "主题色", "Theme color", "テーマ色" },
    ["顯示切換提示"] = new[] { "显示切换提示", "Show mode indicator", "切り替え通知を表示" },
    ["切換提示色"] = new[] { "切换提示色", "Indicator color", "通知の色" },
    ["顯示全半形底色"] = new[] { "显示全角/半角底色", "Show width background", "全角・半角の背景色を表示" },
    ["整句預覽"] = new[] { "整句预览", "Sentence preview", "文のプレビュー" },
    ["輸入時"] = new[] { "输入时", "While typing", "入力時" },
    ["選字時"] = new[] { "选字时", "While selecting", "選択時" },
    ["獨立輸入視窗"] = new[] { "独立输入窗口", "Separate input window", "独立した入力ウィンドウ" },
    ["個人化學習"] = new[] { "个性化学习", "Personalized learning", "個人学習" },
    ["記住選過的字"] = new[] { "记住选过的字", "Remember selections", "選択を記憶" },
    ["選字紀錄"] = new[] { "选字记录", "Selection history", "選択履歴" },
    ["中文詞庫"] = new[] { "中文词库", "Chinese dictionary", "中国語辞書" },
    ["自訂詞"] = new[] { "自定义词", "Custom words", "ユーザー単語" },
    ["排除詞"] = new[] { "排除词", "Excluded words", "除外単語" },
    ["日文詞庫"] = new[] { "日语词库", "Japanese dictionary", "日本語辞書" },
    ["日文自訂詞"] = new[] { "日语自定义词", "Custom Japanese words", "日本語の登録単語" },
    ["日文排除詞"] = new[] { "日语排除词", "Excluded Japanese words", "日本語の除外単語" },
    ["資料位置"] = new[] { "数据位置", "Data location", "保存場所" },
    ["資料夾"] = new[] { "文件夹", "Folder", "フォルダ" },
    ["本機打字統計"] = new[] { "本机打字统计", "Local typing statistics", "ローカル入力統計" },
    ["單鍵敲擊提醒"] = new[] { "单键敲击提醒", "Keystroke reminder", "打鍵数の通知" },
    ["鍵盤外形"] = new[] { "键盘类型", "Keyboard shape", "キーボード形状" },
    ["鍵帽配置"] = new[] { "键帽配置", "Key layout", "キー配列" },
    ["使用概況"] = new[] { "使用概况", "Usage", "使用状況" },
    ["恢復原廠設定"] = new[] { "恢撤销厂设置", "Restore defaults", "初期設定に戻す" },
    ["自動檢查更新"] = new[] { "自动检查更新", "Check automatically", "自動で更新を確認" },
    ["更新設定"] = new[] { "更新设置", "Update settings", "更新設定" },
    ["Space 選字　　Enter 送出　　單按 Shift 切換語言"] = new[] { "Space 选字　　Enter 提交　　轻按 Shift 切换语言", "Space: choose    Enter: commit    Shift: switch language", "Space で選択　Enter で確定　Shift で言語切替" },
    ["全形"] = new[] { "全角", "Full width", "全角" },
    ["編輯自訂詞…"] = new[] { "编辑自定义词…", "Edit custom words…", "ユーザー単語を編集…" },
    ["編輯排除詞…"] = new[] { "编辑排除词…", "Edit excluded words…", "除外単語を編集…" },
    ["檢查 Project Key 安裝"] = new[] { "检查 Project Key 安装", "Check Project Key installation", "Project Key のインストールを確認" },
    ["更新到 "] = new[] { "更新到 ", "Update to ", "更新先：" },
    ["拼音與雙拼"] = new[] { "拼音和双拼", "Pinyin and Shuangpin", "ピンインと双拼" },
    ["ㄅ半模式"] = new[] { "ㄅ半模式", "BoBan mode", "ㄅ半モード" },
    ["輸入聲調後用方向鍵選字，空白鍵翻頁"] = new[] { "输入声调后用方向键选字，空格键翻页", "After a tone, use arrows to select and Space to page", "声調入力後、矢印で選択、スペースでページ移動" },
    ["ㄕㄉㄜ 直接成「是的」"] = new[] { "ㄕㄉㄜ 直接成“是的”", "Type ㄕㄉㄜ for 是的", "ㄕㄉㄜ で「是的」を入力" },
    ["開啟後無法用數字標聲調"] = new[] { "开启后无法用数字标声调", "Disables tone numbers", "数字による声調入力は無効になります" },
    ["超過上限時，自動送出前面的完整詞，保留後面的音節供修改"] = new[] { "超过上限时，自动提交前面的完整词，保留后面的音节供修改", "Commit earlier words and keep the latest syllables editable", "先頭の単語を確定し、末尾の音節を編集可能にします" },
    ["組字區顯示按下的雙拼鍵，不展開為漢語拼音"] = new[] { "组字区显示按下的双拼键，不展开为汉语拼音", "Show typed keys instead of expanded Pinyin", "ピンインに展開せず、押したキーを表示します" },
    ["ㄨㄇ 成「我們」"] = new[] { "ㄨㄇ 成“我们”", "Type ㄨㄇ for 我們", "ㄨㄇ で「我們」を入力" },
    ["ㄓ/ㄗ、ㄣ/ㄥ 等的字也列出"] = new[] { "ㄓ/ㄗ、ㄣ/ㄥ 等的字也显示", "Include similar sounds such as ㄓ/ㄗ and ㄣ/ㄥ", "ㄓ/ㄗ、ㄣ/ㄥ などの類似音も表示します" },
    ["中文模式直接輸入英文與中英混合詞，如 USB線、CP值、GitHub"] = new[] { "中文模式直接输入英语与中英混合词，如 USB线、CP值、GitHub", "Type English and mixed terms such as USB線, CP值 and GitHub in Chinese mode", "中国語モードで英語や USB線、CP值、GitHub などを入力できます" },
    ["送出後重選注音詞（Shift+Backspace）"] = new[] { "提交后重选注音词（Shift+Backspace）", "Reselect a committed Zhuyin word (Shift+Backspace)", "確定した注音の単語を再選択（Shift+Backspace）" },
    ["中英間加空格"] = new[] { "中英间加空格", "Space between Chinese and English", "中英文の間にスペース" },
    ["關閉後，切換語言時會略過英文"] = new[] { "关闭后，切换语言时会略过英语", "Skip English when disabled", "オフの場合は英語をスキップします" },
    ["切換英文與上次使用的語言。關閉 Shift 切換時可輪流切換所有語言"] = new[] { "切换英语与上次使用的语言。关闭 Shift 切换时可轮流切换所有语言", "Switch between English and the previous language. Cycle through all languages if Shift switching is off.", "英語と前の言語を切り替えます。Shift 切り替えがオフの場合は全言語を順番に切り替えます" },
    ["開頭可當注音時，「up next」列在「next」前"] = new[] { "开头可当注音时，“up next”列在“next”前", "Rank “up next” before “next” when the first letters also match Zhuyin.", "先頭が注音としても読める場合に「next」より「up next」を優先します" },
    ["多一個倉頡模式，以字根輸入中文，用單按 Shift 或 Caps Lock 切換"] = new[] { "多一个仓颉模式，以字根输入中文，用轻按 Shift 或 Caps Lock 切换", "Adds a mode that types Chinese by Cangjie roots. Switch to it with Shift or Caps Lock.", "字根で中国語を入力するモードを追加します。Shift または Caps Lock で切り替えます" },
    ["多一個「あ」模式：打羅馬字、注音或かな成假名與漢字，打錯中、日模式時按 Tab 轉換"] = new[] { "多一个“あ”模式：打罗马字、注音或かな成假名与汉字，打错中、日模式时按 Tab 转换", "Use Romaji, Zhuyin or kana to enter Japanese. Press Tab to correct the input mode.", "ローマ字、注音、かなで日本語を入力。入力モードを間違えたら Tab で変換します" },
    ["停用日文選字學習、打字統計和再變換"] = new[] { "停用日语选字学习、打字统计和再变换", "Disable Japanese learning, statistics and reconversion.", "日本語の学習、統計、再変換を無効にします" },
    ["先顯示假名，按空白鍵才轉換漢字"] = new[] { "先显示假名，按空格键才转换汉字", "Show kana first and press Space to convert to kanji.", "かなを表示してからスペースで漢字に変換します" },
    ["單按回到上次使用的語言，連按可輪流切換已啟用的語言"] = new[] { "轻按回到上次使用的语言，连按可轮流切换已启用的语言", "Tap to return to the previous language. Tap repeatedly to cycle through enabled languages.", "一度押すと前の言語に戻り、連打すると有効な言語を順に切り替えます" },
    ["繁體中文與簡體中文都啟用時可用"] = new[] { "繁体中文与简体中文都启用时可用", "Requires both Traditional and Simplified Chinese.", "繁体字と簡体字の両方を有効にしてください" },
    ["全形時英數與符號打成全形"] = new[] { "全角时英数与符号打成全角", "Use full-width letters, numbers and symbols.", "英数字と記号を全角で入力します" },
    ["中文模式下搭配標點鍵輸入全形標點；選 Ctrl 時，Shift+標點鍵輸入半形"] = new[] { "中文模式下搭配标点键输入全角标点；选 Ctrl 时，Shift+标点键输入半角", "Hold this key for full-width punctuation. With Ctrl selected, Shift produces half-width punctuation.", "このキーで全角の句読点を入力します。Ctrl 選択時は Shift で半角になります" },
    ["半形標點"] = new[] { "半角标点", "Half-width punctuation", "半角の句読点" },
    ["用英文輸入 ji3，按 Tab 成「我」，開日文時 kitte 成「切手」"] = new[] { "用英语输入 ji3，按 Tab 成“我”，开日语时 kitte 成“切手”", "Type ji3 in English and press Tab for 我, or kitte for 切手 with Japanese enabled.", "英語で ji3 と入力し Tab で「我」に変換。日本語が有効なら kitte で「切手」に変換します" },
    ["中文或日文（羅馬字）模式打的 hello 按 Tab 成英文，注音也列入候選"] = new[] { "中文或日语（罗马字）模式打的 hello 按 Tab 成英语，注音也列入候选", "Press Tab to convert hello to English in Chinese or Romaji mode. Zhuyin is also offered.", "中国語・ローマ字モードで hello を Tab で英語に変換。注音も候補に表示します" },
    ["按住語音輸入鍵說話，放開後輸入；連按兩下則持續錄音"] = new[] { "按住语音输入键说话，放开后输入；连双击则持续录音", "Hold to speak and release to insert. Double-tap for continuous recording.", "押しながら話し、離すと入力します。連続録音は二度押しします" },
    ["開啟語音輸入時只用來錄音，App 收不到"] = new[] { "开启语音输入时只用来录音，App 收不到", "While enabled, this key is reserved for recording.", "有効時は録音専用キーになり、アプリには送信されません" },
    ["依輸入模式自動選擇"] = new[] { "依输入模式自动选择", "Automatic by input mode", "入力モードで自動選択" },
    ["自動選擇時，中文用台灣黑熊，英文與日文用 Qwen3-ASR。只下載一個時，各模式都用該模型。"] = new[] { "自动选择时，中文用台湾黑熊，英语与日语用 Qwen3-ASR。只下载一个时，各模式都用该模型。", "Automatic uses BlackBear for Chinese and Qwen3-ASR for English and Japanese. A single installed model serves all modes.", "自動選択では中国語に台湾黒熊、英語と日本語に Qwen3-ASR を使います。1 つだけの場合は全モードで使います。" },
    ["語音輸入使用的模型；可兩個都下載，切換後立即改用"] = new[] { "语音输入使用的模型；可两个都下载，切换后立即改用", "Download both models and switch between them instantly.", "両方のモデルをダウンロードしてすぐに切り替えられます" },
    ["開啟選字時，先選游標前或游標後的詞"] = new[] { "开启选字时，先选光标前或光标后的词", "Select the word before or after the cursor first.", "カーソルの前後どちらの単語から選択するかを指定します" },
    ["選字後移到下一個可能選錯的字"] = new[] { "选字后移到下一个可能选错的字", "Jump to the next possible error after selecting a candidate.", "選択後に次の誤変換候補へ移動します" },
    ["送出後列出常接的詞，Shift 加數字選取"] = new[] { "提交后显示常接的词，Shift 加数字选取", "Show likely next words after committing. Select with Shift and a number.", "確定後に予測候補を表示します。Shift と数字で選択します" },
    ["選字時用這些鍵選取；設為字母時，選字中按這些字母不會接著打字"] = new[] { "选字时用这些键选取；设为字母时，选字中按这些字母不会接着打字", "These keys select candidates. Letter keys will not enter text during selection.", "候補選択に使うキーです。選択中は指定した文字キーで入力できません" },
    ["打字時用數字鍵盤選候選列的字"] = new[] { "打字时用数字键盘选候选栏的字", "Use the numeric keypad to select candidates while typing.", "入力中はテンキーで候補を選択します" },
    ["在候選視窗上捲動時逐列移動"] = new[] { "在候选窗口上滚动时逐行移动", "Scroll one row at a time in the candidate window.", "候補ウィンドウで一行ずつスクロールします" },
    ["組字時按空白鍵的動作；注音還沒打完時一律當作一聲，選「無動作」時按 ↓ 選字"] = new[] { "组字时按空格键的动作；注音还没打完时一律当作一声，选“无动作”时按 ↓ 选字", "Space marks the first tone in incomplete Zhuyin. With no action assigned, use ↓ to select.", "注音の入力途中では第一声になります。動作なしの場合は ↓ で候補を選択します" },
    ["組字時按 Enter 的動作；送出整句會把沒加聲調的音節也換成字"] = new[] { "组字时按 Enter 的动作；提交整句会把没加声调的音节也换成字", "Committing the sentence also converts syllables without tones.", "文全体を確定すると声調のない音節も変換します" },
    ["組字時用 Shift+方向鍵加入自訂詞後的游標位置"] = new[] { "组字时用 Shift+方向键添加自定义词后的光标位置", "Cursor position after adding a word with Shift and arrow keys.", "Shift と矢印で単語を追加した後のカーソル位置です" },
    ["關閉後可按 ↓ 選字，整句預覽仍依下方設定顯示"] = new[] { "关闭后可按 ↓ 选字，整句预览仍依下方设置显示", "When off, press ↓ to select. Sentence preview follows the settings below.", "オフの場合は ↓ で選択します。文のプレビューは下の設定に従います" },
    ["直式一行一個候選字，↑↓ 選字，←→ 換頁"] = new[] { "纵向一行一个候选字，↑↓ 选字，←→ 换页", "In vertical layout, use ↑↓ to select and ←→ to change pages.", "縦表示では ↑↓ で選択し、←→ でページを移動します" },
    ["自動隨候選字長短排列；固定時每格等寬"] = new[] { "自动随候选字长短排列；固定时每格等宽", "Automatic fits each candidate. Fixed uses equal widths.", "自動では候補の長さに合わせ、固定では幅を揃えます" },
    ["模糊需要 KDE、GNOME、niri，或開了輸入法模糊的 Hyprland。"] = new[] { "模糊需要 KDE、GNOME、niri，或开了输入法模糊效果的 Hyprland。", "Blur requires KDE, GNOME, niri or Hyprland with input method blur enabled.", "ぼかしには KDE、GNOME、niri または入力メソッドのぼかしを有効にした Hyprland が必要です。" },
    ["切換語言、全半形或繁簡時，在游標旁顯示目前的模式"] = new[] { "切换语言、全角/半角或繁简时，在光标旁显示当前的模式", "Show the current mode by the cursor when switching language, width or script.", "言語、文字幅、字体を切り替えたときにカーソル付近にモードを表示します" },
    ["切換語言或全形時的浮動提示顏色"] = new[] { "切换语言或全角时的浮动提示颜色", "Color of the language and width indicator.", "言語や全角・半角の切り替え表示の色です" },
    ["關閉後，浮動提示只顯示語言圖示，仍可切換全半形"] = new[] { "关闭后，浮动提示只显示语言图示，仍可切换全角/半角", "When off, show only the language icon. Width switching remains available.", "オフの場合は言語アイコンのみ表示します。文字幅は引き続き切り替えられます" },
    ["候選視窗上方列出整句，標出可疑字"] = new[] { "候选窗口上方显示整句，标出可疑字", "Show the sentence above candidates and highlight possible errors.", "候補の上に文を表示し、誤変換の可能性がある文字を強調します" },
    ["整句只顯示在候選視窗，App 內先放一個空白"] = new[] { "整句只显示在候选窗口，App 内先放一个空格", "Show composition in the candidate window and insert a temporary space in the app.", "文は候補ウィンドウだけに表示し、アプリには一時的に空白を挿入します" },
    ["選過的字之後排在前面"] = new[] { "选过的字之后排在前面", "Rank previously selected words higher.", "以前選択した単語を優先します" },
    ["每行一個詞，可只寫詞或附注音／拼音，如 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ"] = new[] { "每行一个词，可只写词或附注音／拼音，如 小键 ㄒㄧㄠˇ-ㄐㄧㄢˋ", "One word per line, optionally followed by Zhuyin or Pinyin, e.g. 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ", "一行に一語。注音やピンインを追加できます。例：小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ" },
    ["選字時按 Delete 也會加入"] = new[] { "选字时按 Delete 也会添加", "Press Delete during selection to add a word here.", "候補選択中に Delete でも追加できます" },
    ["每行一個詞和讀音，如 漢字 か-ん-じ"] = new[] { "每行一个词和读音，如 汉字 か-ん-じ", "One word and reading per line, e.g. 漢字 か-ん-じ", "一行に単語と読みを入力します。例：漢字 か-ん-じ" },
    ["自訂詞、排除詞與選字紀錄存放處"] = new[] { "自定义词、排除词与选字记录存放处", "Stores custom words, exclusions and selection history.", "登録単語、除外単語、選択履歴の保存場所です" },
    ["鍵盤排列"] = new[] { "键盘布局", "Keyboard layout", "キーボード配列" },
    ["方案"] = new[] { "方案", "Scheme", "方式" },
    ["拼音（Beta）"] = new[] { "拼音（Beta）", "Pinyin (Beta)", "ピンイン（ベータ）" },
    ["大千"] = new[] { "大千", "Standard (Daqian)", "標準（大千）" },
    ["倚天"] = new[] { "倚天", "Eten", "倚天" },
    ["許氏"] = new[] { "许氏", "Hsu", "許氏" },
    ["倚天 26 鍵"] = new[] { "倚天 26 键", "Eten 26", "倚天 26 キー" },
    ["與繁體相同"] = new[] { "与繁体相同", "Same as Traditional", "繁体字と同じ" },
    ["漢語拼音"] = new[] { "汉语拼音", "Hanyu Pinyin", "漢語ピンイン" },
    ["注音二式"] = new[] { "注音二式", "MPS II", "注音符号第二式" },
    ["耶魯拼音"] = new[] { "耶鲁拼音", "Yale", "イェール式" },
    ["華羅拼音"] = new[] { "华罗拼音", "Hua Luo", "華羅式" },
    ["通用拼音"] = new[] { "通用拼音", "Tongyong Pinyin", "通用ピンイン" },
    ["威妥瑪拼音"] = new[] { "威妥玛拼音", "Wade–Giles", "ウェード式" },
    ["國語羅馬字"] = new[] { "国语罗马字", "Gwoyeu Romatzyh", "国語ローマ字" },
    ["拉丁化新文字"] = new[] { "拉丁化新文字", "Latinxua Sin Wenz", "ラテン化新文字" },
    ["郵政式拼音"] = new[] { "邮政式拼音", "Postal romanization", "郵政式" },
    ["法式拼音"] = new[] { "法式拼音", "French romanization", "フランス式" },
    ["德式拼音"] = new[] { "德式拼音", "German romanization", "ドイツ式" },
    ["微軟"] = new[] { "微软", "Microsoft", "マイクロソフト" },
    ["搜狗"] = new[] { "搜狗", "Sogou", "捜狗" },
    ["小鶴"] = new[] { "小鹤", "Xiaohe", "小鶴" },
    ["自然碼"] = new[] { "自然码", "Ziranma", "自然碼" },
    ["紫光"] = new[] { "紫光", "Ziguang", "紫光" },
    ["智能 ABC"] = new[] { "智能 ABC", "Intelligent ABC", "智能 ABC" },
    ["拼音加加"] = new[] { "拼音加加", "Pinyin Jiajia", "拼音加加" },
    ["國標"] = new[] { "国标", "GB standard", "中国国家標準" },
    ["不限"] = new[] { "不限", "Unlimited", "制限なし" },
    ["羅馬字（shi：し）"] = new[] { "罗马字（shi：し）", "Romaji (shi → し)", "ローマ字（shi → し）" },
    ["注音（ㄒㄧ：し）"] = new[] { "注音（ㄒㄧ：し）", "Zhuyin (ㄒㄧ → し)", "注音（ㄒㄧ → し）" },
    ["JIS かな（d：し）"] = new[] { "JIS かな（d：し）", "JIS kana (d → し)", "JIS かな（d → し）" },
    ["游標後（Windows）"] = new[] { "光标后（Windows）", "After cursor (Windows)", "カーソルの後ろ（Windows）" },
    ["游標前（macOS）"] = new[] { "光标前（macOS）", "Before cursor (macOS)", "カーソルの前（macOS）" },
    ["自訂"] = new[] { "自定义", "Custom", "カスタム" },
    ["自訂選字鍵"] = new[] { "自定义选字键", "Custom selection keys", "候補選択キーのカスタマイズ" },
    ["輸入空白"] = new[] { "输入空格", "Insert space", "スペースを入力" },
    ["送出整句"] = new[] { "提交整句", "Commit sentence", "文全体を確定" },
    ["無動作"] = new[] { "无动作", "Do nothing", "何もしない" },
    ["原樣送出"] = new[] { "原样提交", "Commit as typed", "そのまま確定" },
    ["移到選取尾端"] = new[] { "移到选取尾端", "End of selection", "選択範囲の末尾" },
    ["移到句尾"] = new[] { "移到句尾", "End of sentence", "文末" },
    ["停在原地"] = new[] { "停在原地", "Keep position", "移動しない" },
    ["橫式"] = new[] { "横向", "Horizontal", "横並び" },
    ["直式"] = new[] { "纵向", "Vertical", "縦並び" },
    ["自動"] = new[] { "自动", "Automatic", "自動" },
    ["固定"] = new[] { "固定", "Fixed", "固定" },
    ["淺色"] = new[] { "浅色", "Light", "ライト" },
    ["深色"] = new[] { "深色", "Dark", "ダーク" },
    ["模糊"] = new[] { "模糊", "Blur", "ぼかし" },
    ["永遠"] = new[] { "永远", "Always", "常に表示" },
    ["有可疑字時"] = new[] { "有可疑字时", "Only for possible errors", "誤変換の可能性がある場合のみ" },
    ["依鍵盤外形"] = new[] { "依键盘类型", "Match keyboard", "キーボードに合わせる" },
    ["美式 QWERTY"] = new[] { "美式 QWERTY", "US QWERTY", "米国 QWERTY" },
    ["德文 QWERTZ"] = new[] { "德文 QWERTZ", "German QWERTZ", "ドイツ語 QWERTZ" },
    ["法文 AZERTY"] = new[] { "法文 AZERTY", "French AZERTY", "フランス語 AZERTY" },
    ["日文 JIS"] = new[] { "日语 JIS", "Japanese JIS", "日本語 JIS" },
    ["隱藏字母與符號"] = new[] { "隐藏字母与符号", "Hide letters and symbols", "英字と記号を非表示" },
    ["少"] = new[] { "少", "Low", "少" },
    ["多"] = new[] { "多", "High", "多" },
    ["鍵盤熱力圖"] = new[] { "键盘热力图", "Keyboard heat map", "キーボードのヒートマップ" },
    ["手指負荷估算（主鍵區，不含空白鍵）"] = new[] { "手指负荷估算（主键区，不含空格键）", "Estimated finger load (main keys, excluding Space)", "指ごとの推定負荷（メインキーのみ、スペースを除く）" },
    ["最近 7 個使用日 · 擊鍵數"] = new[] { "最近 7 个使用日 · 击键数", "Keystrokes on the last 7 active days", "直近の使用日 7 日間の打鍵数" },
    ["左手"] = new[] { "左手", "Left hand", "左手" },
    ["右手"] = new[] { "右手", "Right hand", "右手" },
    ["點選按鍵查看次數"] = new[] { "点击按键查看次数", "Select a key to see its count", "キーを選択して打鍵数を確認" },
    ["累計擊鍵"] = new[] { "累计击键次数", "Total keystrokes", "総打鍵数" },
    ["送出字數"] = new[] { "提交字数", "Characters entered", "入力文字数" },
    ["退格率"] = new[] { "退格率", "Backspace rate", "バックスペース使用率" },
    ["只計算小鍵收到的按鍵和送出字數。不儲存文字、按鍵順序或上傳資料"] = new[] { "只计算小键收到的按键和提交字数。不保存文字、按键顺序或上传数据", "Only keystrokes and committed characters are counted. Text and key sequences are never saved. No data is uploaded.", "打鍵数と確定した文字数のみを集計します。入力内容やキーの順序は保存せず、データも送信しません。" },
    ["各鍵累計達到指定次數時提醒，僅供估算"] = new[] { "各键累计达到指定次数时提醒，仅供估算", "Notify when a key reaches the estimated count.", "各キーが指定の打鍵数に達すると通知します。回数は目安です。" },
    ["只影響統計顯示，不改變輸入方式"] = new[] { "只影响统计显示，不改变输入方式", "Only changes the statistics display.", "統計の表示だけを変更します。" },
    ["尚無統計。開啟後打字，再切回這裡更新。"] = new[] { "尚无统计。开启后打字，再切回这里更新。", "No statistics yet. Enable tracking, type, then return here.", "統計はまだありません。有効にして入力し、この画面に戻ってください。" },
    ["無法讀取統計"] = new[] { "无法读取统计", "Couldn’t read statistics", "統計を読み込めません" },
    ["無法清除統計"] = new[] { "无法清除统计", "Couldn’t clear statistics", "統計を消去できません" },
    ["清除統計…"] = new[] { "清除统计…", "Clear statistics…", "統計を消去…" },
    ["清除所有打字統計？"] = new[] { "清除所有打字统计？", "Clear all typing statistics?", "入力統計をすべて消去しますか？" },
    ["此操作無法復原。"] = new[] { "此操作无法撤销。", "This can’t be undone.", "この操作は取り消せません。" },
    ["清除"] = new[] { "清除", "Clear", "消去" },
    ["清除紀錄"] = new[] { "清除记录", "Clear history", "履歴を消去" },
    ["編輯…"] = new[] { "编辑…", "Edit…", "編集…" },
    ["顯示"] = new[] { "显示", "Show", "表示" },
    ["恢復…"] = new[] { "恢复…", "Reset…", "リセット…" },
    ["恢復設定"] = new[] { "恢复设置", "Reset settings", "設定をリセット" },
    ["一併刪除資料"] = new[] { "一并删除数据", "Also delete data", "データも削除" },
    ["恢復原廠設定？"] = new[] { "恢撤销厂设置？", "Restore default settings?", "設定を初期状態に戻しますか？" },
    ["設定將改回預設值。「一併刪除資料」另刪除自訂詞、排除詞、選字紀錄與打字統計，無法復原；下載的選字模型保留。"] = new[] { "设置将改回默认值。“一并删除数据”另删除自定义词、排除词、选字记录与打字统计，无法撤销；下载的选字模型保留。", "Settings will return to their defaults. “Also delete data” permanently deletes custom and excluded words, selection history and typing statistics. Downloaded models are kept.", "設定を初期状態に戻します。「データも削除」を選ぶと登録単語、除外単語、選択履歴、入力統計も削除され、復元できません。ダウンロード済みのモデルは残ります。" },
    ["重設"] = new[] { "重置", "Reset", "リセット" },
    ["取消"] = new[] { "取消", "Cancel", "キャンセル" },
    ["好"] = new[] { "确定", "OK", "OK" },
    ["重試"] = new[] { "重试", "Retry", "再試行" },
    ["無法開啟"] = new[] { "无法开启", "Couldn’t open", "開けません" },
    ["儲存"] = new[] { "保存", "Save", "保存" },
    ["無法儲存"] = new[] { "无法保存", "Couldn’t save", "保存できません" },
    ["Fcitx5 沒有回應，設定沒有改變。"] = new[] { "Fcitx5 无响应，设置没有改变。", "Fcitx5 didn’t respond. Settings are unchanged.", "Fcitx5 が応答しないため、設定は変更されませんでした。" },
    ["找不到資料夾"] = new[] { "找不到文件夹", "Folder not found", "フォルダが見つかりません" },
    ["無法刪除資料"] = new[] { "无法删除数据", "Couldn’t delete data", "データを削除できません" },
    ["設定已恢復，自訂詞、排除詞或選字紀錄仍在資料夾中。"] = new[] { "设置已恢复，自定义词、排除词或选字记录仍在文件夹中。", "Settings were reset. Some custom words, exclusions or history remain in the folder.", "設定をリセットしました。登録単語、除外単語、選択履歴の一部がフォルダに残っています。" },
    ["每日在背景檢查新版本，有更新時於輸入法選單提示"] = new[] { "每日在后台检查新版本，有更新时于输入法菜单提示", "Check daily in the background and show available updates in the input method menu.", "毎日バックグラウンドで更新を確認し、入力メソッドのメニューで通知します。" },
    ["歷史更新紀錄"] = new[] { "历史更新记录", "Version history", "更新履歴" },
    ["專案資訊"] = new[] { "专案资讯", "Project information", "プロジェクト情報" },
    ["自我診斷"] = new[] { "自我诊断", "Diagnostics", "自己診断" },
    ["複製診斷資訊"] = new[] { "复制诊断资讯", "Copy diagnostics", "診断情報をコピー" },
    ["僅在本機產生。分享前請確認內容。"] = new[] { "仅在本机产生。分享前请确认内容。", "Generated locally. Review before sharing.", "端末内で生成されます。共有前に内容を確認してください。" },
    ["無法複製"] = new[] { "无法复制", "Copy failed", "コピーできませんでした" },
    ["版本"] = new[] { "版本", "Version", "バージョン" },
    ["贊助 Project Key"] = new[] { "赞助 Project Key", "Support Project Key", "Project Key を支援" },
    ["隱私權政策"] = new[] { "隐私权政策", "Privacy Policy", "プライバシーポリシー" },
    ["授權"] = new[] { "许可", "License", "ライセンス" },
    ["引擎與詞庫"] = new[] { "引擎与词库", "Engine and dictionaries", "エンジンと辞書" },
    ["貢獻者"] = new[] { "贡献者", "Contributors", "貢献者" },
    ["程式碼貢獻"] = new[] { "代码贡献", "Code contributions", "コードの貢献" },
    ["問題回報與建議"] = new[] { "问题回报与建议", "Bug reports and feedback", "不具合報告とご意見" },
    ["額外協助"] = new[] { "额外协助", "Additional help", "特別協力" },
    ["讀不到設定：Fcitx5 沒有在執行，或沒有安裝 Project Key。"] = new[] { "读不到设置：Fcitx5 未运行，或没有安装 Project Key。", "Settings unavailable. Start Fcitx5 or install Project Key.", "設定を読み込めません。Fcitx5 を起動するか、Project Key をインストールしてください。" },
    ["歡迎視窗"] = new[] { "欢迎窗口", "Welcome window", "ようこそ画面" },
    ["大小"] = new[] { "大小", "Size", "サイズ" },
    ["比例"] = new[] { "比例", "Scale", "拡大率" },
    ["開啟設定"] = new[] { "开启设置", "Open Settings", "設定を開く" },
    ["在 Finder 顯示"] = new[] { "在 Finder 显示", "Show in Finder", "Finder に表示" },
    ["複製路徑"] = new[] { "复制路径", "Copy path", "パスをコピー" },
    ["快速加入"] = new[] { "快速添加", "Quick add", "すばやく追加" },
    ["要求權限…"] = new[] { "要求权限…", "Request access…", "アクセスを要求…" },
    ["輔助使用權限"] = new[] { "辅助使用权限", "Accessibility access", "アクセシビリティの許可" },
    ["麥克風"] = new[] { "麦克风", "Microphone", "マイク" },
    ["已授權"] = new[] { "已许可", "Allowed", "許可済み" },
    ["未授權"] = new[] { "未许可", "Not allowed", "未許可" },
    ["請先切換至 Project Key"] = new[] { "请先切换至 Project Key", "Switch to Project Key first", "先に Project Key に切り替えてください" },
    ["防止 Electron 等 App 誤觸 ⇥"] = new[] { "防止 Electron 等 App 误触 ⇥", "Prevent unintended Tab actions in Electron and other apps", "Electron などのアプリで意図しない Tab 操作を防ぐ" },
    ["在系統層級攔截 ⇥，避免轉換或送出時同時觸發 App 的 Tab 動作；需授予「輔助使用」權限"] = new[] { "在系统层级拦截 ⇥，避免转换或提交时同时触发 App 的 Tab 动作；需授予“辅助使用”权限", "Intercept Tab during conversion or commit so the app doesn’t also respond. Requires Accessibility access.", "変換や確定時にアプリ側の Tab 操作を防ぎます。アクセシビリティの許可が必要です。" },
    ["僅在有組字或出現 ⇥ 轉換提示時攔截 ⇥，一般按 ⇥ 不受影響"] = new[] { "仅在有组字或出现 ⇥ 转换提示时拦截 ⇥，一般按 ⇥ 不受影响", "Only intercept Tab during composition or when a conversion hint appears.", "入力中または変換のヒントが表示されたときだけ Tab を処理します。" },
    ["無法加入，請到「設定 > 時間與語言 > 語言與地區」新增鍵盤"] = new[] { "无法添加，请到“设置 > 时间与语言 > 语言与地区”新增键盘", "Couldn’t add the keyboard. Go to Settings > Time & language > Language & region.", "キーボードを追加できませんでした。「設定」>「時刻と言語」>「言語と地域」で追加してください。" },
    ["無法加入，請到「設定 > 時間與語言 > 語言」新增鍵盤"] = new[] { "无法添加，请到“设置 > 时间与语言 > 语言”新增键盘", "Couldn’t add the keyboard. Go to Settings > Time & Language > Language.", "キーボードを追加できませんでした。「設定」>「時刻と言語」>「言語」で追加してください。" },
    ["未安裝"] = new[] { "未安装", "Not installed", "未インストール" },
    ["已安裝"] = new[] { "已安装", "Installed", "インストール済み" },
    ["下載未完成"] = new[] { "下载未完成", "Incomplete download", "ダウンロード未完了" },
    ["未下載"] = new[] { "未下载", "Not downloaded", "未ダウンロード" },
    ["重新下載"] = new[] { "重新下载", "Download again", "再ダウンロード" },
    ["下載"] = new[] { "下载", "Download", "ダウンロード" },
    ["下載中 "] = new[] { "下载中 ", "Downloading ", "ダウンロード中" },
    ["下載中 0%"] = new[] { "下载中 0%", "Downloading 0%", "ダウンロード中 0%" },
    ["下載失敗"] = new[] { "下载失败", "Download failed", "ダウンロードに失敗しました" },
    ["檢查失敗"] = new[] { "检查失败", "Check failed", "確認に失敗しました" },
    ["無法下載"] = new[] { "无法下载", "Couldn’t download", "ダウンロードできません" },
    ["移除"] = new[] { "删除", "Remove", "削除" },
    ["無法移除"] = new[] { "无法删除", "Couldn’t remove", "削除できません" },
    ["台灣黑熊"] = new[] { "台湾黑熊", "BlackBear", "台湾黒熊" },
    ["台灣黑熊 BlackBear-ASR"] = new[] { "台湾黑熊 BlackBear-ASR", "BlackBear-ASR", "台湾黒熊 BlackBear-ASR" },
    ["移除台灣黑熊？"] = new[] { "删除台湾黑熊？", "Remove BlackBear?", "台湾黒熊を削除しますか？" },
    ["移除 Qwen3-ASR？"] = new[] { "删除 Qwen3-ASR？", "Remove Qwen3-ASR?", "Qwen3-ASR を削除しますか？" },
    ["將刪除此模型的所有版本與未完成的下載。重新下載後即可再次使用。"] = new[] { "将删除此模型的所有版本与未完成的下载。重新下载后即可再次使用。", "All versions and partial downloads will be deleted. Download the model again to use it.", "すべてのバージョンと未完了のダウンロードを削除します。再ダウンロードするとまた使えます。" },
    ["更新內容"] = new[] { "更新内容", "Release notes", "更新内容" },
    ["在 GitHub 查看完整發行說明"] = new[] { "在 GitHub 查看完整发行说明", "View full release notes on GitHub", "GitHub でリリースノートを読む" },
    ["（目前版本）"] = new[] { "（当前版本）", " (current version)", "（現在のバージョン）" },
    ["目前版本"] = new[] { "当前版本", "Current version", "現在のバージョン" },
    ["目前版本 v"] = new[] { "当前版本 v", "Current version v", "現在のバージョン v" },
    ["有新版本可更新 v"] = new[] { "有新版本可更新 v", "Update available: v", "新しいバージョン v" },
    ["已是最新版本 v"] = new[] { "已是最新版本 v", "Up to date · v", "最新バージョン v" },
    ["正在檢查更新…"] = new[] { "正在检查更新…", "Checking for updates…", "アップデートを確認中…" },
    ["檢查中…"] = new[] { "检查中…", "Checking…", "確認中…" },
    ["檢查更新"] = new[] { "检查更新", "Check for updates", "アップデートを確認" },
    ["無法檢查更新"] = new[] { "无法检查更新", "Couldn’t check for updates", "アップデートを確認できません" },
    ["無法連線至更新伺服器或達到查詢上限"] = new[] { "无法连接至更新服务器或达到查询上限", "The server is unreachable or the request limit was reached.", "サーバーに接続できないか、リクエストの上限に達しました。" },
    ["目前沒有可用的更新"] = new[] { "当前没有可用的更新", "No updates available", "利用可能なアップデートはありません" },
    ["新版有什麼"] = new[] { "新版有什么", "What’s new", "新機能" },
    ["下載頁"] = new[] { "下载页", "Downloads", "ダウンロードページ" },
    ["無法驗證更新來源"] = new[] { "无法验证更新来源", "Couldn’t verify update source", "更新元を確認できません" },
    ["缺少有效的更新連結或 SHA-256 校驗碼，請至 GitHub 手動更新"] = new[] { "缺少有效的更新连结或 SHA-256 校验码，请至 GitHub 手动更新", "Missing update URL or SHA-256 checksum. Update manually on GitHub.", "有効な URL または SHA-256 チェックサムがありません。GitHub から手動で更新してください。" },
    ["無法啟動更新"] = new[] { "无法启动更新", "Couldn’t start update", "更新を開始できません" },
    ["正在更新…"] = new[] { "正在更新…", "Updating…", "更新中…" },
    ["準備開始更新…"] = new[] { "准备开始更新…", "Preparing update…", "更新を準備中…" },
    ["更新完成，正在重新啟動 Fcitx5…"] = new[] { "更新完成，正在重启 Fcitx5…", "Update complete. Restarting Fcitx5…", "更新が完了しました。Fcitx5 を再起動中…" },
    ["已更新完成"] = new[] { "已更新完成", "Update complete", "更新完了" },
    ["請重新開啟設定視窗"] = new[] { "请重新开启设置窗口", "Reopen the settings window", "設定画面を開き直してください" },
    ["無法更新"] = new[] { "无法更新", "Update failed", "更新に失敗しました" },
    ["詳細記錄在 ~/.cache/projectkey-update.log"] = new[] { "详细记录在 ~/.cache/projectkey-update.log", "See ~/.cache/projectkey-update.log for details.", "詳細は ~/.cache/projectkey-update.log をご覧ください。" },
    ["複製指令"] = new[] { "复制指令", "Copy command", "コマンドをコピー" },
    ["已複製"] = new[] { "已复制", "Copied", "コピーしました" },
    ["正在下載更新…"] = new[] { "正在下载更新…", "Downloading update…", "アップデートをダウンロード中…" },
    ["正在安裝並重啟輸入法…"] = new[] { "正在安装并重启输入法…", "Installing and restarting the input method…", "インストールして入力メソッドを再起動中…" },
    ["無法完成更新"] = new[] { "无法完成更新", "Couldn’t finish updating", "更新を完了できません" },
    ["請重試，或前往下載頁手動安裝"] = new[] { "请重试，或前往下载页手动安装", "Try again or install manually from the downloads page.", "再試行するか、ダウンロードページから手動でインストールしてください。" },
    ["複製 brew 指令"] = new[] { "复制 brew 指令", "Copy brew command", "brew コマンドをコピー" },
    ["已複製 brew 指令"] = new[] { "已复制 brew 指令", "Copied brew command", "brew コマンドをコピーしました" },
    ["複製 scoop 指令"] = new[] { "复制 scoop 指令", "Copy Scoop command", "Scoop コマンドをコピー" },
    ["正在下載更新檔案…"] = new[] { "正在下载更新文件…", "Downloading update…", "更新ファイルをダウンロード中…" },
    ["安裝中…"] = new[] { "安装中…", "Installing…", "インストール中…" },
    ["正在驗證 SHA-256 並安裝更新（可能需要系統管理員權限）…"] = new[] { "正在验证 SHA-256 并安装更新（可能需要系统管理员权限）…", "Verifying SHA-256 and installing the update. Administrator access may be required.", "SHA-256 を検証して更新をインストール中です。管理者権限が必要な場合があります。" },
    ["安裝已取消或失敗，請重試"] = new[] { "安装已取消或失败，请重试", "Installation canceled or failed. Try again.", "インストールがキャンセルされたか失敗しました。再試行してください。" },
    ["下載或安裝失敗，請重試"] = new[] { "下载或安装失败，请重试", "Download or installation failed. Try again.", "ダウンロードまたはインストールに失敗しました。再試行してください。" },
    ["暫不支援"] = new[] { "暂不支持", "Not supported yet", "現在未対応" },
    ["約 1 GB"] = new[] { "约 1 GB", "About 1 GB", "約 1 GB" },
    ["OpenFormosa 開發，聽得懂臺灣國語；約 1.5 GB"] = new[] { "OpenFormosa 开发，听得懂台湾国语；约 1.5 GB", "Developed by OpenFormosa for Taiwanese Mandarin. About 1.5 GB.", "OpenFormosa が開発した台湾華語対応モデル。約 1.5 GB。" },
    ["Acrylic 透出後方視窗"] = new[] { "Acrylic 透出后方窗口", "Acrylic shows windows behind the panel.", "Acrylic は背後のウィンドウを透かします。" },
    ["Acrylic 透出後方視窗；Mica 與 Mica Alt 帶入桌布色調"] = new[] { "Acrylic 透出后方窗口；Mica 与 Mica Alt 带入壁纸色调", "Acrylic shows windows behind the panel. Mica and Mica Alt use wallpaper colors.", "Acrylic は背後のウィンドウを透かし、Mica と Mica Alt は壁紙の色を反映します。" },
    ["與繁體中文都開啟時預設輸出簡體，可用選單或快捷鍵切回繁體"] = new[] { "与繁体中文都开启时默认输出简体，可用菜单或快捷键切回繁体", "When both scripts are enabled, Simplified is the default. Use the menu or shortcut to switch back.", "両方を有効にすると簡体字が既定になります。メニューやショートカットで繁体字に戻せます。" },
    ["按 ~ 開啟；關閉時直接打出～"] = new[] { "按 ~ 开启；关闭时直接打出～", "Press ~ to open. When off, type ～ directly.", "~ で開きます。オフの場合は ～ を入力します。" },
    ["點擊後按下想設定的組合鍵或功能鍵（Esc 取消）"] = new[] { "点击后按下想设置的组合键或功能键（Esc 取消）", "Click, then press a shortcut or function key. Esc cancels.", "クリックしてキーの組み合わせまたはファンクションキーを押します。Esc でキャンセルします。" },
    ["點擊後按下想設定的單鍵或組合鍵（Esc 取消）；開啟語音輸入時，這個鍵只用來錄音，App 收不到"] = new[] { "点击后按下想设置的单键或组合键（Esc 取消）；开启语音输入时，这个键只用来录音，App 收不到", "Click and press a key or shortcut. Esc cancels. While voice input is on, the key is reserved for recording.", "クリックしてキーまたは組み合わせを押します。Esc でキャンセルします。音声入力が有効な間は録音専用です。" },
    ["2 個音節"] = new[] { "2 个音节", "2 syllables", "2 音節" },
    ["4 個音節"] = new[] { "4 个音节", "4 syllables", "4 音節" },
    ["8 個音節"] = new[] { "8 个音节", "8 syllables", "8 音節" },
    ["16 個音節"] = new[] { "16 个音节", "16 syllables", "16 音節" },
    ["32 個音節"] = new[] { "32 个音节", "32 syllables", "32 音節" },
    ["1,000 萬次"] = new[] { "1,000 万次", "10 million", "1,000 万回" },
    ["2,000 萬次"] = new[] { "2,000 万次", "20 million", "2,000 万回" },
    ["5,000 萬次"] = new[] { "5,000 万次", "50 million", "5,000 万回" },
    ["8,000 萬次"] = new[] { "8,000 万次", "80 million", "8,000 万回" },
    ["1 億次"] = new[] { "1 亿次", "100 million", "1 億回" },
    ["⇪ 切換英文"] = new[] { "⇪ 切换英语", "Switch to English with ⇪", "⇪ で英語に切り替え" },
    ["單按 ⇧ 切換語言"] = new[] { "轻按 ⇧ 切换语言", "Tap ⇧ to switch languages", "⇧ で言語を切り替え" },
    ["切換語言的 ⇧"] = new[] { "切换语言的 ⇧", "⇧ key for switching", "切り替えに使う ⇧" },
    ["左 ⇧"] = new[] { "左 ⇧", "Left ⇧", "左 ⇧" },
    ["右 ⇧"] = new[] { "右 ⇧", "Right ⇧", "右 ⇧" },
    ["跨語言轉換（⇥）"] = new[] { "跨语言转换（⇥）", "Language conversion (⇥)", "言語変換（⇥）" },
    ["切換英文與上次使用的語言。關閉 ⇧ 切換時可輪流切換所有語言"] = new[] { "切换英语与上次使用的语言。关闭 ⇧ 切换时可轮流切换所有语言", "Switch between English and the previous language. Cycle through all languages if ⇧ switching is off.", "英語と前の言語を切り替えます。⇧ 切り替えがオフの場合は全言語を順番に切り替えます" },
    ["多一個倉頡模式，以字根輸入中文，用單按 ⇧ 或 ⇪ 切換"] = new[] { "多一个仓颉模式，以字根输入中文，用轻按 ⇧ 或 ⇪ 切换", "Adds a mode that types Chinese by Cangjie roots. Switch to it with ⇧ or ⇪.", "字根で中国語を入力するモードを追加します。⇧ または ⇪ で切り替えます" },
    ["多一個「あ」模式：打羅馬字、注音或かな成假名與漢字，打錯中、日模式時按 ⇥ 轉換"] = new[] { "多一个“あ”模式：打罗马字、注音或かな成假名与汉字，打错中、日模式时按 ⇥ 转换", "Use Romaji, Zhuyin or kana to enter Japanese. Press ⇥ to correct the input mode.", "ローマ字、注音、かなで日本語を入力。入力モードを間違えたら ⇥ で変換します" },
    ["用英文輸入 ji3，按 ⇥ 成「我」，開日文時 kitte 成「切手」"] = new[] { "用英语输入 ji3，按 ⇥ 成“我”，开日语时 kitte 成“切手”", "Type ji3 in English and press ⇥ for 我, or kitte for 切手 with Japanese enabled.", "英語で ji3 と入力し ⇥ で「我」に変換。日本語が有効なら kitte で「切手」に変換します" },
    ["中文或日文（羅馬字）模式打的 hello 按 ⇥ 成英文，注音也列入候選"] = new[] { "中文或日语（罗马字）模式打的 hello 按 ⇥ 成英语，注音也列入候选", "Press ⇥ to convert hello to English in Chinese or Romaji mode. Zhuyin is also offered.", "中国語・ローマ字モードで hello を ⇥ で英語に変換。注音も候補に表示します" },
    ["送出後列出常接的詞，⇧ 加數字選取"] = new[] { "提交后显示常接的词，⇧ 加数字选取", "Show likely next words after committing. Select with ⇧ and a number.", "確定後に予測候補を表示します。⇧ と数字で選択します" },
    ["組字時用 ⇧+方向鍵加入自訂詞後的游標位置"] = new[] { "组字时用 ⇧+方向键添加自定义词后的光标位置", "Cursor position after adding a word with ⇧ and arrow keys.", "⇧ と矢印で単語を追加した後のカーソル位置です" },
    ["選字時按 ⌦ 也會加入"] = new[] { "选字时按 ⌦ 也会添加", "Press ⌦ during selection to add a word here.", "候補選択中に ⌦ でも追加できます" },
    ["已下載 "] = new[] { "已下载 ", "Downloaded: ", "ダウンロード済み：" },
    ["未設定"] = new[] { "未设置", "Not set", "未設定" },
    ["請按壓組合鍵"] = new[] { "请按压组合键", "Press a shortcut", "キーの組み合わせを押してください" },
    ["請改用功能鍵、修飾鍵或組合鍵"] = new[] { "请改用功能键、修饰键或组合键", "Use a function key, modifier or shortcut", "ファンクションキー、修飾キー、またはキーの組み合わせを使ってください" },
    ["請改用功能鍵或組合鍵"] = new[] { "请改用功能键或组合键", "Use a function key or shortcut", "ファンクションキーまたはキーの組み合わせを使ってください" },
    ["青綠"] = new[] { "青绿", "Teal", "青緑" },
    ["藍"] = new[] { "蓝", "Blue", "青" },
    ["紫"] = new[] { "紫", "Purple", "紫" },
    ["粉"] = new[] { "粉", "Pink", "ピンク" },
    ["橘"] = new[] { "橘", "Orange", "オレンジ" },
    ["綠"] = new[] { "绿", "Green", "緑" },
    ["石墨"] = new[] { "石墨", "Graphite", "グラファイト" },
    ["白"] = new[] { "白", "White", "白" },
    ["跟隨主題色"] = new[] { "跟随主题色", "Match accent color", "アクセントカラーに合わせる" },
    ["其他按鍵　"] = new[] { "其他按键　", "Other keys: ", "その他のキー：" },
    ["由 Homebrew 管理"] = new[] { "由 Homebrew 管理", "Managed by Homebrew", "Homebrew で管理" },
    ["由 Scoop 管理"] = new[] { "由 Scoop 管理", "Managed by Scoop", "Scoop で管理" },
    ["直接安裝（pkg／zip）"] = new[] { "直接安装（pkg／zip）", "Direct install (pkg/zip)", "直接インストール（pkg／zip）" },
    ["直接安裝（install.ps1 自動升級）"] = new[] { "直接安装（install.ps1 自动升级）", "Direct install (automatic updates via install.ps1)", "直接インストール（install.ps1 で自動更新）" },
    ["透過 install.sh（pkexec）升級"] = new[] { "透过 install.sh（pkexec）升级", "Update via install.sh (pkexec)", "install.sh（pkexec）で更新" },
    ["Homebrew 從原始碼建置，約需幾分鐘…"] = new[] { "Homebrew 从原始码建置，约需几分钟…", "Homebrew is building from source. This may take a few minutes…", "Homebrew でソースからビルド中です。数分かかる場合があります…" },
    ["正在透過 install.sh 更新（可能需要輸入系統密碼）…"] = new[] { "正在透过 install.sh 更新（可能需要输入系统密码）…", "Updating with install.sh. You may be asked for your password…", "install.sh で更新中です。パスワードを求められることがあります…" },
    ["檢查失敗，重試"] = new[] { "检查失败，重试", "Check failed. Retry", "確認に失敗しました。再試行" },
    ["下載失敗，重試"] = new[] { "下载失败，重试", "Download failed. Retry", "ダウンロードに失敗しました。再試行" },
    ["無法儲存：Fcitx5 沒有回應，設定沒有改變。"] = new[] { "无法保存：Fcitx5 无响应，设置没有改变。", "Couldn’t save. Fcitx5 didn’t respond. Settings are unchanged.", "Fcitx5 が応答しないため、設定を保存できませんでした。" },
    ["清除所有打字統計？此操作無法復原。"] = new[] { "清除所有打字统计？此操作无法撤销。", "Clear all typing statistics? This can’t be undone.", "入力統計をすべて消去しますか？この操作は取り消せません。" },
    ["⇧ Space 切換全形"] = new[] { "⇧ Space 切换全角", "Toggle character width with ⇧ Space", "⇧ Space で全角・半角を切り替え" },
    ["中文模式下搭配標點鍵輸入全形標點；選 ⌃ 時，⇧ 加標點鍵輸入半形"] = new[] { "中文模式下搭配标点键输入全角标点；选 ⌃ 时，⇧ 加标点键输入半角", "Hold this key for full-width punctuation. With ⌃ selected, ⇧ produces half-width punctuation.", "このキーで全角の句読点を入力します。⌃ 選択時は ⇧ で半角になります。" },
    ["macOS 27.3 不支援直接拖進清單；請先在系統設定按「+」，再把右側圖示拖進選檔視窗，或按 ⌘⇧G 貼上路徑"] = new[] { "macOS 27.3 不支持直接拖进清单；请先在系统设置按“+”，再把右侧图示拖进选档窗口，或按 ⌘⇧G 贴上路径", "On macOS 27.3, click + in System Settings, then drag the icon into the file dialog or press ⌘⇧G and paste the path.", "macOS 27.3 ではシステム設定で「+」をクリックし、右のアイコンをファイル選択画面にドラッグするか、⌘⇧G でパスを貼り付けてください。" },
    ["若清單中找不到 Project Key，可直接將右側圖示拖進系統設定清單，或在 Finder 顯示"] = new[] { "若清单中找不到 Project Key，可直接将右侧图示拖进系统设置清单，或在 Finder 显示", "If Project Key is missing, drag the icon into the list in System Settings or reveal it in Finder.", "Project Key が見つからない場合は、右のアイコンをシステム設定のリストにドラッグするか、Finder に表示してください。" },
    ["繁體中文輸入方式"] = new[] { "繁体中文输入方式", "Traditional Chinese input method", "繁体字中国語の入力方式" },
    ["簡體中文輸入方式"] = new[] { "简体中文输入方式", "Simplified Chinese input method", "簡体字中国語の入力方式" },
    ["已展開"] = new[] { "已展开", "Expanded", "展開済み" },
    ["已收合"] = new[] { "已收合", "Collapsed", "折りたたみ済み" },
    ["選單鍵"] = new[] { "菜单键", "Menu key", "メニューキー" },
    ["羅馬字"] = new[] { "罗马字", "Romaji", "ローマ字" },
    ["按 %s 開啟；~ 直接打出～"] = new[] { "按 %s 开启；~ 直接打出～", "Press %s to open. The ~ key types ～.", "%s で開きます。~ キーで ～ を入力します。" },
    ["驗證 SHA-256 並套用新版"] = new[] { "验证 SHA-256 并应用新版", "Verifying SHA-256 and applying the update", "SHA-256 を検証してアップデートを適用中" },
    ["進度 "] = new[] { "进度 ", "Progress: ", "進行状況：" },
    ["左 "] = new[] { "左 ", "Left ", "左" },
    ["右 "] = new[] { "右 ", "Right ", "右" },
    ["關閉視窗"] = new[] { "关闭窗口", "Close Window", "ウインドウを閉じる" },
    ["結束 Project Key 設定"] = new[] { "结束 Project Key 设置", "Quit Project Key Settings", "Project Key 設定を終了" },
    ["半形"] = new[] { "半角", "Half width", "半角" },
    ["按 Shift 切換"] = new[] { "按 Shift 切换", "Press Shift to switch", "Shift で切り替え" },
    ["學習紀錄"] = new[] { "学习记录", "Learning History", "学習履歴" },
    ["管理…"] = new[] { "管理…", "Manage…", "管理…" },
    ["常用字串"] = new[] { "常用字符串", "Frequent Sequences", "よく使う文字列" },
    ["搜尋"] = new[] { "搜索", "Search", "検索" },
    ["新詞"] = new[] { "新词", "New word", "新語" },
    ["句首"] = new[] { "句首", "Sentence start", "文頭" },
    ["句尾"] = new[] { "句尾", "Sentence end", "文末" },
    ["%s 次"] = new[] { "%s 次", "%s times", "%s 回" },
    ["刪除"] = new[] { "删除", "Delete", "削除" },
    ["刪除符合項目…"] = new[] { "删除匹配项…", "Delete Matches…", "一致する項目を削除…" },
    ["刪除 %s 筆項目？"] = new[] { "删除 %s 项？", "Delete %s items?", "%s 件の項目を削除しますか？" },
    ["全部清除…"] = new[] { "全部清除…", "Clear All…", "すべて消去…" },
    ["清除所有學習紀錄？"] = new[] { "清除所有学习记录？", "Clear all learning history?", "学習履歴をすべて消去しますか？" },
    ["沒有紀錄"] = new[] { "没有记录", "No history", "履歴はありません" },
    ["無法刪除"] = new[] { "无法删除", "Couldn't delete", "削除できません" },
    ["無法讀取紀錄"] = new[] { "无法读取记录", "Couldn't read history", "履歴を読み込めません" },
    ["無法讀取檔案。請確認存取權限，關閉占用檔案的程式後重試。"] = new[] { "无法读取文件。请确认存取权限，关闭占用文件的程序后重试。", "Couldn’t read the file. Check permissions, close any app using it, and retry.", "ファイルを読み込めません。アクセス権を確認し、使用中のアプリを閉じて再試行してください。" },
    ["無法解密，原檔已保留。請使用原電腦的 Windows 帳戶，或從備份還原。"] = new[] { "无法解密，原档已保留。请使用原电脑的 Windows 帐户，或从备份还原。", "Couldn’t decrypt the file. The original is intact. Use the original Windows account on the same PC or restore a backup.", "復号できません。元のファイルは保持されています。元の PC と Windows アカウントを使用するか、バックアップから復元してください。" },
    ["檔案格式異常，原檔已保留。請確認版本或從備份還原。"] = new[] { "文件格式异常，原档已保留。请确认版本或从备份还原。", "Unrecognized file format. The original is intact. Check the version or restore a backup.", "ファイル形式を認識できません。元のファイルは保持されています。バージョンを確認するか、バックアップから復元してください。" },
    ["加密轉換失敗，原檔仍為明文。請確認寫入權限及磁碟空間後重試。"] = new[] { "加密转换失败，原档仍为明文。请确认写入权限及磁碟空间后重试。", "Encryption failed. The original is still in plain text. Check write permissions and free disk space, then retry.", "暗号化に失敗し、元のファイルは平文のままです。書き込み権限とディスクの空き容量を確認して再試行してください。" },
    ["變更尚未儲存。請確認寫入權限及磁碟空間後重試。"] = new[] { "变更尚未保存。请确认写入权限及磁碟空间后重试。", "Changes haven’t been saved. Check write permissions and free disk space, then retry.", "変更を保存できません。書き込み権限とディスクの空き容量を確認して再試行してください。" },
    ["詞庫已在其他視窗或輸入法中更新。請先複製變更，再重新開啟詞庫。"] = new[] { "词库已在其他窗口或输入法中更新。请先复制变更，再重新开启词库。", "The dictionary changed elsewhere. Copy your edits before reopening it.", "辞書が別の場所で更新されました。変更内容をコピーしてから辞書を開き直してください。" },
    ["無法解密，原檔已保留。請解鎖原帳戶的鑰匙圈，或從備份還原。"] = new[] { "无法解密，原档已保留。请解锁原帐户的钥匙圈，或从备份还原。", "Couldn’t decrypt the file. The original is intact. Unlock the original account’s keyring or restore a backup.", "復号できません。元のファイルは保持されています。元のアカウントのキーリングを解除するか、バックアップから復元してください。" },
// End generated messages
  };
}
