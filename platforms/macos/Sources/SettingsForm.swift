// The settings content: a grouped form for each page, as in System Settings.
import AppKit
import Darwin
import Carbon.HIToolbox
import CryptoKit
import SwiftUI

private struct Contributor: Identifiable {
  let id: String
  let name: String
  let profile: URL
  let photo: NSImage
  let role: String

  static let all: [Contributor] = {
    guard let folder = Bundle.main.resourceURL?.appendingPathComponent("contributors"),
          let list = try? String(contentsOf: folder.appendingPathComponent("people.tsv"), encoding: .utf8)
    else { return [] }
    return list.split(whereSeparator: { $0.isNewline }).compactMap { line in
      let fields = line.split(separator: "\t")
      guard fields.count >= 2 else { return nil }
      let file = folder.appendingPathComponent(String(fields[0]))
      let login = file.deletingPathExtension().lastPathComponent
      let role = fields.count >= 3 ? String(fields[2]) : "code"
      guard let profile = URL(string: "https://github.com/\(login)"),
            let photo = NSImage(contentsOf: file) else { return nil }
      return Contributor(id: login, name: String(fields[1]), profile: profile, photo: photo, role: role)
    }
  }()
}

private struct TypingDashboard: Decodable {
  struct Keycap: Decodable {
    let label, detail: String
    let width, heat, join: Int
    let selected: Bool
  }
  struct Day: Decodable {
    let date, count, detail: String
    let height: Int
  }
  let totals: [String]
  let rows: [[Keycap]]
  let hands: [[String]]
  let left: Int
  let days: [Day]
  let other: String
}

private struct TypingChart: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }
  let data: TypingDashboard
  @State private var selection: String?
  private let colors = [0x303b42, 0x294d50, 0x236561, 0x148575, 0x18a892, 0x65dfbd]

  private func rgb(_ n: Int) -> Color {
    Color(red: Double(n >> 16) / 255, green: Double((n >> 8) & 255) / 255, blue: Double(n & 255) / 255)
  }

  private var detail: String {
    selection ?? data.rows.joined().first(where: { $0.selected })?.detail ?? "點選按鍵查看次數"
  }

  private func cap(_ key: TypingDashboard.Keycap, width: CGFloat) -> some View {
    Button { selection = key.detail } label: {
      Text(key.label).font(.system(size: key.width > 4 ? 9 : 11, weight: .medium))
        .lineLimit(1).minimumScaleFactor(0.7)
        .frame(width: max(1, width - 2), height: 28)
        .foregroundColor(key.heat >= 4 ? rgb(0x062f29) : .white)
        .background(rgb(colors.indices.contains(key.heat) ? colors[key.heat] : 0x20292f))
        .clipShape(RoundedRectangle(cornerRadius: 4))
        .overlay(RoundedRectangle(cornerRadius: 4).stroke(key.detail == detail ? Color.white : Color.clear))
        .overlay(alignment: key.join > 0 ? .bottomTrailing : .topTrailing) {
          if key.join != 0 {
            rgb(colors[key.heat]).frame(width: max(1, width * (key.join > 0 ? 5 / 6 : 1) - 2), height: 6)
              .offset(y: key.join > 0 ? 1 : -1)
          }
        }
    }
    .buttonStyle(.plain).disabled(key.heat < 0).help(key.detail).padding(1)
  }

  private var keyboard: some View {
    VStack(alignment: .leading, spacing: 8) {
      HStack(spacing: 3) {
        Text(ui("鍵盤熱力圖")).bold()
        Spacer()
        Text(ui("少")).font(.caption)
        ForEach(colors, id: \.self) { n in
          RoundedRectangle(cornerRadius: 2).fill(rgb(n)).frame(width: 11, height: 8)
        }
        Text(ui("多")).font(.caption)
      }
      GeometryReader { proxy in
        VStack(spacing: 0) {
          ForEach(data.rows.indices, id: \.self) { r in
            HStack(spacing: 0) {
              ForEach(data.rows[r].indices, id: \.self) { k in
                let key = data.rows[r][k]
                cap(key, width: proxy.size.width * CGFloat(key.width) / 60)
              }
            }
          }
        }
      }
      .frame(height: CGFloat(data.rows.count * 30))
      .padding(5).background(rgb(0x151d21), in: RoundedRectangle(cornerRadius: 9))
      Text(ui(detail))
      if !data.other.isEmpty { Text(ui("其他按鍵　") + data.other).font(.caption) }
    }
  }

  private var hands: some View {
    VStack(alignment: .leading, spacing: 6) {
      Text(ui("手指負荷估算（主鍵區，不含空白鍵）")).bold()
      ForEach(data.hands.indices, id: \.self) { i in
        let row = data.hands[i]
        if row.count == 3 {
          HStack(spacing: 24) {
            ForEach(1...2, id: \.self) { side in
              HStack {
                Text(ui(i == 0 ? (side == 1 ? "左手" : "右手") : row[0]))
                Spacer()
                Text(row[side])
              }.frame(maxWidth: .infinity)
            }
          }
        }
        if i == 0 && (0...1000).contains(data.left) {
          GeometryReader { proxy in
            rgb(0x8597ab).overlay(alignment: .leading) {
              rgb(0x189987).frame(width: proxy.size.width * CGFloat(data.left) / 1000)
            }.clipShape(Capsule())
          }.frame(height: 7)
        }
      }
    }
  }

  var body: some View {
    VStack(alignment: .leading, spacing: 12) {
      HStack {
        ForEach(Array(data.totals.prefix(3).indices), id: \.self) { i in
          VStack(alignment: .leading) {
            Text(["累計擊鍵", "送出字數", "退格率"][i]).foregroundColor(.secondary)
            Text(data.totals[i]).font(.title2.bold()).minimumScaleFactor(0.7).lineLimit(1)
          }.frame(maxWidth: .infinity, alignment: .leading)
        }
      }
      Divider()
      keyboard
      Divider()
      hands
      Divider()
      Text(ui("最近 7 個使用日 · 擊鍵數")).bold()
      HStack(alignment: .bottom, spacing: 4) {
        ForEach(data.days.indices, id: \.self) { i in
          let day = data.days[i]
          VStack(spacing: 4) {
            Text(day.count).lineLimit(1).minimumScaleFactor(0.7)
            RoundedRectangle(cornerRadius: 3).fill(rgb(0x189987))
              .frame(height: CGFloat(max(1, day.height))).padding(.horizontal, 4)
            Text(day.date)
          }.frame(maxWidth: .infinity).help(day.detail)
        }
      }.font(.caption)
    }
    .monospacedDigit().padding(14)
  }
}

private struct LearnedChoice: Decodable, Hashable {
  let word: String
  let reading: String
  let pinyin: Bool
  let newWord: Bool
}

private struct LearnedTyped: Decodable, Hashable {
  let triple: String
  let text: String
  let start: Bool
  let end: Bool
  let count: Int
}

private struct LearningReport: Decodable {
  var choices: [LearnedChoice] = []
  var typed: [LearnedTyped] = []
}

// 學習紀錄: what the input method learned, listed from its files and deleted from them
// (core/engine/model/LearningRecords.h); the input method reads a changed file again on its own.
private struct LearningRecordsView: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }
  @Environment(\.dismiss) private var dismiss
  @State private var readFailed = false
  @State private var report = LearningReport()
  @State private var tab = 0
  @State private var query = ""
  @State private var confirmingMatches = false
  @State private var confirmingClear = false
  @State private var failed = false
  // Of the most typed, only so many are listed; the search finds the rest.
  private let typedListed = 200

  private func readingText(_ reading: String) -> String { reading.replacingOccurrences(of: "-", with: " ") }
  private var choices: [LearnedChoice] {
    query.isEmpty ? report.choices : report.choices.filter { $0.word.contains(query) || readingText($0.reading).contains(query) }
  }
  private var typed: [LearnedTyped] { query.isEmpty ? report.typed : report.typed.filter { $0.text.contains(query) } }
  private var matches: Int { tab == 0 ? choices.count : typed.count }

  private func reload() {
    readFailed = true
    report = LearningReport()
    guard let json = PKLearningReport(), let read = try? JSONDecoder().decode(LearningReport.self, from: json) else { return }
    report = read
    readFailed = false
  }
  private func forget(_ items: [LearnedChoice]) {
    failed = !PKForgetChoices(items.map(\.word), items.map(\.reading), items.map { NSNumber(value: $0.pinyin) })
    reload()
  }
  private func forget(_ items: [LearnedTyped]) {
    failed = !PKForgetTyped(items.map(\.triple))
    reload()
  }

  private func row(_ title: String, _ subtitle: String, _ tag: String?, forget: @escaping () -> Void) -> some View {
    HStack {
      VStack(alignment: .leading) {
        Text(verbatim: title)  // what was typed, not a message
        Text(verbatim: subtitle).font(.caption).foregroundStyle(.secondary)
      }
      Spacer()
      if let tag { Text(tag).font(.caption).foregroundStyle(.secondary) }
      Button(action: forget) { Image(systemName: "trash") }
        .buttonStyle(.borderless)
        .help(ui("刪除"))
        .accessibilityLabel(ui("刪除"))
    }
  }

  var body: some View {
    VStack(spacing: 12) {
      Picker("", selection: $tab) {
        Text(ui("選字紀錄")).tag(0)
        Text(ui("常用字串")).tag(1)
      }
      .pickerStyle(.segmented).labelsHidden().fixedSize()
      TextField(ui("搜尋"), text: $query).textFieldStyle(.roundedBorder)
      if readFailed {
        Text(ui("無法讀取紀錄"))
        Button(ui("重試"), action: reload)
        Spacer()
      } else if matches == 0 {
        Text(ui("沒有紀錄")).foregroundStyle(.secondary).frame(maxWidth: .infinity, maxHeight: .infinity)
      } else {
        List {
          if tab == 0 {
            ForEach(choices, id: \.self) { choice in
              row(choice.word, readingText(choice.reading), choice.newWord ? ui("新詞") : nil) { forget([choice]) }
            }
          } else {
            ForEach(typed.prefix(typedListed), id: \.triple) { item in
              row(item.text, ui("%s 次").replacingOccurrences(of: "%s", with: String(item.count)),
                  item.start ? ui("句首") : item.end ? ui("句尾") : nil) { forget([item]) }
            }
          }
        }
      }
      HStack {
        Button(ui("刪除符合項目…")) { confirmingMatches = true }.disabled(query.isEmpty || matches == 0)
        Spacer()
        Button(ui("全部清除…"), role: .destructive) { confirmingClear = true }.disabled(readFailed)
        Button(ui("完成")) { dismiss() }.keyboardShortcut(.defaultAction)
      }
    }
    .padding()
    .frame(width: 520, height: 600)
    .onAppear(perform: reload)
    .alert(ui("刪除 %s 筆項目？").replacingOccurrences(of: "%s", with: String(matches)), isPresented: $confirmingMatches) {
      Button(ui("刪除"), role: .destructive) {
        if tab == 0 { forget(choices) } else { forget(typed) }
      }
      Button(ui("取消"), role: .cancel) {}
    } message: {
      Text(ui("此操作無法復原。"))
    }
    .alert(ui("清除所有學習紀錄？"), isPresented: $confirmingClear) {
      Button(ui("清除"), role: .destructive) {
        failed = !PKClearLearning()
        reload()
      }
      Button(ui("取消"), role: .cancel) {}
    } message: {
      Text(ui("此操作無法復原。"))
    }
    .alert(ui("無法刪除"), isPresented: $failed) {
      Button(ui("好")) {}
    }
  }
}

private struct TypingStatsView: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }
  @AppStorage("StatsShape") private var shape = 0
  @AppStorage("StatsLegends") private var legends = 0
  @AppStorage(PKTypingStatsKey) private var enabled = false
  @AppStorage(PKSwitchLifeKey) private var threshold = 50_000_000
  @State private var report: TypingDashboard?
  @State private var message = ""
  @State private var clearing = false
  @State private var canClear = false
  private var file: URL { PKSupportDirectory().appendingPathComponent("typing-stats.txt") }

  private func reload() {
    report = nil
    canClear = FileManager.default.fileExists(atPath: file.path)
    guard canClear else {
      message = "尚無統計資料。啟用統計並輸入文字後，返回此頁查看更新。"
      return
    }
    guard let json = PKTypingReport(shape, legends) else {
      message = "無法讀取統計"
      return
    }
    do {
      report = try JSONDecoder().decode(TypingDashboard.self, from: json)
    } catch { message = "無法讀取統計" }
  }

  var body: some View {
    Section {
      Toggle(isOn: $enabled) {
        SettingTitle("本機打字統計")
        Text(ui("只計算小鍵收到的按鍵和送出字數。不儲存文字、按鍵順序或上傳資料"))
      }
      Picker(selection: $threshold) {
        Text(ui("關閉")).tag(0)
        Text(ui("1,000 萬次")).tag(10_000_000)
        Text(ui("2,000 萬次")).tag(20_000_000)
        Text(ui("5,000 萬次")).tag(50_000_000)
        Text(ui("8,000 萬次")).tag(80_000_000)
        Text(ui("1 億次")).tag(100_000_000)
      } label: {
        SettingTitle("單鍵敲擊提醒")
        Text(ui("各鍵累計達到指定次數時提醒，僅供估算"))
      }
      .disabled(!enabled)
      Picker(selection: $shape, label: SettingTitle("鍵盤外形")) {
        Text("ANSI").tag(0)
        Text("ISO").tag(1)
        Text("JIS").tag(2)
      }
      Picker(selection: $legends) {
        Text(ui("依鍵盤外形")).tag(0)
        Text(ui("美式 QWERTY")).tag(1)
        Text(ui("德文 QWERTZ")).tag(2)
        Text(ui("法文 AZERTY")).tag(3)
        Text(ui("日文 JIS")).tag(4)
        Text(ui("隱藏字母與符號")).tag(5)
      } label: {
        SettingTitle("鍵帽配置")
        Text(ui("只影響統計顯示，不改變輸入方式"))
      }
    }
    .onAppear(perform: reload)
    .onChange(of: shape) { _ in reload() }
    .onChange(of: legends) { _ in reload() }
    Section {
      if let report {
        TypingChart(data: report).id([String(shape), String(legends)] + report.totals).listRowInsets(EdgeInsets())
      } else {
        Text(ui(message)).foregroundColor(.secondary).textSelection(.enabled)
      }
    } header: {
      HStack {
        Text(ui("使用概況"))
        Spacer()
        Button(ui("更新"), action: reload)
      }
    }
    HStack {
      Spacer()
      Button(ui("清除統計…"), role: .destructive) { clearing = true }.disabled(!canClear)
    }
    .alert(ui("清除所有打字統計？"), isPresented: $clearing) {
      Button(ui("清除"), role: .destructive) {
        do {
          if FileManager.default.fileExists(atPath: file.path) { try FileManager.default.removeItem(at: file) }
          reload()
        } catch { report = nil; message = "無法清除統計" }
      }
      Button(ui("取消"), role: .cancel) {}
    } message: { Text(ui("此操作無法復原。")) }
  }
}

// A setting's name in its row, by which the search scrolls to the row and marks it for a moment.
private struct OpenedSettingKey: EnvironmentKey {
  static let defaultValue: String? = nil
}

private extension EnvironmentValues {
  var openedSetting: String? {
    get { self[OpenedSettingKey.self] }
    set { self[OpenedSettingKey.self] = newValue }
  }
}

private struct SettingTitle: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  @Environment(\.openedSetting) private var openedSetting
  let source: String
  let color: Color?

  init(_ source: String, color: Color? = nil) {
    self.source = source
    self.color = color
  }

  var body: some View {
    Text(interfaceText(source, interfaceLanguage))
      .foregroundColor(openedSetting == source ? .accentColor : color)
      .id(source)
  }
}

struct SettingsForm: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }

  @AppStorage(PKDigitPicksKey) private var digitPicks = false
  @AppStorage(PKJucheKey) private var juche = false
  @AppStorage(PKCompositionLimitKey) private var compositionLimit = 0
  @AppStorage(PKShuangpinKeysKey) private var shuangpinKeys = true
  @AppStorage(PKBoBanKey) private var boBan = false
  @AppStorage(PKOmitTonesKey) private var omitTones = false
  @AppStorage(PKAbbreviatedKey) private var abbreviated = false
  @AppStorage(PKFuzzySoundsKey) private var fuzzySounds = false
  @AppStorage(PKMixedInputKey) private var mixedInput = true
  @AppStorage(PKZhuyinKeysKey) private var zhuyinKeys = false
  @AppStorage(PKCjkSpacingKey) private var cjkSpacing = false
  @AppStorage("ZhuyinReconversion") private var zhuyinReconversion = false
  @AppStorage(PKEmojiListKey) private var emojiList = false
  @AppStorage(PKEmojiKeyCodeKey) private var emojiKeyCode = Int(kVK_ANSI_Grave)
  @AppStorage(PKEmojiModifiersKey) private var emojiModifiers = Int(NSEvent.ModifierFlags.shift.rawValue)
  @AppStorage(PKSelectionKeysKey) private var selectionKeys = 0
  @AppStorage(PKCustomSelectionKeysKey) private var customSelectionKeys = ""
  // 自訂選字鍵 as typed: saved once they can pick
  @State private var selectionKeysDraft = PKDefaults().string(forKey: PKCustomSelectionKeysKey) ?? ""
  @AppStorage(PKKeypadPicksKey) private var keypadPicks = false
  @AppStorage(PKWheelScrollKey) private var wheelScroll = true
  @AppStorage(PKSpaceActionKey) private var spaceAction = 0
  @AppStorage(PKReturnActionKey) private var returnAction = 0
  @AppStorage(PKAddWordCursorKey) private var addWordCursor = 0
  @AppStorage(PKRememberChoicesKey) private var rememberChoices = true
  @AppStorage(PKEnglishModeKey) private var englishMode = true
  @AppStorage(PKShiftToggleKey) private var shiftToggle = true
  @AppStorage(PKShiftSideKey) private var shiftSide = 0
  @AppStorage(PKFullWidthToggleKey) private var fullWidthToggle = false
  @AppStorage(PKModePerAppKey) private var modePerApp = false
  @AppStorage(PKShowModeOnFocusKey) private var showModeOnFocus = true
  @AppStorage(PKShowWidthFillKey) private var showWidthFill = false
  @AppStorage(PKShowModeBadgeKey) private var showModeBadge = true
  @AppStorage(PKCapsLockToggleKey) private var capsLockToggle = false
  @AppStorage("JapanesePrivate") private var japanesePrivate = false
  @AppStorage("JapaneseTraditional") private var japaneseTraditional = false
  @AppStorage(PKCangjieKey) private var cangjie = 0
  @AppStorage(PKJapaneseKey) private var japanese = 0
  @AppStorage(PKEnglishToZhuyinKey) private var englishToZhuyin = true
  @AppStorage(PKZhuyinToEnglishKey) private var zhuyinToEnglish = true
  @AppStorage(PKEnglishPhraseFirstKey) private var englishPhraseFirst = false
  @AppStorage(PKTabSwitchesModeKey) private var tabSwitchesMode = true
  @AppStorage(PKControlPunctuationKey) private var controlPunctuation = 0
  @AppStorage(PKHalfWidthPunctuationKey) private var halfWidthPunctuation = 0
  @AppStorage(PKBackslashKeyKey) private var backslashKey = false
  @AppStorage(PKSymbolKeyboardKey) private var symbolKeyboard = false
  @State private var resettingSymbolKeyboard = false
  @State private var resetSymbolKeyboardFailed = false
  @AppStorage(PKTabInterceptKey) private var tabIntercept = false
  @AppStorage(PKDictationKey) private var dictation = false
  @AppStorage(PKDictationKeyCodeKey) private var dictationKeyCode = Int(kVK_RightOption)
  @AppStorage(PKDictationModifiersKey) private var dictationModifiers = 0
  @AppStorage(PKOcrKey) private var ocr = false
  @AppStorage(PKOcrKeyCodeKey) private var ocrKeyCode = Int(kVK_ANSI_2)
  @AppStorage(PKOcrModifiersKey) private var ocrModifiers = Int(NSEvent.ModifierFlags.option.union(.shift).rawValue)
  @AppStorage(PKOcrActionKey) private var ocrAction = 0
  @AppStorage(PKOcrKeepLineBreaksKey) private var ocrKeepLineBreaks = true
  @AppStorage(PKOcrQrCodeKey) private var ocrQrCode = true
  @AppStorage(PKOcrEngineKey) private var ocrEngine = 0
  @AppStorage(PKTextSnippetsKey) private var textSnippets = true
  @AppStorage(PKTextSnippetsInEnglishKey) private var textSnippetsInEnglish = true
  @AppStorage(PKAutomaticSpeechKey) private var automaticSpeech = true
  @AppStorage(PKSpeechChineseKey) private var speechChinese = 0
  @AppStorage(PKSpeechEnglishKey) private var speechEnglish = 1
  @AppStorage(PKSpeechJapaneseKey) private var speechJapanese = 1
  @AppStorage(PKTraditionalChineseKey) private var traditional = true
  @AppStorage(PKSimplifiedKey) private var simplified = false
  @AppStorage(PKSimplifiedToggleKey) private var simplifiedToggle = false
  @AppStorage(PKSimplifiedKeyCodeKey) private var simplifiedKeyCode = Int(kVK_ANSI_F)
  @AppStorage(PKSimplifiedModifiersKey) private var simplifiedModifiers = Int(NSEvent.ModifierFlags.control.union(.shift).rawValue)
  @AppStorage(PKCheckForUpdatesKey) private var checkForUpdates = true
  @AppStorage(PKSelectionModelKey) private var selectionModel = 0
  @AppStorage(PKAppearanceKey) private var appearance = 3
  @AppStorage(PKProofPreviewKey) private var proofPreview = 2
  @AppStorage(PKChoosingProofKey) private var choosingProof = 2
  @AppStorage(PKInputWindowKey) private var inputWindow = false
  @AppStorage(PKInputWindowScaleKey) private var inputWindowScale = 100
  @AppStorage(PKCandidatePositionKey) private var candidatePosition = 1
  @AppStorage(PKNextDoubtfulKey) private var nextDoubtful = true
  @AppStorage(PKGridColumnsKey) private var gridColumns = 0
  @AppStorage(PKRowWidthKey) private var rowWidth = 0
  @AppStorage(PKTypingCandidatesKey) private var typingCandidates = true
  @AppStorage(PKVerticalKey) private var vertical = 0
  @AppStorage(PKCandidateSizeKey) private var candidateSize = 0
  @AppStorage(PKKeyboardLayoutKey) private var keyboardLayout = 0
  @AppStorage(PKSimplifiedKeyboardLayoutKey) private var simplifiedKeyboardLayout = -1
  @State private var managingLearning = false
  @State private var storageUnavailable = false
  @State private var authorizingStorage = false
  @State private var restoring = false
  @State private var removeFailed = false
  @State private var recordingTarget: String?
  @State private var update = UpdateState.checking
  @State private var releases: [ChangelogRelease] = loadBundledChangelog()
  @State private var copiedBrewCommand = false
  @StateObject private var tabPermissions = InputMethodPermissionState(kind: .accessibility)
  @StateObject private var ocrPermissions = InputMethodPermissionState(kind: .screenCapture)
  @StateObject private var microphones = MicrophoneList()
  @StateObject private var shanjieModel = ShanjieModelUpdater()
  @AppStorage(PKMicrophoneKey) private var microphone = ""
  let models: PKModels
  // The speech models dictation chooses between (PKAutomaticSpeechKey), in PKSpeechChineseKey's order.
  @ObservedObject var blackBear: ModelsUpdater
  @ObservedObject var qwen: ModelsUpdater
  @ObservedObject var ocrModel: ModelsUpdater
  let clearChoices: () -> Void

  // The pages, listed in a sidebar as on the other platforms; 語音輸入 only where it is supported.
  private enum Page: String, CaseIterable {
    case general = "一般設定", mode = "快捷鍵", inputs = "中文", english = "英文", japanese = "日文", voice = "語音輸入", ocr = "螢幕取字"
    case choose = "組字與選字", window = "外觀與顯示", words = "詞庫與學習", snippets = "文字範本", stats = "打字統計"
    case updates = "更新", about = "關於"
    static let runs: [[Page]] = [[.inputs, .english, .japanese], [.general, .mode, .voice, .ocr, .choose, .window], [.words, .snippets, .stats], [.updates, .about]]

    @ViewBuilder var icon: some View {
      switch self {
      case .inputs: Text("中")
      case .english: Text("Ａ")
      case .japanese: Text("あ")
      case .mode: Image(systemName: "command")
      case .voice: Image(systemName: "mic.fill")
      case .ocr: Image(systemName: "text.viewfinder")
      case .window: Image(systemName: "rectangle.split.3x1.fill")
      case .choose: Image(systemName: "checklist")
      case .words: Image(systemName: "books.vertical.fill")
      case .snippets: Image(systemName: "text.badge.plus")
      case .stats: Image(systemName: "chart.bar.fill")
      case .general: Image(systemName: "gearshape.2.fill")
      case .updates: Image(systemName: "arrow.down.circle.fill")
      case .about: Image(systemName: "info.circle.fill")
      }
    }
  }
  @State private var page = Page.inputs
  @State private var licenses: LicensePage?  // the sub page open over 關於
  @State private var licenseLeft: String?  // the row that opened the one just left, to scroll back to

  private struct SearchableSetting: Identifiable {
    let page: Page
    let title: String
    let line: String  // as PKFindSettings takes it
    let shown: Bool   // its page has it for now
    var id: String { page.rawValue + title }
  }
  @State private var query = ""
  @State private var openedSetting: String?
  @State private var openings = 0  // so that the same setting opens again

  private var searchable: [SearchableSetting] {
    var settings: [SearchableSetting] = []
    func add(_ page: Page, _ title: String, _ text: String, _ shown: Bool = true) {
      settings.append(SearchableSetting(page: page, title: title, line: "\(title)\t\(page.rawValue)\t\(text)\n", shown: shown))
    }
    // Generated by tools/settings-search.py
    add(.inputs, "繁體中文", "中文鍵盤\t注音\t鍵盤排列\t大千\t倚天\t許氏\t倚天 26 鍵\tIBM\t拼音（Beta）\t方案\t漢語拼音\t注音二式\t耶魯拼音\t華羅拼音\t通用拼音\t威妥瑪拼音\t國語羅馬字\t拉丁化新文字\t郵政式拼音\t法式拼音\t德式拼音\t雙拼\t微軟\t搜狗\t國標\t自然碼\t紫光\t智能 ABC\t拼音加加")
    add(.inputs, "簡體中文", "中文鍵盤\t與繁體相同\t注音\t鍵盤排列\t大千\t倚天\t許氏\t倚天 26 鍵\tIBM\t拼音（Beta）\t方案\t漢語拼音\t注音二式\t耶魯拼音\t華羅拼音\t通用拼音\t威妥瑪拼音\t國語羅馬字\t拉丁化新文字\t郵政式拼音\t法式拼音\t德式拼音\t雙拼\t微軟\t搜狗\t國標\t自然碼\t紫光\t智能 ABC\t拼音加加")
    add(.inputs, "倉頡輸入（Beta）", "中文鍵盤\t關閉\t倉頡（最多 5 碼）\t速成（首尾 2 碼）\t以倉頡字根輸入中文，啟用後可按 ⇧ 或 ⇪ 切換")
    add(.inputs, "ㄅ半模式", "注音\t輸入聲調後用方向鍵選字，空白鍵翻頁")
    add(.inputs, "省略聲調", "注音\tㄕㄉㄜ 直接成「是的」；關閉時 ㄞㄋㄧˇ 仍為「愛你」")
    add(.inputs, "送出後重選注音詞（Shift+Backspace）", "注音")
    add(.inputs, "數字鍵選字", "拼音與雙拼\t開啟後無法用數字標聲調")
    add(.inputs, "組字音節上限", "拼音與雙拼\t不限\t2 個音節\t4 個音節\t8 個音節\t16 個音節\t32 個音節\t超過上限時，自動送出前面的完整詞，保留後面的音節供修改")
    add(.inputs, "雙拼顯示按鍵", "拼音與雙拼\t組字區顯示按下的雙拼鍵，不展開為漢語拼音")
    add(.inputs, "簡拼", "中文共用\tㄨㄇ 成「我們」")
    add(.inputs, "近似音", "中文共用\tㄓ/ㄗ、ㄣ/ㄥ 等的字也列出")
    add(.inputs, "中英混打", "中文共用\t中文模式直接輸入英文與中英混合詞，如 USB線、CP值、GitHub。關閉後不自動辨識英文")
    add(.inputs, "注音顯示按鍵", "中文共用\t組字區顯示按下的按鍵，注音列在候選視窗；拼不成注音的按鍵保留為英文")
    add(.inputs, "中英間加空格", "中文共用")
    add(.english, "啟用", "英文\t關閉後，切換語言時會略過英文")
    add(.english, "⇪ 切換英文", "英文\t切換英文與上次使用的語言。關閉 ⇧ 切換時可輪流切換所有語言", englishMode)
    add(.english, "整段英文優先", "英文\t開頭可當注音時，「up next」列在「next」前", zhuyinToEnglish || mixedInputActive)
    add(.japanese, "日文輸入（Beta）", "日文\t關閉\t羅馬字（shi：し）\t注音（ㄒㄧ：し）\tJIS かな（d：し）\t以羅馬字、注音或かな輸入日文，模式錯誤時可按 ⇥ 轉換")
    add(.japanese, "日文隱私模式", "日文", japaneseOn)
    add(.japanese, "日文傳統變換", "日文\t先顯示假名，按空白鍵才轉換漢字", japaneseOn)
    add(.mode, "單按 ⇧ 切換語言", "切換語言\t單按回到上次使用的語言，連按可輪流切換已啟用的語言")
    add(.mode, "切換語言的 ⇧", "切換語言\t左右皆可\t左 ⇧\t右 ⇧")
    add(.mode, "快捷鍵切換繁簡", "繁簡切換\t繁體中文與簡體中文都啟用時可用")
    add(.mode, "繁簡切換鍵", "繁簡切換")
    add(.mode, "⇧ Space 切換全形", "全半形\t全形模式下，英數字元與符號以全形輸入")
    add(.mode, "標點組合鍵", "標點符號\t⇧\t⌃\t微軟注音\t中文模式下搭配標點鍵輸入中文標點；選 ⌃ 時，注音的 ⇧ 加標點鍵輸入鍵面上的符號；選微軟注音時，直接按符號依全半形模式輸出、⌃ 組合鍵出全形中文標點")
    add(.mode, "標點寬度", "標點符號\t全形\t半形\t自訂\t設定中文模式的標點寬度。選擇「自訂」可逐一設定。")
    add(.mode, "自訂標點寬度", "標點符號\t選取符號可切換寬度。底色填滿表示全形，僅填滿左半部表示半形。", halfWidthPunctuation == 2)
    add(.mode, "\\ 鍵輸入反斜線", "標點符號")
    add(.mode, "鍵盤式符號表", "標點符號\t按 ` 開啟鍵盤式符號表，按 Tab 切換頁面；關閉時顯示清單式符號表")
    add(.mode, "自訂鍵盤符號表", "標點符號\t編輯各鍵符號或新增分頁，存檔後下次按 ` 生效", symbolKeyboard)
    add(.mode, "表情符號表", "表情符號\t按 ~ 開啟。停用此功能時，按 ~ 直接輸入～。\t按 %s 開啟。按 ~ 直接輸入～。")
    add(.mode, "表情符號表鍵", "表情符號")
    add(.mode, "英文轉中文或日文", "跨語言轉換（⇥）\t用英文輸入 ji3，按 ⇥ 成「我」，開日文時 kitte 成「切手」")
    add(.mode, "中文或日文轉英文", "跨語言轉換（⇥）\t已開啟中英混打，中文模式會直接輸入英文；關閉後可調整此項目\t中文或日文（羅馬字）模式打的 hello 按 ⇥ 成英文，注音也列入候選")
    add(.mode, "轉換後切換語言", "跨語言轉換（⇥）")
    add(.mode, "防止 Electron 等 App 誤觸 ⇥", "跨語言轉換（⇥）\t在系統層級攔截 ⇥，避免轉換或送出時同時觸發 App 的 Tab 動作；需授予「輔助使用」權限")
    add(.mode, "輔助使用權限", "跨語言轉換（⇥）\t僅在有組字或出現 ⇥ 轉換提示時攔截 ⇥，一般按 ⇥ 不受影響", tabIntercept)
    add(.mode, "快速加入", "跨語言轉換（⇥）\tmacOS 27.3 不支援直接拖放至清單。請在「系統設定」按一下「+」，將右側圖示拖放至檔案選擇視窗，或按 ⌘⇧G 貼上路徑。\t若清單未列出 Project Key，可將右側圖示拖放至「系統設定」清單，或在 Finder 中顯示。", tabIntercept && !tabPermissions.granted)
    add(.voice, "語音輸入（Beta）", "錄音\t按住語音輸入鍵說話，放開後輸入；連按兩下則持續錄音", blackBear.supported)
    add(.voice, "語音輸入鍵", "錄音\t啟用語音輸入時，此按鍵專供錄音，不會傳送至應用程式。", blackBear.supported)
    add(.voice, "麥克風", "錄音\t跟隨系統" + microphones.names(keeping: microphone).map { "\t" + $0 }.joined(), blackBear.supported)
    add(.voice, "依輸入模式自動選擇", "辨識模型\t自動選擇時，中文用台灣黑熊，英文與日文用 Qwen3-ASR。", blackBear.supported && blackBear.hasInstalledVersion && qwen.hasInstalledVersion)
    add(.voice, "中文", "辨識模型\t台灣黑熊\tQwen3-ASR", blackBear.supported && blackBear.hasInstalledVersion && qwen.hasInstalledVersion)
    add(.voice, "英文", "辨識模型\t台灣黑熊\tQwen3-ASR", blackBear.supported && blackBear.hasInstalledVersion && qwen.hasInstalledVersion)
    add(.voice, "日文", "辨識模型\t台灣黑熊\tQwen3-ASR", blackBear.supported && blackBear.hasInstalledVersion && qwen.hasInstalledVersion)
    add(.voice, "台灣黑熊 BlackBear-ASR", "辨識模型\tOpenFormosa 開發，聽得懂臺灣國語；約 1.5 GB", blackBear.supported)
    add(.voice, "Qwen3-ASR 0.6B", "辨識模型\t約 1 GB", blackBear.supported)
    add(.ocr, "啟用螢幕取字（OCR）", "螢幕擷取\t框選螢幕區域辨識文字或 QR Code，放開後自動複製到剪貼簿")
    add(.ocr, "螢幕取字快捷鍵", "螢幕擷取\t點選後按下組合鍵或功能鍵（按 Esc 取消）")
    add(.ocr, "螢幕錄製權限", "螢幕擷取\t需要「螢幕錄製」權限才能擷取畫面文字，影像僅在本機處理，不會儲存或上傳")
    add(.ocr, "快速加入", "螢幕擷取\tmacOS 27.3 不支援直接拖放至清單。請在「系統設定」按一下「+」，將右側圖示拖放至檔案選擇視窗，或按 ⌘⇧G 貼上路徑。\t若清單未列出 Project Key，可將右側圖示拖放至「系統設定」清單，或在 Finder 中顯示。", !ocrPermissions.granted)
    add(.ocr, "辨識後動作", "螢幕擷取\t複製到剪貼簿\t複製並輸入至游標處\t僅輸入至游標處")
    add(.ocr, "保留換行", "螢幕擷取\t辨識多行文字時保留原有換行；仍可在結果通知中單次切換")
    add(.ocr, "同時辨識 QR Code", "螢幕擷取\t框選區域內含 QR Code 時自動解碼內容，網址可在通知中開啟")
    add(.ocr, "辨識引擎", "辨識引擎\t系統內建\t本機離線模型\t使用作業系統內建的文字辨識，或切換為下載的本機離線模型")
    add(.ocr, "本機 OCR 模型", "辨識引擎\t可選下載，提供跨平台一致的中文、英文與日文辨識；約 25 MB")
    add(.window, "輸入時顯示候選字", "顯示與排列\t關閉後可按 ↓ 選字，整句預覽仍依下方設定顯示")
    add(.window, "候選字排列", "顯示與排列\t橫式\t直式")
    add(.window, "每列欄數", "顯示與排列\t6\t7\t8\t9")
    add(.window, "候選列寬度", "顯示與排列\t自動\t固定\t自動隨候選字長短排列；固定時每格等寬")
    add(.window, "大小", "顏色與效果\t自動\t自訂")
    add(.window, "比例", "顏色與效果", candidateSize > 0)
    add(.window, "外觀", "顏色與效果\t自動\t淺色\t深色\tLiquid Glass")
    add(.window, "主題色", "顏色與效果\t青綠\t藍\t紫\t粉\t橘\t綠\t石墨\t跟隨系統\t自訂")
    add(.window, "顯示切換提示", "顏色與效果\t切換語言、全半形或繁簡時，在游標旁顯示目前的模式")
    add(.window, "切換提示色", "顏色與效果\t切換語言或全形時的浮動提示顏色\t青綠\t藍\t紫\t粉\t橘\t綠\t石墨\t跟隨主題色\t白\t跟隨系統\t自訂")
    add(.window, "顯示全半形底色", "顏色與效果\t關閉後，浮動提示只顯示語言圖示，仍可切換全半形")
    add(.window, "輸入時", "整句預覽\t永遠\t有可疑字時\t關閉\t候選視窗上方列出整句，標出可疑字")
    add(.window, "選字時", "整句預覽\t永遠\t有可疑字時\t關閉")
    add(.window, "獨立輸入視窗", "整句預覽\t整句只顯示在候選視窗，App 內先放一個空白")
    add(.window, "獨立輸入視窗縮放比例", "整句預覽\t80%\t100%\t120%\t150%\t175%\t200%\t調整獨立輸入視窗的顯示大小，不影響候選字視窗")
    add(.choose, "選字起點", "選字行為\t游標後（Windows）\t游標前（macOS）\t開啟選字時，先選游標前或游標後的詞")
    add(.choose, "選完跳到下一個可疑處", "選字行為\t選字後移到下一個可能選錯的字")
    add(.choose, "選字鍵", "操作方式\t123456789\tasdfghjkl\tasdfgzxcvb\t自訂\t使用指定按鍵選取候選字。選字期間，指定的字母鍵僅用於選字。")
    add(.choose, "自訂選字鍵", "操作方式\tasdfghjkl", selectionKeys == 3)
    add(.choose, "數字鍵盤選字", "操作方式\t輸入時可使用數字鍵盤選取候選字")
    add(.choose, "滾輪捲動候選列", "操作方式\t在候選視窗上捲動時逐列移動")
    add(.choose, "空白鍵", "組字與送出\t選字\t輸入空白\t送出整句\t無動作\t插入空白，繼續組字\t設定組字時的空白鍵功能。注音尚未輸入完整時，空白鍵一律輸入第一聲。選擇「無動作」時，按 ↓ 選字。")
    add(.choose, "Enter 鍵", "組字與送出\t原樣送出\t送出整句\t組字時按 Enter 的動作；送出整句會把沒加聲調的音節也換成字")
    add(.choose, "加詞後游標", "組字與送出\t移到選取尾端\t移到句尾\t停在原地\t組字時用 ⇧+方向鍵加入自訂詞後的游標位置")
    add(.words, "記住選過的字", "個人化學習\t選過的字之後排在前面")
    add(.words, "學習紀錄", "個人化學習")
    add(.words, "自訂詞", "中文詞庫\t每行一個詞，可只寫詞或附注音／拼音，如 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ")
    add(.words, "排除詞", "中文詞庫\t選字時按 ⌦ 也會加入")
    add(.words, "英文自訂詞", "英文詞庫\t每行一個詞，中英混打時會認成英文，如 Orca")
    add(.words, "日文自訂詞", "日文詞庫\t每行一個詞和讀音，如 漢字 か-ん-じ", japanese != 0)
    add(.words, "日文排除詞", "日文詞庫\t選字時按 ⌦ 也會加入", japanese != 0)
    add(.words, "資料夾", "資料位置\t自訂詞、排除詞與選字紀錄存放處")
    add(.snippets, "啟用文字範本", "一般\t輸入自訂代碼後，按 Tab 展開為完整文字（如住址、信箱或常用句）")
    add(.snippets, "英文模式也啟用", "一般\t在英文模式下輸入代碼時也能按 Tab 展開文字範本")
    add(.stats, "本機打字統計", "\t只計算小鍵收到的按鍵和送出字數。不儲存文字、按鍵順序或上傳資料")
    add(.stats, "單鍵敲擊提醒", "\t關閉\t1,000 萬次\t2,000 萬次\t5,000 萬次\t8,000 萬次\t1 億次\t各鍵累計達到指定次數時提醒，僅供估算")
    add(.stats, "鍵盤外形", "\tANSI\tISO\tJIS")
    add(.stats, "鍵帽配置", "\t依鍵盤外形\t美式 QWERTY\t德文 QWERTZ\t法文 AZERTY\t日文 JIS\t隱藏字母與符號\t只影響統計顯示，不改變輸入方式")
    add(.general, "介面語言", "\t跟隨系統\t繁體中文\t简体中文\tEnglish\t日本語")
    add(.general, "記住各 App 的輸入狀態", "應用程式\t返回應用程式時，恢復原先的輸入語言、繁簡及全半形狀態")
    add(.general, "聚焦時顯示輸入模式", "應用程式\t切換視窗或點入輸入框時，顯示目前的輸入模式")
    add(.general, "主體紀元", "日期\t今天、今年等日期也列出北韓紀年，如 主體115年")
    add(.updates, "自動檢查更新", "更新設定\t每日在背景檢查新版本，有更新時於輸入法選單提示")
    add(.updates, "選字模型", "更新設定")
    add(.updates, "選字模型來源", "第三方模型\tProject Key（內建）\t善解輸入法（BopoMola）\t切換內建選字模型或已安裝的第三方模型")
    add(.updates, "善解輸入法（BopoMola）", "第三方模型\t下載中 \t匯入中…\t已匯入\t已下載 \t未下載\t完整五檔模型（通語、辨類、承接、連文、會意，約 204 MB；CC BY-SA 4.0）")
    add(.about, "版本", "專案資訊")
    add(.about, "歡迎視窗", "專案資訊")
    add(.about, "更新摘要", "專案資訊")
    add(.about, "GitHub", "專案資訊")
    add(.about, "贊助 Project Key", "專案資訊")
    add(.about, "隱私權政策", "專案資訊")
    add(.about, "授權", "專案資訊\tProject Key 與所用軟體、詞庫、模型的授權條文")
    add(.about, "引擎與詞庫", "專案資訊")
    add(.about, "恢復原廠設定", "重設\t無法刪除資料")
    // End generated settings
    return settings
  }

  private var found: [SearchableSetting] {
    let settings = searchable.filter(\.shown)  // an exact match among the others would leave out the near ones
    return PKFindSettings(query, settings.map(\.line).joined()).map { settings[$0.intValue] }
  }

  private func openSetting(_ setting: SearchableSetting) {
    page = setting.page
    licenses = nil
    licenseLeft = nil
    openedSetting = setting.title
    openings += 1
  }

  @ViewBuilder private var results: some View {
    let found = self.found
    if found.isEmpty {
      Text(ui("沒有符合的設定")).foregroundStyle(.secondary).frame(maxWidth: .infinity, maxHeight: .infinity)
    } else {
      List(found) { setting in
        Button { openSetting(setting) } label: {
          VStack(alignment: .leading, spacing: 2) {
            Text(ui(setting.title))
            Text(ui(setting.page.rawValue)).font(.caption).foregroundStyle(.secondary)
          }
          .frame(maxWidth: .infinity, alignment: .leading)
          .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
      }
    }
  }

  @State private var showDiagnostics = false
  @State private var diagnosticReport = ""
  @State private var copyStatus = ""

  // Every switch and picker of the window but 打字統計's. Never serialize the defaults domain: its text may be personal.
  private func diagnostics() -> String {
    #if arch(arm64)
    let arch = "arm64"
    #else
    let arch = "x86_64"
    #endif
    let os = ProcessInfo.processInfo.operatingSystemVersion
    var lines = ["Project Key Diagnostics v1", "Version: \(currentVersion)",
                 "Platform: macOS \(os.majorVersion).\(os.minorVersion).\(os.patchVersion) \(arch)",
                 "Framework: InputMethodKit", "", "[Settings]"]
    func flag(_ key: String, _ value: Bool) { lines.append("\(key): \(value)") }
    // An option by its text; a number none of them has, as it is.
    func choice(_ key: String, _ value: Int, _ options: [Int: String]) { lines.append("\(key): \(options[value] ?? String(value))") }
    var layouts = [-1: "與繁體相同"]
    for method in Self.inputMethods {
      for (index, layout) in method.layouts.enumerated() {
        layouts[method.first + index] = method.name == "雙拼" ? layout + method.name : layout
      }
    }
    // Generated by tools/settings-search.py (report)
    flag(PKTraditionalChineseKey, traditional)
    choice(PKKeyboardLayoutKey, keyboardLayout, layouts)
    flag(PKSimplifiedKey, simplified)
    choice(PKSimplifiedKeyboardLayoutKey, simplifiedKeyboardLayout, layouts)
    choice(PKCangjieKey, cangjie, [0: "關閉", 1: "倉頡（最多 5 碼）", 2: "速成（首尾 2 碼）"])
    flag(PKBoBanKey, boBan)
    flag(PKOmitTonesKey, omitTones)
    flag("ZhuyinReconversion", zhuyinReconversion)
    flag(PKDigitPicksKey, digitPicks)
    choice(PKCompositionLimitKey, compositionLimit, [0: "不限", 2: "2 個音節", 4: "4 個音節", 8: "8 個音節", 16: "16 個音節", 32: "32 個音節"])
    flag(PKShuangpinKeysKey, shuangpinKeys)
    flag(PKAbbreviatedKey, abbreviated)
    flag(PKFuzzySoundsKey, fuzzySounds)
    flag(PKMixedInputKey, mixedInput)
    flag(PKZhuyinKeysKey, zhuyinKeys)
    flag(PKCjkSpacingKey, cjkSpacing)
    flag(PKEnglishModeKey, englishMode)
    flag(PKCapsLockToggleKey, capsLockToggle)
    flag(PKEnglishPhraseFirstKey, englishPhraseFirst)
    choice(PKJapaneseKey, japanese, [0: "關閉", 1: "羅馬字（shi：し）", 2: "注音（ㄒㄧ：し）", 3: "JIS かな（d：し）"])
    flag("JapanesePrivate", japanesePrivate)
    flag("JapaneseTraditional", japaneseTraditional)
    flag(PKShiftToggleKey, shiftToggle)
    choice(PKShiftSideKey, shiftSide, [0: "左右皆可", 1: "左 ⇧", 2: "右 ⇧"])
    flag(PKSimplifiedToggleKey, simplifiedToggle)
    flag(PKFullWidthToggleKey, fullWidthToggle)
    choice(PKControlPunctuationKey, controlPunctuation, [0: "⇧", 1: "⌃", 2: "微軟注音"])
    choice(PKHalfWidthPunctuationKey, halfWidthPunctuation, [0: "全形", 1: "半形", 2: "自訂"])
    flag(PKBackslashKeyKey, backslashKey)
    flag(PKSymbolKeyboardKey, symbolKeyboard)
    flag(PKEmojiListKey, emojiList)
    flag(PKEnglishToZhuyinKey, englishToZhuyin)
    flag(PKZhuyinToEnglishKey, zhuyinToEnglish)
    flag(PKTabSwitchesModeKey, tabSwitchesMode)
    flag(PKTabInterceptKey, tabIntercept)
    flag(PKDictationKey, dictation)
    flag(PKAutomaticSpeechKey, automaticSpeech)
    choice(PKSpeechChineseKey, speechChinese, [0: "台灣黑熊", 1: "Qwen3-ASR"])
    choice(PKSpeechEnglishKey, speechEnglish, [0: "台灣黑熊", 1: "Qwen3-ASR"])
    choice(PKSpeechJapaneseKey, speechJapanese, [0: "台灣黑熊", 1: "Qwen3-ASR"])
    flag(PKOcrKey, ocr)
    choice(PKOcrActionKey, ocrAction, [0: "複製到剪貼簿", 1: "複製並輸入至游標處", 2: "僅輸入至游標處"])
    flag(PKOcrKeepLineBreaksKey, ocrKeepLineBreaks)
    flag(PKOcrQrCodeKey, ocrQrCode)
    choice(PKOcrEngineKey, ocrEngine, [0: "系統內建", 1: "本機離線模型"])
    flag(PKTypingCandidatesKey, typingCandidates)
    choice(PKVerticalKey, vertical, [0: "橫式", 1: "直式"])
    choice(PKGridColumnsKey, gridColumns, [0: "6", 1: "7", 2: "8", 3: "9"])
    choice(PKRowWidthKey, rowWidth, [0: "自動", 1: "固定"])
    choice(PKCandidateSizeKey, candidateSize, [:])
    choice(PKAppearanceKey, appearance, [3: "自動", 2: "淺色", 0: "深色", 1: "Liquid Glass"])
    flag(PKShowModeBadgeKey, showModeBadge)
    flag(PKShowWidthFillKey, showWidthFill)
    choice(PKProofPreviewKey, proofPreview, [0: "永遠", 1: "有可疑字時", 2: "關閉"])
    choice(PKChoosingProofKey, choosingProof, [0: "永遠", 1: "有可疑字時", 2: "關閉"])
    flag(PKInputWindowKey, inputWindow)
    choice(PKInputWindowScaleKey, inputWindowScale, [80: "80%", 100: "100%", 120: "120%", 150: "150%", 175: "175%", 200: "200%"])
    choice(PKCandidatePositionKey, candidatePosition, [0: "游標後（Windows）", 1: "游標前（macOS）"])
    flag(PKNextDoubtfulKey, nextDoubtful)
    choice(PKSelectionKeysKey, selectionKeys, [0: "123456789", 1: "asdfghjkl", 2: "asdfgzxcvb", 3: "自訂"])
    flag(PKKeypadPicksKey, keypadPicks)
    flag(PKWheelScrollKey, wheelScroll)
    choice(PKSpaceActionKey, spaceAction, [0: "選字", 1: "輸入空白", 2: "送出整句", 3: "無動作", 4: "插入空白，繼續組字"])
    choice(PKReturnActionKey, returnAction, [0: "原樣送出", 1: "送出整句"])
    choice(PKAddWordCursorKey, addWordCursor, [0: "移到選取尾端", 1: "移到句尾", 2: "停在原地"])
    flag(PKRememberChoicesKey, rememberChoices)
    flag(PKTextSnippetsKey, textSnippets)
    flag(PKTextSnippetsInEnglishKey, textSnippetsInEnglish)
    flag(PKModePerAppKey, modePerApp)
    flag(PKShowModeOnFocusKey, showModeOnFocus)
    flag(PKJucheKey, juche)
    flag(PKCheckForUpdatesKey, checkForUpdates)
    choice(PKSelectionModelKey, selectionModel, [0: "Project Key（內建）", 1: "善解輸入法（BopoMola）"])
    // End generated report
    lines += ["", "[Speech]", "BlackBearInstalled: \(blackBear.hasInstalledVersion)", "QwenInstalled: \(qwen.hasInstalledVersion)"]
    return lines.joined(separator: "\n")
  }

  private var diagnosticButton: some View {
    Button(ui("自我診斷")) {
      diagnosticReport = diagnostics()
      copyStatus = ""
      showDiagnostics = true
    }
    .sheet(isPresented: $showDiagnostics) {
      VStack(alignment: .leading, spacing: 12) {
        Text(ui("自我診斷")).font(.headline)
        Text(ui("僅在本機產生。分享前請確認內容。"))
        ScrollView {
          Text(verbatim: diagnosticReport).font(.system(.body, design: .monospaced))
            .textSelection(.enabled).frame(maxWidth: .infinity, alignment: .leading)
        }
        HStack {
          Button(ui("複製診斷資訊")) {
            let board = NSPasteboard.general
            board.clearContents()
            copyStatus = board.setString(diagnosticReport, forType: .string) ? "已複製" : "無法複製"
          }
          if !copyStatus.isEmpty { Text(ui(copyStatus)) }
          Spacer()
          Button(ui("完成")) { showDiagnostics = false }.keyboardShortcut(.defaultAction)
        }
      }.padding(20).frame(width: 520, height: 500)
    }
  }


  // 輸入方式's 輸入方式 and the 鍵盤排列 or 方案 under it, which make up Setting::kKeyboardLayout (#12):
  // a method's layouts are the values from its first on.
  private struct InputMethod {
    let name: String
    let layoutsTitle: String
    let first: Int
    let layouts: [String]
  }
  private static let inputMethods = [
    InputMethod(name: "注音", layoutsTitle: "鍵盤排列", first: 0, layouts: ["大千", "倚天", "許氏", "倚天 26 鍵", "IBM"]),
    InputMethod(name: "拼音（Beta）", layoutsTitle: "方案", first: 5, layouts: ["漢語拼音", "注音二式", "耶魯拼音", "華羅拼音", "通用拼音", "威妥瑪拼音", "國語羅馬字", "拉丁化新文字", "郵政式拼音", "法式拼音", "德式拼音"]),
    InputMethod(name: "雙拼", layoutsTitle: "方案", first: 16, layouts: ["微軟", "搜狗", "國標", "自然碼", "紫光", "智能 ABC", "拼音加加"]),
  ]

  // Nil for 簡體中文's -1, 與繁體相同.
  private static func method(of layout: Int) -> InputMethod? { inputMethods.last { $0.first <= layout } }

  // Another method saves its first layout. 與繁體相同 needs no layout picker.
  @ViewBuilder private func inputMethodRows(_ layout: Binding<Int>, sameAsTraditional: Bool = false) -> some View {
    Picker(selection: Binding(get: { Self.method(of: layout.wrappedValue)?.first ?? -1 }, set: { layout.wrappedValue = $0 })) {
      if sameAsTraditional { Text(ui("與繁體相同")).tag(-1) }
      ForEach(Self.inputMethods, id: \.first) { Text(ui($0.name)).tag($0.first) }
    } label: {
      Text(ui("輸入方式"))
    }
    if let method = Self.method(of: layout.wrappedValue) {
      Picker(selection: layout) {
        ForEach(method.layouts.indices, id: \.self) { Text(ui(method.layouts[$0])).tag(method.first + $0) }
      } label: {
        Text(ui(method.layoutsTitle))
      }
    }
  }


  private var scriptSwitchLabel: Color { canSwitchScript ? .primary : Color(nsColor: .disabledControlTextColor) }
  private var simplifiedLayout: Int { simplifiedKeyboardLayout < 0 ? keyboardLayout : simplifiedKeyboardLayout }
  private var japaneseOn: Bool { japanese != 0 }
  private var cangjieOn: Bool { cangjie != 0 }
  private var traditionalZhuyin: Bool { keyboardLayout < 5 }
  private var simplifiedZhuyin: Bool { simplifiedLayout < 5 }
  private var microsoftPunctuation: Bool { controlPunctuation == 2 }
  // Generated by tools/settings-rules.py
  private var chinese: Bool { traditional || simplified }
  private var onlyTraditional: Bool { traditional && !simplified && !japaneseOn }
  private var onlySimplified: Bool { simplified && !traditional && !japaneseOn }
  private var canSwitchScript: Bool { traditional && simplified }
  private var canShift: Bool { englishMode || (chinese && (japaneseOn || cangjieOn)) }
  private var canRemember: Bool { canShift || fullWidthToggle || canSwitchScript }
  private var hasZhuyin: Bool { (traditional && traditionalZhuyin) || (simplified && simplifiedZhuyin) }
  private var hasPinyin: Bool { (traditional && !traditionalZhuyin) || (simplified && !simplifiedZhuyin) }
  private var canSetPunctuationWidth: Bool { chinese && (!microsoftPunctuation || hasPinyin || cangjieOn) }
  private var zhuyinSentence: Bool { hasZhuyin && !boBan }
  private var canOmitTones: Bool { zhuyinSentence && !abbreviated }
  private var chineseSentence: Bool { hasPinyin || zhuyinSentence }
  private var mixedInputActive: Bool { chineseSentence && mixedInput }
  private var canShowZhuyinKeys: Bool { zhuyinSentence && mixedInput && !abbreviated && !omitTones }
  private var canZhuyinToEnglish: Bool { !mixedInputActive }
  private var doubtfulInput: Bool { zhuyinSentence || japaneseOn }
  private var sentenceInput: Bool { chineseSentence || japaneseOn }
  private var canPickByKeypad: Bool { (sentenceInput && typingCandidates) || (chinese && cangjieOn) }
  private var returnActs: Bool { sentenceInput || (chinese && cangjieOn) }
  // End generated rules
  private var newerReleaseNotes: ChangelogRelease? {
    let target: String
    switch update {
    case .installable(let version, _): target = version
    default: return nil
    }
    return releases.first { $0.version == target }
  }

  private func runUpdateCheck() async {
    update = .checking
    update = await checkForUpdate()
  }

  private var englishLabel: Color { englishMode ? .primary : Color(nsColor: .disabledControlTextColor) }
  private var zhuyinToEnglishLabel: Color { canZhuyinToEnglish ? .primary : Color(nsColor: .disabledControlTextColor) }
  private var phraseFirstLabel: Color { (zhuyinToEnglish || mixedInputActive) ? .primary : Color(nsColor: .disabledControlTextColor) }
  private var tabConverts: Bool { englishMode && (zhuyinToEnglish || mixedInputActive || englishToZhuyin) }
  private var tabSwitchLabel: Color { tabConverts ? .primary : Color(nsColor: .disabledControlTextColor) }
  private var shiftLabel: Color { canShift ? .primary : Color(nsColor: .disabledControlTextColor) }
  private var scriptKeyLabel: Color { canSwitchScript && simplifiedToggle ? .primary : Color(nsColor: .disabledControlTextColor) }
  private var sentenceLabel: Color { !sentenceInput ? Color(nsColor: .disabledControlTextColor) : .primary }
  private var zhuyinKeysLabel: Color { canShowZhuyinKeys ? .primary : Color(nsColor: .disabledControlTextColor) }

  var body: some View {
    NavigationSplitView {
      VStack(spacing: 0) {
        TextField(ui("搜尋"), text: $query).textFieldStyle(.roundedBorder).padding(.horizontal, 10).padding(.vertical, 6)
          .onSubmit { if let first = found.first { openSetting(first) } }
        // The results stand in for the pages while there is text.
        if query.allSatisfy(\.isWhitespace) {
          List(selection: Binding<Page?>(get: { page }, set: { chosen in
            guard let chosen else { return }
            page = chosen
            licenses = nil
            licenseLeft = nil
          })) {
            // The pages fall in groups, set apart as System Settings sets its own.
            ForEach(Page.runs.indices, id: \.self) { index in
              let run = Page.runs[index]
              Section(ui(["語言", "共用設定", "個人化", "系統"][index])) {
                ForEach(run.filter { $0 != .voice || blackBear.supported }, id: \.self) { page in
                  Label {
                    Text(ui(page.rawValue))
                  } icon: {
                    page.icon
                  }
                }
              }
              .tag(page as Page?)
            }
          }
        } else {
          results
        }
      }
      .navigationSplitViewColumnWidth(190)
      .modifier(FixedSidebar())
    } detail: {
      ScrollViewReader { rows in
        Form {
          if let licenses {
            LicensesForm(page: licenses, open: openLicenses)
          } else {
            pageContent(page)
          }
        }
          .formStyle(.grouped)
          .id(licenses)  // each sub page from its top
          .environment(\.openedSetting, openedSetting)
          .task(id: licenses) {
            guard let licenseLeft else { return }
            try? await Task.sleep(nanoseconds: 100_000_000)  // the page is laid out by then
            rows.scrollTo(licenseLeft, anchor: .center)
          }
          .task(id: openings) {
            guard let title = openedSetting else { return }
            try? await Task.sleep(nanoseconds: 100_000_000)  // the page is laid out by then
            rows.scrollTo(title, anchor: .center)
            try? await Task.sleep(nanoseconds: 1_500_000_000)
            if !Task.isCancelled { openedSetting = nil }
          }
      }
      .navigationTitle(detailTitle)
      .toolbar {
        if let licenses {
          ToolbarItem(placement: .navigation) { LicenseBackButton(page: licenses, open: openLicenses) }
        }
      }
    }
    .frame(width: min(940, (NSScreen.main?.visibleFrame.width ?? 972) - 32),
           height: min(740, (NSScreen.main?.visibleFrame.height ?? 788) - 48))
    .task { await runUpdateCheck() }
    .task {
      let history = await releaseHistory()
      if !history.isEmpty { releases = history }
    }
    .task {
      if blackBear.supported {
        microphones.refresh()  // for the search, before their page shows
        await blackBear.check()
        await qwen.check()
      }
      await ocrModel.check()
    }
  }

  private func openLicenses(_ next: LicensePage?) {
    if next == nil { licenseLeft = "授權" } else if case .item(let item) = licenses { licenseLeft = item.name } else { licenseLeft = nil }
    licenses = next
  }

  private var detailTitle: String {
    switch licenses {
    case .list: return ui("授權")
    case .item(let item): return item.name
    case nil: return ui(page.rawValue)
    }
  }

  // A mode's speech model by hand, kept while automatic selection decides.
  private func speechPicker(_ title: String, _ model: Binding<Int>) -> some View {
    Picker(selection: model, label: SettingTitle(title)) {
      Text(ui("台灣黑熊")).tag(0)
      Text("Qwen3-ASR").tag(1)
    }
    .disabled(automaticSpeech)
  }

  private func keyboard(_ title: String, enabled: Binding<Bool>, layout: Binding<Int>, locked: Bool, inherit: Bool = false) -> some View {
    LabeledContent {
      HStack {
        if enabled.wrappedValue {
          inputMethodRows(layout, sameAsTraditional: inherit)
            .labelsHidden()
            .fixedSize()
        }
        Toggle(ui(title), isOn: enabled).labelsHidden().toggleStyle(.switch).disabled(locked)
      }
    } label: {
      SettingTitle(title)
    }
  }

  private var zhuyinOptions: some View {
    GroupBox(ui("注音")) {
      VStack(alignment: .leading, spacing: 12) {
        Toggle(isOn: $boBan) {
          SettingTitle("ㄅ半模式")
          Text(ui("輸入聲調後用方向鍵選字，空白鍵翻頁"))
        }
        .disabled(!hasZhuyin)
        Toggle(isOn: $omitTones) {
          SettingTitle("省略聲調", color: sentenceLabel)
          Text(ui("ㄕㄉㄜ 直接成「是的」；關閉時 ㄞㄋㄧˇ 仍為「愛你」"))
        }
        .disabled(!canOmitTones)
        Toggle(isOn: $zhuyinReconversion) { SettingTitle("送出後重選注音詞（Shift+Backspace）") }
        .disabled(!zhuyinSentence)
      }
      .frame(maxWidth: .infinity, alignment: .leading)
      .padding(6)
    }
  }

  private var pinyinOptions: some View {
    GroupBox(ui("拼音與雙拼")) {
      VStack(alignment: .leading, spacing: 12) {
        Toggle(isOn: $digitPicks) {
          SettingTitle("數字鍵選字")
          Text(ui("開啟後無法用數字標聲調"))
        }
        .disabled(!hasPinyin || !typingCandidates)
        Picker(selection: $compositionLimit) {
          Text(ui("不限")).tag(0)
          ForEach([2, 4, 8, 16, 32], id: \.self) { count in
            Text(ui("\(count) 個音節")).tag(count)
          }
        } label: {
          SettingTitle("組字音節上限")
          Text(ui("超過上限時，自動送出前面的完整詞，保留後面的音節供修改"))
        }
        .disabled(!hasPinyin)
        Toggle(isOn: $shuangpinKeys) {
          SettingTitle("雙拼顯示按鍵")
          Text(ui("組字區顯示按下的雙拼鍵，不展開為漢語拼音"))
        }
        .disabled(!hasPinyin)
      }
      .frame(maxWidth: .infinity, alignment: .leading)
      .padding(6)
    }
  }

  @ViewBuilder private func pageContent(_ selected: Page) -> some View {
    switch selected {
    case .inputs: inputsPage
    case .english: englishPage
    case .japanese: japanesePage
    case .mode: modePage
    case .voice: voicePage
    case .ocr: ocrPage
    case .window: windowPage
    case .choose: choosePage
    case .words: wordsPage
    case .snippets: snippetsPage
    case .stats: statsPage
    case .general: generalPage
    case .updates: updatesPage
    case .about: aboutPage
    }
  }

  @ViewBuilder private var inputsPage: some View {
    Section(ui("中文鍵盤")) {
      keyboard("繁體中文", enabled: $traditional, layout: $keyboardLayout, locked: onlyTraditional)
      keyboard("簡體中文", enabled: $simplified, layout: $simplifiedKeyboardLayout, locked: onlySimplified, inherit: true)
        .help(ui("與繁體中文都開啟時預設輸出簡體，可用選單或快捷鍵切回繁體"))
      Picker(selection: $cangjie) {
        Text(ui("關閉")).tag(0)
        Text(ui("倉頡（最多 5 碼）")).tag(1)
        Text(ui("速成（首尾 2 碼）")).tag(2)
      } label: {
        SettingTitle("倉頡輸入（Beta）")
        Text(ui("以倉頡字根輸入中文，啟用後可按 ⇧ 或 ⇪ 切換"))
      }
      .disabled(!chinese)
    }
    ViewThatFits(in: .horizontal) {
      HStack(alignment: .top, spacing: 16) {
        zhuyinOptions.frame(minWidth: 280)
        pinyinOptions.frame(minWidth: 280)
      }
      VStack(spacing: 16) {
        zhuyinOptions
        pinyinOptions
      }
    }
    Section(ui("中文共用")) {
      Toggle(isOn: $abbreviated) {
        SettingTitle("簡拼", color: sentenceLabel)
        Text(ui("ㄨㄇ 成「我們」"))
      }
      .disabled(!chineseSentence)
      Toggle(isOn: $fuzzySounds) {
        SettingTitle("近似音")
        Text(ui("ㄓ/ㄗ、ㄣ/ㄥ 等的字也列出"))
      }
      .disabled(!chinese)
      Toggle(isOn: $mixedInput) {
        SettingTitle("中英混打", color: sentenceLabel)
        Text(ui("中文模式直接輸入英文與中英混合詞，如 USB線、CP值、GitHub。關閉後不自動辨識英文"))
      }
      .disabled(!chineseSentence)
      Toggle(isOn: $zhuyinKeys) {
        SettingTitle("注音顯示按鍵", color: zhuyinKeysLabel)
        Text(ui("組字區顯示按下的按鍵，注音列在候選視窗；拼不成注音的按鍵保留為英文"))
      }
      .disabled(!canShowZhuyinKeys)
      Toggle(isOn: $cjkSpacing) { SettingTitle("中英間加空格") }
      .disabled(!chinese)
    }
  }

  @ViewBuilder private var englishPage: some View {
    Section(ui("英文")) {
      Toggle(isOn: $englishMode) {
        SettingTitle("啟用")
        Text(ui("關閉後，切換語言時會略過英文"))
      }
      if englishMode {
        Toggle(isOn: $capsLockToggle) {
          SettingTitle("⇪ 切換英文", color: englishLabel)
          Text(ui("切換英文與上次使用的語言。關閉 ⇧ 切換時可輪流切換所有語言"))
        }
      }
      if zhuyinToEnglish || mixedInputActive {
        Toggle(isOn: $englishPhraseFirst) {
          SettingTitle("整段英文優先", color: phraseFirstLabel)
          Text(ui("開頭可當注音時，「up next」列在「next」前"))
        }
      }
    }
  }

  @ViewBuilder private var japanesePage: some View {
    Section(ui("日文")) {
      Picker(selection: Binding(get: { japanese }, set: { if $0 != 0 || chinese { japanese = $0 } })) {
        Text(ui("關閉")).tag(0)
        Text(ui("羅馬字（shi：し）")).tag(1)
        Text(ui("注音（ㄒㄧ：し）")).tag(2)
        Text(ui("JIS かな（d：し）")).tag(3)
      } label: {
        SettingTitle("日文輸入（Beta）")
        Text(ui("以羅馬字、注音或かな輸入日文，模式錯誤時可按 ⇥ 轉換"))
      }
      if japaneseOn {
        Toggle(isOn: $japanesePrivate) { SettingTitle("日文隱私模式") }
        Toggle(isOn: $japaneseTraditional) {
          SettingTitle("日文傳統變換")
          Text(ui("先顯示假名，按空白鍵才轉換漢字"))
        }
      }
    }
  }

  @ViewBuilder private var modePage: some View {
    Section(ui("切換語言")) {
      Toggle(isOn: $shiftToggle) {
        SettingTitle("單按 ⇧ 切換語言", color: shiftLabel)
        Text(ui("單按回到上次使用的語言，連按可輪流切換已啟用的語言"))
      }
      .disabled(!canShift)
      Picker(selection: $shiftSide, label: SettingTitle("切換語言的 ⇧")) {
        Text(ui("左右皆可")).tag(0)
        Text(ui("左 ⇧")).tag(1)
        Text(ui("右 ⇧")).tag(2)
      }
      .disabled(!canShift || !shiftToggle)
    }
    Section(ui("繁簡切換")) {
      Toggle(isOn: $simplifiedToggle) {
        SettingTitle("快捷鍵切換繁簡", color: scriptSwitchLabel)
        Text(ui("繁體中文與簡體中文都啟用時可用"))
      }
      .disabled(!canSwitchScript)
      HotkeyRecorderRow(id: "simplified", title: "繁簡切換鍵", keyCode: $simplifiedKeyCode, modifiers: $simplifiedModifiers,
                        allowLoneModifier: false, activeRecorder: $recordingTarget, labelColor: scriptKeyLabel)
        .disabled(!canSwitchScript || !simplifiedToggle)
    }
    Section(ui("全半形")) {
      Toggle(isOn: $fullWidthToggle) {
        SettingTitle("⇧ Space 切換全形")
        Text(ui("全形模式下，英數字元與符號以全形輸入"))
      }
    }
    Section(ui("標點符號")) {
      Picker(selection: $controlPunctuation) {
        Text("⇧").tag(0)
        Text("⌃").tag(1)
        Text(ui("微軟注音")).tag(2)
      } label: {
        SettingTitle("標點組合鍵")
        Text(ui("中文模式下搭配標點鍵輸入中文標點；選 ⌃ 時，注音的 ⇧ 加標點鍵輸入鍵面上的符號；選微軟注音時，直接按符號依全半形模式輸出、⌃ 組合鍵出全形中文標點"))
      }
      Picker(selection: $halfWidthPunctuation) {
        Text(ui("全形")).tag(0)
        Text(ui("半形")).tag(1)
        Text(ui("自訂")).tag(2)
      } label: {
        SettingTitle("標點寬度")
        Text(ui("設定中文模式的標點寬度。選擇「自訂」可逐一設定。"))
      }
      .disabled(!canSetPunctuationWidth)
      if halfWidthPunctuation == 2 {
        LabeledContent {
          EmptyView()
        } label: {
          SettingTitle("自訂標點寬度")
          Text(ui("選取符號可切換寬度。底色填滿表示全形，僅填滿左半部表示半形。"))
        }
        .disabled(!canSetPunctuationWidth)
        WidthMarks(controlPunctuation: controlPunctuation == 1)
          .disabled(!canSetPunctuationWidth)
      }
      Toggle(isOn: $backslashKey) { SettingTitle("\\ 鍵輸入反斜線") }
      .disabled(!canSetPunctuationWidth)
      Toggle(isOn: $symbolKeyboard) {
        SettingTitle("鍵盤式符號表")
        Text(ui("按 ` 開啟鍵盤式符號表，按 Tab 切換頁面；關閉時顯示清單式符號表"))
      }
      if symbolKeyboard {
        LabeledContent {
          HStack(spacing: 8) {
            Button(ui("編輯…")) { PKEditSymbolKeyboard() }
            Button(ui("還原預設")) { resettingSymbolKeyboard = true }
          }
        } label: {
          SettingTitle("自訂鍵盤符號表")
          Text(ui("編輯各鍵符號或新增分頁，存檔後下次按 ` 生效"))
        }
        .alert(ui("還原預設鍵盤符號表？"), isPresented: $resettingSymbolKeyboard) {
          Button(ui("還原預設"), role: .destructive) {
            if !PKResetSymbolKeyboard() { resetSymbolKeyboardFailed = true }
          }
          Button(ui("取消"), role: .cancel) {}
        } message: {
          Text(ui("將刪除自訂的符號表設定，並恢復內建的「一般」、「數學」、「特殊」三頁。"))
        }
        .alert(ui("無法刪除資料"), isPresented: $resetSymbolKeyboardFailed) {
          Button(ui("好")) {}
        }
      }
    }
    Section(ui("表情符號")) {
      Toggle(isOn: $emojiList) {
        SettingTitle("表情符號表")
        if emojiKeyCode == Int(kVK_ANSI_Grave) &&
           (NSEvent.ModifierFlags(rawValue: UInt(emojiModifiers)).intersection(hotkeyModifierMask) == .shift) {
          Text(ui("按 ~ 開啟。停用此功能時，按 ~ 直接輸入～。"))
        } else {
          Text(ui("按 %s 開啟。按 ~ 直接輸入～。").replacingOccurrences(of: "%s", with: formatHotkey(keyCode: emojiKeyCode, modifiers: emojiModifiers)))
        }
      }
      HotkeyRecorderRow(id: "emoji", title: "表情符號表鍵", keyCode: $emojiKeyCode, modifiers: $emojiModifiers,
                        allowLoneModifier: false, activeRecorder: $recordingTarget)
        .disabled(!emojiList)
    }
    Section(ui("跨語言轉換（⇥）")) {
      Toggle(isOn: $englishToZhuyin) {
        SettingTitle("英文轉中文或日文", color: englishLabel)
        Text(ui("用英文輸入 ji3，按 ⇥ 成「我」，開日文時 kitte 成「切手」"))
      }
      .disabled(!englishMode)
      Toggle(isOn: $zhuyinToEnglish) {
        SettingTitle("中文或日文轉英文", color: zhuyinToEnglishLabel)
        Text(ui(mixedInputActive
          ? "已開啟中英混打，中文模式會直接輸入英文；關閉後可調整此項目"
          : "中文或日文（羅馬字）模式打的 hello 按 ⇥ 成英文，注音也列入候選"))
      }
      .disabled(!canZhuyinToEnglish)
      Toggle(isOn: $tabSwitchesMode) {
        SettingTitle("轉換後切換語言", color: tabSwitchLabel)
      }
      .disabled(!tabConverts)
      Toggle(isOn: $tabIntercept) {
        SettingTitle("防止 Electron 等 App 誤觸 ⇥")
        Text(ui("在系統層級攔截 ⇥，避免轉換或送出時同時觸發 App 的 Tab 動作；需授予「輔助使用」權限"))
      }
      .onChange(of: tabIntercept) { enabled in
        PKNotifyTabInterceptChanged()
        if enabled {
          tabPermissions.refresh()
          if !tabPermissions.granted { tabPermissions.requestAccess() }
        }
      }
      if tabIntercept {
        LabeledContent {
          HStack(spacing: 8) {
            PermissionBadge(granted: tabPermissions.granted, known: tabPermissions.known, running: tabPermissions.inputMethodRunning)
            if !tabPermissions.granted {
              Button(ui("要求權限…")) { tabPermissions.requestAccess() }
              Button(ui("開啟設定")) { PKOpenAccessibilitySettings() }
            }
          }
        } label: {
          SettingTitle("輔助使用權限")
          Text(ui("僅在有組字或出現 ⇥ 轉換提示時攔截 ⇥，一般按 ⇥ 不受影響"))
        }
        if !tabPermissions.granted {
          QuickAddInputMethodRow()
        }
      }
    }
    .onAppear { tabPermissions.refresh() }
    .task(id: tabIntercept) {
      guard tabIntercept else { return }
      tabPermissions.refresh()
      while !Task.isCancelled && !tabPermissions.granted {
        try? await Task.sleep(nanoseconds: 1_500_000_000)
        if tabPermissions.isWindowVisible { tabPermissions.refresh() }
      }
    }
  }

  @ViewBuilder private var voicePage: some View {
    Section(ui("錄音")) {
      Toggle(isOn: $dictation) {
        SettingTitle("語音輸入（Beta）")
        Text(ui("按住語音輸入鍵說話，放開後輸入；連按兩下則持續錄音"))
      }
      .onChange(of: dictation) { _ in blackBear.reloadChosen() }
      HotkeyRecorderRow(id: "dictation", title: "語音輸入鍵", detail: "啟用語音輸入時，此按鍵專供錄音，不會傳送至應用程式。",
                        keyCode: $dictationKeyCode, modifiers: $dictationModifiers,
                        allowLoneModifier: true, activeRecorder: $recordingTarget)
        .disabled(!dictation)
      Picker(selection: $microphone) {
        Text(ui("跟隨系統")).tag("")
        ForEach(microphones.names(keeping: microphone), id: \.self) { name in
          Text(name).tag(name)
        }
      } label: {
        SettingTitle("麥克風")
      }
      .disabled(!dictation)
      .onAppear { microphones.refresh() }
    }
    Section(ui("辨識模型")) {
      // With one downloaded every mode uses it (ResolveSpeechModel), so there is a choice only with both.
      if blackBear.hasInstalledVersion && qwen.hasInstalledVersion {
        Toggle(isOn: $automaticSpeech) {
          SettingTitle("依輸入模式自動選擇")
          Text(ui("自動選擇時，中文用台灣黑熊，英文與日文用 Qwen3-ASR。"))
        }
        speechPicker("中文", $speechChinese)
        speechPicker("英文", $speechEnglish)
        speechPicker("日文", $speechJapanese)
      }
      SpeechModelRow(updater: blackBear, title: "台灣黑熊 BlackBear-ASR", detail: "OpenFormosa 開發，聽得懂臺灣國語；約 1.5 GB",
                     removeTitle: "移除台灣黑熊？")
      SpeechModelRow(updater: qwen, title: "Qwen3-ASR 0.6B", detail: "約 1 GB", removeTitle: "移除 Qwen3-ASR？")
    }
  }

  @ViewBuilder private var ocrPage: some View {
    Section(ui("螢幕擷取")) {
      Toggle(isOn: $ocr) {
        SettingTitle("啟用螢幕取字（OCR）")
        Text(ui("框選螢幕區域辨識文字或 QR Code，放開後自動複製到剪貼簿"))
      }
      .onChange(of: ocr) { enabled in
        DistributedNotificationCenter.default().postNotificationName(.PKReloadOcr, object: nil, userInfo: nil, deliverImmediately: true)
        if enabled { ocrPermissions.refresh() }
      }
      HotkeyRecorderRow(id: "ocr", title: "螢幕取字快捷鍵", detail: "點選後按下組合鍵或功能鍵（按 Esc 取消）",
                        keyCode: $ocrKeyCode, modifiers: $ocrModifiers,
                        allowLoneModifier: false, activeRecorder: $recordingTarget,
                        onRecordingChanged: { recording in
                          DistributedNotificationCenter.default().postNotificationName(
                            recording ? .PKPauseOcrHotkey : .PKReloadOcr, object: nil, userInfo: nil, deliverImmediately: true)
                        })
        .onChange(of: ocrKeyCode) { _ in
          DistributedNotificationCenter.default().postNotificationName(.PKReloadOcr, object: nil, userInfo: nil, deliverImmediately: true)
        }
        .onChange(of: ocrModifiers) { _ in
          DistributedNotificationCenter.default().postNotificationName(.PKReloadOcr, object: nil, userInfo: nil, deliverImmediately: true)
        }
      LabeledContent {
        HStack(spacing: 8) {
          PermissionBadge(granted: ocrPermissions.granted, known: ocrPermissions.known, running: ocrPermissions.inputMethodRunning)
          if !ocrPermissions.granted {
            Button(ui("要求權限…")) { ocrPermissions.requestAccess() }
            Button(ui("開啟設定")) { PKOpenScreenCaptureSettings() }
          }
        }
      } label: {
        SettingTitle("螢幕錄製權限")
        Text(ui("需要「螢幕錄製」權限才能擷取畫面文字，影像僅在本機處理，不會儲存或上傳"))
      }
      if !ocrPermissions.granted {
        QuickAddInputMethodRow()
      }
      Picker(selection: $ocrAction, label: SettingTitle("辨識後動作")) {
        Text(ui("複製到剪貼簿")).tag(0)
        Text(ui("複製並輸入至游標處")).tag(1)
        Text(ui("僅輸入至游標處")).tag(2)
      }
      .disabled(!ocr)
      Toggle(isOn: $ocrKeepLineBreaks) {
        SettingTitle("保留換行")
        Text(ui("辨識多行文字時保留原有換行；仍可在結果通知中單次切換"))
      }
      .disabled(!ocr)
      Toggle(isOn: $ocrQrCode) {
        SettingTitle("同時辨識 QR Code")
        Text(ui("框選區域內含 QR Code 時自動解碼內容，網址可在通知中開啟"))
      }
      .disabled(!ocr)
    }
    .onAppear { ocrPermissions.refresh() }
    .task(id: ocrPermissions.granted) {
      guard !ocrPermissions.granted else { return }
      ocrPermissions.refresh()
      while !Task.isCancelled && !ocrPermissions.granted {
        try? await Task.sleep(nanoseconds: 1_500_000_000)
        if ocrPermissions.isWindowVisible { ocrPermissions.refresh() }
      }
    }
    Section(ui("辨識引擎")) {
      Picker(selection: $ocrEngine) {
        Text(ui("系統內建")).tag(0)
        Text(ui("本機離線模型")).tag(1)
      } label: {
        SettingTitle("辨識引擎")
        Text(ui("使用作業系統內建的文字辨識，或切換為下載的本機離線模型"))
      }
      .disabled(!ocr)
      .onChange(of: ocrEngine) { _ in
        DistributedNotificationCenter.default().postNotificationName(.PKReloadOcr, object: nil, userInfo: nil, deliverImmediately: true)
      }
      SpeechModelRow(updater: ocrModel, title: "本機 OCR 模型", detail: "可選下載，提供跨平台一致的中文、英文與日文辨識；約 25 MB",
                     removeTitle: "移除本機 OCR 模型？")
    }
  }

  @ViewBuilder private var windowPage: some View {
    Section(ui("顯示與排列")) {
      Toggle(isOn: $typingCandidates) {
        SettingTitle("輸入時顯示候選字", color: sentenceLabel)
        Text(ui("關閉後可按 ↓ 選字，整句預覽仍依下方設定顯示"))
      }
      .disabled(!sentenceInput)
      Picker(selection: $vertical, label: SettingTitle("候選字排列")) {
        Text(ui("橫式")).tag(0)
        Text(ui("直式")).tag(1)
      }
      .help(ui("直式一行一個候選字，↑↓ 選字，→ 展開"))
      Picker(selection: $gridColumns, label: SettingTitle("每列欄數")) {
        ForEach(0..<4) { Text("\($0 + 6)").tag($0) }
      }
      Picker(selection: $rowWidth) {
        Text(ui("自動")).tag(0)
        Text(ui("固定")).tag(1)
      } label: {
        SettingTitle("候選列寬度")
        Text(ui("自動隨候選字長短排列；固定時每格等寬"))
      }
      .disabled(vertical != 0)
    }
    Section(ui("顏色與效果")) {
      Picker(selection: Binding(get: { candidateSize > 0 }, set: { candidateSize = $0 ? 100 : 0 }), label: SettingTitle("大小")) {
        Text(ui("自動")).tag(false)
        Text(ui("自訂")).tag(true)
      }
      if candidateSize > 0 {
        LabeledContent {
          HStack {
            Slider(value: Binding(get: { Double(candidateSize) }, set: { candidateSize = Int($0) }), in: 70...150, step: 10)
            Text("\(candidateSize)%").monospacedDigit().frame(width: 44, alignment: .trailing)
          }
        } label: {
          SettingTitle("比例")
        }
      }
      Picker(selection: $appearance, label: SettingTitle("外觀")) {
        Text(ui("自動")).tag(3)
        Text(ui("淺色")).tag(2)
        Text(ui("深色")).tag(0)
        if PKGlassAvailable() { Text("Liquid Glass").tag(1) }
      }
      ThemeColors(title: "主題色", choiceKey: PKThemeColorKey, customKey: PKCustomThemeColorKey)
      Toggle(isOn: $showModeBadge) {
        SettingTitle("顯示切換提示")
        Text(ui("切換語言、全半形或繁簡時，在游標旁顯示目前的模式"))
      }
      ThemeColors(title: "切換提示色", detail: "切換語言或全形時的浮動提示顏色", choiceKey: PKBadgeColorKey, customKey: PKCustomBadgeColorKey, badge: true)
        .disabled(!showModeBadge)
      Toggle(isOn: $showWidthFill) {
        SettingTitle("顯示全半形底色")
        Text(ui("關閉後，浮動提示只顯示語言圖示，仍可切換全半形"))
      }
      .disabled(!fullWidthToggle || !showModeBadge)
    }
    Section(ui("整句預覽")) {
      Picker(selection: $proofPreview) {
        Text(ui("永遠")).tag(0)
        Text(ui("有可疑字時")).tag(1)
        Text(ui("關閉")).tag(2)
      } label: {
        SettingTitle("輸入時")
        Text(ui("候選視窗上方列出整句，標出可疑字"))
      }
      .disabled(inputWindow || !doubtfulInput)
      Picker(selection: $choosingProof, label: SettingTitle("選字時")) {
        Text(ui("永遠")).tag(0)
        Text(ui("有可疑字時")).tag(1)
        Text(ui("關閉")).tag(2)
      }
      .disabled(inputWindow || !doubtfulInput)
      Toggle(isOn: $inputWindow) {
        SettingTitle("獨立輸入視窗")
        Text(ui("整句只顯示在候選視窗，App 內先放一個空白"))
      }
      Picker(selection: $inputWindowScale) {
        ForEach([80, 100, 120, 150, 175, 200], id: \.self) { scale in
          Text("\(scale)%").tag(scale)
        }
      } label: {
        SettingTitle("獨立輸入視窗縮放比例")
        Text(ui("調整獨立輸入視窗的顯示大小，不影響候選字視窗"))
      }
      .disabled(!inputWindow)
    }
  }

  @ViewBuilder private var choosePage: some View {
    Section(ui("選字行為")) {
      Picker(selection: $candidatePosition) {
        Text(ui("游標後（Windows）")).tag(0)
        Text(ui("游標前（macOS）")).tag(1)
      } label: {
        SettingTitle("選字起點")
        Text(ui("開啟選字時，先選游標前或游標後的詞"))
      }
      .disabled(!sentenceInput)
      Toggle(isOn: $nextDoubtful) {
        SettingTitle("選完跳到下一個可疑處")
        Text(ui("選字後移到下一個可能選錯的字"))
      }
      .disabled(!doubtfulInput)
    }
    Section(ui("操作方式")) {
      Picker(selection: $selectionKeys) {
        Text("123456789").tag(0)
        Text("asdfghjkl").tag(1)
        Text("asdfgzxcvb").tag(2)
        Text(ui("自訂")).tag(3)
      } label: {
        SettingTitle("選字鍵")
        Text(ui("使用指定按鍵選取候選字。選字期間，指定的字母鍵僅用於選字。"))
      }
      if selectionKeys == 3 {
        LabeledContent {
          TextField("", text: $selectionKeysDraft, prompt: Text("asdfghjkl"))
            .frame(width: 140)
            .onChange(of: selectionKeysDraft) { keys in
              if !keys.isEmpty && PKSelectionKeysError(keys) == nil { customSelectionKeys = keys }
            }
        } label: {
          SettingTitle("自訂選字鍵")
          if !selectionKeysDraft.isEmpty, let error = PKSelectionKeysError(selectionKeysDraft) {
            Text(error).foregroundStyle(.red)
          }
        }
      }
      Toggle(isOn: $keypadPicks) {
        SettingTitle("數字鍵盤選字")
        Text(ui("輸入時可使用數字鍵盤選取候選字"))
      }
      .disabled(!canPickByKeypad)
      Toggle(isOn: $wheelScroll) {
        SettingTitle("滾輪捲動候選列")
        Text(ui("在候選視窗上捲動時逐列移動"))
      }
    }
    Section(ui("組字與送出")) {
      Picker(selection: $spaceAction) {
        Text(ui("選字")).tag(0)
        Text(ui("輸入空白")).tag(1)
        Text(ui("送出整句")).tag(2)
        Text(ui("無動作")).tag(3)
        Text(ui("插入空白，繼續組字")).tag(4)
      } label: {
        SettingTitle("空白鍵", color: sentenceLabel)
        Text(ui("設定組字時的空白鍵功能。注音尚未輸入完整時，空白鍵一律輸入第一聲。選擇「無動作」時，按 ↓ 選字。"))
      }
      .disabled(!zhuyinSentence)
      Picker(selection: $returnAction) {
        Text(ui("原樣送出")).tag(0)
        Text(ui("送出整句")).tag(1)
      } label: {
        SettingTitle("Enter 鍵", color: returnActs ? .primary : Color(nsColor: .disabledControlTextColor))
        Text(ui("組字時按 Enter 的動作；送出整句會把沒加聲調的音節也換成字"))
      }
      .disabled(!returnActs)
      Picker(selection: $addWordCursor) {
        Text(ui("移到選取尾端")).tag(0)
        Text(ui("移到句尾")).tag(1)
        Text(ui("停在原地")).tag(2)
      } label: {
        SettingTitle("加詞後游標", color: sentenceLabel)
        Text(ui("組字時用 ⇧+方向鍵加入自訂詞後的游標位置"))
      }
      .disabled(!sentenceInput)
    }
  }

  @ViewBuilder private var wordsPage: some View {
    Section(ui("個人化學習")) {
      Toggle(isOn: $rememberChoices) {
        SettingTitle("記住選過的字")
        Text(ui("選過的字之後排在前面"))
      }
      if storageUnavailable {
        Button(ui("授權存取鑰匙圈…")) {
          authorizingStorage = true
          PKRequestStorage(true) { ready in
            storageUnavailable = !ready
            authorizingStorage = false
          }
        }.disabled(authorizingStorage)
      }
      LabeledContent {
        Button(ui("管理…")) { managingLearning = true }
      } label: {
        SettingTitle("學習紀錄")
      }
      .onAppear { storageUnavailable = PKStorageUnavailable() }
      .onReceive(NotificationCenter.default.publisher(for: Notification.Name("PKStorageFinished"))) { _ in
        storageUnavailable = PKStorageUnavailable()
      }
      .sheet(isPresented: $managingLearning) { LearningRecordsView() }
    }
    Section(ui("中文詞庫")) {
      LabeledContent {
        Button(ui("編輯…")) { PKEditUserPhrases() }
      } label: {
        SettingTitle("自訂詞")
        Text(ui("每行一個詞，可只寫詞或附注音／拼音，如 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ"))
      }
      LabeledContent {
        Button(ui("編輯…")) { PKEditExcludedPhrases() }
      } label: {
        SettingTitle("排除詞")
        Text(ui("選字時按 ⌦ 也會加入"))
      }
    }
    Section(ui("英文詞庫")) {
      LabeledContent {
        Button(ui("編輯…")) { PKEditEnglishPhrases() }
      } label: {
        SettingTitle("英文自訂詞")
        Text(ui("每行一個詞，中英混打時會認成英文，如 Orca"))
      }
    }
    if japanese != 0 {
      Section(ui("日文詞庫")) {
        LabeledContent {
          Button(ui("編輯…")) { PKEditJapanesePhrases() }
        } label: {
          SettingTitle("日文自訂詞")
          Text(ui("每行一個詞和讀音，如 漢字 か-ん-じ"))
        }
        LabeledContent {
          Button(ui("編輯…")) { PKEditJapaneseExcludedPhrases() }
        } label: {
          SettingTitle("日文排除詞")
          Text(ui("選字時按 ⌦ 也會加入"))
        }
      }
    }
    Section(ui("資料位置")) {
      LabeledContent {
        Button(ui("顯示")) { PKShowDataFolder() }
      } label: {
        SettingTitle("資料夾")
        Text(ui("自訂詞、排除詞與選字紀錄存放處"))
      }
    }
  }

  @ViewBuilder private var snippetsPage: some View {
    Section(ui("一般")) {
      Toggle(isOn: $textSnippets) {
        SettingTitle("啟用文字範本")
        Text(ui("輸入自訂代碼後，按 Tab 展開為完整文字（如住址、信箱或常用句）"))
      }
      Toggle(isOn: $textSnippetsInEnglish) {
        SettingTitle("英文模式也啟用")
        Text(ui("在英文模式下輸入代碼時也能按 Tab 展開文字範本"))
      }
      .disabled(!textSnippets)
    }
    SnippetsManagerView(enabled: textSnippets)
  }

  @ViewBuilder private var statsPage: some View {
    TypingStatsView()
  }

  @ViewBuilder private var generalPage: some View {
    Section {
      InterfacePicker(language: $interfaceLanguage)
      Text(ui("設定、選單和提示的顯示語言，不影響輸入方式。")).font(.caption).foregroundStyle(.secondary)
    }
    Section(ui("應用程式")) {
      Toggle(isOn: $modePerApp) {
        SettingTitle("記住各 App 的輸入狀態")
        Text(ui("返回應用程式時，恢復原先的輸入語言、繁簡及全半形狀態"))
      }
      .disabled(!canRemember)
      Toggle(isOn: $showModeOnFocus) {
        SettingTitle("聚焦時顯示輸入模式")
        Text(ui("切換視窗或點入輸入框時，顯示目前的輸入模式"))
      }
      .disabled(!showModeBadge)
    }
    Section(ui("日期")) {
      Toggle(isOn: $juche) {
        SettingTitle("主體紀元")
        Text(ui("今天、今年等日期也列出北韓紀年，如 主體115年"))
      }
    }
  }

  @ViewBuilder private var updatesPage: some View {
    Section {
      VStack(alignment: .leading, spacing: 10) {
        HStack(alignment: .center, spacing: 12) {
          VStack(alignment: .leading, spacing: 2) {
            switch update {
            case .checking:
              Text(ui("正在檢查更新…")).font(.headline)
              Text(ui("目前版本 v") + currentVersion).font(.caption).foregroundStyle(.secondary)
            case .current:
              Text(ui("已是最新版本 v") + currentVersion).font(.headline)
              Text(ui("目前沒有可用的更新")).font(.caption).foregroundStyle(.secondary)
            case .installable(let version, _):
              Text(ui("有新版本可更新 v") + version).font(.headline)
              Text(ui("目前版本 v") + currentVersion + " · " + ui(isHomebrewCaskInstalled() ? "由 Homebrew 管理" : "直接安裝（pkg／zip）"))
                .font(.caption).foregroundStyle(.secondary)
            case .installing(let fraction):
              Text(ui(fraction < 1 ? "正在下載更新…" : "正在開啟安裝程式…")).font(.headline)
              Text(fraction < 1 ? ui("進度 ") + "\(Int(fraction * 100))%" : ui("驗證 SHA-256")).font(.caption).foregroundStyle(.secondary)
            case .installerOpened:
              Text(ui("請在安裝程式中完成更新")).font(.headline)
            case .installFailed:
              Text(ui("無法完成更新")).font(.headline)
              Text(ui("請重試，或前往下載頁手動安裝")).font(.caption).foregroundStyle(.secondary)
            case .failed:
              Text(ui("無法檢查更新")).font(.headline)
              Text(ui("無法連線至更新伺服器或達到查詢上限")).font(.caption).foregroundStyle(.secondary)
            }
          }
          Spacer()
          switch update {
          case .checking:
            ProgressView().controlSize(.small)
          case .current:
            Button(ui("檢查更新")) { Task { await runUpdateCheck() } }
          case .installable(let version, let file):
            if isHomebrewCaskInstalled() {
              Button(ui(copiedBrewCommand ? "已複製 brew 指令" : "複製 brew 指令")) {
                NSPasteboard.general.clearContents()
                NSPasteboard.general.setString("brew upgrade --cask project-key", forType: .string)
                copiedBrewCommand = true
              }
            }
            Button(ui("更新到 ") + version) {
              update = .installing(0)
              Task { update = await installUpdate(file, progress: { update = .installing($0) }) ? .installerOpened : .installFailed }
            }
            .buttonStyle(.borderedProminent)
          case .installing, .installerOpened:
            EmptyView()
          case .installFailed, .failed:
            Button(ui("重試")) { Task { await runUpdateCheck() } }
            Link(ui("下載頁"), destination: URL(string: "https://github.com/KoukeNeko/Project-Key/releases")!)
          }
        }
        if case .installing(let fraction) = update {
          if fraction < 1 {
            ProgressView(value: fraction)
          } else {
            ProgressView().progressViewStyle(.linear)
          }
        }
        if let newer = newerReleaseNotes {
          Divider()
          VStack(alignment: .leading, spacing: 6) {
            Text("v\(newer.version) " + ui("新版有什麼")).font(.subheadline.bold())
            ReleaseNotesBody(release: newer)
          }
        }
      }
    }
    Section(ui("更新設定")) {
      Toggle(isOn: $checkForUpdates) {
        SettingTitle("自動檢查更新")
        Text(ui("每日在背景檢查新版本，有更新時於輸入法選單提示"))
      }
      LabeledContent { Text(ui(bundledModelStatus(models))) } label: { SettingTitle("選字模型") }
    }
    Section(ui("第三方模型")) {
      Picker(selection: $selectionModel) {
        Text(ui("Project Key（內建）")).tag(0)
        Text(ui("善解輸入法（BopoMola）")).tag(1)
      } label: {
        SettingTitle("選字模型來源")
        Text(ui("切換內建選字模型或已安裝的第三方模型"))
      }
      .disabled(!shanjieModel.isInstalled && selectionModel == 0)
      .onChange(of: selectionModel) { _ in models.reloadAdvanced() }
      LabeledContent {
        HStack(spacing: 8) {
          switch shanjieModel.state {
          case .downloading(let fraction):
            Text(ui("下載中 ") + "\(Int(fraction * 100))%").foregroundStyle(.secondary)
          case .importing:
            Text(ui("匯入中…")).foregroundStyle(.secondary)
          case .idle:
            if let error = shanjieModel.errorMessage {
              Text(ui(error)).foregroundStyle(.secondary)
            } else if shanjieModel.version == "imported" {
              Text(ui("已匯入")).foregroundStyle(.secondary)
            } else if shanjieModel.isInstalled {
              Text(ui("已下載 ") + shanjieModel.version).foregroundStyle(.secondary)
            } else {
              Text(ui("未下載")).foregroundStyle(.secondary)
            }
            if shanjieModel.version != shanjieModel.latestVersion {
              Button(ui("下載") + " \(shanjieModel.latestVersion)（\(shanjieModel.megabytes) MB）") {
                shanjieModel.download(models: models)
              }
            }
            Button(ui("匯入…")) { shanjieModel.importFolder(models: models) }
            if shanjieModel.removable {
              Button(ui("移除")) { shanjieModel.confirmRemove = true }
            }
          }
        }
      } label: {
        SettingTitle("善解輸入法（BopoMola）")
        Text(ui("完整五檔模型（通語、辨類、承接、連文、會意，約 204 MB；CC BY-SA 4.0）"))
      }
      .alert(ui("移除善解輸入法模型？"), isPresented: $shanjieModel.confirmRemove) {
        Button(ui("移除"), role: .destructive) {
          if selectionModel == 1 { selectionModel = 0 }
          shanjieModel.remove(models: models)
        }
        Button(ui("取消"), role: .cancel) {}
      } message: {
        Text(ui("將刪除此第三方模型的所有版本與未完成的下載，並切回內建選字模型。"))
      }
      .onAppear {
        shanjieModel.refresh()
        if !shanjieModel.isInstalled && selectionModel == 1 { selectionModel = 0 }
      }
    }
    if !releases.isEmpty {
      Section(ui("歷史更新紀錄")) {
        ForEach(releases) { release in
          DisclosureGroup {
            ReleaseNotesBody(release: release)
              .padding(.top, 4)
          } label: {
            VStack(alignment: .leading, spacing: 2) {
              HStack(spacing: 6) {
                Text("v\(release.version)").font(.body.monospaced().bold())
                if release.version == currentVersion {
                  Text(ui("目前版本")).font(.caption2.bold())
                    .padding(.horizontal, 6).padding(.vertical, 1)
                    .background(Color.accentColor.opacity(0.16), in: Capsule())
                    .foregroundStyle(Color.accentColor)
                }
                if !release.date.isEmpty {
                  Text(release.date).font(.caption).foregroundStyle(.secondary)
                }
              }
              if !release.summary.isEmpty {
                Text(release.summary).font(.caption).foregroundStyle(.secondary).lineLimit(1)
              }
            }
          }
        }
        .disclosureGroupStyle(ReleaseDisclosureStyle())
      }
    }
  }

  @ViewBuilder private var aboutPage: some View {
    Section(ui("專案資訊")) {
      LabeledContent { Text(currentVersion) } label: { SettingTitle("版本") }
      diagnosticButton
      LabeledContent {
        Button(ui("顯示")) { WelcomeWindow.show(models: models) }
      } label: {
        SettingTitle("歡迎視窗")
      }
      LabeledContent {
        Button(ui("顯示")) { WhatsNewWindow.show() }
      } label: {
        SettingTitle("更新摘要")
      }
      LabeledContent {
        Link("KoukeNeko/Project-Key", destination: URL(string: "https://github.com/KoukeNeko/Project-Key")!)
      } label: {
        SettingTitle("GitHub")
      }
      LabeledContent {
        Link("Buy Me a Coffee", destination: URL(string: "https://buymeacoffee.com/doeshing")!)
      } label: {
        SettingTitle("贊助 Project Key")
      }
      LabeledContent {
        Link("PRIVACY.md", destination: URL(string: "https://github.com/KoukeNeko/Project-Key/blob/main/PRIVACY.md")!)
      } label: {
        SettingTitle("隱私權政策")
      }
      LicenseRow(license: "MITNC-1.0") {
        licenseLeft = nil
        licenses = .list
      } label: {
        SettingTitle("授權")
        Text(ui("Project Key 與所用軟體、詞庫、模型的授權條文"))
      }
      LabeledContent {
        Link("McBopomofo", destination: URL(string: "https://github.com/openvanilla/McBopomofo")!)
      } label: {
        SettingTitle("引擎與詞庫")
      }
    }
    if !Contributor.all.isEmpty {
      Section(ui("貢獻者")) {
        VStack(alignment: .leading, spacing: 14) {
          ForEach([("程式碼貢獻", "code"), ("額外協助", "extra"), ("問題回報與建議", "issue")], id: \.1) { title, role in
            let group = Contributor.all.filter { $0.role == role }
            if !group.isEmpty {
              VStack(alignment: .leading, spacing: 8) {
                Text(ui(title))
                  .font(.subheadline)
                  .foregroundStyle(.secondary)
                LazyVGrid(columns: [GridItem(.flexible()), GridItem(.flexible())], spacing: 12) {
                  ForEach(group) { person in
                    Link(destination: person.profile) {
                      HStack(spacing: 10) {
                        Image(nsImage: person.photo).resizable().scaledToFill()
                          .frame(width: 32, height: 32).clipShape(Circle())
                        Text(person.name)
                      }
                    }.frame(maxWidth: .infinity, alignment: .leading)
                  }
                }
              }
            }
          }
        }
      }
    }
    Section(ui("重設")) {
      LabeledContent {
        if removeFailed {
          Text(ui("無法刪除資料"))
        } else {
          Button(ui("恢復…")) { restoring = true }
        }
      } label: {
        SettingTitle("恢復原廠設定")
      }
      .alert(ui("恢復原廠設定？"), isPresented: $restoring) {
        Button(ui("恢復設定")) { PKRestoreSettings() }
        Button(ui("一併刪除資料"), role: .destructive) {
          PKRestoreSettings()
          removeFailed = !PKRemoveUserWords()
          clearChoices()  // personal.txt, and the choices the input method holds in memory
        }
        Button(ui("取消"), role: .cancel) {}
      } message: {
        Text(ui("設定將改回預設值。「一併刪除資料」另刪除自訂詞、排除詞、文字範本、選字紀錄與打字統計，無法復原；下載的語音模型保留。"))
      }
    }
  }
}

private func settingsReply(_ note: Notification) -> [AnyHashable: Any]? {
  guard let payload = note.object as? String else { return note.userInfo }
  return (try? JSONSerialization.jsonObject(with: Data(payload.utf8))) as? [String: Any]
}

// Tracks TCC permissions of ProjectKey.app (both inside ProjectKey.app and when opened
// from the standalone Project Key 設定.app).
@MainActor
private final class InputMethodPermissionState: ObservableObject {
  enum Kind {
    case accessibility
    case screenCapture
  }

  private static let settingsWindowIdentifier = "ProjectKeySettingsWindow"
  private static let promptCheckDelayNs: UInt64 = 250_000_000
  private static let replyGraceDelayNs: UInt64 = 300_000_000
  private static let screenCaptureFallbackDelayNs: UInt64 = 500_000_000

  static var requiresManualOverrideAdd: Bool {
    let version = ProcessInfo.processInfo.operatingSystemVersion
    return version.majorVersion > 27 || (version.majorVersion == 27 && version.minorVersion >= 3)
  }

  let kind: Kind
  @Published var granted = false
  @Published var inputMethodRunning = true
  @Published var known = false
  var isWindowVisible = true
  private var pendingOpenSettings = false
  private var statusObserver: NSObjectProtocol?
  private var centerObservers: [NSObjectProtocol] = []
  private var requestTask: Task<Void, Never>?

  init(kind: Kind) {
    self.kind = kind
    let notificationName: Notification.Name = (kind == .accessibility) ? .PKTabPermissionStatus : .PKOcrPermissionStatus
    let statusKey = (kind == .accessibility) ? "accessibility" : "granted"
    statusObserver = DistributedNotificationCenter.default().addObserver(
      forName: notificationName,
      object: nil,
      queue: .main
    ) { [weak self] note in
      let info = settingsReply(note)
      let isGranted = (info?[statusKey] as? NSNumber)?.boolValue ?? false
      let wasRequested = (info?["requested"] as? NSNumber)?.boolValue ?? false
      Task { @MainActor [weak self] in
        guard let self else { return }
        self.granted = isGranted
        self.inputMethodRunning = true
        self.known = true
        if self.kind == .screenCapture && self.pendingOpenSettings && wasRequested {
          self.pendingOpenSettings = false
          self.requestTask?.cancel()
          if !isGranted { PKOpenScreenCaptureSettings() }
        }
      }
    }
    let center = NotificationCenter.default
    centerObservers.append(center.addObserver(
      forName: NSApplication.didBecomeActiveNotification,
      object: nil,
      queue: .main
    ) { [weak self] _ in
      Task { @MainActor [weak self] in self?.refresh() }
    })
    centerObservers.append(center.addObserver(
      forName: NSWindow.willCloseNotification,
      object: nil,
      queue: .main
    ) { [weak self] note in
      let windowID = (note.object as? NSWindow)?.identifier?.rawValue
      Task { @MainActor [weak self] in
        if windowID == Self.settingsWindowIdentifier { self?.isWindowVisible = false }
      }
    })
    centerObservers.append(center.addObserver(
      forName: NSWindow.didBecomeKeyNotification,
      object: nil,
      queue: .main
    ) { [weak self] note in
      let windowID = (note.object as? NSWindow)?.identifier?.rawValue
      Task { @MainActor [weak self] in
        guard windowID == Self.settingsWindowIdentifier else { return }
        self?.isWindowVisible = true
        self?.refresh()
      }
    })
  }

  deinit {
    requestTask?.cancel()
    if let statusObserver { DistributedNotificationCenter.default().removeObserver(statusObserver) }
    for observer in centerObservers { NotificationCenter.default.removeObserver(observer) }
  }

  func refresh() {
    inputMethodRunning = PKIsInputMethodRunning()
    if !PKIsRunningInSettingsApp() {
      granted = (kind == .accessibility) ? PKAccessibilityGranted() : PKOcrPermissionGranted()
      known = true
      return
    }
    if inputMethodRunning {
      switch kind {
      case .accessibility: PKQueryTabPermissions()
      case .screenCapture: PKQueryOcrPermission()
      }
    } else {
      granted = false
      known = false
    }
  }

  func requestAccess() {
    let running = PKIsInputMethodRunning()
    inputMethodRunning = running
    requestTask?.cancel()
    pendingOpenSettings = false
    switch kind {
    case .accessibility:
      PKRequestTabPermissions()
      guard Self.requiresManualOverrideAdd && running else { return }
      requestTask = Task { @MainActor [weak self] in
        try? await Task.sleep(nanoseconds: Self.promptCheckDelayNs)
        guard !Task.isCancelled, let self else { return }
        self.refresh()
        // Give the async distributed-notification reply from the IME process time to arrive before opening Settings.
        try? await Task.sleep(nanoseconds: Self.replyGraceDelayNs)
        guard !Task.isCancelled else { return }
        if !self.granted { PKOpenAccessibilitySettings() }
      }
    case .screenCapture:
      if !PKIsRunningInSettingsApp() {
        granted = PKRequestOcrPermission()
        known = true
        if !granted { PKOpenScreenCaptureSettings() }
        return
      }
      _ = PKRequestOcrPermission()
      guard running else { return }
      // Wait for ProjectKey.app to call CGRequestScreenCaptureAccess() first so ProjectKey.app
      // is registered in TCC before System Settings opens; fall back if no reply arrives.
      pendingOpenSettings = true
      requestTask = Task { @MainActor [weak self] in
        try? await Task.sleep(nanoseconds: Self.screenCaptureFallbackDelayNs)
        guard !Task.isCancelled, let self, self.pendingOpenSettings else { return }
        self.pendingOpenSettings = false
        if !self.granted { PKOpenScreenCaptureSettings() }
      }
    }
  }
}

// The microphones ProjectKey.app records from (InputController.mm), which it lists when asked: the
// names it opens them by.
@MainActor
private final class MicrophoneList: ObservableObject {
  @Published var names: [String] = []
  private var observer: NSObjectProtocol?

  init() {
    observer = DistributedNotificationCenter.default().addObserver(forName: .PKMicrophones, object: nil, queue: .main) { [weak self] note in
      let names = settingsReply(note)?["names"] as? [String] ?? []
      Task { @MainActor [weak self] in self?.names = names }
    }
  }

  deinit {
    if let observer { DistributedNotificationCenter.default().removeObserver(observer) }
  }

  func refresh() {
    DistributedNotificationCenter.default().postNotificationName(.PKQueryMicrophones, object: nil, userInfo: nil, deliverImmediately: true)
  }

  // With the saved one while it is unplugged, so the picker still shows it chosen.
  func names(keeping saved: String) -> [String] {
    saved.isEmpty || names.contains(saved) ? names : names + [saved]
  }
}

private struct CopyPathButton: View {
  private static let feedbackDurationNs: UInt64 = 1_500_000_000
  let url: URL
  @State private var copied = false
  @State private var resetTask: Task<Void, Never>?

  var body: some View {
    Button(copied ? "已複製" : "複製路徑") {
      NSPasteboard.general.clearContents()
      NSPasteboard.general.setString(url.path, forType: .string)
      copied = true
      resetTask?.cancel()
      resetTask = Task { @MainActor in
        try? await Task.sleep(nanoseconds: Self.feedbackDurationNs)
        if !Task.isCancelled { copied = false }
      }
    }
    .onDisappear { resetTask?.cancel() }
  }
}

// Native AppKit file drag source so SwiftUI's Form gestures never swallow drags and Finder file pasteboard
// types (public.file-url / NSFilenamesPboardType) are written synchronously for System Settings drops.
private final class DraggableAppNSView: NSView, NSDraggingSource {
  private static let dragThreshold: CGFloat = 3
  private static let iconSize: CGFloat = 16
  private static let dragIconSize: CGFloat = 32
  private static let cornerRadius: CGFloat = 6
  private static let borderWidth: CGFloat = 1
  private static let horizontalPadding: CGFloat = 8
  private static let verticalPadding: CGFloat = 4
  private static let itemSpacing: CGFloat = 5

  private let iconView = NSImageView()
  private let labelField = NSTextField(labelWithString: "")
  private let stackView = NSStackView()
  private var fileURL: URL?
  private var dragOrigin: NSPoint?
  private var dragStarted = false

  override init(frame frameRect: NSRect) {
    super.init(frame: frameRect)
    setupViews()
  }

  required init?(coder: NSCoder) {
    fatalError("init(coder:) has not been implemented")
  }

  override var wantsUpdateLayer: Bool { true }
  override var mouseDownCanMoveWindow: Bool { false }
  override var intrinsicContentSize: NSSize { stackView.fittingSize }

  override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

  override func resetCursorRects() {
    addCursorRect(bounds, cursor: .openHand)
  }

  override func updateLayer() {
    layer?.cornerRadius = Self.cornerRadius
    layer?.borderWidth = Self.borderWidth
    layer?.backgroundColor = NSColor.controlBackgroundColor.cgColor
    layer?.borderColor = NSColor.separatorColor.cgColor
  }

  func configure(url: URL) {
    let standardized = url.standardizedFileURL
    fileURL = standardized
    iconView.image = NSWorkspace.shared.icon(forFile: standardized.path)
    labelField.stringValue = standardized.lastPathComponent
    toolTip = InputMethodPermissionState.requiresManualOverrideAdd
      ? "在「系統設定」按一下「+」，再將此圖示拖放至檔案選擇視窗以定位。"
      : "拖曳到系統設定清單即可加入"
    invalidateIntrinsicContentSize()
  }

  override func mouseDown(with event: NSEvent) {
    dragOrigin = convert(event.locationInWindow, from: nil)
    dragStarted = false
  }

  override func mouseDragged(with event: NSEvent) {
    guard !dragStarted, let origin = dragOrigin, let url = fileURL else { return }
    let current = convert(event.locationInWindow, from: nil)
    guard hypot(current.x - origin.x, current.y - origin.y) >= Self.dragThreshold else { return }
    dragStarted = true

    let item = NSDraggingItem(pasteboardWriter: url as NSURL)
    let dragIcon = NSWorkspace.shared.icon(forFile: url.path)
    dragIcon.size = NSSize(width: Self.dragIconSize, height: Self.dragIconSize)
    let frame = NSRect(
      x: current.x - Self.dragIconSize / 2,
      y: current.y - Self.dragIconSize / 2,
      width: Self.dragIconSize,
      height: Self.dragIconSize
    )
    item.setDraggingFrame(frame, contents: dragIcon)
    _ = beginDraggingSession(with: [item], event: event, source: self)
  }

  override func mouseUp(with event: NSEvent) {
    dragOrigin = nil
    dragStarted = false
  }

  func draggingSession(_ session: NSDraggingSession, sourceOperationMaskFor context: NSDraggingContext) -> NSDragOperation {
    context == .outsideApplication ? [.copy, .link, .generic] : .copy
  }

  func draggingSession(_ session: NSDraggingSession, endedAt screenPoint: NSPoint, operation: NSDragOperation) {
    dragOrigin = nil
    dragStarted = false
  }

  private func setupViews() {
    wantsLayer = true

    iconView.isEditable = false
    iconView.imageScaling = .scaleProportionallyUpOrDown
    iconView.translatesAutoresizingMaskIntoConstraints = false

    labelField.font = NSFont.systemFont(ofSize: NSFont.smallSystemFontSize, weight: .medium)
    labelField.textColor = .labelColor
    labelField.lineBreakMode = .byTruncatingMiddle

    stackView.orientation = .horizontal
    stackView.alignment = .centerY
    stackView.spacing = Self.itemSpacing
    stackView.edgeInsets = NSEdgeInsets(
      top: Self.verticalPadding,
      left: Self.horizontalPadding,
      bottom: Self.verticalPadding,
      right: Self.horizontalPadding
    )
    stackView.translatesAutoresizingMaskIntoConstraints = false
    stackView.setContentHuggingPriority(.required, for: .horizontal)
    stackView.setContentHuggingPriority(.required, for: .vertical)
    stackView.setContentCompressionResistancePriority(.required, for: .horizontal)
    stackView.setContentCompressionResistancePriority(.required, for: .vertical)
    stackView.addArrangedSubview(iconView)
    stackView.addArrangedSubview(labelField)
    addSubview(stackView)

    NSLayoutConstraint.activate([
      iconView.widthAnchor.constraint(equalToConstant: Self.iconSize),
      iconView.heightAnchor.constraint(equalToConstant: Self.iconSize),
      stackView.topAnchor.constraint(equalTo: topAnchor),
      stackView.bottomAnchor.constraint(equalTo: bottomAnchor),
      stackView.leadingAnchor.constraint(equalTo: leadingAnchor),
      stackView.trailingAnchor.constraint(equalTo: trailingAnchor),
    ])
  }
}

private struct DraggableAppChip: NSViewRepresentable {
  let url: URL

  func makeNSView(context: Context) -> DraggableAppNSView {
    let view = DraggableAppNSView()
    view.configure(url: url)
    return view
  }

  func updateNSView(_ nsView: DraggableAppNSView, context: Context) {
    nsView.configure(url: url)
  }
}

private struct QuickAddInputMethodRow: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }

  var body: some View {
    let manualAdd = InputMethodPermissionState.requiresManualOverrideAdd
    LabeledContent {
      HStack(spacing: 8) {
        if let appURL = PKInputMethodBundleURL() {
          DraggableAppChip(url: appURL).fixedSize()
          if manualAdd {
            CopyPathButton(url: appURL)
          }
        }
        Button(ui("在 Finder 顯示")) { PKRevealInputMethodInFinder() }
      }
    } label: {
      SettingTitle("快速加入")
      if manualAdd {
        Text(ui("macOS 27.3 不支援直接拖放至清單。請在「系統設定」按一下「+」，將右側圖示拖放至檔案選擇視窗，或按 ⌘⇧G 貼上路徑。"))
      } else {
        Text(ui("若清單未列出 Project Key，可將右側圖示拖放至「系統設定」清單，或在 Finder 中顯示。"))
      }
    }
  }
}

private struct PermissionBadge: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }
  let granted: Bool
  let known: Bool
  let running: Bool

  var body: some View {
    if !known && !running {
      Text(ui("請先切換至 Project Key")).font(.caption).foregroundStyle(.secondary)
    } else if !known {
      Text(ui("檢查中…")).font(.caption).foregroundStyle(.secondary)
    } else if granted {
      Label(ui("已授權"), systemImage: "checkmark.circle.fill")
        .font(.caption)
        .foregroundStyle(.green)
    } else {
      Text(ui("未授權")).font(.caption).foregroundStyle(.orange)
    }
  }
}

// The sidebar stays: the window is too small to want it hidden.
private struct FixedSidebar: ViewModifier {
  func body(content: Content) -> some View {
    if #available(macOS 14, *) {
      content.toolbar(removing: .sidebarToggle)
    } else {
      content
    }
  }
}

let currentVersion = PKInputMethodBundle()?.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? ""

private enum UpdateState {
  case checking, current, failed
  case installable(String, ModelsUpdater.File)  // its macOS package
  case installing(Double)                       // the fraction downloaded; 1 while it is put in place
  case installerOpened, installFailed
}

// 自訂標點寬度: a button for each mark, filled for full-width and on the left half only for half-width, as the mode
// badge draws 全半形.
private struct WidthMarks: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }
  let controlPunctuation: Bool
  @AppStorage(PKHalfWidthMarksKey) private var half = PKDefaultHalfWidthMarks
  @Environment(\.accessibilityReduceMotion) private var reduceMotion
  private static let groups = PKWidthMarks()

  var body: some View {
    VStack(alignment: .leading, spacing: 8) {
      group("標點", Self.groups[0], first: 0)
      group("符號", Self.groups[1], first: Self.groups[0].count)
      Text(ui("引號、書名號、頓號和刪節號僅支援全形。")).font(.caption).foregroundStyle(.secondary)
      if controlPunctuation {
        Text(ui("標點組合鍵設為 ⌃ 時，在注音模式按 ⇧ 加標點鍵可輸入 < > ? : ! \"，寬度依此處的設定。")).font(.caption).foregroundStyle(.secondary)
      }
    }
  }

  @ViewBuilder private func group(_ title: String, _ marks: [[String]], first: Int) -> some View {
    let bits = ((1 << marks.count) - 1) << first
    HStack(spacing: 12) {
      Text(ui(title)).fontWeight(.medium)
      Button(ui("全部全形")) { half &= ~bits }.disabled(half & bits == 0)
        .accessibilityLabel(ui(title) + " " + ui("全部全形"))
      Button(ui("全部半形")) { half |= bits }.disabled(half & bits == bits)
        .accessibilityLabel(ui(title) + " " + ui("全部半形"))
    }
    .buttonStyle(.link)
    HStack(spacing: 6) {
      ForEach(marks.indices, id: \.self) { i in mark(marks[i], bit: 1 << (first + i)) }
    }
  }

  // （ and ） have a button each, which switch together.
  private func mark(_ mark: [String], bit: Int) -> some View {
    let isHalf = half & bit != 0
    let name = ui(isHalf ? "%s：半形" : "%s：全形").replacingOccurrences(of: "%s", with: ui(mark[2]))
    let characters = Array(mark[isHalf ? 1 : 0])
    let slide: Animation? = reduceMotion ? nil : .easeOut(duration: 0.15)
    return ForEach(characters.indices, id: \.self) { i in
      let label = Text(verbatim: String(characters[i])).font(.system(size: 18)).frame(width: 20, height: 28)
        .contentTransition(.identity)  // one glyph that moves, not two that cross-fade
        .offset(x: isHalf ? -11 : 0)  // the middle of the left half
        .animation(slide, value: isHalf)
      Button { half ^= bit } label: { label.hidden() }
        .buttonStyle(.bordered)
        .overlay {
          // The system's accented button, whole for full-width and its left half for half-width.
          // It takes the clicks while whole, to show the press; the base does while half.
          Button { half ^= bit } label: { label }
            .buttonStyle(.borderedProminent)
            .mask { Rectangle().scaleEffect(x: isHalf ? 0.5 : 1, anchor: .leading) }
            .allowsHitTesting(!isHalf)
            .accessibilityHidden(true)
            .focusable(false)
        }
        .animation(slide, value: isHalf)
        .help(name)
        .accessibilityLabel(name)
    }
  }
}

// 主題色's or 切換提示色's swatches: (for 切換提示色, 跟隨主題色 and 白,) 跟隨系統, the presets
// (PanelMetrics.h's), and 自訂, which opens the color panel.
private struct ThemeColors: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }
  let title: String
  let detail: String?
  let badge: Bool
  @AppStorage private var choice: Int
  @AppStorage private var custom: Int  // -1: none chosen yet
  @State private var target = ColorPanelTarget()
  private static let names = ["青綠", "藍", "紫", "粉", "橘", "綠", "石墨"]
  private static let system = 7, own = 8, followTheme = 9, monochrome = 10

  init(title: String, detail: String? = nil, choiceKey: String, customKey: String, badge: Bool = false) {
    self.title = title
    self.detail = detail
    self.badge = badge
    _choice = AppStorage(wrappedValue: badge ? Self.followTheme : 0, choiceKey)
    _custom = AppStorage(wrappedValue: -1, customKey)
  }

  private var name: String {
    switch choice {
    case Self.followTheme where badge: return "跟隨主題色"
    case Self.monochrome where badge: return "白"
    case Self.system: return "跟隨系統"
    case Self.own: return ui("自訂") + String(format: " #%06X", custom)
    default: return Self.names.indices.contains(choice) ? Self.names[choice] : Self.names[0]
    }
  }

  var body: some View {
    LabeledContent {
      VStack(alignment: .trailing, spacing: 4) {
        HStack(spacing: 7) {
          if badge {
            swatch(Self.followTheme, "跟隨主題色", AnyShapeStyle(.clear)) {
              Circle().strokeBorder(.secondary, lineWidth: 1.5).overlay(Circle().fill(.secondary).padding(5))
            }
            swatch(Self.monochrome, "白", AnyShapeStyle(Color(nsColor: Self.color(0xe8ecee))))
          }
          swatch(Self.system, "跟隨系統", AnyShapeStyle(AngularGradient(colors: [.red, .yellow, .green, .blue, .purple, .red], center: .center)))
          ForEach(Self.names.indices, id: \.self) { i in
            swatch(i, Self.names[i], AnyShapeStyle(Color(nsColor: PKThemePresetColor(i))))
          }
          Button(action: pickOwn) {
            ZStack {
              if custom >= 0 {
                Circle().fill(Color(nsColor: Self.color(custom)))
              } else {
                Circle().strokeBorder(.secondary, lineWidth: 1.5)
                Image(systemName: "plus").font(.system(size: 8, weight: .bold)).foregroundStyle(.secondary)
              }
            }
            .frame(width: 16, height: 16)
            .padding(3)
            .overlay(Circle().strokeBorder(choice == Self.own ? Color.secondary : .clear, lineWidth: 1.5))
          }
          .buttonStyle(.plain)
          .help(ui("自訂"))
          .accessibilityLabel(ui("自訂"))
          .accessibilityAddTraits(choice == Self.own ? .isSelected : [])
        }
        Text(ui(name)).font(.caption).foregroundStyle(.secondary)
      }
    } label: {
      SettingTitle(title)
      if let detail { Text(ui(detail)) }
    }
  }

  private func swatch(_ value: Int, _ label: String, _ fill: AnyShapeStyle) -> some View {
    swatch(value, label, fill) {
      Circle().fill(fill).overlay(Circle().strokeBorder(.black.opacity(0.12)))
    }
  }

  private func swatch(_ value: Int, _ label: String, _ fill: AnyShapeStyle, @ViewBuilder face: () -> some View) -> some View {
    // 跟隨系統, 跟隨主題色 and 白 are ringed in gray, as their fill would not show as a ring.
    let ring = [Self.system, Self.followTheme, Self.monochrome].contains(value) ? AnyShapeStyle(.secondary) : fill
    return Button { choice = value } label: {
      face()
        .frame(width: 16, height: 16)
        .padding(3)
        .overlay(Circle().strokeBorder(choice == value ? ring : AnyShapeStyle(.clear), lineWidth: 1.5))
    }
    .buttonStyle(.plain)
    .help(ui(label))
    .accessibilityLabel(label)
    .accessibilityAddTraits(choice == value ? .isSelected : [])
  }

  private static func color(_ rgb: Int) -> NSColor {
    NSColor(srgbRed: CGFloat((rgb >> 16) & 0xff) / 255, green: CGFloat((rgb >> 8) & 0xff) / 255, blue: CGFloat(rgb & 0xff) / 255, alpha: 1)
  }

  // Each color the panel takes becomes 自訂 at once, as every setting applies when changed.
  private func pickOwn() {
    let panel = NSColorPanel.shared
    panel.showsAlpha = false
    if custom >= 0 { panel.color = Self.color(custom) }
    target.changed = { color in
      guard let srgb = color.usingColorSpace(.sRGB) else { return }
      custom = Int((srgb.redComponent * 255).rounded()) << 16 | Int((srgb.greenComponent * 255).rounded()) << 8 | Int((srgb.blueComponent * 255).rounded())
      choice = Self.own
    }
    panel.setTarget(target)
    panel.setAction(#selector(ColorPanelTarget.colorChanged(_:)))
    panel.orderFront(nil)
    if custom >= 0 { choice = Self.own }
  }
}

private final class ColorPanelTarget: NSObject {
  var changed: (NSColor) -> Void = { _ in }
  @objc func colorChanged(_ panel: NSColorPanel) { changed(panel.color) }
}

struct ChangelogSection: Decodable, Hashable {
  let title: String
  let items: [String]
}

struct ChangelogRelease: Decodable, Identifiable {
  var id: String { version }
  let version: String
  let date: String
  let summary: String
  let url: String
  let sections: [ChangelogSection]
}

private struct ReleaseManifest: Decodable {
  let tag_name: String?
  let latest: String?
  let html_url: URL?
  let assets: [ModelsUpdater.File]?
  let releases: [ChangelogRelease]?
}

func loadBundledChangelog() -> [ChangelogRelease] {
  let candidates = [
    Bundle.main.url(forResource: "changelog", withExtension: "json"),
    PKInputMethodBundle()?.url(forResource: "changelog", withExtension: "json"),
  ]
  for case let url? in candidates {
    if let data = try? Data(contentsOf: url),
       let manifest = try? JSONDecoder().decode(ReleaseManifest.self, from: data),
       let list = manifest.releases {
      return list
    }
  }
  return []
}

private func isHomebrewCaskInstalled() -> Bool {
  let fm = FileManager.default
  return fm.fileExists(atPath: "/opt/homebrew/Caskroom/project-key") || fm.fileExists(atPath: "/usr/local/Caskroom/project-key")
}

struct ReleaseDisclosureStyle: DisclosureGroupStyle {
  var inset: CGFloat = 0  // inside the button, so a card's side margins open it too

  func makeBody(configuration: Configuration) -> some View {
    VStack(alignment: .leading, spacing: 4) {
      Button {
        configuration.isExpanded.toggle()
      } label: {
        HStack(spacing: 8) {
          Image(systemName: "chevron.right")
            .font(.caption.bold())
            .rotationEffect(.degrees(configuration.isExpanded ? 90 : 0))
            .accessibilityHidden(true)
          configuration.label
        }
        .frame(maxWidth: .infinity, minHeight: 36, alignment: .leading)
        .padding(.vertical, 4)
        .padding(.horizontal, inset)
        .contentShape(Rectangle())
      }
      .buttonStyle(.plain)
      .accessibilityValue(interfaceText(configuration.isExpanded ? "已展開" : "已收合", PKDefaults().integer(forKey: "InterfaceLanguage")))
      if configuration.isExpanded {
        configuration.content.padding(.horizontal, inset)
      }
    }
  }
}

private struct ReleaseNotesBody: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }
  let release: ChangelogRelease

  var body: some View {
    VStack(alignment: .leading, spacing: 6) {
      ForEach(release.sections, id: \.self) { sec in
        if !sec.title.isEmpty {
          Text(ui(sec.title)).font(.caption.bold()).padding(.top, 2)
        }
        ForEach(sec.items, id: \.self) { item in
          HStack(alignment: .top, spacing: 5) {
            Text("•").foregroundStyle(.secondary)
            Text(item).font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
          }
        }
      }
      if let link = URL(string: release.url) {
        Link(ui("在 GitHub 查看完整發行說明"), destination: link).font(.caption).padding(.top, 2)
      }
    }
    .frame(maxWidth: .infinity, alignment: .leading)
  }
}

private func requestWithUserAgent(_ url: URL) -> URLRequest {
  var req = URLRequest(url: url)
  req.setValue("ProjectKey", forHTTPHeaderField: "User-Agent")  // GitHub rejects requests without an ASCII User-Agent
  return req
}

private struct GitHubReleaseEntry: Decodable {
  let tag_name: String
  let draft: Bool
  let prerelease: Bool
  let html_url: URL
  let published_at: String?
  let body: String?
}

private func cleanMarkdownInline(_ input: String) -> String {
  var text = input
  text = text.replacingOccurrences(of: #"\[`[0-9a-f]{7,40}`\]\([^)]+\)"#, with: "", options: .regularExpression)
  text = text.replacingOccurrences(of: #"\[([^\]]+)\]\([^)]+\)"#, with: "$1", options: .regularExpression)
  text = text.replacingOccurrences(of: "**", with: "")
  text = text.replacingOccurrences(of: "`", with: "")
  text = text.replacingOccurrences(of: #"(\s*·\s*)+$"#, with: "", options: .regularExpression)
  return text.trimmingCharacters(in: .whitespacesAndNewlines)
}

private func parseZhHantReleaseBody(_ body: String, version: String, date: String, url: String) -> ChangelogRelease? {
  let lines = body.components(separatedBy: .newlines)
  guard let startIdx = lines.firstIndex(where: { $0.trimmingCharacters(in: .whitespaces) == "## 繁體中文" }) else { return nil }
  var intro = ""
  var subHeading = ""
  var sections: [ChangelogSection] = []
  func appendItem(_ item: String, to title: String) {
    if let last = sections.last, last.title == title {
      sections[sections.count - 1] = ChangelogSection(title: last.title, items: last.items + [item])
    } else {
      sections.append(ChangelogSection(title: title, items: [item]))
    }
  }
  var currentTitle = "更新內容"
  for raw in lines[(startIdx + 1)...] {
    let s = raw.trimmingCharacters(in: .whitespaces)
    if s.isEmpty { continue }
    if s == "---" || s.hasPrefix("## English") || s.hasPrefix("## 貢獻者") || s.hasPrefix("## ❤️") || s.hasPrefix("## Files") { break }
    if s.hasPrefix("|") || s.hasPrefix(">") || s.hasPrefix("**完整變更紀錄**") || s.hasPrefix("完整變更紀錄") { continue }
    if s.hasPrefix("####") {
      subHeading = cleanMarkdownInline(String(s.drop(while: { $0 == "#" })))
      continue
    }
    if s.hasPrefix("##") {
      let t = cleanMarkdownInline(String(s.drop(while: { $0 == "#" })))
      if !t.isEmpty { currentTitle = t }
      subHeading = ""
      continue
    }
    if s.hasPrefix("- ") || s.hasPrefix("* ") {
      var text = cleanMarkdownInline(String(s.dropFirst(2)))
      if text.isEmpty { continue }
      if !subHeading.isEmpty && !text.hasPrefix(subHeading) { text = "\(subHeading)：\(text)" }
      appendItem(text, to: currentTitle)
      continue
    }
    var text = cleanMarkdownInline(s)
    if text.isEmpty { continue }
    if sections.isEmpty && currentTitle == "更新內容" {
      if intro.isEmpty { intro = text }
    } else {
      if !subHeading.isEmpty {
        text = "\(subHeading) — \(text)"
        subHeading = ""
      }
      appendItem(text, to: currentTitle)
    }
  }
  if sections.isEmpty && !intro.isEmpty { sections = [ChangelogSection(title: "更新內容", items: [intro])] }
  guard !sections.isEmpty else { return nil }
  let summary = !intro.isEmpty ? intro : (sections.first?.items.first ?? "")
  return ChangelogRelease(version: version, date: date, summary: summary, url: url, sections: sections)
}

private func checkForUpdate() async -> UpdateState {
  await withCheckedContinuation { continuation in
    PKCheckRelease { version, digest, size in
      guard let version else { return continuation.resume(returning: .failed) }
      guard !version.isEmpty else { return continuation.resume(returning: .current) }
      let name = "ProjectKey-\(version)-macos.pkg"
      guard let digest, let size,
            let url = URL(string: "https://github.com/KoukeNeko/Project-Key/releases/download/v\(version)/\(name)") else {
        return continuation.resume(returning: .failed)
      }
      continuation.resume(returning: .installable(version, .init(name: name, size: size.int64Value,
        digest: "sha256:" + digest, browser_download_url: url)))
    }
  }
}

private func releaseHistory() async -> [ChangelogRelease] {
  let api = URL(string: "https://api.github.com/repos/KoukeNeko/Project-Key/releases?per_page=30")!
  guard let (data, response) = try? await URLSession.shared.data(for: requestWithUserAgent(api)),
        (response as? HTTPURLResponse)?.statusCode == 200,
        let entries = try? JSONDecoder().decode([GitHubReleaseEntry].self, from: data) else {
    return []
  }
  let appReleases = entries.filter { !$0.draft && !$0.prerelease && $0.tag_name.hasPrefix("v") && !$0.tag_name.contains("-") }
  let history: [ChangelogRelease] = appReleases.compactMap { entry in
    let ver = String(entry.tag_name.dropFirst())
    let date = String((entry.published_at ?? "").prefix(10))
    return parseZhHantReleaseBody(entry.body ?? "", version: ver, date: date, url: entry.html_url.absoluteString)
  }
  return history
}

// Keep the verified package available until Installer has finished reading it.
@MainActor
private func installUpdate(_ file: ModelsUpdater.File, progress: @escaping @MainActor (Double) -> Void) async -> Bool {
  let fileManager = FileManager.default
  do {
    let work = try fileManager.url(for: .cachesDirectory, in: .userDomainMask, appropriateFor: nil, create: true)
      .appendingPathComponent("Updates", isDirectory: true)
    try fileManager.createDirectory(at: work, withIntermediateDirectories: true)
    let archive = work.appendingPathComponent(file.name)
    try? fileManager.removeItem(at: archive)
    let response = try await fetch(file.browser_download_url, to: archive) { received in
      progress(min(0.99, Double(received) / Double(max(file.size, 1))))
    }
    guard (response as? HTTPURLResponse)?.statusCode == 200,
          try await Task.detached(operation: { try sha256(of: archive) }).value == file.digest else {
      throw URLError(.badServerResponse)
    }
    progress(1)
    return NSWorkspace.shared.open(archive)
  } catch {
    return false
  }
}

func bundledModelStatus(_ models: PKModels) -> String {
  models.loaded ? (models.version.isEmpty ? "已安裝" : models.version) : "未安裝"
}

// Speech downloads outlive individual settings windows.
@MainActor
final class ModelsUpdater: ObservableObject {
  struct Release {
    let date: String
    let files: [File]
    var megabytes: Int64 { files.reduce(0) { $0 + $1.size } / 1_000_000 }
  }
  struct File: Decodable {
    let name: String
    let size: Int64
    let digest: String?  // sha256:<hex>
    let browser_download_url: URL
  }
  enum State {
    case current, unavailable, available(Release), downloading(Double), checkFailed, failed
  }

  // speech: in its folder, SpeechFolder's (core/engine/controller/Controller.h), from <folder>-YYYY-MM-DD releases.
  private static var sharedSpeech: [String: ModelsUpdater] = [:]

  static func speech(_ folder: String, for models: PKModels) -> ModelsUpdater {
    if let made = sharedSpeech[folder] { return made }
    let made = ModelsUpdater(models: models, folder: folder, prefix: folder + "-", required: ["speech.gguf", "speech-encoder.gguf"])
    sharedSpeech[folder] = made
    return made
  }
  static func ocr(for models: PKModels) -> ModelsUpdater {
    let folder = PKOcrModelFolder()
    if let made = sharedSpeech[folder] { return made }
    let made = ModelsUpdater(models: models, folder: folder, prefix: PKOcrModelPrefix(), required: PKOcrModelRequiredFiles())
    sharedSpeech[folder] = made
    return made
  }
  @Published private(set) var state = State.current
  private let models: PKModels
  private let folder: String
  private let prefix: String
  private let required: [String]

  private init(models: PKModels, folder: String, prefix: String, required: [String]) {
    self.models = models
    self.folder = folder
    self.prefix = prefix
    self.required = required
  }

  var hasInstalledVersion: Bool { !version.isEmpty }
  private var version: String { models.speechVersion(in: folder) }
  private var downloads: URL { models.speechDownloads(in: folder) }
  var supported: Bool { models.advancedSupported }
  var removable: Bool {
    if case .downloading(_) = state { return false }
    return (!version.isEmpty || incomplete)
  }

  var incomplete: Bool {
    guard let entries = try? FileManager.default.contentsOfDirectory(atPath: downloads.path) else { return false }
    return entries.contains { $0.range(of: #"^\d{4}-\d{2}-\d{2}\.partial$"#, options: .regularExpression) != nil }
  }

  // What the row says while nothing newer is offered.
  var installed: String {
    if !version.isEmpty { return "已下載 " + version }
    return incomplete ? "下載未完成" : "未下載"
  }

  func check() async {
    switch state {
    case .current, .unavailable, .failed, .checkFailed: break
    case .available, .downloading: return
    }
    struct GitHubRelease: Decodable {
      let tag_name: String
      let draft: Bool
      let assets: [File]
    }
    // shortcut: add-on releases are found only within the newest 100, GitHub's page limit; page through once one falls further back.
    let api = URL(string: "https://api.github.com/repos/KoukeNeko/Project-Key/releases?per_page=100")!
    guard let (data, response) = try? await URLSession.shared.data(for: requestWithUserAgent(api)),
          (response as? HTTPURLResponse)?.statusCode == 200,
          let releases = try? JSONDecoder().decode([GitHubRelease].self, from: data) else {
      if version.isEmpty { state = .checkFailed }
      return
    }
    // The metadata is fetched: the date and file names become paths, so they must stay inside the folder.
    func isSafe(_ file: File) -> Bool {
      !file.name.contains("/") && !file.name.contains("..") && file.browser_download_url.scheme == "https"
    }
    let complete = releases.filter { release in
      release.tag_name.hasPrefix(prefix) && !release.draft
          && String(release.tag_name.dropFirst(prefix.count)).range(of: #"^\d{4}-\d{2}-\d{2}$"#, options: .regularExpression) != nil
          && required.allSatisfy { name in release.assets.contains { $0.name == name && $0.digest != nil && isSafe($0) } }
    }
    guard let newest = complete.max(by: { $0.tag_name < $1.tag_name }) else {
      if version.isEmpty { state = .unavailable }
      return
    }
    let date = String(newest.tag_name.dropFirst(prefix.count))
    let verifiedFiles = newest.assets.filter { $0.digest != nil && isSafe($0) }
    state = date > version ? .available(Release(date: date, files: verifiedFiles)) : .current
  }

  // After dictation is turned on or off: the input method starts or stops its model.
  func reloadChosen() { models.reloadAdvanced() }

  private func lockDownloads() -> Int32 {
    do {
      try FileManager.default.createDirectory(at: downloads.deletingLastPathComponent(), withIntermediateDirectories: true)
    } catch { return -1 }
    return Darwin.open(downloads.path + ".lock", O_CREAT | O_RDWR | O_CLOEXEC | O_EXLOCK | O_NONBLOCK, 0o600)
  }

  // Remove only this speech model’s versions, then refresh its download offer.
  func remove() async -> Bool {
    let lock = lockDownloads()
    guard lock >= 0 else { return false }
    defer { Darwin.close(lock) }
    let fileManager = FileManager.default
    let removed = (try? fileManager.removeItem(at: downloads)) != nil || !fileManager.fileExists(atPath: downloads.path)
    models.reloadAdvanced()
    objectWillChange.send()  // removable and installed read the folder
    state = .current
    await check()
    return removed
  }

  func download(_ release: Release) {
    state = .downloading(0)
    Task {
      let fileManager = FileManager.default
      let lock = lockDownloads()
      guard lock >= 0 else { state = .failed; return }
      defer { Darwin.close(lock) }
      let partial = downloads.appendingPathComponent(release.date + ".partial", isDirectory: true)
      do {
        for left in (try? fileManager.contentsOfDirectory(at: downloads, includingPropertiesForKeys: nil)) ?? []
        where left.lastPathComponent.range(of: #"^\d{4}-\d{2}-\d{2}\.partial$"#, options: .regularExpression) != nil {
          try fileManager.removeItem(at: left)  // a download cut short
        }
        try fileManager.createDirectory(at: partial, withIntermediateDirectories: true)
        let total = Double(max(release.files.reduce(0) { $0 + $1.size }, 1))  // a file without a size must not divide by zero
        var done: Int64 = 0
        for file in release.files {
          let target = partial.appendingPathComponent(file.name)
          let base = done
          let response = try await fetch(file.browser_download_url, to: target) { received in
            self.state = .downloading(min(1.0, max(0.0, Double(base + received) / total)))
          }
          guard (response as? HTTPURLResponse)?.statusCode == 200,
                try await Task.detached(operation: { try sha256(of: target) }).value == file.digest else {
            throw URLError(.badServerResponse)
          }
          if folder == PKOcrModelFolder() && file.name == PKOcrModelRunnerName() {
            guard Darwin.chmod(target.path, 0o700) == 0 else {
              throw CocoaError(.fileWriteUnknown)
            }
          }
          done += file.size
        }
        // Written last: a folder with it is complete (core/engine/model/Models.h).
        try Data((release.date + "\n").utf8).write(to: partial.appendingPathComponent("models-version.txt"))
        let target = downloads.appendingPathComponent(release.date, isDirectory: true)
        if fileManager.fileExists(atPath: target.path) {
          guard renamex_np(partial.path, target.path, UInt32(RENAME_SWAP)) == 0 else {
            throw CocoaError(.fileWriteUnknown)
          }
          try? fileManager.removeItem(at: partial)  // now holds the previous model
        } else {
          try fileManager.moveItem(at: partial, to: target)
        }
        models.reloadAdvanced()
        state = .current
      } catch {
        try? fileManager.removeItem(at: partial)
        state = .failed
      }
    }
  }
}

// What a models row shows: the version in use (or current), a button that downloads a newer one,
// or the download's progress.
struct ModelsState: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }
  @ObservedObject var updater: ModelsUpdater
  var current: String? = nil

  var body: some View {
    switch updater.state {
    case .current: Text(ui(current ?? updater.installed))
    case .unavailable: Text(ui(current ?? "尚未發布"))
    case .available(let release):
      Button(ui(updater.incomplete ? "重新下載" : "下載") + " \(release.date)（\(release.megabytes) MB）") { updater.download(release) }
    case .downloading(let fraction): Text(ui("下載中 ") + "\(Int(fraction * 100))%")
    case .checkFailed:
      Text(ui(updater.installed))
      Text(ui("檢查失敗"))
      Button(ui("重試")) { Task { await updater.check() } }
    case .failed:
      Text(ui("下載失敗"))
      Button(ui("重試")) { Task { await updater.check() } }
    }
  }
}

// Third-party Shanjie (BopoMola) model pack downloader/importer/remover backed by ThirdPartyModels.h.
@MainActor
final class ShanjieModelUpdater: ObservableObject {
  struct Asset {
    let name: String
    let url: URL
    let digest: String
    let size: Int64
  }
  enum State {
    case idle
    case downloading(Double)
    case importing
  }

  let rootFolder: String
  let packFolder: String
  let latestVersion: String
  let assets: [Asset]
  var megabytes: Int64 { assets.reduce(0) { $0 + $1.size } / 1_000_000 }

  @Published private(set) var state = State.idle
  @Published private(set) var version = ""
  @Published var errorMessage: String?
  @Published var confirmRemove = false

  var isInstalled: Bool { !version.isEmpty }
  var packDirectory: URL {
    PKSupportDirectory()
      .appendingPathComponent(rootFolder, isDirectory: true)
      .appendingPathComponent(packFolder, isDirectory: true)
  }
  var removable: Bool {
    isInstalled || ((try? FileManager.default.contentsOfDirectory(atPath: packDirectory.path).isEmpty) == false)
  }

  init() {
    let lines = PKShanjieModelManifest().split(separator: "\n", omittingEmptySubsequences: true)
    let header = lines.first?.split(separator: "\t").map(String.init) ?? ["third-party", "shanjie", "1.4.0"]
    self.rootFolder = header.count > 0 ? header[0] : "third-party"
    self.packFolder = header.count > 1 ? header[1] : "shanjie"
    self.latestVersion = header.count > 2 ? header[2] : "1.4.0"
    var parsed: [Asset] = []
    for line in lines.dropFirst() {
      let parts = line.split(separator: "\t").map(String.init)
      if parts.count >= 4, let url = URL(string: parts[1]), let size = Int64(parts[3]) {
        parsed.append(Asset(name: parts[0], url: url, digest: "sha256:" + parts[2], size: size))
      }
    }
    self.assets = parsed
    self.version = PKInstalledShanjieModelVersion()
  }

  func refresh() {
    version = PKInstalledShanjieModelVersion()
  }

  private func lockDownloads() -> Int32 {
    let folder = packDirectory
    do {
      try FileManager.default.createDirectory(at: folder.deletingLastPathComponent(), withIntermediateDirectories: true)
    } catch { return -1 }
    return Darwin.open(folder.path + ".lock", O_CREAT | O_RDWR | O_CLOEXEC | O_EXLOCK | O_NONBLOCK, 0o600)
  }

  func download(models: PKModels) {
    let lock = lockDownloads()
    guard lock >= 0 else {
      errorMessage = "下載失敗"
      return
    }
    errorMessage = nil
    state = .downloading(0)
    Task {
      defer { Darwin.close(lock) }
      let fm = FileManager.default
      let folder = packDirectory
      let partial = folder.appendingPathComponent(latestVersion + ".partial", isDirectory: true)
      do {
        try fm.createDirectory(at: folder, withIntermediateDirectories: true)
        if fm.fileExists(atPath: partial.path) { try fm.removeItem(at: partial) }
        try fm.createDirectory(at: partial, withIntermediateDirectories: true)
        let total = Double(max(assets.reduce(0) { $0 + $1.size }, 1))
        var done: Int64 = 0
        for asset in assets {
          let target = partial.appendingPathComponent(asset.name)
          let base = done
          let response = try await fetch(asset.url, to: target) { received in
            self.state = .downloading(min(1.0, max(0.0, Double(base + received) / total)))
          }
          guard (response as? HTTPURLResponse)?.statusCode == 200,
                try await Task.detached(operation: { try sha256(of: target) }).value == asset.digest else {
            throw URLError(.badServerResponse)
          }
          done += asset.size
        }
        try Data((latestVersion + "\n").utf8).write(to: partial.appendingPathComponent("models-version.txt"))
        let target = folder.appendingPathComponent(latestVersion, isDirectory: true)
        if fm.fileExists(atPath: target.path) {
          guard renamex_np(partial.path, target.path, UInt32(RENAME_SWAP)) == 0 else {
            throw CocoaError(.fileWriteUnknown)
          }
          try? fm.removeItem(at: partial)
        } else {
          try fm.moveItem(at: partial, to: target)
        }
        if let items = try? fm.contentsOfDirectory(at: folder, includingPropertiesForKeys: nil) {
          for item in items where item.lastPathComponent == "imported" || item.lastPathComponent.hasPrefix("imported-") {
            try? fm.removeItem(at: item.appendingPathComponent("models-version.txt"))
            try? fm.removeItem(at: item)
          }
        }
        models.reloadAdvanced()
        refresh()
        state = .idle
      } catch {
        try? fm.removeItem(at: partial)
        errorMessage = "下載失敗"
        state = .idle
      }
    }
  }

  func importFolder(models: PKModels) {
    let panel = NSOpenPanel()
    panel.canChooseDirectories = true
    panel.canChooseFiles = false
    panel.allowsMultipleSelection = false
    guard panel.runModal() == .OK, let url = panel.url else { return }
    let lock = lockDownloads()
    guard lock >= 0 else {
      errorMessage = "匯入失敗"
      return
    }
    errorMessage = nil
    state = .importing
    Task {
      defer { Darwin.close(lock) }
      let err = await Task.detached { PKImportShanjieModelDir(url) }.value
      if let err {
        errorMessage = err
        state = .idle
        return
      }
      models.reloadAdvanced()
      refresh()
      state = .idle
    }
  }

  func remove(models: PKModels) {
    let lock = lockDownloads()
    guard lock >= 0 else {
      errorMessage = "無法移除"
      return
    }
    defer { Darwin.close(lock) }
    errorMessage = nil
    let fm = FileManager.default
    if fm.fileExists(atPath: packDirectory.path) {
      do {
        try fm.removeItem(at: packDirectory)
      } catch {
        errorMessage = "無法移除"
      }
    }
    models.reloadAdvanced()
    refresh()
  }
}

// A speech model's row: its version or a download, and 移除 once one is downloaded.
struct SpeechModelRow: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }
  @ObservedObject var updater: ModelsUpdater
  let title: String, detail: String, removeTitle: String
  @State private var removing = false
  @State private var removeFailed = false

  var body: some View {
    LabeledContent {
      HStack {
        ModelsState(updater: updater, current: removeFailed ? "無法移除" : nil)
        if updater.removable { Button(ui("移除")) { removing = true } }
      }
    } label: {
      SettingTitle(title)
      Text(ui(detail))
    }
    .alert(ui(removeTitle), isPresented: $removing) {
      Button(ui("移除"), role: .destructive) { Task { removeFailed = !(await updater.remove()) } }
      Button(ui("取消"), role: .cancel) {}
    } message: {
      Text(ui("將刪除此模型的所有版本與未完成的下載。重新下載後即可再次使用。"))
    }
  }
}

private let hotkeyModifierMask: NSEvent.ModifierFlags = [.control, .option, .shift, .command]

private struct ModifierDescriptor {
  let keyCode: Int
  let genericFlag: NSEvent.ModifierFlags
  let deviceMask: UInt
  let pairDeviceMask: UInt
  let label: String
}

private let modifierDescriptors: [ModifierDescriptor] = [
  ModifierDescriptor(keyCode: Int(kVK_Control), genericFlag: .control, deviceMask: 0x0001, pairDeviceMask: 0x2001, label: "左 ⌃"),
  ModifierDescriptor(keyCode: Int(kVK_RightControl), genericFlag: .control, deviceMask: 0x2000, pairDeviceMask: 0x2001, label: "右 ⌃"),
  ModifierDescriptor(keyCode: Int(kVK_Shift), genericFlag: .shift, deviceMask: 0x0002, pairDeviceMask: 0x0006, label: "左 ⇧"),
  ModifierDescriptor(keyCode: Int(kVK_RightShift), genericFlag: .shift, deviceMask: 0x0004, pairDeviceMask: 0x0006, label: "右 ⇧"),
  ModifierDescriptor(keyCode: Int(kVK_Command), genericFlag: .command, deviceMask: 0x0008, pairDeviceMask: 0x0018, label: "左 ⌘"),
  ModifierDescriptor(keyCode: Int(kVK_RightCommand), genericFlag: .command, deviceMask: 0x0010, pairDeviceMask: 0x0018, label: "右 ⌘"),
  ModifierDescriptor(keyCode: Int(kVK_Option), genericFlag: .option, deviceMask: 0x0020, pairDeviceMask: 0x0060, label: "左 ⌥"),
  ModifierDescriptor(keyCode: Int(kVK_RightOption), genericFlag: .option, deviceMask: 0x0040, pairDeviceMask: 0x0060, label: "右 ⌥"),
]

private func findModifier(_ keyCode: Int) -> ModifierDescriptor? {
  modifierDescriptors.first { $0.keyCode == keyCode }
}

private func isModifierPressed(keyCode: Int, flags: NSEvent.ModifierFlags) -> Bool {
  guard let descriptor = findModifier(keyCode) else { return false }
  if (flags.rawValue & descriptor.pairDeviceMask) != 0 {
    return (flags.rawValue & descriptor.deviceMask) != 0
  }
  return flags.contains(descriptor.genericFlag)
}

private func formatModifiersPrefix(_ flags: NSEvent.ModifierFlags) -> String {
  var result = ""
  if flags.contains(.control) { result += "⌃" }
  if flags.contains(.option) { result += "⌥" }
  if flags.contains(.shift) { result += "⇧" }
  if flags.contains(.command) { result += "⌘" }
  return result
}

private func layoutKeyLabel(_ keyCode: Int, shiftHeld: Bool = false) -> String? {
  guard let source = TISCopyCurrentKeyboardLayoutInputSource()?.takeRetainedValue(),
        let raw = TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData) else { return nil }
  let data = Unmanaged<CFData>.fromOpaque(raw).takeUnretainedValue() as Data
  return data.withUnsafeBytes { bytes -> String? in
    guard let layout = bytes.bindMemory(to: UCKeyboardLayout.self).baseAddress else { return nil }
    var deadState: UInt32 = 0
    var chars = [UniChar](repeating: 0, count: 4)
    var length = 0
    let mods: UInt32 = shiftHeld ? UInt32((shiftKey >> 8) & 0xFF) : 0
    let status = UCKeyTranslate(layout, UInt16(keyCode), UInt16(kUCKeyActionDisplay), mods,
                                UInt32(LMGetKbdType()), OptionBits(kUCKeyTranslateNoDeadKeysMask),
                                &deadState, chars.count, &length, &chars)
    guard status == noErr, length > 0 else { return nil }
    let text = String(utf16CodeUnits: chars, count: length).trimmingCharacters(in: .whitespacesAndNewlines)
    guard !text.isEmpty, text.unicodeScalars.allSatisfy({ $0.value >= 0x21 && $0.value != 0x7F }) else { return nil }
    if shiftHeld { return text }
    let upper = text.uppercased()
    // Preserve characters whose uppercase expands to multiple characters (e.g. German ß -> SS).
    return upper.count == text.count ? upper : text
  }
}

private func formatKeyName(_ keyCode: Int, shiftHeld: Bool = false) -> String {
  if let modifier = findModifier(keyCode) { return modifier.label }
  switch keyCode {
  case Int(kVK_Space): return "Space"
  case Int(kVK_Tab): return "⇥"
  case Int(kVK_Return): return "↩"
  case Int(kVK_Delete): return "⌫"
  case Int(kVK_ForwardDelete): return "⌦"
  case Int(kVK_Escape): return "⎋"
  case Int(kVK_Home): return "Home"
  case Int(kVK_End): return "End"
  case Int(kVK_PageUp): return "Page Up"
  case Int(kVK_PageDown): return "Page Down"
  case Int(kVK_Help): return "Help"
  case Int(kVK_LeftArrow): return "←"
  case Int(kVK_RightArrow): return "→"
  case Int(kVK_UpArrow): return "↑"
  case Int(kVK_DownArrow): return "↓"
  case Int(kVK_F1): return "F1"
  case Int(kVK_F2): return "F2"
  case Int(kVK_F3): return "F3"
  case Int(kVK_F4): return "F4"
  case Int(kVK_F5): return "F5"
  case Int(kVK_F6): return "F6"
  case Int(kVK_F7): return "F7"
  case Int(kVK_F8): return "F8"
  case Int(kVK_F9): return "F9"
  case Int(kVK_F10): return "F10"
  case Int(kVK_F11): return "F11"
  case Int(kVK_F12): return "F12"
  case Int(kVK_F13): return "F13"
  case Int(kVK_F14): return "F14"
  case Int(kVK_F15): return "F15"
  case Int(kVK_F16): return "F16"
  case Int(kVK_F17): return "F17"
  case Int(kVK_F18): return "F18"
  case Int(kVK_F19): return "F19"
  case Int(kVK_F20): return "F20"
  case Int(kVK_ANSI_Keypad0), Int(kVK_ANSI_Keypad1), Int(kVK_ANSI_Keypad2), Int(kVK_ANSI_Keypad3),
       Int(kVK_ANSI_Keypad4), Int(kVK_ANSI_Keypad5), Int(kVK_ANSI_Keypad6), Int(kVK_ANSI_Keypad7),
       Int(kVK_ANSI_Keypad8), Int(kVK_ANSI_Keypad9), Int(kVK_ANSI_KeypadMultiply), Int(kVK_ANSI_KeypadPlus),
       Int(kVK_ANSI_KeypadMinus), Int(kVK_ANSI_KeypadDecimal), Int(kVK_ANSI_KeypadDivide),
       Int(kVK_ANSI_KeypadEquals), Int(kVK_ANSI_KeypadEnter), Int(kVK_ANSI_KeypadClear):
    return ansiKeyLabel(keyCode) ?? "Key \(keyCode)"
  default:
    if let label = layoutKeyLabel(keyCode, shiftHeld: shiftHeld) { return label }
    switch keyCode {
    case Int(kVK_ANSI_Grave): return shiftHeld ? "~" : "`"
    case Int(kVK_ANSI_Minus): return shiftHeld ? "_" : "-"
    case Int(kVK_ANSI_Equal): return shiftHeld ? "+" : "="
    case Int(kVK_ANSI_LeftBracket): return shiftHeld ? "{" : "["
    case Int(kVK_ANSI_RightBracket): return shiftHeld ? "}" : "]"
    case Int(kVK_ANSI_Backslash): return shiftHeld ? "|" : "\\"
    case Int(kVK_ANSI_Semicolon): return shiftHeld ? ":" : ";"
    case Int(kVK_ANSI_Quote): return shiftHeld ? "\"" : "'"
    case Int(kVK_ANSI_Comma): return shiftHeld ? "<" : ","
    case Int(kVK_ANSI_Period): return shiftHeld ? ">" : "."
    case Int(kVK_ANSI_Slash): return shiftHeld ? "?" : "/"
    default: return ansiKeyLabel(keyCode) ?? "Key \(keyCode)"
    }
  }
}

private let ansiKeyLabels: [Int: String] = [
  Int(kVK_ANSI_A): "A", Int(kVK_ANSI_B): "B", Int(kVK_ANSI_C): "C", Int(kVK_ANSI_D): "D",
  Int(kVK_ANSI_E): "E", Int(kVK_ANSI_F): "F", Int(kVK_ANSI_G): "G", Int(kVK_ANSI_H): "H",
  Int(kVK_ANSI_I): "I", Int(kVK_ANSI_J): "J", Int(kVK_ANSI_K): "K", Int(kVK_ANSI_L): "L",
  Int(kVK_ANSI_M): "M", Int(kVK_ANSI_N): "N", Int(kVK_ANSI_O): "O", Int(kVK_ANSI_P): "P",
  Int(kVK_ANSI_Q): "Q", Int(kVK_ANSI_R): "R", Int(kVK_ANSI_S): "S", Int(kVK_ANSI_T): "T",
  Int(kVK_ANSI_U): "U", Int(kVK_ANSI_V): "V", Int(kVK_ANSI_W): "W", Int(kVK_ANSI_X): "X",
  Int(kVK_ANSI_Y): "Y", Int(kVK_ANSI_Z): "Z",
  Int(kVK_ANSI_0): "0", Int(kVK_ANSI_1): "1", Int(kVK_ANSI_2): "2", Int(kVK_ANSI_3): "3",
  Int(kVK_ANSI_4): "4", Int(kVK_ANSI_5): "5", Int(kVK_ANSI_6): "6", Int(kVK_ANSI_7): "7",
  Int(kVK_ANSI_8): "8", Int(kVK_ANSI_9): "9",
  Int(kVK_ANSI_Keypad0): "Num 0", Int(kVK_ANSI_Keypad1): "Num 1", Int(kVK_ANSI_Keypad2): "Num 2",
  Int(kVK_ANSI_Keypad3): "Num 3", Int(kVK_ANSI_Keypad4): "Num 4", Int(kVK_ANSI_Keypad5): "Num 5",
  Int(kVK_ANSI_Keypad6): "Num 6", Int(kVK_ANSI_Keypad7): "Num 7", Int(kVK_ANSI_Keypad8): "Num 8",
  Int(kVK_ANSI_Keypad9): "Num 9", Int(kVK_ANSI_KeypadMultiply): "Num *", Int(kVK_ANSI_KeypadPlus): "Num +",
  Int(kVK_ANSI_KeypadMinus): "Num -", Int(kVK_ANSI_KeypadDecimal): "Num .", Int(kVK_ANSI_KeypadDivide): "Num /",
  Int(kVK_ANSI_KeypadEquals): "Num =", Int(kVK_ANSI_KeypadEnter): "Num ↩", Int(kVK_ANSI_KeypadClear): "Clear",
]

private func ansiKeyLabel(_ keyCode: Int) -> String? {
  ansiKeyLabels[keyCode]
}

private let shiftSymbolKeyCodes: Set<Int> = [
  Int(kVK_ANSI_Grave), Int(kVK_ISO_Section), Int(kVK_ANSI_Minus), Int(kVK_ANSI_Equal),
  Int(kVK_ANSI_LeftBracket), Int(kVK_ANSI_RightBracket), Int(kVK_ANSI_Backslash),
  Int(kVK_ANSI_Semicolon), Int(kVK_ANSI_Quote), Int(kVK_ANSI_Comma),
  Int(kVK_ANSI_Period), Int(kVK_ANSI_Slash),
]

private let nonTypingFunctionKeyCodes: Set<Int> = [
  Int(kVK_F1), Int(kVK_F2), Int(kVK_F3), Int(kVK_F4), Int(kVK_F5), Int(kVK_F6),
  Int(kVK_F7), Int(kVK_F8), Int(kVK_F9), Int(kVK_F10), Int(kVK_F11), Int(kVK_F12),
  Int(kVK_F13), Int(kVK_F14), Int(kVK_F15), Int(kVK_F16), Int(kVK_F17), Int(kVK_F18),
  Int(kVK_F19), Int(kVK_F20), Int(kVK_ForwardDelete), Int(kVK_Home), Int(kVK_End),
  Int(kVK_PageUp), Int(kVK_PageDown), Int(kVK_Help),
]

private func formatHotkey(keyCode: Int, modifiers: Int) -> String {
  let flags = NSEvent.ModifierFlags(rawValue: UInt(modifiers)).intersection(hotkeyModifierMask)
  if flags == .shift && keyCode == Int(kVK_ANSI_Grave) { return "~" }
  if flags == .shift && shiftSymbolKeyCodes.contains(keyCode) {
    return formatKeyName(keyCode, shiftHeld: true)
  }
  if flags.isEmpty { return formatKeyName(keyCode) }
  return formatModifiersPrefix(flags) + formatKeyName(keyCode)
}

private func isAcceptableHotkey(keyCode: Int, modifiers: NSEvent.ModifierFlags, allowLoneModifier: Bool) -> Bool {
  if findModifier(keyCode) != nil || keyCode == Int(kVK_CapsLock) { return false }
  let relevant = modifiers.intersection(hotkeyModifierMask)
  if !relevant.intersection([.control, .option, .command]).isEmpty { return true }
  if nonTypingFunctionKeyCodes.contains(keyCode) { return true }
  if !allowLoneModifier && relevant == .shift && shiftSymbolKeyCodes.contains(keyCode) {
    // Classify the shifted character so German Shift+ß (?) is allowed while Shift+ü/ö/ä (Ü/Ö/Ä) stay rejected.
    if let label = layoutKeyLabel(keyCode, shiftHeld: true),
       label.unicodeScalars.allSatisfy({ CharacterSet.letters.contains($0) }) {
      return false
    }
    return true
  }
  return false
}

private struct HotkeyRecorderRow: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }
  let id: String
  let title: String
  var detail: String? = nil
  @Binding var keyCode: Int
  @Binding var modifiers: Int
  let allowLoneModifier: Bool
  @Binding var activeRecorder: String?
  var labelColor: Color = .primary
  var onRecordingChanged: ((Bool) -> Void)? = nil

  @State private var monitor: Any?
  @State private var promptText = "請按下組合鍵"
  @State private var heldModifierKeyCodes: Set<Int> = []
  @State private var pendingLoneModifier: Int?

  private var isRecording: Bool { activeRecorder == id }

  var body: some View {
    LabeledContent {
      Button {
        if isRecording { stopRecording() } else { startRecording() }
      } label: {
        Text(ui(isRecording ? promptText : formatHotkey(keyCode: keyCode, modifiers: modifiers)))
          .frame(minWidth: 120)
      }
      .tint(isRecording ? .accentColor : nil)
    } label: {
      SettingTitle(title, color: labelColor)
      if let detail { Text(ui(detail)) }
    }
    .onChange(of: activeRecorder) { current in
      if current != id { removeMonitor() }
    }
    .onDisappear {
      if isRecording { activeRecorder = nil }
      removeMonitor()
    }
  }

  private func startRecording() {
    activeRecorder = id
    onRecordingChanged?(true)
    heldModifierKeyCodes.removeAll()
    pendingLoneModifier = nil
    promptText = "請按下組合鍵"
    removeMonitor()
    monitor = NSEvent.addLocalMonitorForEvents(matching: [.keyDown, .flagsChanged]) { event in
      handleRecordedEvent(event)
      return nil
    }
  }

  private func stopRecording() {
    if activeRecorder == id { activeRecorder = nil }
    removeMonitor()
  }

  private func removeMonitor() {
    let hadMonitor = monitor != nil
    if let monitor {
      NSEvent.removeMonitor(monitor)
      self.monitor = nil
    }
    if hadMonitor { onRecordingChanged?(false) }
    heldModifierKeyCodes.removeAll()
    pendingLoneModifier = nil
  }

  private func handleRecordedEvent(_ event: NSEvent) {
    let code = Int(event.keyCode)
    let mods = event.modifierFlags.intersection(hotkeyModifierMask)
    if event.type == .flagsChanged {
      guard findModifier(code) != nil else { return }
      if isModifierPressed(keyCode: code, flags: event.modifierFlags) {
        heldModifierKeyCodes.insert(code)
        if allowLoneModifier && heldModifierKeyCodes.count == 1, let desc = findModifier(code) {
          pendingLoneModifier = code
          promptText = desc.label + "…"
        } else {
          pendingLoneModifier = nil
          promptText = mods.isEmpty ? "請按下組合鍵" : formatModifiersPrefix(mods) + "…"
        }
      } else {
        heldModifierKeyCodes.remove(code)
        if allowLoneModifier && pendingLoneModifier == code && heldModifierKeyCodes.isEmpty {
          keyCode = code
          modifiers = 0
          stopRecording()
        } else {
          pendingLoneModifier = nil
          promptText = mods.isEmpty ? "請按下組合鍵" : formatModifiersPrefix(mods) + "…"
        }
      }
      return
    }
    pendingLoneModifier = nil
    if code == Int(kVK_Escape) && mods.isEmpty {
      stopRecording()
      return
    }
    if isAcceptableHotkey(keyCode: code, modifiers: mods, allowLoneModifier: allowLoneModifier) {
      keyCode = code
      modifiers = Int(mods.rawValue)
      stopRecording()
    } else {
      promptText = allowLoneModifier ? "請改用功能鍵、修飾鍵或組合鍵" : "請改用功能鍵或組合鍵"
    }
  }
}

// Downloads url into target, reporting the bytes received so far every quarter second.
private func fetch(_ url: URL, to target: URL, received: @escaping @MainActor (Int64) -> Void) async throws -> URLResponse {
  final class Download: @unchecked Sendable {
    private let lock = NSLock()
    private var _task: URLSessionDownloadTask?
    private var cancelled = false
    var task: URLSessionDownloadTask? {
      lock.lock()
      defer { lock.unlock() }
      return _task
    }
    func setTask(_ task: URLSessionDownloadTask) {
      lock.lock()
      let shouldCancel = cancelled
      _task = task
      lock.unlock()
      if shouldCancel { task.cancel() }
    }
    func cancel() {
      lock.lock()
      cancelled = true
      let current = _task
      lock.unlock()
      current?.cancel()
    }
  }
  let download = Download()
  let poll = Task { @MainActor in
    while !Task.isCancelled {
      if let task = download.task { received(task.countOfBytesReceived) }
      try? await Task.sleep(nanoseconds: 250_000_000)
    }
  }
  defer { poll.cancel() }
  return try await withTaskCancellationHandler {
    try await withCheckedThrowingContinuation { continuation in
      let task = URLSession.shared.downloadTask(with: url) { temporary, response, error in
        // The temporary file is gone once this returns.
        guard let temporary, let response else { return continuation.resume(throwing: error ?? URLError(.unknown)) }
        do {
          try FileManager.default.moveItem(at: temporary, to: target)
          continuation.resume(returning: response)
        } catch {
          continuation.resume(throwing: error)
        }
      }
      download.setTask(task)
      task.resume()
    }
  } onCancel: {
    download.cancel()
  }
}

private func sha256(of file: URL) throws -> String {
  let handle = try FileHandle(forReadingFrom: file)
  defer { try? handle.close() }
  var hash = SHA256()
  while let chunk = try handle.read(upToCount: 1 << 20), !chunk.isEmpty {
    hash.update(data: chunk)
  }
  return "sha256:" + hash.finalize().map { String(format: "%02x", $0) }.joined()
}

@objc(PKSettingsForm)
final class SettingsFormFactory: NSObject {
  @MainActor @objc(menuText:) static func menuText(_ source: String) -> String {
    interfaceText(source, PKDefaults().integer(forKey: "InterfaceLanguage"))
  }

  @MainActor @objc static func makeView(clearChoices: @escaping () -> Void, models: PKModels) -> NSView {
    let view = NSHostingView(rootView: SettingsForm(models: models, blackBear: ModelsUpdater.speech("blackbear", for: models),
                                                    qwen: ModelsUpdater.speech("speech", for: models),
                                                    ocrModel: ModelsUpdater.ocr(for: models),
                                                    clearChoices: clearChoices).defaultAppStorage(PKDefaults()))
    // The window takes its toolbar and title from the split view, as a SwiftUI window would.
    if #available(macOS 14, *) { view.sceneBridgingOptions = [.toolbars, .title] }
    return view
  }
}

func interfaceText(_ source: String, _ selection: Int) -> String {
  for prefix in ["已下載 ", "左 ", "右 "] where source.hasPrefix(prefix) && source.count > prefix.count {
    return interfaceText(prefix, selection) + String(source.dropFirst(prefix.count))
  }
  let locale = Locale.preferredLanguages.first ?? "en"
  let system = locale.hasPrefix("ja") ? 4 : locale.hasPrefix("zh") ? (locale.contains("Hans") ? 2 : 1) : 3
  let language = selection == 0 ? system : selection
  guard (2...4).contains(language), let translations = interfaceMessages[source] else { return source }
  return translations[language - 2]
}

struct InterfacePicker: View {
  @Binding var language: Int
  var body: some View {
    Picker(selection: $language, label: SettingTitle("介面語言")) {
      Text(interfaceText("跟隨系統", language)).tag(0)
      Text(verbatim: "繁體中文").tag(1)
      Text(verbatim: "简体中文").tag(2)
      Text(verbatim: "English").tag(3)
      Text(verbatim: "日本語").tag(4)
    }
  }
}

private let interfaceMessages: [String: [String]] = [
// Generated by tools/ui/generate.py
  "介面語言": ["界面语言", "Interface language", "表示言語"],
  "跟隨系統": ["跟随系统", "System default", "システムに合わせる"],
  "設定、選單和提示的顯示語言，不影響輸入方式。": ["更改设置、菜单和提示的显示语言，不影响输入方式。", "Changes the interface language, leaving your input method unchanged.", "入力方式を変えずに表示言語だけを変更します。"],
  "Project Key 設定": ["Project Key 设置", "Project Key Settings", "Project Key 設定"],
  "語言": ["输入语言", "Input Languages", "入力言語"],
  "中文": ["中文", "Chinese", "中国語"],
  "英文": ["英语", "English", "英語"],
  "日文": ["日语", "Japanese", "日本語"],
  "共用設定": ["通用设置", "Shared Settings", "共通設定"],
  "一般設定": ["常规设置", "General", "一般設定"],
  "快捷鍵": ["快捷键", "Shortcuts", "ショートカット"],
  "語音輸入": ["语音输入", "Voice Input", "音声入力"],
  "組字與選字": ["组字与选字", "Composition", "変換と候補"],
  "外觀與顯示": ["外观与显示", "Appearance", "外観と表示"],
  "個人化": ["个性化", "Personalization", "個人設定"],
  "詞庫與學習": ["词库与学习", "Dictionary", "辞書と学習"],
  "打字統計": ["打字统计", "Typing Statistics", "入力統計"],
  "系統": ["系统", "System", "システム"],
  "更新": ["更新", "Updates", "更新"],
  "關於": ["关于", "About", "このアプリについて"],
  "加入鍵盤": ["添加键盘", "Add keyboard", "キーボードを追加"],
  "加入輸入方式": ["添加输入法", "Add input source", "入力ソースを追加"],
  "加入輸入法": ["添加输入法", "Add input method", "入力メソッドを追加"],
  "加入": ["添加", "Add", "追加"],
  "已加入": ["已添加", "Added", "追加済み"],
  "切換到 Project Key": ["切换到 Project Key", "Switch to Project Key", "Project Key に切り替える"],
  "使用中": ["使用中", "Active", "使用中"],
  "試打": ["试打", "Try typing", "入力テスト"],
  "選字": ["选字", "Choose", "候補選択"],
  "送出": ["提交", "Commit", "確定"],
  "單按切換語言": ["轻按切换语言", "Tap to switch languages", "押して言語を切り替え"],
  "選字模型": ["选字模型", "Candidate model", "変換モデル"],
  "設定…": ["设置…", "Settings…", "設定…"],
  "完成": ["完成", "Done", "完了"],
  "Fcitx5 沒有執行": ["Fcitx5 未运行", "Fcitx5 is not running", "Fcitx5 が起動していません"],
  "請重新啟動 Fcitx5": ["请重启 Fcitx5", "Restart Fcitx5", "Fcitx5 を再起動してください"],
  "應用程式": ["应用", "Applications", "アプリ"],
  "記住各 App 的輸入狀態": ["记住各应用的输入状态", "Remember input settings per app", "アプリごとに入力状態を記憶"],
  "返回應用程式時，恢復原先的輸入語言、繁簡及全半形狀態": ["返回应用时，恢撤销先的输入语言、繁简及全角/半角状态", "Restore language, Chinese script and character width when returning to an app", "アプリに戻ると入力言語、繁体字・簡体字、全角・半角を復元します"],
  "遊戲模式（Alpha）": ["游戏模式（Alpha）", "Game mode (Alpha)", "ゲームモード（α）"],
  "在遊戲中停用輸入法，僅於聊天時恢復。此功能仍在 Alpha 測試階段，部分遊戲可能偵測有誤。": ["在游戏中停用输入法，仅于聊天时恢复。此功能仍在 Alpha 测试阶段，部分游戏可能侦测有误。", "Turns the input method off in games, except while you chat. This feature is in alpha and may misdetect some games.", "ゲーム中は入力を停止し、チャット中のみ再開します。アルファ版のため、一部のゲームでは正しく判定できない場合があります。"],
  "按下遊戲的聊天鍵後開始輸入，按 Enter 傳送或按 Esc 取消後結束。單按右 Shift 也可開始或結束輸入。": ["按下游戏的聊天键后开始输入，按 Enter 传送或按 Esc 取消后结束。轻按右 Shift 也可开始或结束输入。", "Press the game’s chat key to start typing; Enter or Esc stops it. You can also tap right Shift to start or stop.", "ゲームのチャットキーを押すと入力を開始し、Enter で送信するか Esc で取り消すと終了します。右 Shift の単独押しでも開始・終了できます。"],
  "遊戲": ["游戏", "Games", "ゲーム"],
  "加入遊戲…": ["添加游戏…", "Add game…", "ゲームを追加…"],
  "執行過的遊戲會自動列於此處。若遊戲未自動列出，請按「加入遊戲…」並選擇其執行檔。": ["执行过的游戏会自动列于此处。若游戏未自动显示，请按“添加游戏…”并选择其可执行文件。", "Games you have run are listed here automatically. If a game is missing, choose Add game… and select its program file.", "実行したゲームは自動的にここに表示されます。表示されないゲームは「ゲームを追加…」から実行ファイルを選択してください。"],
  "聊天鍵": ["聊天键", "Chat keys", "チャットキー"],
  "聊天鍵：%s": ["聊天键：%s", "Chat keys: %s", "チャットキー：%s"],
  "尚未設定聊天鍵": ["尚未设置聊天键", "No chat key yet", "チャットキー未設定"],
  "在遊戲中按下任一聊天鍵即啟用輸入法": ["在游戏中按下任一聊天键即启用输入法", "Pressing any of these in the game turns the input method on", "ゲーム中にいずれかを押すと入力を開始します"],
  "其他按鍵…": ["其他按键…", "Other key…", "ほかのキー…"],
  "請按下按鍵（Esc 取消）": ["请按下按键（Esc 取消）", "Press a key (Esc cancels)", "キーを押してください（Esc で取り消し）"],
  "不支援此按鍵，請改用其他按鍵": ["不支持此按键，请改用其他按键", "This key is not supported. Press another.", "このキーは使用できません。別のキーを押してください"],
  "從清單移除": ["从清单删除", "Remove from the list", "一覧から削除"],
  "同時清除此遊戲的聊天鍵設定": ["同时清除此游戏的聊天键设置", "Also clears the chat keys set for this game", "このゲームのチャットキー設定も削除されます"],
  "聚焦時顯示輸入模式": ["获得焦点时显示输入模式", "Show input mode on focus", "フォーカス時に入力モードを表示"],
  "切換視窗或點入輸入框時，顯示目前的輸入模式": ["切换窗口或点击输入框时，显示当前的输入模式", "Show the current mode when switching windows or entering a text field", "ウィンドウや入力欄を切り替えるときに現在のモードを表示します"],
  "日期": ["日期", "Dates", "日付"],
  "主體紀元": ["主体纪元", "Juche calendar", "主体暦"],
  "今天、今年等日期也列出北韓紀年，如 主體115年": ["今天、今年等日期也显示朝鲜纪年，如 主体115年", "Include Juche years in date suggestions, such as Juche 115", "日付の候補に主体暦も表示します（例：主体115年）"],
  "開啟": ["开启", "On", "オン"],
  "關閉": ["关闭", "Off", "オフ"],
  "中文鍵盤": ["中文键盘", "Chinese keyboards", "中国語キーボード"],
  "中文共用": ["中文通用设置", "Shared Chinese settings", "中国語の共通設定"],
  "繁體中文": ["繁体中文", "Traditional Chinese", "繁体字中国語"],
  "簡體中文": ["简体中文", "Simplified Chinese", "簡体字中国語"],
  "輸入方式": ["输入方式", "Input method", "入力方式"],
  "注音": ["注音", "Zhuyin", "注音"],
  "拼音": ["拼音", "Pinyin", "ピンイン"],
  "雙拼": ["双拼", "Shuangpin", "双拼"],
  "省略聲調": ["省略声调", "Omit tones", "声調を省略"],
  "數字鍵選字": ["数字键选字", "Select with number keys", "数字キーで候補を選択"],
  "組字音節上限": ["组字音节上限", "Syllable limit", "音節数の上限"],
  "雙拼顯示按鍵": ["双拼显示按键", "Show Shuangpin keys", "双拼のキーを表示"],
  "簡拼": ["简拼", "Initials", "簡拼"],
  "近似音": ["模糊音", "Fuzzy matching", "あいまい入力"],
  "中英混打": ["中英混打", "Mixed Chinese and English", "中国語と英語の混在入力"],
  "注音顯示按鍵": ["注音显示按键", "Show Zhuyin keys", "注音のキーを表示"],
  "英文設定": ["英语设置", "English settings", "英語設定"],
  "啟用": ["启用", "Enable", "有効にする"],
  "Caps Lock 切換英文": ["Caps Lock 切换英语", "Switch to English with Caps Lock", "Caps Lock で英語に切り替え"],
  "整段英文優先": ["整段英语优先", "Prefer English phrases", "英語フレーズを優先"],
  "倉頡輸入（Beta）": ["仓颉输入（Beta）", "Cangjie input (Beta)", "倉頡入力（ベータ）"],
  "倉頡": ["仓颉", "Cangjie", "倉頡"],
  "速成": ["速成", "Quick", "速成"],
  "倉頡（最多 5 碼）": ["仓颉（最多 5 码）", "Cangjie (up to 5 keys)", "倉頡（最大 5 キー）"],
  "速成（首尾 2 碼）": ["速成（首尾 2 码）", "Quick (first and last keys)", "速成（最初と最後の 2 キー）"],
  "日文設定": ["日语设置", "Japanese settings", "日本語設定"],
  "日文輸入（Beta）": ["日语输入（Beta）", "Japanese input (Beta)", "日本語入力（ベータ）"],
  "日文隱私模式": ["日语隐私模式", "Private mode", "プライベートモード"],
  "日文傳統變換": ["日语传统变换", "Traditional conversion", "従来の変換"],
  "切換語言": ["切换语言", "Switch languages", "言語切り替え"],
  "單按 Shift 切換語言": ["轻按 Shift 切换语言", "Tap Shift to switch languages", "Shift で言語を切り替え"],
  "切換語言的 Shift": ["切换语言的 Shift", "Shift key for switching", "切り替えに使う Shift"],
  "左右皆可": ["左右皆可", "Either", "左右どちらでも"],
  "左 Shift": ["左 Shift", "Left Shift", "左 Shift"],
  "右 Shift": ["右 Shift", "Right Shift", "右 Shift"],
  "繁簡切換": ["繁简切换", "Chinese script", "繁体字・簡体字"],
  "快捷鍵切換繁簡": ["快捷键切换繁简", "Switch scripts with a shortcut", "ショートカットで字体を切り替え"],
  "繁簡切換鍵": ["繁简切换键", "Script shortcut", "字体切り替えキー"],
  "全半形": ["全角/半角", "Character width", "全角・半角"],
  "Shift+Space 切換全形": ["Shift+Space 切换全角", "Toggle width with Shift+Space", "Shift+Space で全角・半角を切り替え"],
  "標點符號": ["标点符号", "Punctuation", "句読点"],
  "標點組合鍵": ["标点组合键", "Punctuation modifier", "句読点の修飾キー"],
  "表情符號": ["表情符号", "Emoji", "絵文字"],
  "表情符號表": ["表情面板", "Emoji picker", "絵文字一覧"],
  "表情符號表鍵": ["表情面板键", "Emoji shortcut", "絵文字キー"],
  "跨語言轉換（Tab）": ["跨语言转换（Tab）", "Language conversion (Tab)", "言語変換（Tab）"],
  "英文轉中文或日文": ["英语转中文或日语", "English to Chinese or Japanese", "英語から中国語・日本語へ"],
  "中文或日文轉英文": ["中文或日语转英语", "Chinese or Japanese to English", "中国語・日本語から英語へ"],
  "轉換後切換語言": ["转换后切换语言", "Switch language after conversion", "変換後に言語を切り替え"],
  "錄音": ["录音", "Recording", "録音"],
  "語音輸入（Beta）": ["语音输入（Beta）", "Voice input (Beta)", "音声入力（ベータ）"],
  "語音輸入鍵": ["语音输入键", "Voice input shortcut", "音声入力キー"],
  "辨識模型": ["识别模型", "Recognition model", "認識モデル"],
  "語音模型": ["语音模型", "Speech model", "音声モデル"],
  "選字行為": ["选字行为", "Candidate selection", "候補選択"],
  "選字起點": ["选字起点", "Selection starts at", "選択開始位置"],
  "選完跳到下一個可疑處": ["选完跳到下一个可疑处", "Jump to next possible error", "次の誤り候補へ移動"],
  "操作方式": ["操作方式", "Controls", "操作"],
  "選字鍵": ["选字键", "Selection keys", "選択キー"],
  "數字鍵盤選字": ["数字键盘选字", "Select with keypad", "テンキーで選択"],
  "滾輪捲動候選列": ["滚轮滚动候选栏", "Scroll candidates with mouse wheel", "ホイールで候補をスクロール"],
  "組字與送出": ["组字与提交", "Composition and commit", "入力と確定"],
  "空白鍵": ["空格键", "Space", "スペースキー"],
  "Enter 鍵": ["Enter 键", "Enter", "Enter キー"],
  "加詞後游標": ["加词后光标", "Cursor after adding a word", "単語追加後のカーソル"],
  "顯示與排列": ["显示与排列", "Layout", "表示と配置"],
  "輸入時顯示候選字": ["输入时显示候选字", "Show candidates while typing", "入力中に候補を表示"],
  "候選字排列": ["候选字排列", "Candidate layout", "候補の配置"],
  "每列欄數": ["每行列数", "Columns per row", "列数"],
  "候選列寬度": ["候选栏宽度", "Candidate width", "候補の幅"],
  "顏色與效果": ["颜色与效果", "Colors and effects", "色と効果"],
  "外觀": ["外观", "Appearance", "外観"],
  "主題色": ["主题色", "Theme color", "テーマ色"],
  "顯示切換提示": ["显示切换提示", "Show mode indicator", "切り替え通知を表示"],
  "切換提示色": ["切换提示色", "Indicator color", "通知の色"],
  "顯示全半形底色": ["显示全角/半角底色", "Show width background", "全角・半角の背景色を表示"],
  "整句預覽": ["整句预览", "Sentence preview", "文のプレビュー"],
  "輸入時": ["输入时", "While typing", "入力時"],
  "選字時": ["选字时", "While selecting", "選択時"],
  "獨立輸入視窗": ["独立输入窗口", "Separate input window", "独立した入力ウィンドウ"],
  "獨立輸入視窗縮放比例": ["独立输入窗口缩放比例", "Separate input window scale", "独立した入力ウィンドウの拡大率"],
  "調整獨立輸入視窗的顯示大小，不影響候選字視窗": ["调整独立输入窗口的显示大小，不影响候选字窗口", "Adjusts the display size of the separate input window without affecting the candidate window", "候補ウィンドウに影響せず、独立した入力ウィンドウの表示サイズを調整します"],
  "個人化學習": ["个性化学习", "Personalized learning", "個人学習"],
  "記住選過的字": ["记住选过的字", "Remember selections", "選択を記憶"],
  "選字紀錄": ["选字记录", "Selection history", "選択履歴"],
  "中文詞庫": ["中文词库", "Chinese dictionary", "中国語辞書"],
  "自訂詞": ["自定义词", "Custom words", "ユーザー単語"],
  "排除詞": ["排除词", "Excluded words", "除外単語"],
  "英文詞庫": ["英语词库", "English dictionary", "英語辞書"],
  "英文自訂詞": ["英语自定义词", "Custom English words", "英語の登録単語"],
  "日文詞庫": ["日语词库", "Japanese dictionary", "日本語辞書"],
  "日文自訂詞": ["日语自定义词", "Custom Japanese words", "日本語の登録単語"],
  "日文排除詞": ["日语排除词", "Excluded Japanese words", "日本語の除外単語"],
  "資料位置": ["数据位置", "Data location", "保存場所"],
  "資料夾": ["文件夹", "Folder", "フォルダ"],
  "本機打字統計": ["本机打字统计", "Local typing statistics", "ローカル入力統計"],
  "單鍵敲擊提醒": ["单键敲击提醒", "Keystroke reminder", "打鍵数の通知"],
  "鍵盤外形": ["键盘类型", "Keyboard shape", "キーボード形状"],
  "鍵帽配置": ["键帽配置", "Key layout", "キー配列"],
  "使用概況": ["使用概况", "Usage", "使用状況"],
  "恢復原廠設定": ["恢复默认设置", "Restore defaults", "初期設定に戻す"],
  "自動檢查更新": ["自动检查更新", "Check automatically", "自動で更新を確認"],
  "更新設定": ["更新设置", "Update settings", "更新設定"],
  "Space 選字　　Enter 送出　　單按 Shift 切換語言": ["Space 选字　　Enter 提交　　轻按 Shift 切换语言", "Space: choose    Enter: commit    Shift: switch language", "Space で選択　Enter で確定　Shift で言語切替"],
  "全形": ["全角", "Full width", "全角"],
  "編輯自訂詞…": ["编辑自定义词…", "Edit custom words…", "ユーザー単語を編集…"],
  "編輯排除詞…": ["编辑排除词…", "Edit excluded words…", "除外単語を編集…"],
  "檢查 Project Key 安裝": ["检查 Project Key 安装", "Check Project Key installation", "Project Key のインストールを確認"],
  "更新到 ": ["更新到 ", "Update to ", "更新先："],
  "拼音與雙拼": ["拼音和双拼", "Pinyin and Shuangpin", "ピンインと双拼"],
  "ㄅ半模式": ["ㄅ半模式", "BoBan mode", "ㄅ半モード"],
  "輸入聲調後用方向鍵選字，空白鍵翻頁": ["输入声调后用方向键选字，空格键翻页", "After a tone, use arrows to select and Space to page", "声調入力後、矢印で選択、スペースでページ移動"],
  "ㄕㄉㄜ 直接成「是的」；關閉時 ㄞㄋㄧˇ 仍為「愛你」": ["ㄕㄉㄜ 直接成“是的”；关闭时 ㄞㄋㄧˇ 仍为“爱你”", "Type ㄕㄉㄜ for 是的; when off, ㄞㄋㄧˇ is still 愛你", "ㄕㄉㄜ で「是的」を入力。オフでも ㄞㄋㄧˇ は「愛你」"],
  "開啟後無法用數字標聲調": ["开启后无法用数字标声调", "Disables tone numbers", "数字による声調入力は無効になります"],
  "超過上限時，自動送出前面的完整詞，保留後面的音節供修改": ["超过上限时，自动提交前面的完整词，保留后面的音节供修改", "Commit earlier words and keep the latest syllables editable", "先頭の単語を確定し、末尾の音節を編集可能にします"],
  "組字區顯示按下的雙拼鍵，不展開為漢語拼音": ["组字区显示按下的双拼键，不展开为汉语拼音", "Show typed keys instead of expanded Pinyin", "ピンインに展開せず、押したキーを表示します"],
  "組字區顯示按下的按鍵，注音列在候選視窗；拼不成注音的按鍵保留為英文": ["组字区显示按下的按键，注音列在候选窗口；拼不成注音的按键保留为英语", "Show typed keys in the composition and Zhuyin in the candidate window; keys that don't form Zhuyin stay English", "変換中は押したキーを表示し、注音は候補ウィンドウに表示します。注音にならないキーは英語のまま残します"],
  "ㄨㄇ 成「我們」": ["ㄨㄇ 成“我们”", "Type ㄨㄇ for 我們", "ㄨㄇ で「我們」を入力"],
  "ㄓ/ㄗ、ㄣ/ㄥ 等的字也列出": ["ㄓ/ㄗ、ㄣ/ㄥ 等的字也显示", "Include similar sounds such as ㄓ/ㄗ and ㄣ/ㄥ", "ㄓ/ㄗ、ㄣ/ㄥ などの類似音も表示します"],
  "中文模式直接輸入英文與中英混合詞，如 USB線、CP值、GitHub。關閉後不自動辨識英文": ["中文模式直接输入英语与中英混合词，如 USB线、CP值、GitHub。关闭后不自动识别英语", "Type English and mixed terms such as USB線, CP值 and GitHub in Chinese mode. When off, English is not recognized automatically.", "中国語モードで英語や USB線、CP值、GitHub などを入力できます。オフの場合、英語は自動認識されません"],
  "習慣手動切換中英時，可關閉「中英混打」": ["习惯手动切换中英时，可关闭“中英混打”", "If you prefer to switch languages manually, turn off Mixed Chinese and English.", "中国語と英語を手動で切り替える場合は、「中国語と英語の混在入力」をオフにします"],
  "送出後重選注音詞（Shift+Backspace）": ["提交后重选注音词（Shift+Backspace）", "Reselect a committed Zhuyin word (Shift+Backspace)", "確定した注音の単語を再選択（Shift+Backspace）"],
  "中英間加空格": ["中英间加空格", "Space between Chinese and English", "中英文の間にスペース"],
  "關閉後，切換語言時會略過英文": ["关闭后，切换语言时会略过英语", "Skip English when disabled", "オフの場合は英語をスキップします"],
  "切換英文與上次使用的語言。關閉 Shift 切換時可輪流切換所有語言": ["切换英语与上次使用的语言。关闭 Shift 切换时可轮流切换所有语言", "Switch between English and the previous language. Cycle through all languages if Shift switching is off.", "英語と前の言語を切り替えます。Shift 切り替えがオフの場合は全言語を順番に切り替えます"],
  "開頭可當注音時，「up next」列在「next」前": ["开头可当注音时，“up next”列在“next”前", "Rank “up next” before “next” when the first letters also match Zhuyin.", "先頭が注音としても読める場合に「next」より「up next」を優先します"],
  "以倉頡字根輸入中文，啟用後可按 Shift 或 Caps Lock 切換": ["以仓颉字根输入中文，启用后可按 Shift 或 Caps Lock 切换", "Type Chinese with Cangjie radicals. When enabled, press Caps Lock or Shift to switch.", "倉頡の字根で中国語を入力します。有効にすると、Shift または Caps Lock で切り替えられます"],
  "以羅馬字、注音或かな輸入日文，模式錯誤時可按 Tab 轉換": ["以罗马字、注音或かな输入日语，模式错误时可按 Tab 转换", "Use Romaji, Zhuyin or kana to enter Japanese. Press Tab to correct the input mode.", "ローマ字、注音、かなで日本語を入力。入力モードを間違えたら Tab で変換します"],
  "停用日文選字學習、打字統計和再變換": ["停用日语选字学习、打字统计和再变换", "Disable Japanese learning, statistics and reconversion.", "日本語の学習、統計、再変換を無効にします"],
  "先顯示假名，按空白鍵才轉換漢字": ["先显示假名，按空格键才转换汉字", "Show kana first and press Space to convert to kanji.", "かなを表示してからスペースで漢字に変換します"],
  "單按回到上次使用的語言，連按可輪流切換已啟用的語言": ["轻按回到上次使用的语言，连按可轮流切换已启用的语言", "Tap to return to the previous language. Tap repeatedly to cycle through enabled languages.", "一度押すと前の言語に戻り、連打すると有効な言語を順に切り替えます"],
  "繁體中文與簡體中文都啟用時可用": ["繁体中文与简体中文都启用时可用", "Requires both Traditional and Simplified Chinese.", "繁体字と簡体字の両方を有効にしてください"],
  "全形模式下，英數字元與符號以全形輸入": ["全角模式下，英数字元与符号以全角输入", "Use full-width letters, numbers and symbols.", "英数字と記号を全角で入力します"],
  "中文模式下搭配標點鍵輸入中文標點；選 Ctrl 時，注音的 Shift+標點鍵輸入鍵面上的符號；選微軟注音時，直接按符號依全半形模式輸出、Ctrl 組合鍵出全形中文標點": ["中文模式下搭配标点键输入中文标点；选 Ctrl 时，注音的 Shift+标点键输入键面上的符号；选微软注音时，直接按符号依全角/半角模式输出、Ctrl 组合键出全角中文标点", "Hold this key for Chinese punctuation. With Ctrl, Shift types keycap symbols in Zhuyin. With Microsoft Bopomofo, symbol keys follow character width and Ctrl chords type full-width Chinese marks.", "このキーで中国語の句読点を入力します。Ctrl は注音の Shift で印字記号、Microsoft 注音は記号キーが全角・半角モードに従い、Ctrl の組み合わせが全角の中文句読点になります"],
  "微軟注音": ["微软注音", "Microsoft Bopomofo", "Microsoft 注音"],
  "標點寬度": ["标点宽度", "Punctuation width", "句読点の幅"],
  "設定中文模式的標點寬度。選擇「自訂」可逐一設定。": ["设置中文模式的标点宽度。选择“自定义”可逐一设置。", "Full-width or half-width marks in Chinese mode. Choose Custom to set each mark.", "中国語モードの句読点を全角か半角で入力します。「カスタム」では記号ごとに選べます"],
  "自訂標點寬度": ["自定义标点宽度", "Custom punctuation width", "句読点の幅のカスタマイズ"],
  "選取符號可切換寬度。底色填滿表示全形，僅填滿左半部表示半形。": ["选取符号可切换宽度。底色填满表示全角，仅填满左半部表示半角。", "Select a symbol to switch its width. A fully shaded background indicates full width. Shading on the left half indicates half width.", "記号を選択すると幅が切り替わります。背景全体の塗りは全角、左半分の塗りは半角を示します。"],
  "標點": ["标点", "Punctuation marks", "句読点類"],
  "符號": ["符号", "Symbols", "記号"],
  "全部全形": ["全部全角", "All full width", "すべて全角"],
  "全部半形": ["全部半角", "All half width", "すべて半角"],
  "%s：全形": ["%s：全角", "%s: full width", "%s：全角"],
  "%s：半形": ["%s：半角", "%s: half width", "%s：半角"],
  "引號、書名號、頓號和刪節號僅支援全形。": ["引号、书名号、顿号和省略号仅支持全角。", "Quotation marks, title marks, enumeration commas and ellipses have no half-width form and stay full width.", "かぎ括弧、二重山括弧、読点（、）、三点リーダーは半角がないため、常に全角です。"],
  "標點組合鍵設為 Ctrl 時，在注音模式按 Shift+標點鍵可輸入 < > ? : ! \"，寬度依此處的設定。": ["标点组合键设为 Ctrl 时，在注音模式按 Shift+标点键可输入 < > ? : ! \"，宽度依此处的设置。", "The punctuation modifier is Ctrl, so in Zhuyin mode Shift types < > ? : ! \" in the width set here.", "句読点の修飾キーが Ctrl のため、注音モードでは Shift で < > ? : ! \" をここで設定した幅で入力します。"],
  "標點組合鍵設為 ⌃ 時，在注音模式按 ⇧ 加標點鍵可輸入 < > ? : ! \"，寬度依此處的設定。": ["标点组合键设为 ⌃ 时，在注音模式按 ⇧ 加标点键可输入 < > ? : ! \"，宽度依此处的设置。", "The punctuation modifier is ⌃, so in Zhuyin mode ⇧ types < > ? : ! \" in the width set here.", "句読点の修飾キーが ⌃ のため、注音モードでは ⇧ で < > ? : ! \" をここで設定した幅で入力します。"],
  "逗號": ["逗号", "Comma", "コンマ"],
  "句號": ["句号", "Period", "句点"],
  "分號": ["分号", "Semicolon", "セミコロン"],
  "冒號": ["冒号", "Colon", "コロン"],
  "問號": ["问号", "Question mark", "疑問符"],
  "驚嘆號": ["感叹号", "Exclamation mark", "感嘆符"],
  "括號": ["括号", "Parentheses", "丸括弧"],
  "At 符號": ["At 符号", "At sign", "アットマーク"],
  "井號": ["井号", "Number sign", "番号記号"],
  "錢號": ["钱号", "Dollar sign", "ドル記号"],
  "百分號": ["百分号", "Percent sign", "パーセント記号"],
  "And 符號": ["And 符号", "Ampersand", "アンパサンド"],
  "星號": ["星号", "Asterisk", "アスタリスク"],
  "加號": ["加号", "Plus sign", "プラス記号"],
  "等號": ["等号", "Equals sign", "等号"],
  "直線": ["竖线", "Vertical bar", "縦線"],
  "波浪號": ["波浪号", "Tilde", "チルダ"],
  "底線": ["下划线", "Underscore", "アンダースコア"],
  "角括號": ["角括号", "Angle brackets", "山括弧"],
  "雙引號": ["双引号", "Double quotation mark", "二重引用符"],
  "\\ 鍵輸入反斜線": ["\\ 键输入反斜杠", "Type \\ with the \\ key", "\\ キーでバックスラッシュを入力"],
  "用英文輸入 ji3，按 Tab 成「我」，開日文時 kitte 成「切手」": ["用英语输入 ji3，按 Tab 成“我”，开日语时 kitte 成“切手”", "Type ji3 in English and press Tab for 我, or kitte for 切手 with Japanese enabled.", "英語で ji3 と入力し Tab で「我」に変換。日本語が有効なら kitte で「切手」に変換します"],
  "中文或日文（羅馬字）模式打的 hello 按 Tab 成英文，注音也列入候選": ["中文或日语（罗马字）模式打的 hello 按 Tab 成英语，注音也列入候选", "Press Tab to convert hello to English in Chinese or Romaji mode. Zhuyin is also offered.", "中国語・ローマ字モードで hello を Tab で英語に変換。注音も候補に表示します"],
  "按住語音輸入鍵說話，放開後輸入；連按兩下則持續錄音": ["按住语音输入键说话，放开后输入；连双击则持续录音", "Hold to speak and release to insert. Double-tap for continuous recording.", "押しながら話し、離すと入力します。連続録音は二度押しします"],
  "啟用語音輸入時，此按鍵專供錄音，不會傳送至應用程式。": ["启用语音输入时，此按键专供录音，不会传送至应用。", "While enabled, this key is reserved for recording.", "有効時は録音専用キーになり、アプリには送信されません"],
  "依輸入模式自動選擇": ["依输入模式自动选择", "Automatic by input mode", "入力モードで自動選択"],
  "自動選擇時，中文用台灣黑熊，英文與日文用 Qwen3-ASR。": ["自动选择时，中文用台湾黑熊，英语与日语用 Qwen3-ASR。", "Automatic uses BlackBear for Chinese and Qwen3-ASR for English and Japanese.", "自動選択では中国語に台湾黒熊、英語と日本語に Qwen3-ASR を使います。"],
  "開啟選字時，先選游標前或游標後的詞": ["开启选字时，先选光标前或光标后的词", "Select the word before or after the cursor first.", "カーソルの前後どちらの単語から選択するかを指定します"],
  "選字後移到下一個可能選錯的字": ["选字后移到下一个可能选错的字", "Jump to the next possible error after selecting a candidate.", "選択後に次の誤変換候補へ移動します"],
  "使用指定按鍵選取候選字。選字期間，指定的字母鍵僅用於選字。": ["使用指定按键选取候选字。选字期间，指定的字母键仅用于选字。", "These keys select candidates. Letter keys will not enter text during selection.", "候補選択に使うキーです。選択中は指定した文字キーで入力できません"],
  "輸入時可使用數字鍵盤選取候選字": ["输入时可使用数字键盘选取候选字", "Use the numeric keypad to select candidates while typing.", "入力中はテンキーで候補を選択します"],
  "在候選視窗上捲動時逐列移動": ["在候选窗口上滚动时逐行移动", "Scroll one row at a time in the candidate window.", "候補ウィンドウで一行ずつスクロールします"],
  "設定組字時的空白鍵功能。注音尚未輸入完整時，空白鍵一律輸入第一聲。選擇「無動作」時，按 ↓ 選字。": ["设置组字时的空格键功能。注音尚未输入完整时，空格键一律输入第一声。选择“无动作”时，按 ↓ 选字。", "Space marks the first tone in incomplete Zhuyin. With no action assigned, use ↓ to select.", "注音の入力途中では第一声になります。動作なしの場合は ↓ で候補を選択します"],
  "組字時按 Enter 的動作；送出整句會把沒加聲調的音節也換成字": ["组字时按 Enter 的动作；提交整句会把没加声调的音节也换成字", "Committing the sentence also converts syllables without tones.", "文全体を確定すると声調のない音節も変換します"],
  "組字時用 Shift+方向鍵加入自訂詞後的游標位置": ["组字时用 Shift+方向键添加自定义词后的光标位置", "Cursor position after adding a word with Shift and arrow keys.", "Shift と矢印で単語を追加した後のカーソル位置です"],
  "關閉後可按 ↓ 選字，整句預覽仍依下方設定顯示": ["关闭后可按 ↓ 选字，整句预览仍依下方设置显示", "When off, press ↓ to select. Sentence preview follows the settings below.", "オフの場合は ↓ で選択します。文のプレビューは下の設定に従います"],
  "直式一行一個候選字，↑↓ 選字，→ 展開": ["纵向一行一个候选字，↑↓ 选字，→ 展开", "In vertical layout, use ↑↓ to select and → to show more columns.", "縦表示では ↑↓ で選択し、→ で列を広げます"],
  "自動隨候選字長短排列；固定時每格等寬": ["自动随候选字长短排列；固定时每格等宽", "Automatic fits each candidate. Fixed uses equal widths.", "自動では候補の長さに合わせ、固定では幅を揃えます"],
  "模糊需要 KDE、GNOME、niri，或開了輸入法模糊的 Hyprland。": ["模糊需要 KDE、GNOME、niri，或开了输入法模糊效果的 Hyprland。", "Blur requires KDE, GNOME, niri or Hyprland with input method blur enabled.", "ぼかしには KDE、GNOME、niri または入力メソッドのぼかしを有効にした Hyprland が必要です。"],
  "切換語言、全半形或繁簡時，在游標旁顯示目前的模式": ["切换语言、全角/半角或繁简时，在光标旁显示当前的模式", "Show the current mode by the cursor when switching language, width or script.", "言語、文字幅、字体を切り替えたときにカーソル付近にモードを表示します"],
  "切換語言或全形時的浮動提示顏色": ["切换语言或全角时的浮动提示颜色", "Color of the language and width indicator.", "言語や全角・半角の切り替え表示の色です"],
  "關閉後，浮動提示只顯示語言圖示，仍可切換全半形": ["关闭后，浮动提示只显示语言图示，仍可切换全角/半角", "When off, show only the language icon. Width switching remains available.", "オフの場合は言語アイコンのみ表示します。文字幅は引き続き切り替えられます"],
  "候選視窗上方列出整句，標出可疑字": ["候选窗口上方显示整句，标出可疑字", "Show the sentence above candidates and highlight possible errors.", "候補の上に文を表示し、誤変換の可能性がある文字を強調します"],
  "整句只顯示在候選視窗，App 內先放一個空白": ["整句只显示在候选窗口，App 内先放一个空格", "Show composition in the candidate window and insert a temporary space in the app.", "文は候補ウィンドウだけに表示し、アプリには一時的に空白を挿入します"],
  "選過的字之後排在前面": ["选过的字之后排在前面", "Rank previously selected words higher.", "以前選択した単語を優先します"],
  "每行一個詞，可只寫詞或附注音／拼音，如 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ": ["每行一个词，可只写词或附注音／拼音，如 小键 ㄒㄧㄠˇ-ㄐㄧㄢˋ", "One word per line, optionally followed by Zhuyin or Pinyin, e.g. 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ", "一行に一語。注音やピンインを追加できます。例：小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ"],
  "選字時按 Delete 也會加入": ["选字时按 Delete 也会添加", "Press Delete during selection to add a word here.", "候補選択中に Delete でも追加できます"],
  "每行一個詞，中英混打時會認成英文，如 Orca": ["每行一个词，中英混打时会认成英语，如 Orca", "One word per line, recognized as English when Mixed Chinese and English is on, e.g. Orca", "一行に一語。中国語と英語の混在入力で英語として認識します。例：Orca"],
  "每行一個詞和讀音，如 漢字 か-ん-じ": ["每行一个词和读音，如 汉字 か-ん-じ", "One word and reading per line, e.g. 漢字 か-ん-じ", "一行に単語と読みを入力します。例：漢字 か-ん-じ"],
  "自訂詞、排除詞與選字紀錄存放處": ["自定义词、排除词与选字记录存放处", "Stores custom words, exclusions and selection history.", "登録単語、除外単語、選択履歴の保存場所です"],
  "鍵盤排列": ["键盘布局", "Keyboard layout", "キーボード配列"],
  "方案": ["方案", "Scheme", "方式"],
  "拼音（Beta）": ["拼音（Beta）", "Pinyin (Beta)", "ピンイン（ベータ）"],
  "大千": ["大千", "Standard (Daqian)", "標準（大千）"],
  "倚天": ["倚天", "Eten", "倚天"],
  "許氏": ["许氏", "Hsu", "許氏"],
  "倚天 26 鍵": ["倚天 26 键", "Eten 26", "倚天 26 キー"],
  "與繁體相同": ["与繁体相同", "Same as Traditional", "繁体字と同じ"],
  "漢語拼音": ["汉语拼音", "Hanyu Pinyin", "漢語ピンイン"],
  "注音二式": ["注音二式", "MPS II", "注音符号第二式"],
  "耶魯拼音": ["耶鲁拼音", "Yale", "イェール式"],
  "華羅拼音": ["华罗拼音", "Hua Luo", "華羅式"],
  "通用拼音": ["通用拼音", "Tongyong Pinyin", "通用ピンイン"],
  "威妥瑪拼音": ["威妥玛拼音", "Wade–Giles", "ウェード式"],
  "國語羅馬字": ["国语罗马字", "Gwoyeu Romatzyh", "国語ローマ字"],
  "拉丁化新文字": ["拉丁化新文字", "Latinxua Sin Wenz", "ラテン化新文字"],
  "郵政式拼音": ["邮政式拼音", "Postal romanization", "郵政式"],
  "法式拼音": ["法式拼音", "French romanization", "フランス式"],
  "德式拼音": ["德式拼音", "German romanization", "ドイツ式"],
  "微軟": ["微软", "Microsoft", "マイクロソフト"],
  "搜狗": ["搜狗", "Sogou", "捜狗"],
  "自然碼": ["自然码", "Ziranma", "自然碼"],
  "紫光": ["紫光", "Ziguang", "紫光"],
  "智能 ABC": ["智能 ABC", "Intelligent ABC", "智能 ABC"],
  "拼音加加": ["拼音加加", "Pinyin Jiajia", "拼音加加"],
  "國標": ["国标", "GB standard", "中国国家標準"],
  "不限": ["不限", "Unlimited", "制限なし"],
  "羅馬字（shi：し）": ["罗马字（shi：し）", "Romaji (shi → し)", "ローマ字（shi → し）"],
  "注音（ㄒㄧ：し）": ["注音（ㄒㄧ：し）", "Zhuyin (ㄒㄧ → し)", "注音（ㄒㄧ → し）"],
  "JIS かな（d：し）": ["JIS かな（d：し）", "JIS kana (d → し)", "JIS かな（d → し）"],
  "游標後（Windows）": ["光标后（Windows）", "After cursor (Windows)", "カーソルの後ろ（Windows）"],
  "游標前（macOS）": ["光标前（macOS）", "Before cursor (macOS)", "カーソルの前（macOS）"],
  "自訂": ["自定义", "Custom", "カスタム"],
  "自訂選字鍵": ["自定义选字键", "Custom selection keys", "候補選択キーのカスタマイズ"],
  "輸入空白": ["输入空格", "Insert space", "スペースを入力"],
  "送出整句": ["提交整句", "Commit sentence", "文全体を確定"],
  "無動作": ["无动作", "Do nothing", "何もしない"],
  "插入空白，繼續組字": ["插入空格，继续组字", "Insert space and keep composing", "スペースを挿入して入力を続ける"],
  "原樣送出": ["原样提交", "Commit as typed", "そのまま確定"],
  "移到選取尾端": ["移到选取尾端", "End of selection", "選択範囲の末尾"],
  "移到句尾": ["移到句尾", "End of sentence", "文末"],
  "停在原地": ["停在原地", "Keep position", "移動しない"],
  "橫式": ["横向", "Horizontal", "横並び"],
  "直式": ["纵向", "Vertical", "縦並び"],
  "自動": ["自动", "Automatic", "自動"],
  "固定": ["固定", "Fixed", "固定"],
  "淺色": ["浅色", "Light", "ライト"],
  "深色": ["深色", "Dark", "ダーク"],
  "模糊": ["模糊", "Blur", "ぼかし"],
  "永遠": ["永远", "Always", "常に表示"],
  "有可疑字時": ["有可疑字时", "Only for possible errors", "誤変換の可能性がある場合のみ"],
  "依鍵盤外形": ["依键盘类型", "Match keyboard", "キーボードに合わせる"],
  "美式 QWERTY": ["美式 QWERTY", "US QWERTY", "米国 QWERTY"],
  "德文 QWERTZ": ["德文 QWERTZ", "German QWERTZ", "ドイツ語 QWERTZ"],
  "法文 AZERTY": ["法文 AZERTY", "French AZERTY", "フランス語 AZERTY"],
  "日文 JIS": ["日语 JIS", "Japanese JIS", "日本語 JIS"],
  "隱藏字母與符號": ["隐藏字母与符号", "Hide letters and symbols", "英字と記号を非表示"],
  "少": ["少", "Low", "少"],
  "多": ["多", "High", "多"],
  "鍵盤熱力圖": ["键盘热力图", "Keyboard heat map", "キーボードのヒートマップ"],
  "手指負荷估算（主鍵區，不含空白鍵）": ["手指负荷估算（主键区，不含空格键）", "Estimated finger load (main keys, excluding Space)", "指ごとの推定負荷（メインキーのみ、スペースを除く）"],
  "最近 7 個使用日 · 擊鍵數": ["最近 7 个使用日 · 击键数", "Keystrokes on the last 7 active days", "直近の使用日 7 日間の打鍵数"],
  "左手": ["左手", "Left hand", "左手"],
  "右手": ["右手", "Right hand", "右手"],
  "點選按鍵查看次數": ["点击按键查看次数", "Select a key to see its count", "キーを選択して打鍵数を確認"],
  "累計擊鍵": ["累计击键次数", "Total keystrokes", "総打鍵数"],
  "送出字數": ["提交字数", "Characters entered", "入力文字数"],
  "退格率": ["退格率", "Backspace rate", "バックスペース使用率"],
  "只計算小鍵收到的按鍵和送出字數。不儲存文字、按鍵順序或上傳資料": ["只计算小键收到的按键和提交字数。不保存文字、按键顺序或上传数据", "Only keystrokes and committed characters are counted. Text and key sequences are never saved. No data is uploaded.", "打鍵数と確定した文字数のみを集計します。入力内容やキーの順序は保存せず、データも送信しません。"],
  "各鍵累計達到指定次數時提醒，僅供估算": ["各键累计达到指定次数时提醒，仅供估算", "Notify when a key reaches the estimated count.", "各キーが指定の打鍵数に達すると通知します。回数は目安です。"],
  "只影響統計顯示，不改變輸入方式": ["只影响统计显示，不改变输入方式", "Only changes the statistics display.", "統計の表示だけを変更します。"],
  "尚無統計資料。啟用統計並輸入文字後，返回此頁查看更新。": ["尚无统计数据。启用统计并输入文字后，返回此页查看更新。", "No statistics yet. Enable tracking, type, then return here.", "統計はまだありません。有効にして入力し、この画面に戻ってください。"],
  "無法讀取統計": ["无法读取统计", "Couldn’t read statistics", "統計を読み込めません"],
  "無法清除統計": ["无法清除统计", "Couldn’t clear statistics", "統計を消去できません"],
  "清除統計…": ["清除统计…", "Clear statistics…", "統計を消去…"],
  "清除所有打字統計？": ["清除所有打字统计？", "Clear all typing statistics?", "入力統計をすべて消去しますか？"],
  "此操作無法復原。": ["此操作无法撤销。", "This can’t be undone.", "この操作は取り消せません。"],
  "清除": ["清除", "Clear", "消去"],
  "清除紀錄": ["清除记录", "Clear history", "履歴を消去"],
  "編輯…": ["编辑…", "Edit…", "編集…"],
  "顯示": ["显示", "Show", "表示"],
  "恢復…": ["恢复…", "Reset…", "リセット…"],
  "恢復設定": ["恢复设置", "Reset settings", "設定をリセット"],
  "一併刪除資料": ["一并删除数据", "Also delete data", "データも削除"],
  "恢復原廠設定？": ["恢复默认设置？", "Restore default settings?", "設定を初期状態に戻しますか？"],
  "設定將改回預設值。「一併刪除資料」另刪除自訂詞、排除詞、文字範本、選字紀錄與打字統計，無法復原；下載的選字模型保留。": ["设置将改回默认值。“一并删除数据”另删除自定义词、排除词、文字范本、选字记录与打字统计，无法撤销；下载的选字模型保留。", "Settings will return to their defaults. “Also delete data” permanently deletes custom and excluded words, text snippets, selection history and typing statistics. Downloaded models are kept.", "設定を初期状態に戻します。「データも削除」を選ぶと登録単語、除外単語、テキストスニペット、選択履歴、入力統計も削除され、復元できません。ダウンロード済みのモデルは残ります。"],
  "重設": ["重置", "Reset", "リセット"],
  "取消": ["取消", "Cancel", "キャンセル"],
  "好": ["确定", "OK", "OK"],
  "重試": ["重试", "Retry", "再試行"],
  "無法開啟": ["无法开启", "Couldn’t open", "開けません"],
  "儲存": ["保存", "Save", "保存"],
  "無法儲存": ["无法保存", "Couldn’t save", "保存できません"],
  "Fcitx5 沒有回應，設定沒有改變。": ["Fcitx5 无响应，设置没有改变。", "Fcitx5 didn’t respond. Settings are unchanged.", "Fcitx5 が応答しないため、設定は変更されませんでした。"],
  "找不到資料夾": ["找不到文件夹", "Folder not found", "フォルダが見つかりません"],
  "無法刪除資料": ["无法删除数据", "Couldn’t delete data", "データを削除できません"],
  "設定已恢復，自訂詞、排除詞或選字紀錄仍在資料夾中。": ["设置已恢复，自定义词、排除词或选字记录仍在文件夹中。", "Settings were reset. Some custom words, exclusions or history remain in the folder.", "設定をリセットしました。登録単語、除外単語、選択履歴の一部がフォルダに残っています。"],
  "每日在背景檢查新版本，有更新時於輸入法選單提示": ["每日在后台检查新版本，有更新时于输入法菜单提示", "Check daily in the background and show available updates in the input method menu.", "毎日バックグラウンドで更新を確認し、入力メソッドのメニューで通知します。"],
  "歷史更新紀錄": ["历史更新记录", "Version history", "更新履歴"],
  "專案資訊": ["专案资讯", "Project information", "プロジェクト情報"],
  "自我診斷": ["自我诊断", "Diagnostics", "自己診断"],
  "複製診斷資訊": ["复制诊断资讯", "Copy diagnostics", "診断情報をコピー"],
  "僅在本機產生。分享前請確認內容。": ["仅在本机产生。分享前请确认内容。", "Generated locally. Review before sharing.", "端末内で生成されます。共有前に内容を確認してください。"],
  "無法複製": ["无法复制", "Copy failed", "コピーできませんでした"],
  "版本": ["版本", "Version", "バージョン"],
  "贊助 Project Key": ["赞助 Project Key", "Support Project Key", "Project Key を支援"],
  "隱私權政策": ["隐私权政策", "Privacy Policy", "プライバシーポリシー"],
  "授權": ["许可", "License", "ライセンス"],
  "引擎與詞庫": ["引擎与词库", "Engine and dictionaries", "エンジンと辞書"],
  "貢獻者": ["贡献者", "Contributors", "貢献者"],
  "程式碼貢獻": ["代码贡献", "Code contributions", "コードの貢献"],
  "問題回報與建議": ["问题回报与建议", "Bug reports and feedback", "不具合報告とご意見"],
  "額外協助": ["额外协助", "Additional help", "特別協力"],
  "讀不到設定：Fcitx5 沒有在執行，或沒有安裝 Project Key。": ["读不到设置：Fcitx5 未运行，或没有安装 Project Key。", "Settings unavailable. Start Fcitx5 or install Project Key.", "設定を読み込めません。Fcitx5 を起動するか、Project Key をインストールしてください。"],
  "歡迎視窗": ["欢迎窗口", "Welcome window", "ようこそ画面"],
  "大小": ["大小", "Size", "サイズ"],
  "比例": ["比例", "Scale", "拡大率"],
  "開啟設定": ["开启设置", "Open Settings", "設定を開く"],
  "在 Finder 顯示": ["在 Finder 显示", "Show in Finder", "Finder に表示"],
  "複製路徑": ["复制路径", "Copy path", "パスをコピー"],
  "快速加入": ["快速添加", "Quick add", "すばやく追加"],
  "要求權限…": ["要求权限…", "Request access…", "アクセスを要求…"],
  "輔助使用權限": ["辅助使用权限", "Accessibility access", "アクセシビリティの許可"],
  "麥克風": ["麦克风", "Microphone", "マイク"],
  "已授權": ["已许可", "Allowed", "許可済み"],
  "未授權": ["未许可", "Not allowed", "未許可"],
  "請先切換至 Project Key": ["请先切换至 Project Key", "Switch to Project Key first", "先に Project Key に切り替えてください"],
  "防止 Electron 等 App 誤觸 ⇥": ["防止 Electron 等 App 误触 ⇥", "Prevent unintended Tab actions in Electron and other apps", "Electron などのアプリで意図しない Tab 操作を防ぐ"],
  "在系統層級攔截 ⇥，避免轉換或送出時同時觸發 App 的 Tab 動作；需授予「輔助使用」權限": ["在系统层级拦截 ⇥，避免转换或提交时同时触发 App 的 Tab 动作；需授予“辅助使用”权限", "Intercept Tab during conversion or commit so the app doesn’t also respond. Requires Accessibility access.", "変換や確定時にアプリ側の Tab 操作を防ぎます。アクセシビリティの許可が必要です。"],
  "僅在有組字或出現 ⇥ 轉換提示時攔截 ⇥，一般按 ⇥ 不受影響": ["仅在有组字或出现 ⇥ 转换提示时拦截 ⇥，一般按 ⇥ 不受影响", "Only intercept Tab during composition or when a conversion hint appears.", "入力中または変換のヒントが表示されたときだけ Tab を処理します。"],
  "無法加入，請到「設定 > 時間與語言 > 語言與地區」新增鍵盤": ["无法添加，请到“设置 > 时间与语言 > 语言与地区”新增键盘", "Couldn’t add the keyboard. Go to Settings > Time & language > Language & region.", "キーボードを追加できませんでした。「設定」>「時刻と言語」>「言語と地域」で追加してください。"],
  "無法加入，請到「設定 > 時間與語言 > 語言」新增鍵盤": ["无法添加，请到“设置 > 时间与语言 > 语言”新增键盘", "Couldn’t add the keyboard. Go to Settings > Time & Language > Language.", "キーボードを追加できませんでした。「設定」>「時刻と言語」>「言語」で追加してください。"],
  "未安裝": ["未安装", "Not installed", "未インストール"],
  "已安裝": ["已安装", "Installed", "インストール済み"],
  "下載未完成": ["下载未完成", "Incomplete download", "ダウンロード未完了"],
  "未下載": ["未下载", "Not downloaded", "未ダウンロード"],
  "重新下載": ["重新下载", "Download again", "再ダウンロード"],
  "下載": ["下载", "Download", "ダウンロード"],
  "下載中 ": ["下载中 ", "Downloading ", "ダウンロード中"],
  "下載中 0%": ["下载中 0%", "Downloading 0%", "ダウンロード中 0%"],
  "下載失敗": ["下载失败", "Download failed", "ダウンロードに失敗しました"],
  "檢查失敗": ["检查失败", "Check failed", "確認に失敗しました"],
  "無法下載": ["无法下载", "Couldn’t download", "ダウンロードできません"],
  "移除": ["删除", "Remove", "削除"],
  "無法移除": ["无法删除", "Couldn’t remove", "削除できません"],
  "台灣黑熊": ["台湾黑熊", "BlackBear", "台湾黒熊"],
  "台灣黑熊 BlackBear-ASR": ["台湾黑熊 BlackBear-ASR", "BlackBear-ASR", "台湾黒熊 BlackBear-ASR"],
  "移除台灣黑熊？": ["删除台湾黑熊？", "Remove BlackBear?", "台湾黒熊を削除しますか？"],
  "移除 Qwen3-ASR？": ["删除 Qwen3-ASR？", "Remove Qwen3-ASR?", "Qwen3-ASR を削除しますか？"],
  "將刪除此模型的所有版本與未完成的下載。重新下載後即可再次使用。": ["将删除此模型的所有版本与未完成的下载。重新下载后即可再次使用。", "All versions and partial downloads will be deleted. Download the model again to use it.", "すべてのバージョンと未完了のダウンロードを削除します。再ダウンロードするとまた使えます。"],
  "更新內容": ["更新内容", "Release notes", "更新内容"],
  "在 GitHub 查看完整發行說明": ["在 GitHub 查看完整发行说明", "View full release notes on GitHub", "GitHub でリリースノートを読む"],
  "（目前版本）": ["（当前版本）", " (current version)", "（現在のバージョン）"],
  "目前版本": ["当前版本", "Current version", "現在のバージョン"],
  "目前版本 v": ["当前版本 v", "Current version v", "現在のバージョン v"],
  "有新版本可更新 v": ["有新版本可更新 v", "Update available: v", "新しいバージョン v"],
  "已是最新版本 v": ["已是最新版本 v", "Up to date · v", "最新バージョン v"],
  "正在檢查更新…": ["正在检查更新…", "Checking for updates…", "アップデートを確認中…"],
  "檢查中…": ["检查中…", "Checking…", "確認中…"],
  "檢查更新": ["检查更新", "Check for updates", "アップデートを確認"],
  "無法檢查更新": ["无法检查更新", "Couldn’t check for updates", "アップデートを確認できません"],
  "無法連線至更新伺服器或達到查詢上限": ["无法连接至更新服务器或达到查询上限", "The server is unreachable or the request limit was reached.", "サーバーに接続できないか、リクエストの上限に達しました。"],
  "目前沒有可用的更新": ["当前没有可用的更新", "No updates available", "利用可能なアップデートはありません"],
  "新版有什麼": ["新版有什么", "What’s new", "新機能"],
  "下載頁": ["下载页", "Downloads", "ダウンロードページ"],
  "無法驗證更新來源": ["无法验证更新来源", "Couldn’t verify update source", "更新元を確認できません"],
  "缺少有效的更新連結或 SHA-256 校驗碼，請至 GitHub 手動更新": ["缺少有效的更新连结或 SHA-256 校验码，请至 GitHub 手动更新", "Missing update URL or SHA-256 checksum. Update manually on GitHub.", "有効な URL または SHA-256 チェックサムがありません。GitHub から手動で更新してください。"],
  "無法啟動更新": ["无法启动更新", "Couldn’t start update", "更新を開始できません"],
  "正在更新…": ["正在更新…", "Updating…", "更新中…"],
  "準備開始更新…": ["准备开始更新…", "Preparing update…", "更新を準備中…"],
  "更新完成，正在重新啟動 Fcitx5…": ["更新完成，正在重启 Fcitx5…", "Update complete. Restarting Fcitx5…", "更新が完了しました。Fcitx5 を再起動中…"],
  "已更新完成": ["已更新完成", "Update complete", "更新完了"],
  "請重新開啟設定視窗": ["请重新开启设置窗口", "Reopen the settings window", "設定画面を開き直してください"],
  "無法更新": ["无法更新", "Update failed", "更新に失敗しました"],
  "詳細記錄在 ~/.cache/projectkey-update.log": ["详细记录在 ~/.cache/projectkey-update.log", "See ~/.cache/projectkey-update.log for details.", "詳細は ~/.cache/projectkey-update.log をご覧ください。"],
  "複製指令": ["复制指令", "Copy command", "コマンドをコピー"],
  "已複製": ["已复制", "Copied", "コピーしました"],
  "正在下載更新…": ["正在下载更新…", "Downloading update…", "アップデートをダウンロード中…"],
  "正在安裝並重啟輸入法…": ["正在安装并重启输入法…", "Installing and restarting the input method…", "インストールして入力メソッドを再起動中…"],
  "無法完成更新": ["无法完成更新", "Couldn’t finish updating", "更新を完了できません"],
  "請重試，或前往下載頁手動安裝": ["请重试，或前往下载页手动安装", "Try again or install manually from the downloads page.", "再試行するか、ダウンロードページから手動でインストールしてください。"],
  "複製 brew 指令": ["复制 brew 指令", "Copy brew command", "brew コマンドをコピー"],
  "已複製 brew 指令": ["已复制 brew 指令", "Copied brew command", "brew コマンドをコピーしました"],
  "複製 scoop 指令": ["复制 scoop 指令", "Copy Scoop command", "Scoop コマンドをコピー"],
  "正在下載更新檔案…": ["正在下载更新文件…", "Downloading update…", "更新ファイルをダウンロード中…"],
  "安裝中…": ["安装中…", "Installing…", "インストール中…"],
  "正在驗證 SHA-256 並安裝更新（可能需要系統管理員權限）…": ["正在验证 SHA-256 并安装更新（可能需要系统管理员权限）…", "Verifying SHA-256 and installing the update. Administrator access may be required.", "SHA-256 を検証して更新をインストール中です。管理者権限が必要な場合があります。"],
  "安裝已取消或失敗，請重試": ["安装已取消或失败，请重试", "Installation canceled or failed. Try again.", "インストールがキャンセルされたか失敗しました。再試行してください。"],
  "下載或安裝失敗，請重試": ["下载或安装失败，请重试", "Download or installation failed. Try again.", "ダウンロードまたはインストールに失敗しました。再試行してください。"],
  "暫不支援": ["暂不支持", "Not supported yet", "現在未対応"],
  "約 1 GB": ["约 1 GB", "About 1 GB", "約 1 GB"],
  "OpenFormosa 開發，聽得懂臺灣國語；約 1.5 GB": ["OpenFormosa 开发，听得懂台湾国语；约 1.5 GB", "Developed by OpenFormosa for Taiwanese Mandarin. About 1.5 GB.", "OpenFormosa が開発した台湾華語対応モデル。約 1.5 GB。"],
  "Acrylic 透出後方視窗": ["Acrylic 透出后方窗口", "Acrylic shows windows behind the panel.", "Acrylic は背後のウィンドウを透かします。"],
  "Acrylic 透出後方視窗；Mica 與 Mica Alt 帶入桌布色調": ["Acrylic 透出后方窗口；Mica 与 Mica Alt 带入壁纸色调", "Acrylic shows windows behind the panel. Mica and Mica Alt use wallpaper colors.", "Acrylic は背後のウィンドウを透かし、Mica と Mica Alt は壁紙の色を反映します。"],
  "與繁體中文都開啟時預設輸出簡體，可用選單或快捷鍵切回繁體": ["与繁体中文都开启时默认输出简体，可用菜单或快捷键切回繁体", "When both scripts are enabled, Simplified is the default. Use the menu or shortcut to switch back.", "両方を有効にすると簡体字が既定になります。メニューやショートカットで繁体字に戻せます。"],
  "按 ~ 開啟。停用此功能時，按 ~ 直接輸入～。": ["按 ~ 开启。停用此功能时，按 ~ 直接输入～。", "Press ~ to open. When off, type ～ directly.", "~ で開きます。オフの場合は ～ を入力します。"],
  "點選後按下組合鍵或功能鍵（按 Esc 取消）": ["点击后按下组合键或功能键（按 Esc 取消）", "Click, then press a shortcut or function key. Esc cancels.", "クリックしてキーの組み合わせまたはファンクションキーを押します。Esc でキャンセルします。"],
  "點選後按下單鍵或組合鍵（按 Esc 取消）。啟用語音輸入時，此按鍵專供錄音，不會傳送至應用程式。": ["点击后按下单键或组合键（按 Esc 取消）。启用语音输入时，此按键专供录音，不会传送至应用。", "Click and press a key or shortcut. Esc cancels. While voice input is on, the key is reserved for recording.", "クリックしてキーまたは組み合わせを押します。Esc でキャンセルします。音声入力が有効な間は録音専用です。"],
  "2 個音節": ["2 个音节", "2 syllables", "2 音節"],
  "4 個音節": ["4 个音节", "4 syllables", "4 音節"],
  "8 個音節": ["8 个音节", "8 syllables", "8 音節"],
  "16 個音節": ["16 个音节", "16 syllables", "16 音節"],
  "32 個音節": ["32 个音节", "32 syllables", "32 音節"],
  "1,000 萬次": ["1,000 万次", "10 million", "1,000 万回"],
  "2,000 萬次": ["2,000 万次", "20 million", "2,000 万回"],
  "5,000 萬次": ["5,000 万次", "50 million", "5,000 万回"],
  "8,000 萬次": ["8,000 万次", "80 million", "8,000 万回"],
  "1 億次": ["1 亿次", "100 million", "1 億回"],
  "⇪ 切換英文": ["⇪ 切换英语", "Switch to English with ⇪", "⇪ で英語に切り替え"],
  "單按 ⇧ 切換語言": ["轻按 ⇧ 切换语言", "Tap ⇧ to switch languages", "⇧ で言語を切り替え"],
  "切換語言的 ⇧": ["切换语言的 ⇧", "⇧ key for switching", "切り替えに使う ⇧"],
  "左 ⇧": ["左 ⇧", "Left ⇧", "左 ⇧"],
  "右 ⇧": ["右 ⇧", "Right ⇧", "右 ⇧"],
  "跨語言轉換（⇥）": ["跨语言转换（⇥）", "Language conversion (⇥)", "言語変換（⇥）"],
  "切換英文與上次使用的語言。關閉 ⇧ 切換時可輪流切換所有語言": ["切换英语与上次使用的语言。关闭 ⇧ 切换时可轮流切换所有语言", "Switch between English and the previous language. Cycle through all languages if ⇧ switching is off.", "英語と前の言語を切り替えます。⇧ 切り替えがオフの場合は全言語を順番に切り替えます"],
  "以倉頡字根輸入中文，啟用後可按 ⇧ 或 ⇪ 切換": ["以仓颉字根输入中文，启用后可按 ⇧ 或 ⇪ 切换", "Type Chinese with Cangjie radicals. When enabled, press ⇪ or ⇧ to switch.", "倉頡の字根で中国語を入力します。有効にすると、⇧ または ⇪ で切り替えられます"],
  "以羅馬字、注音或かな輸入日文，模式錯誤時可按 ⇥ 轉換": ["以罗马字、注音或かな输入日语，模式错误时可按 ⇥ 转换", "Use Romaji, Zhuyin or kana to enter Japanese. Press ⇥ to correct the input mode.", "ローマ字、注音、かなで日本語を入力。入力モードを間違えたら ⇥ で変換します"],
  "用英文輸入 ji3，按 ⇥ 成「我」，開日文時 kitte 成「切手」": ["用英语输入 ji3，按 ⇥ 成“我”，开日语时 kitte 成“切手”", "Type ji3 in English and press ⇥ for 我, or kitte for 切手 with Japanese enabled.", "英語で ji3 と入力し ⇥ で「我」に変換。日本語が有効なら kitte で「切手」に変換します"],
  "中文或日文（羅馬字）模式打的 hello 按 ⇥ 成英文，注音也列入候選": ["中文或日语（罗马字）模式打的 hello 按 ⇥ 成英语，注音也列入候选", "Press ⇥ to convert hello to English in Chinese or Romaji mode. Zhuyin is also offered.", "中国語・ローマ字モードで hello を ⇥ で英語に変換。注音も候補に表示します"],
  "組字時用 ⇧+方向鍵加入自訂詞後的游標位置": ["组字时用 ⇧+方向键添加自定义词后的光标位置", "Cursor position after adding a word with ⇧ and arrow keys.", "⇧ と矢印で単語を追加した後のカーソル位置です"],
  "選字時按 ⌦ 也會加入": ["选字时按 ⌦ 也会添加", "Press ⌦ during selection to add a word here.", "候補選択中に ⌦ でも追加できます"],
  "已下載 ": ["已下载 ", "Downloaded: ", "ダウンロード済み："],
  "未設定": ["未设置", "Not set", "未設定"],
  "請按下組合鍵": ["请按下组合键", "Press a shortcut", "キーの組み合わせを押してください"],
  "請改用功能鍵、修飾鍵或組合鍵": ["请改用功能键、修饰键或组合键", "Use a function key, modifier or shortcut", "ファンクションキー、修飾キー、またはキーの組み合わせを使ってください"],
  "請改用功能鍵或組合鍵": ["请改用功能键或组合键", "Use a function key or shortcut", "ファンクションキーまたはキーの組み合わせを使ってください"],
  "青綠": ["青绿", "Teal", "青緑"],
  "藍": ["蓝", "Blue", "青"],
  "紫": ["紫", "Purple", "紫"],
  "粉": ["粉", "Pink", "ピンク"],
  "橘": ["橘", "Orange", "オレンジ"],
  "綠": ["绿", "Green", "緑"],
  "石墨": ["石墨", "Graphite", "グラファイト"],
  "白": ["白", "White", "白"],
  "跟隨主題色": ["跟随主题色", "Match accent color", "アクセントカラーに合わせる"],
  "其他按鍵　": ["其他按键　", "Other keys: ", "その他のキー："],
  "由 Homebrew 管理": ["由 Homebrew 管理", "Managed by Homebrew", "Homebrew で管理"],
  "由 Scoop 管理": ["由 Scoop 管理", "Managed by Scoop", "Scoop で管理"],
  "直接安裝（pkg／zip）": ["直接安装（pkg／zip）", "Direct install (pkg/zip)", "直接インストール（pkg／zip）"],
  "直接安裝（install.ps1 自動升級）": ["直接安装（install.ps1 自动升级）", "Direct install (automatic updates via install.ps1)", "直接インストール（install.ps1 で自動更新）"],
  "透過 install.sh（pkexec）升級": ["透过 install.sh（pkexec）升级", "Update via install.sh (pkexec)", "install.sh（pkexec）で更新"],
  "Homebrew 從原始碼建置，約需幾分鐘…": ["Homebrew 从原始码建置，约需几分钟…", "Homebrew is building from source. This may take a few minutes…", "Homebrew でソースからビルド中です。数分かかる場合があります…"],
  "正在透過 install.sh 更新（可能需要輸入系統密碼）…": ["正在透过 install.sh 更新（可能需要输入系统密码）…", "Updating with install.sh. You may be asked for your password…", "install.sh で更新中です。パスワードを求められることがあります…"],
  "檢查失敗，重試": ["检查失败，重试", "Check failed. Retry", "確認に失敗しました。再試行"],
  "下載失敗，重試": ["下载失败，重试", "Download failed. Retry", "ダウンロードに失敗しました。再試行"],
  "無法儲存：Fcitx5 沒有回應，設定沒有改變。": ["无法保存：Fcitx5 无响应，设置没有改变。", "Couldn’t save. Fcitx5 didn’t respond. Settings are unchanged.", "Fcitx5 が応答しないため、設定を保存できませんでした。"],
  "清除所有打字統計？此操作無法復原。": ["清除所有打字统计？此操作无法撤销。", "Clear all typing statistics? This can’t be undone.", "入力統計をすべて消去しますか？この操作は取り消せません。"],
  "⇧ Space 切換全形": ["⇧ Space 切换全角", "Toggle character width with ⇧ Space", "⇧ Space で全角・半角を切り替え"],
  "中文模式下搭配標點鍵輸入中文標點；選 ⌃ 時，注音的 ⇧ 加標點鍵輸入鍵面上的符號；選微軟注音時，直接按符號依全半形模式輸出、⌃ 組合鍵出全形中文標點": ["中文模式下搭配标点键输入中文标点；选 ⌃ 时，注音的 ⇧ 加标点键输入键面上的符号；选微软注音时，直接按符号依全角/半角模式输出、⌃ 组合键出全角中文标点", "Hold this key for Chinese punctuation. With ⌃, ⇧ types keycap symbols in Zhuyin. With Microsoft Bopomofo, symbol keys follow character width and ⌃ chords type full-width Chinese marks.", "このキーで中国語の句読点を入力します。⌃ は注音の ⇧ で印字記号、Microsoft 注音は記号キーが全角・半角モードに従い、⌃ の組み合わせが全角の中文句読点になります"],
  "macOS 27.3 不支援直接拖放至清單。請在「系統設定」按一下「+」，將右側圖示拖放至檔案選擇視窗，或按 ⌘⇧G 貼上路徑。": ["macOS 27.3 不支持直接拖放至清单。请在“系统设置”按一下“+”，将右侧图示拖放至文件选择窗口，或按 ⌘⇧G 贴上路径。", "On macOS 27.3, click + in System Settings, then drag the icon into the file dialog or press ⌘⇧G and paste the path.", "macOS 27.3 ではシステム設定で「+」をクリックし、右のアイコンをファイル選択画面にドラッグするか、⌘⇧G でパスを貼り付けてください。"],
  "若清單未列出 Project Key，可將右側圖示拖放至「系統設定」清單，或在 Finder 中顯示。": ["若清单未显示 Project Key，可将右侧图示拖放至“系统设置”清单，或在 Finder 中显示。", "If Project Key is missing, drag the icon into the list in System Settings or reveal it in Finder.", "Project Key が見つからない場合は、右のアイコンをシステム設定のリストにドラッグするか、Finder に表示してください。"],
  "繁體中文輸入方式": ["繁体中文输入方式", "Traditional Chinese input method", "繁体字中国語の入力方式"],
  "簡體中文輸入方式": ["简体中文输入方式", "Simplified Chinese input method", "簡体字中国語の入力方式"],
  "已展開": ["已展开", "Expanded", "展開済み"],
  "已收合": ["已收合", "Collapsed", "折りたたみ済み"],
  "選單鍵": ["菜单键", "Menu key", "メニューキー"],
  "羅馬字": ["罗马字", "Romaji", "ローマ字"],
  "按 %s 開啟。按 ~ 直接輸入～。": ["按 %s 开启。按 ~ 直接输入～。", "Press %s to open. The ~ key types ～.", "%s で開きます。~ キーで ～ を入力します。"],
  "驗證 SHA-256 並套用新版": ["验证 SHA-256 并应用新版", "Verifying SHA-256 and applying the update", "SHA-256 を検証してアップデートを適用中"],
  "進度 ": ["进度 ", "Progress: ", "進行状況："],
  "左 ": ["左 ", "Left ", "左"],
  "右 ": ["右 ", "Right ", "右"],
  "關閉視窗": ["关闭窗口", "Close Window", "ウインドウを閉じる"],
  "結束 Project Key 設定": ["结束 Project Key 设置", "Quit Project Key Settings", "Project Key 設定を終了"],
  "編輯": ["编辑", "Edit", "編集"],
  "還原": ["撤销", "Undo", "取り消す"],
  "重做": ["重做", "Redo", "やり直す"],
  "剪下": ["剪切", "Cut", "カット"],
  "拷貝": ["拷贝", "Copy", "コピー"],
  "貼上": ["粘贴", "Paste", "ペースト"],
  "全選": ["全选", "Select All", "すべてを選択"],
  "半形": ["半角", "Half width", "半角"],
  "按 Shift 切換": ["按 Shift 切换", "Press Shift to switch", "Shift で切り替え"],
  "學習紀錄": ["学习记录", "Learning History", "学習履歴"],
  "管理…": ["管理…", "Manage…", "管理…"],
  "常用字串": ["常用字符串", "Frequent Sequences", "よく使う文字列"],
  "搜尋": ["搜索", "Search", "検索"],
  "新詞": ["新词", "New word", "新語"],
  "句首": ["句首", "Sentence start", "文頭"],
  "句尾": ["句尾", "Sentence end", "文末"],
  "%s 次": ["%s 次", "%s times", "%s 回"],
  "刪除": ["删除", "Delete", "削除"],
  "刪除符合項目…": ["删除匹配项…", "Delete Matches…", "一致する項目を削除…"],
  "刪除 %s 筆項目？": ["删除 %s 项？", "Delete %s items?", "%s 件の項目を削除しますか？"],
  "授權存取鑰匙圈…": ["授权访问钥匙串…", "Authorize Keychain Access…", "キーチェーンへのアクセスを許可…"],
  "全部清除…": ["全部清除…", "Clear All…", "すべて消去…"],
  "清除所有學習紀錄？": ["清除所有学习记录？", "Clear all learning history?", "学習履歴をすべて消去しますか？"],
  "沒有紀錄": ["没有记录", "No history", "履歴はありません"],
  "無法刪除": ["无法删除", "Couldn't delete", "削除できません"],
  "無法讀取紀錄": ["无法读取记录", "Couldn't read history", "履歴を読み込めません"],
  "無法讀取檔案。請確認存取權限，關閉占用檔案的程式後重試。": ["无法读取文件。请确认存取权限，关闭占用文件的程序后重试。", "Couldn’t read the file. Check permissions, close any app using it, and retry.", "ファイルを読み込めません。アクセス権を確認し、使用中のアプリを閉じて再試行してください。"],
  "無法解密，原檔已保留。請使用原電腦的 Windows 帳戶，或從備份還原。": ["无法解密，原档已保留。请使用原电脑的 Windows 帐户，或从备份还原。", "Couldn’t decrypt the file. The original is intact. Use the original Windows account on the same PC or restore a backup.", "復号できません。元のファイルは保持されています。元の PC と Windows アカウントを使用するか、バックアップから復元してください。"],
  "檔案格式異常，原檔已保留。請確認版本或從備份還原。": ["文件格式异常，原档已保留。请确认版本或从备份还原。", "Unrecognized file format. The original is intact. Check the version or restore a backup.", "ファイル形式を認識できません。元のファイルは保持されています。バージョンを確認するか、バックアップから復元してください。"],
  "加密轉換失敗，原檔仍為明文。請確認寫入權限及磁碟空間後重試。": ["加密转换失败，原档仍为明文。请确认写入权限及磁碟空间后重试。", "Encryption failed. The original is still in plain text. Check write permissions and free disk space, then retry.", "暗号化に失敗し、元のファイルは平文のままです。書き込み権限とディスクの空き容量を確認して再試行してください。"],
  "變更尚未儲存。請確認寫入權限及磁碟空間後重試。": ["变更尚未保存。请确认写入权限及磁碟空间后重试。", "Changes haven’t been saved. Check write permissions and free disk space, then retry.", "変更を保存できません。書き込み権限とディスクの空き容量を確認して再試行してください。"],
  "詞庫已在其他視窗或輸入法中更新。請先複製變更，再重新開啟詞庫。": ["词库已在其他窗口或输入法中更新。请先复制变更，再重新开启词库。", "The dictionary changed elsewhere. Copy your edits before reopening it.", "辞書が別の場所で更新されました。変更内容をコピーしてから辞書を開き直してください。"],
  "無法解密，原檔已保留。請解鎖原帳戶的鑰匙圈，或從備份還原。": ["无法解密，原档已保留。请解锁原帐户的钥匙圈，或从备份还原。", "Couldn’t decrypt the file. The original is intact. Unlock the original account’s keyring or restore a backup.", "復号できません。元のファイルは保持されています。元のアカウントのキーリングを解除するか、バックアップから復元してください。"],
  "已開啟中英混打，中文模式會直接輸入英文；關閉後可調整此項目": ["已开启中英混打，中文模式会直接输入英语；关闭后可调整此项目", "Mixed Chinese and English is on, so English is typed inline in Chinese mode; turn it off to change this", "中英混在入力がオンのため、中国語モードで直接英語が入力されます。変更するにはオフにしてください"],
  "設定將改回預設值。「一併刪除資料」另刪除自訂詞、排除詞、文字範本、選字紀錄與打字統計，無法復原；下載的語音模型保留。": ["设置将改回默认值。“一并删除数据”另删除自定义词、排除词、文字范本、选字记录与打字统计，无法撤销；下载的语音模型保留。", "Settings will return to their defaults. “Also delete data” permanently deletes custom and excluded words, text snippets, selection history and typing statistics. Downloaded speech models are kept.", "設定を初期状態に戻します。「データも削除」を選ぶと登録単語、除外単語、テキストスニペット、選択履歴、入力統計も削除され、復元できません。ダウンロード済みの音声モデルは残ります。"],
  "正在開啟安裝程式…": ["正在开启安装程序…", "Opening Installer…", "インストーラを開いています…"],
  "請在安裝程式中完成更新": ["请在安装程序中完成更新", "Complete the update in Installer", "インストーラで更新を完了してください"],
  "驗證 SHA-256": ["验证 SHA-256", "Verifying SHA-256", "SHA-256 を検証中"],
  "使用方向": ["使用方向", "Setup style", "入力スタイル"],
  "啟用與試打": ["启用与试打", "Enable and try", "有効化と試し打ち"],
  "先選一個最接近的使用方向": ["先选一个最接近的使用方向", "Pick a starting style", "近い入力スタイルを選択"],
  "之後隨時可在設定微調": ["之后随时可在设置微调", "You can change any setting later", "あとから設定で変更できます"],
  "繁體注音（整句）": ["繁体注音（整句）", "Zhuyin (Sentence)", "繁体注音（文節）"],
  "大千鍵盤、上下文選字": ["大千键盘、上下文选字", "Standard layout, smart context", "大千配列・文脈変換"],
  "傳統注音（ㄅ半）": ["传统注音（ㄅ半）", "Classic Zhuyin (BoBan)", "従来注音（ㄅ半）"],
  "打完聲調逐字選字": ["打完声调逐字选字", "Character-by-character selection", "1文字ずつ候補選択"],
  "拼音／雙拼": ["拼音／双拼", "Pinyin / Shuangpin", "ピンイン／双拼"],
  "漢語拼音、數字鍵選字": ["汉语拼音、数字键选字", "Hanyu Pinyin, number-key selection", "漢語ピンイン・数字キー選択"],
  "中・英・日多語": ["中・英・日多语", "Multilingual (ZH / EN / JA)", "中・英・日 マルチ"],
  "繁中整句加日文羅馬字": ["繁中整句加日语罗马字", "Chinese plus Japanese Romaji", "中国語と日本語ローマ字"],
  "微調選項": ["微调选项", "Quick tweaks", "クイック調整"],
  "輸入語言": ["输入语言", "Input languages", "入力言語"],
  "中文輸入方式": ["中文输入方式", "Chinese input method", "中国語方式"],
  "注音手感": ["注音手感", "Zhuyin style", "注音動作"],
  "拼音手感": ["拼音手感", "Pinyin style", "ピンイン動作"],
  "整句選字": ["整句选字", "Sentence", "文節変換"],
  "ㄅ半逐字": ["ㄅ半逐字", "BoBan", "ㄅ半"],
  "切換與候選列": ["切换与候选栏", "Switch and candidates", "切替と候補表示"],
  "單按 Shift 切換": ["轻按 Shift 切换", "Tap Shift to switch", "Shift で切替"],
  "Caps Lock 切換": ["Caps Lock 切换", "Caps Lock to switch", "Caps Lock で切替"],
  "Shift 與 Caps Lock": ["Shift 与 Caps Lock", "Shift and Caps Lock", "Shift と Caps Lock"],
  "套用並繼續": ["应用并继续", "Apply and continue", "適用して次へ"],
  "調整方向": ["调整方向", "Back", "戻る"],
  "稍後再試": ["稍后再试", "Skip for now", "あとで試す"],
  "至少保留一種輸入語言": ["至少保留一种输入语言", "Keep at least one language", "言語は1つ以上残してください"],
  "按快捷鍵或從選單列切換": ["按快捷键或从菜单列切换", "Press shortcut or pick from menu bar", "ショートカットまたはメニューから切替"],
  "翻頁": ["翻页", "Next page", "次ページ"],
  "確認詞彙": ["确认词汇", "Confirm word", "文節を確定"],
  "轉換／選字": ["转换／选字", "Convert / choose", "変換／選択"],
  "切換 中／英／日": ["切换 中／英／日", "Switch ZH / EN / JA", "中／英／日を切替"],
  "更新摘要": ["更新摘要", "What’s New", "更新内容"],
  "已更新至 Project Key": ["已更新至 Project Key", "Updated to Project Key", "Project Key を更新しました"],
  "從 %s 升級": ["从 %s 升级", "Updated from %s", "%s から更新"],
  "涵蓋 %s 個版本更新": ["涵盖 %s 个版本更新", "Includes %s releases", "%s 件のリリースを含む"],
  "查看完整修正與改進": ["查看完整修正与改进", "View full changes and fixes", "すべての変更と修正を表示"],
  "共通與本機": ["共通与本机", "This platform and shared", "この環境と共通"],
  "全部平台": ["全部平台", "All platforms", "すべてのプラットフォーム"],
  "本機 %s 項 · 共 %s 項": ["本机 %s 项 · 共 %s 项", "%s local · %s total", "この環境 %s 件・全 %s 件"],
  "%s 項": ["%s 项", "%s items", "%s 件"],
  "更新後自動顯示": ["更新后自动显示", "Show after updates", "更新後に自動表示"],
  "偏好設定…": ["偏好设置…", "Preferences…", "環境設定…"],
  "知道了": ["知道了", "Got it", "OK"],
  "已開啟": ["已开启", "On", "オン"],
  "未開啟": ["未开启", "Off", "オフ"],
  "本次更新沒有可顯示的摘要。": ["本次更新没有可显示的摘要。", "No release notes are available for this version.", "このバージョンの更新内容はありません。"],
  "沒有符合的設定": ["没有符合的设置", "No matching settings", "一致する設定はありません"],
  "Project Key 與所用軟體、詞庫、模型的授權條文": ["Project Key 与所用软件、词库、模型的许可条文", "Licenses for Project Key and the software, dictionaries and models it uses", "Project Key と使用しているソフトウェア、辞書、モデルのライセンス"],
  "本程式": ["本程序", "This app", "このアプリ"],
  "隨程式安裝": ["随程序安装", "Installed with the app", "アプリに同梱"],
  "詞庫與模型": ["词库与模型", "Dictionaries and models", "辞書とモデル"],
  "未隨程式安裝": ["未随程序安装", "Not installed with the app", "アプリに含まれないもの"],
  "授權條款": ["许可条款", "License", "ライセンス"],
  "著作權": ["著作权", "Copyright", "著作権"],
  "來源": ["来源", "Source", "出典"],
  "檔案位置": ["文件位置", "File", "ファイル"],
  "授權條文": ["许可条文", "License text", "ライセンス全文"],
  "說明": ["说明", "Notes", "説明"],
  "項目": ["项目", "Items", "項目"],
  "複製": ["复制", "Copy", "コピー"],
  "返回": ["返回", "Back", "戻る"],
  "無法讀取授權內容": ["无法读取许可内容", "Unable to read the licenses", "ライセンスを読み込めません"],
  "檔案可能已損壞，請重新安裝 Project Key": ["文件可能已损坏，请重新安装 Project Key", "The file may be damaged. Reinstall Project Key.", "ファイルが壊れている可能性があります。Project Key を再インストールしてください"],
  "在 GitHub 查看原始檔案": ["在 GitHub 查看原始文件", "View the original file on GitHub", "GitHub で元のファイルを見る"],
  "螢幕鍵盤": ["屏幕键盘", "On-Screen Keyboard", "スクリーンキーボード"],
  "螢幕取字（OCR）": ["屏幕取字（OCR）", "Screen OCR", "画面 OCR"],
  "螢幕取字": ["屏幕取字", "Screen OCR", "画面 OCR"],
  "啟用螢幕取字（OCR）": ["启用屏幕取字（OCR）", "Enable Screen OCR", "画面 OCR を有効にする"],
  "框選螢幕區域辨識文字或 QR Code，放開後自動複製到剪貼簿": ["框选屏幕区域识别文字或 QR Code，放开后自动复制到剪贴簿", "Capture a screen area to recognize text or QR codes and copy it to the clipboard.", "画面の範囲を選択して文字や QR コードを認識し、クリップボードにコピーします"],
  "螢幕取字快捷鍵": ["屏幕取字快捷键", "Screen OCR shortcut", "画面 OCR ショートカット"],
  "按下快捷鍵後框選螢幕區域（Esc 或右鍵取消）": ["按下快捷键后框选屏幕区域（Esc 或右键取消）", "Press the shortcut, then drag to select an area (Esc or right-click cancels).", "ショートカットを押して範囲を選択します（Esc または右クリックでキャンセル）"],
  "辨識後動作": ["识别后动作", "After recognition", "認識後の動作"],
  "複製到剪貼簿": ["复制到剪贴簿", "Copy to clipboard", "クリップボードにコピー"],
  "複製並輸入至游標處": ["复制并输入至光标处", "Copy and insert at cursor", "コピーしてカーソル位置に入力"],
  "僅輸入至游標處": ["仅输入至光标处", "Insert at cursor only", "カーソル位置に入力のみ"],
  "保留換行": ["保留换行", "Keep line breaks", "改行を保持"],
  "移除換行": ["删除换行", "Remove line breaks", "改行を削除"],
  "辨識多行文字時保留原有換行；仍可在結果通知中單次切換": ["识别多行文字时保留原有换行；仍可在结果通知中单次切换", "Preserve line breaks in multi-line text. You can still toggle per capture in the toast.", "複数行の改行を保持します。結果通知から 1 回ごとに切り替えることもできます"],
  "同時辨識 QR Code": ["同时识别 QR Code", "Detect QR codes", "QR コードも認識"],
  "框選區域內含 QR Code 時自動解碼內容，網址可在通知中開啟": ["框选区域内含 QR Code 时自动解码内容，网址可在通知中开启", "Automatically decode QR codes in the selected area and offer opening links.", "選択範囲に QR コードがある場合、内容をデコードしてリンクを開けます"],
  "辨識引擎": ["识别引擎", "Recognition engine", "認識エンジン"],
  "系統內建": ["系统内建", "System built-in", "システム内蔵"],
  "本機離線模型": ["本机离线模型", "Local offline model", "ローカルオフラインモデル"],
  "使用作業系統內建的文字辨識，或切換為下載的本機離線模型": ["使用作业系统内建的文字识别，或切换为下载的本机离线模型", "Use the OS built-in OCR or switch to the downloaded local model.", "OS 標準の文字認識、またはダウンロードしたローカルモデルを使用します"],
  "本機 OCR 模型": ["本机 OCR 模型", "Local OCR model", "ローカル OCR モデル"],
  "可選下載，提供跨平台一致的中文、英文與日文辨識；約 25 MB": ["可选下载，提供跨平台一致的中文、英语与日语识别；约 25 MB", "Optional download for consistent CJK and English OCR across platforms. About 25 MB.", "任意のダウンロード。クロスプラットフォーム対応の日中英 OCR モデル（約 25 MB）"],
  "移除本機 OCR 模型？": ["删除本机 OCR 模型？", "Remove local OCR model?", "ローカル OCR モデルを削除しますか？"],
  "螢幕錄製權限": ["屏幕录制权限", "Screen Recording access", "画面収録の許可"],
  "需要「螢幕錄製」權限才能擷取畫面文字，影像僅在本機處理，不會儲存或上傳": ["需要“屏幕录制”权限才能撷取画面文字，影像仅在本机处理，不会保存或上传", "Screen Recording access is needed to capture screen text. Images stay on-device and are never saved or uploaded.", "画面の文字を取得するには「画面収録」の許可が必要です。画像はローカル処理のみで保存・送信されません"],
  "已複製 %s 字": ["已复制 %s 字", "Copied %s chars", "%s 文字をコピーしました"],
  "已輸入 %s 字": ["已输入 %s 字", "Inserted %s chars", "%s 文字を入力しました"],
  "已複製並輸入 %s 字": ["已复制并输入 %s 字", "Copied and inserted %s chars", "%s 文字をコピーして入力しました"],
  "已複製 QR Code": ["已复制 QR Code", "Copied QR code", "QR コードをコピーしました"],
  "輸入": ["输入", "Insert", "入力"],
  "複製並輸入": ["复制并输入", "Copy and insert", "コピーして入力"],
  "已辨識": ["已识别", "Recognized", "認識しました"],
  "已辨識 %s 字": ["已识别 %s 字", "Recognized %s chars", "%s 文字を認識しました"],
  "已辨識 QR Code": ["已识别 QR Code", "Recognized QR code", "QR コードを認識しました"],
  "%s 字": ["%s 字", "%s chars", "%s 文字"],
  "開啟連結": ["开启连结", "Open link", "リンクを開く"],
  "插入": ["插入", "Insert", "挿入"],
  "未偵測到文字": ["未侦测到文字", "No text detected", "文字が検出されませんでした"],
  "尚無可用的 OCR 引擎，請在設定下載並切換至本機離線模型": ["尚无可用的 OCR 引擎，请在设置下载并切换至本机离线模型", "No OCR engine available. Download and switch to the local offline model in Settings.", "利用可能な OCR エンジンがありません。設定からローカルオフラインモデルをダウンロードして切り替えてください"],
  "拖曳框選文字或 QR Code · 按住空白鍵移動 · Esc 取消": ["拖曳框选文字或 QR Code · 按住空格键移动 · Esc 取消", "Drag to select text or QR code · Hold Space to move · Esc cancels", "ドラッグで文字や QR コードを選択・Space で移動・Esc でキャンセル"],
  "螢幕擷取": ["屏幕撷取", "Screen capture", "画面キャプチャ"],
  "尚未發布": ["尚未发布", "Not yet released", "未公開"],
  "macOS 已因安全輸入切換至英文。請切換至其他應用程式，再返回原應用程式。": ["macOS 已因安全输入切换至英语。请切换至其他应用，再返回原应用。", "macOS switched to English for secure input. Switch to another app and back.", "セキュア入力で英字入力になりました。別のアプリに切り替えてから戻ってください。"],
  "鍵盤式符號表": ["键盘式符号表", "Keyboard symbol table", "キーボード式記号表"],
  "按 ` 開啟鍵盤式符號表，按 Tab 切換頁面；關閉時顯示清單式符號表": ["按 ` 开启键盘式符号表，按 Tab 切换页面；关闭时显示清单式符号表", "Press ` to open the keyboard symbol table and Tab to switch pages. When off, shows the list menu.", "「`」でキーボード式記号表を開き、Tab でページを切り替えます。オフの場合はリスト表示になります。"],
  "自訂鍵盤符號表": ["自定义键盘符号表", "Custom symbol table", "記号表のカスタマイズ"],
  "編輯各鍵符號或新增分頁，存檔後下次按 ` 生效": ["编辑各键符号或新增分页，存档后下次按 ` 生效", "Edit key symbols or add pages; changes take effect next time you press `.", "各キーの記号を編集またはページを追加できます。保存後、次回「`」を押したときに反映されます。"],
  "還原預設": ["还原默认", "Reset to default", "デフォルトに戻す"],
  "還原預設鍵盤符號表？": ["还原默认键盘符号表？", "Reset the symbol table to defaults?", "記号表をデフォルトに戻しますか？"],
  "將刪除自訂的符號表設定，並恢復內建的「一般」、「數學」、「特殊」三頁。": ["将删除自定义的符号表设置，并恢复内建的“一般”、“数学”、“特殊”三页。", "Removes your custom symbol table and restores the built-in General, Math, and Special pages.", "カスタム記号表を削除し、内蔵の「一般」「数学」「特殊」ページに戻します。"],
  "無法讀取檔案，已保留原始檔案以避免資料遺失。": ["无法读取文件，已保留原始文件以避免数据遗失。", "Couldn't read the file. The original file was kept to prevent data loss.", "ファイルを読み込めませんでした。データ損失を防ぐため元のファイルを保持しています。"],
  "鍵盤符號表檔案超過 256 KB 上限。": ["键盘符号表文件超过 256 KB 上限。", "The symbol table file exceeds the 256 KB limit.", "記号表ファイルが 256 KB の上限を超えています。"],
  "鍵盤符號表已在其他視窗變更。請先複製內容，再重新開啟。": ["键盘符号表已在其他窗口变更。请先复制内容，再重新开启。", "The symbol table changed in another window. Copy your edits and reopen it.", "記号表が別のウィンドウで変更されました。内容をコピーしてから開き直してください。"],
  "釘選": ["钉选", "Pin", "固定"],
  "取消釘選": ["取消钉选", "Unpin", "固定解除"],
  "文字範本": ["文字范本", "Text snippets", "テキストスニペット"],
  "啟用文字範本": ["启用文字范本", "Enable text snippets", "テキストスニペットを有効にする"],
  "輸入自訂代碼後，按 Tab 展開為完整文字（如住址、信箱或常用句）": ["输入自定义代码后，按 Tab 展开为完整文字（如住址、信箱或常用句）", "Type a custom code and press Tab to expand it into full text, such as an address or email.", "カスタムコードを入力して Tab を押すと、住所やメールなどの定型文を展開します。"],
  "英文模式也啟用": ["英语模式也启用", "Also enable in English mode", "英語モードでも有効にする"],
  "在英文模式下輸入代碼時也能按 Tab 展開文字範本": ["在英语模式下输入代码时也能按 Tab 展开文字范本", "Expand text snippets with Tab while typing in English mode.", "英語モードでの入力中も Tab でスニペットを展開します。"],
  "範本清單": ["范本清单", "Snippets", "スニペット一覧"],
  "搜尋代碼或內容…": ["搜索代码或内容…", "Search codes or text…", "コードや内容を検索…"],
  "新增": ["新增", "Add", "追加"],
  "新增文字範本": ["新增文字范本", "Add text snippet", "テキストスニペットを追加"],
  "編輯文字範本": ["编辑文字范本", "Edit text snippet", "テキストスニペットを編集"],
  "匯入 CSV…": ["汇入 CSV…", "Import CSV…", "CSV をインポート…"],
  "匯出 CSV…": ["汇出 CSV…", "Export CSV…", "CSV をエクスポート…"],
  "更多選項": ["更多选项", "More options", "その他のオプション"],
  "本機加密儲存": ["本机加密保存", "Encrypted locally", "ローカル暗号化保存"],
  "尚未建立文字範本": ["尚未建立文字范本", "No text snippets yet", "テキストスニペットはまだありません"],
  "建立代碼與常用文字的對應，例如輸入 ad 按 Tab 即展開為完整住址。": ["建立代码与常用文字的对应，例如输入 ad 按 Tab 即展开为完整住址。", "Map short codes to frequent text. For example, type ad and press Tab to insert your full address.", "短いコードと定型文を対応付けます。例：ad と入力して Tab を押すと住所を展開します。"],
  "沒有符合的文字範本": ["没有符合的文字范本", "No matching text snippets", "一致するスニペットはありません"],
  "共 %s 筆範本": ["共 %s 笔范本", "%s snippets", "%s 件のスニペット"],
  "顯示 %s / %s 筆": ["显示 %s / %s 笔", "Showing %s of %s", "%s / %s 件を表示"],
  "%s 行": ["%s 行", "%s lines", "%s 行"],
  "代碼": ["代码", "Code", "コード"],
  "範本內容": ["范本内容", "Text", "内容"],
  "例如 ad、mail、;addr": ["例如 ad、mail、;addr", "e.g. ad, mail, ;addr", "例：ad、mail、;addr"],
  "限 1–64 字元英數與半形符號，不可含空白；不分大小寫": ["限 1–64 字元英数与半角符号，不可含空格；不分大小写", "1–64 ASCII letters, digits, or symbols without spaces; case-insensitive.", "1〜64 文字の半角英数字・記号（空白不可、大文字小文字区別なし）"],
  "支援多行文字、中英文與表情符號": ["支持多行文字、中英语与表情符号", "Supports multi-line text, Chinese, English, and emoji.", "複数行テキスト・日本語・英語・絵文字に対応"],
  "請輸入代碼": ["请输入代码", "Enter a code", "コードを入力してください"],
  "代碼不可超過 64 個字元": ["代码不可超过 64 个字元", "Code cannot exceed 64 characters", "コードは 64 文字以内にしてください"],
  "代碼不可包含空白": ["代码不可包含空格", "Code cannot contain spaces", "コードに空白は含められません"],
  "代碼只能包含英文字母、數字與半形符號": ["代码只能包含英语字母、数字与半角符号", "Code may only use ASCII letters, digits, and symbols", "コードには半角英数字と記号のみ使用できます"],
  "請輸入範本內容": ["请输入范本内容", "Enter snippet text", "内容を入力してください"],
  "範本內容不可超過 4096 位元組": ["范本内容不可超过 4096 位元组", "Snippet text cannot exceed 4096 bytes", "内容は 4096 バイト以内にしてください"],
  "範本內容格式無效": ["范本内容格式无效", "Invalid snippet text encoding", "内容のエンコーディングが無効です"],
  "代碼「%s」已存在": ["代码“%s”已存在", "Code \"%s\" already exists", "コード「%s」はすでに存在します"],
  "已達範本數量上限（5,000 筆）": ["已达范本数量上限（5,000 笔）", "Snippet limit reached (5,000)", "スニペットの上限（5,000 件）に達しました"],
  "清除所有文字範本？": ["清除所有文字范本？", "Clear all text snippets?", "すべてのテキストスニペットを削除しますか？"],
  "匯入 CSV 預覽": ["汇入 CSV 预览", "CSV import preview", "CSV インポートプレビュー"],
  "略過首列標題": ["略过首列标题", "Skip header row", "ヘッダー行をスキップ"],
  "遇到重複代碼時的處理方式": ["遇到重复代码时的处理方式", "When a code already exists", "コードが重複する場合の動作"],
  "略過重複（保留現有）": ["略过重复（保留现有）", "Skip duplicates (keep existing)", "重複をスキップ（既存を保持）"],
  "覆蓋現有項目": ["覆盖现有项目", "Overwrite existing", "既存を上書き"],
  "取代全部現有範本": ["取代全部现有范本", "Replace all existing snippets", "既存をすべて置き換え"],
  "將清除目前既有的 %s 筆範本，僅保留此次匯入的有效項目。": ["将清除当前既有的 %s 笔范本，仅保留此次汇入的有效项目。", "This removes all %s existing snippets and keeps only valid imported entries.", "既存の %s 件をすべて削除し、今回インポートする有効な項目のみを保持します。"],
  "可新增 %s 筆": ["可新增 %s 笔", "%s to add", "新規 %s 件"],
  "代碼重複 %s 筆": ["代码重复 %s 笔", "%s duplicates", "重複 %s 件"],
  "格式略過 %s 筆": ["格式略过 %s 笔", "%s invalid", "エラー %s 件"],
  "覆蓋": ["覆盖", "Overwrite", "上書き"],
  "略過": ["略过", "Skip", "スキップ"],
  "取代": ["取代", "Replace", "置換"],
  "錯誤": ["错误", "Error", "エラー"],
  "原：%s": ["原：%s", "Current: %s", "現在：%s"],
  "保留：%s": ["保留：%s", "Keep: %s", "保持：%s"],
  "匯入 %s 筆範本": ["汇入 %s 笔范本", "Import %s snippets", "%s 件をインポート"],
  "取代並匯入 %s 筆範本": ["取代并汇入 %s 笔范本", "Replace and import %s snippets", "置き換えて %s 件をインポート"],
  "第 %s 行：%s": ["第 %s 行：%s", "Line %s: %s", "%s 行目：%s"],
  "尚有 %s 筆未顯示": ["尚有 %s 笔未显示", "%s more rows not shown", "ほか %s 件（省略表示）"],
  "CSV 檔案超過 20 MB 上限": ["CSV 文件超过 20 MB 上限", "CSV file exceeds the 20 MB limit.", "CSV ファイルが 20 MB の上限を超えています。"],
  "檔案非 UTF-8 編碼，請另存為「CSV UTF-8」後再試": ["文件非 UTF-8 编码，请另存为“CSV UTF-8”后再试", "File is not valid UTF-8. Save it as CSV UTF-8 and try again.", "UTF-8 形式ではありません。「CSV UTF-8」で保存し直してください。"],
  "CSV 檔案中沒有可匯入的資料": ["CSV 文件中没有可汇入的数据", "No importable rows found in the CSV file.", "CSV ファイルにインポート可能なデータがありません。"],
  "引號未正確閉合": ["引号未正确闭合", "Unclosed quote", "引用符が閉じられていません"],
  "引號格式錯誤": ["引号格式错误", "Malformed quotes", "引用符の形式が正しくありません"],
  "欄位不足，需要「代碼,內容」兩欄": ["栏位不足，需要“代码,内容”两栏", "Need two columns: code and text", "「コード,内容」の 2 列が必要です"],
  "欄位過多，僅支援「代碼,內容」兩欄": ["栏位过多，仅支持“代码,内容”两栏", "Too many columns; only code and text are supported", "列が多すぎます。「コード,内容」の 2 列のみ対応しています"],
  "匯出失敗，請確認寫入權限後重試。": ["汇出失败，请确认写入权限后重试。", "Export failed. Check write permissions and try again.", "エクスポートに失敗しました。書き込み権限を確認して再試行してください。"],
  "無法讀取文字範本": ["无法读取文字范本", "Unable to read text snippets", "テキストスニペットを読み込めません"],
  "無法儲存文字範本": ["无法保存文字范本", "Unable to save text snippets", "テキストスニペットを保存できません"],
  "請先授權存取鑰匙圈，才能讀寫加密的文字範本。": ["请先许可存取钥匙圈，才能读写加密的文字范本。", "Authorize Keychain access to read and save encrypted text snippets.", "暗号化されたテキストスニペットを読み書きするには、先にキーチェーンへのアクセスを許可してください。"],
  "支援兩欄 CSV（代碼,內容）批次匯入": ["支持两栏 CSV（代码,内容）批次汇入", "Supports two-column CSV (code, text) batch import", "2 列 CSV（コード,内容）の一括インポートに対応"],
  "CSV 檔案": ["CSV 文件", "CSV files", "CSV ファイル"],
  "一般": ["一般", "General", "一般"],
  "第三方模型": ["第三方模型", "Third-party models", "サードパーティモデル"],
  "選字模型來源": ["选字模型来源", "Selection model source", "変換モデルのソース"],
  "切換內建選字模型或已安裝的第三方模型": ["切换内建选字模型或已安装的第三方模型", "Switch between the built-in selection model and installed third-party models", "内蔵変換モデルとインストール済みのサードパーティモデルを切り替えます"],
  "Project Key（內建）": ["Project Key（内建）", "Project Key (Built-in)", "Project Key（内蔵）"],
  "善解輸入法（BopoMola）": ["善解输入法（BopoMola）", "BopoMola (Shanjie)", "BopoMola（善解）"],
  "完整五檔模型（通語、辨類、承接、連文、會意，約 204 MB；CC BY-SA 4.0）": ["完整五档模型（通语、辨类、承接、连文、会意，约 204 MB；CC BY-SA 4.0）", "Complete 5-file pack (bigram, classes, KN, trigram, TinyLM; ~204 MB, CC BY-SA 4.0)", "5 ファイル構成（約 204 MB、CC BY-SA 4.0）"],
  "已匯入": ["已汇入", "Imported", "インポート済み"],
  "匯入…": ["汇入…", "Import…", "インポート…"],
  "匯入失敗": ["汇入失败", "Import failed", "インポートに失敗しました"],
  "匯入中…": ["汇入中…", "Importing…", "インポート中…"],
  "選擇善解模型資料夾": ["选择善解模型文件夹", "Select BopoMola model folder", "BopoMola モデルフォルダを選択"],
  "移除善解輸入法模型？": ["删除善解输入法模型？", "Remove BopoMola model?", "BopoMola モデルを削除しますか？"],
  "將刪除此第三方模型的所有版本與未完成的下載，並切回內建選字模型。": ["将删除此第三方模型的所有版本与未完成的下载，并切回内建选字模型。", "Removes all versions and incomplete downloads of this third-party model and switches back to the built-in model.", "このサードパーティモデルのすべてのバージョンと未完了のダウンロードを削除し、内蔵モデルに戻します。"],
  "資料夾中找不到有效的善解模型檔": ["文件夹中找不到有效的善解模型档", "No valid BopoMola model files found in folder", "有効な BopoMola モデルファイルが見つかりません"],
  "模型檔損毀或彼此不符": ["模型档损毁或彼此不符", "Model files are corrupted or mismatched", "モデルファイルが破損または不一致です"],
// End generated messages
]
