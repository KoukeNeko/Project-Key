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

  static let all: [Contributor] = {
    guard let folder = Bundle.main.resourceURL?.appendingPathComponent("contributors"),
          let list = try? String(contentsOf: folder.appendingPathComponent("people.tsv"), encoding: .utf8)
    else { return [] }
    return list.split(whereSeparator: { $0.isNewline }).compactMap { line in
      let fields = line.split(separator: "\t")
      guard fields.count == 2 else { return nil }
      let file = folder.appendingPathComponent(String(fields[0]))
      let login = file.deletingPathExtension().lastPathComponent
      guard let profile = URL(string: "https://github.com/\(login)"),
            let photo = NSImage(contentsOf: file) else { return nil }
      return Contributor(id: login, name: String(fields[1]), profile: profile, photo: photo)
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
        Text("鍵盤熱力圖").bold()
        Spacer()
        Text("少").font(.caption)
        ForEach(colors, id: \.self) { n in
          RoundedRectangle(cornerRadius: 2).fill(rgb(n)).frame(width: 11, height: 8)
        }
        Text("多").font(.caption)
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
      Text(detail)
      if !data.other.isEmpty { Text("其他按鍵　" + data.other).font(.caption) }
    }
  }

  private var hands: some View {
    VStack(alignment: .leading, spacing: 6) {
      Text("手指負荷估算（主鍵區，不含空白鍵）").bold()
      ForEach(data.hands.indices, id: \.self) { i in
        let row = data.hands[i]
        if row.count == 3 {
          HStack(spacing: 24) {
            ForEach(1...2, id: \.self) { side in
              HStack {
                Text(i == 0 ? (side == 1 ? "左手" : "右手") : row[0])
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
      Text("最近 7 個使用日 · 擊鍵數").bold()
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

private struct TypingStatsView: View {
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
      message = "尚無統計。開啟後打字，再切回這裡更新。"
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
        Text("本機打字統計")
        Text("只計算小鍵收到的按鍵和送出字數。不儲存文字、按鍵順序或上傳資料")
      }
      Picker(selection: $threshold) {
        Text("關閉").tag(0)
        Text("1,000 萬次").tag(10_000_000)
        Text("2,000 萬次").tag(20_000_000)
        Text("5,000 萬次").tag(50_000_000)
        Text("8,000 萬次").tag(80_000_000)
        Text("1 億次").tag(100_000_000)
      } label: {
        Text("單鍵敲擊提醒")
        Text("各鍵累計達到指定次數時提醒，僅供估算")
      }
      .disabled(!enabled)
      Picker("鍵盤外形", selection: $shape) {
        Text("ANSI").tag(0)
        Text("ISO").tag(1)
        Text("JIS").tag(2)
      }
      Picker(selection: $legends) {
        Text("依鍵盤外形").tag(0)
        Text("美式 QWERTY").tag(1)
        Text("德文 QWERTZ").tag(2)
        Text("法文 AZERTY").tag(3)
        Text("日文 JIS").tag(4)
        Text("隱藏字母與符號").tag(5)
      } label: {
        Text("鍵帽配置")
        Text("只影響統計顯示，不改變輸入方式")
      }
    }
    .onAppear(perform: reload)
    .onChange(of: shape) { _ in reload() }
    .onChange(of: legends) { _ in reload() }
    Section {
      if let report {
        TypingChart(data: report).id([String(shape), String(legends)] + report.totals).listRowInsets(EdgeInsets())
      } else {
        Text(message).foregroundColor(.secondary).textSelection(.enabled)
      }
    } header: {
      HStack {
        Text("使用概況")
        Spacer()
        Button("更新", action: reload)
      }
    }
    HStack {
      Spacer()
      Button("清除統計…", role: .destructive) { clearing = true }.disabled(!canClear)
    }
    .alert("清除所有打字統計？", isPresented: $clearing) {
      Button("清除", role: .destructive) {
        do {
          if FileManager.default.fileExists(atPath: file.path) { try FileManager.default.removeItem(at: file) }
          reload()
        } catch { report = nil; message = "無法清除統計" }
      }
      Button("取消", role: .cancel) {}
    } message: { Text("此操作無法復原。") }
  }
}

struct SettingsForm: View {
  @AppStorage(PKDigitPicksKey) private var digitPicks = false
  @AppStorage(PKJucheKey) private var juche = false
  @AppStorage(PKCompositionLimitKey) private var compositionLimit = 0
  @AppStorage(PKShuangpinKeysKey) private var shuangpinKeys = false
  @AppStorage(PKBoBanKey) private var boBan = false
  @AppStorage(PKOmitTonesKey) private var omitTones = false
  @AppStorage(PKAbbreviatedKey) private var abbreviated = false
  @AppStorage(PKFuzzySoundsKey) private var fuzzySounds = false
  @AppStorage(PKEmojiListKey) private var emojiList = false
  @AppStorage(PKEmojiKeyCodeKey) private var emojiKeyCode = Int(kVK_ANSI_Grave)
  @AppStorage(PKEmojiModifiersKey) private var emojiModifiers = Int(NSEvent.ModifierFlags.shift.rawValue)
  @AppStorage(PKAssociatedPhrasesKey) private var associatedPhrases = false
  @AppStorage(PKSelectionKeysKey) private var selectionKeys = 0
  @AppStorage(PKCustomSelectionKeysKey) private var customSelectionKeys = ""
  // 自訂選字鍵 as typed: saved once they can pick
  @State private var selectionKeysDraft = PKDefaults().string(forKey: PKCustomSelectionKeysKey) ?? ""
  @AppStorage(PKKeypadPicksKey) private var keypadPicks = true
  @AppStorage(PKWheelScrollKey) private var wheelScroll = true
  @AppStorage(PKSpaceActionKey) private var spaceAction = 0
  @AppStorage(PKReturnActionKey) private var returnAction = 0
  @AppStorage(PKAddWordCursorKey) private var addWordCursor = 0
  @AppStorage(PKRememberChoicesKey) private var rememberChoices = true
  @AppStorage(PKEnglishModeKey) private var englishMode = true
  @AppStorage(PKShiftToggleKey) private var shiftToggle = true
  @AppStorage(PKFullWidthToggleKey) private var fullWidthToggle = true
  @AppStorage(PKModePerAppKey) private var modePerApp = false
  @AppStorage(PKShowModeOnFocusKey) private var showModeOnFocus = true
  @AppStorage(PKShowWidthFillKey) private var showWidthFill = true
  @AppStorage(PKShowModeBadgeKey) private var showModeBadge = true
  @AppStorage(PKCapsLockToggleKey) private var capsLockToggle = false
  @AppStorage(PKJapaneseKey) private var japanese = 0
  @AppStorage(PKEnglishToZhuyinKey) private var englishToZhuyin = true
  @AppStorage(PKZhuyinToEnglishKey) private var zhuyinToEnglish = true
  @AppStorage(PKEnglishPhraseFirstKey) private var englishPhraseFirst = false
  @AppStorage(PKTabSwitchesModeKey) private var tabSwitchesMode = true
  @AppStorage(PKControlPunctuationKey) private var controlPunctuation = 0
  @AppStorage(PKTabInterceptKey) private var tabIntercept = false
  @AppStorage(PKDictationKey) private var dictation = false
  @AppStorage(PKDictationKeyCodeKey) private var dictationKeyCode = Int(kVK_RightOption)
  @AppStorage(PKDictationModifiersKey) private var dictationModifiers = 0
  @AppStorage(PKSpeechModelKey) private var speechModel = 0
  @AppStorage(PKTraditionalChineseKey) private var traditional = true
  @AppStorage(PKSimplifiedKey) private var simplified = false
  @AppStorage(PKSimplifiedToggleKey) private var simplifiedToggle = false
  @AppStorage(PKSimplifiedKeyCodeKey) private var simplifiedKeyCode = Int(kVK_ANSI_F)
  @AppStorage(PKSimplifiedModifiersKey) private var simplifiedModifiers = Int(NSEvent.ModifierFlags.control.union(.shift).rawValue)
  @AppStorage(PKCheckForUpdatesKey) private var checkForUpdates = true
  @AppStorage(PKAppearanceKey) private var appearance = 3
  @AppStorage(PKProofPreviewKey) private var proofPreview = 1
  @AppStorage(PKChoosingProofKey) private var choosingProof = 1
  @AppStorage(PKInputWindowKey) private var inputWindow = false
  @AppStorage(PKCandidatePositionKey) private var candidatePosition = 1
  @AppStorage(PKNextDoubtfulKey) private var nextDoubtful = true
  @AppStorage(PKGridColumnsKey) private var gridColumns = 0
  @AppStorage(PKRowWidthKey) private var rowWidth = 0
  @AppStorage(PKTypingCandidatesKey) private var typingCandidates = true
  @AppStorage(PKVerticalKey) private var vertical = 0
  @AppStorage(PKCandidateSizeKey) private var candidateSize = 0
  @AppStorage(PKKeyboardLayoutKey) private var keyboardLayout = 0
  @AppStorage(PKSimplifiedKeyboardLayoutKey) private var simplifiedKeyboardLayout = -1
  @State private var cleared = false
  @State private var restoring = false
  @State private var removeFailed = false
  @State private var recordingTarget: String?
  @State private var update = UpdateState.checking
  @State private var releases: [ChangelogRelease] = loadBundledChangelog()
  @State private var copiedBrewCommand = false
  @StateObject private var tabPermissions = TabPermissionState()
  @ObservedObject var models: ModelsUpdater
  // The speech models PKSpeechModelKey chooses between, in its order.
  @ObservedObject var blackBear: ModelsUpdater
  @ObservedObject var qwen: ModelsUpdater
  let clearChoices: () -> Void

  // The pages, listed in a sidebar as on the other platforms; 語音輸入 only where it is supported.
  private enum Page: String, CaseIterable {
    case method = "輸入方式", mode = "快捷鍵", typing = "打字", voice = "語音輸入"
    case window = "候選視窗", choose = "選字", words = "詞庫"
    case stats = "打字統計", advanced = "進階", updates = "更新", about = "關於"
    static let runs: [[Page]] = [[.method, .mode, .typing, .voice], [.window, .choose, .words], [.stats, .advanced], [.updates, .about]]

    var symbol: String {
      switch self {
      case .method: "keyboard.fill"
      case .mode: "command"
      case .typing: "wand.and.stars"
      case .voice: "mic.fill"
      case .window: "rectangle.split.3x1.fill"
      case .choose: "checklist"
      case .words: "books.vertical.fill"
      case .stats: "chart.bar.fill"
      case .advanced: "gearshape.2.fill"
      case .updates: "arrow.down.circle.fill"
      case .about: "info.circle.fill"
      }
    }
    var color: Color {
      switch self {
      case .method: .blue
      case .mode: .indigo
      case .typing: .purple
      case .voice: .red
      case .window: Color(red: 0.08, green: 0.5, blue: 0.44)  // 青綠, the candidate window's own
      case .choose: .orange
      case .words: .brown
      case .stats: .teal
      case .advanced: .gray
      case .updates: Color(red: 0.08, green: 0.5, blue: 0.44)
      case .about: .gray
      }
    }
  }
  @State private var page = Page.method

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
    InputMethod(name: "雙拼", layoutsTitle: "方案", first: 16, layouts: ["微軟", "搜狗", "小鶴", "自然碼", "紫光", "智能 ABC", "拼音加加", "國標"]),
  ]

  // Nil for 簡體中文's -1, 與繁體相同.
  private static func method(of layout: Int) -> InputMethod? { inputMethods.last { $0.first <= layout } }

  // Another method saves its first layout; 與繁體相同 shows no row under it.
  @ViewBuilder private func inputMethodRows(_ layout: Binding<Int>, label: Color = .primary, sameAsTraditional: Bool = false) -> some View {
    Picker(selection: Binding(get: { Self.method(of: layout.wrappedValue)?.first ?? -1 }, set: { layout.wrappedValue = $0 })) {
      if sameAsTraditional { Text("與繁體相同").tag(-1) }
      ForEach(Self.inputMethods, id: \.first) { Text($0.name).tag($0.first) }
    } label: {
      Text("輸入方式").foregroundStyle(label)
    }
    if let method = Self.method(of: layout.wrappedValue) {
      Picker(selection: layout) {
        ForEach(method.layouts.indices, id: \.self) { Text(method.layouts[$0]).tag(method.first + $0) }
      } label: {
        Text(method.layoutsTitle).foregroundStyle(label)
      }
    }
  }

  private var simplifiedLabel: Color { simplified ? .primary : Color(nsColor: .disabledControlTextColor) }
  private var scriptSwitchLabel: Color { canSwitchScript ? .primary : Color(nsColor: .disabledControlTextColor) }
  private var simplifiedLayout: Int { simplifiedKeyboardLayout < 0 ? keyboardLayout : simplifiedKeyboardLayout }
  private var japaneseOn: Bool { japanese != 0 }
  private var traditionalZhuyin: Bool { keyboardLayout < 5 }
  private var simplifiedZhuyin: Bool { simplifiedLayout < 5 }
  // Generated by tools/settings-rules.py
  private var chinese: Bool { traditional || simplified }
  private var onlyTraditional: Bool { traditional && !simplified && !japaneseOn }
  private var onlySimplified: Bool { simplified && !traditional && !japaneseOn }
  private var canSwitchScript: Bool { traditional && simplified }
  private var canShift: Bool { englishMode || (chinese && japaneseOn) }
  private var canRemember: Bool { canShift || fullWidthToggle || canSwitchScript }
  private var hasZhuyin: Bool { (traditional && traditionalZhuyin) || (simplified && simplifiedZhuyin) }
  private var hasPinyin: Bool { (traditional && !traditionalZhuyin) || (simplified && !simplifiedZhuyin) }
  private var zhuyinSentence: Bool { hasZhuyin && !boBan }
  private var canOmitTones: Bool { zhuyinSentence && !abbreviated }
  private var chineseSentence: Bool { hasPinyin || zhuyinSentence }
  private var doubtfulInput: Bool { zhuyinSentence || japaneseOn }
  private var sentenceInput: Bool { chineseSentence || japaneseOn }
  private var canPickByKeypad: Bool { (sentenceInput && typingCandidates) || (chineseSentence && associatedPhrases) }
  // End generated rules
  private var newerReleaseNotes: ChangelogRelease? {
    let target: String
    switch update {
    case .available(let version, _), .installable(let version, _): target = version
    default: return nil
    }
    return releases.first { $0.version == target }
  }

  private func runUpdateCheck() async {
    update = .checking
    let result = await checkForUpdate()
    update = result.state
    if !result.releases.isEmpty { releases = result.releases }
  }

  private var englishLabel: Color { englishMode ? .primary : Color(nsColor: .disabledControlTextColor) }
  private var phraseFirstLabel: Color { zhuyinToEnglish ? .primary : Color(nsColor: .disabledControlTextColor) }
  private var tabConverts: Bool { englishMode && (zhuyinToEnglish || englishToZhuyin) }
  private var tabSwitchLabel: Color { tabConverts ? .primary : Color(nsColor: .disabledControlTextColor) }
  private var shiftLabel: Color { canShift ? .primary : Color(nsColor: .disabledControlTextColor) }
  private var scriptKeyLabel: Color { canSwitchScript && simplifiedToggle ? .primary : Color(nsColor: .disabledControlTextColor) }
  private var sentenceLabel: Color { !sentenceInput ? Color(nsColor: .disabledControlTextColor) : .primary }

  var body: some View {
    NavigationSplitView {
      List(selection: Binding<Page?>(get: { page }, set: { if let chosen = $0 { page = chosen } })) {
        // The pages fall in three runs, set apart as System Settings sets its own.
        ForEach(Page.runs, id: \.self) { run in
          Section {
            ForEach(run.filter { $0 != .voice || blackBear.supported }, id: \.self) { page in
              Label {
                Text(page.rawValue)
              } icon: {
                // A tile as System Settings draws its own: a gradient, the symbol white over it.
                Image(systemName: page.symbol)
                  .font(.system(size: 11, weight: .medium))
                  .foregroundStyle(.white)
                  .shadow(color: .black.opacity(0.2), radius: 0.5, y: 0.5)
                  .frame(width: 22, height: 22)
                  .background(page.color.gradient, in: RoundedRectangle(cornerRadius: 6, style: .continuous))
              }
              .tag(page as Page?)
            }
          }
        }
      }
      .navigationSplitViewColumnWidth(190)
      .modifier(FixedSidebar())
    } detail: {
      Form { pageContent }
        .formStyle(.grouped)
        .navigationTitle(page.rawValue)
    }
    .frame(width: 700, height: 500)
    .task { await runUpdateCheck() }
    .task { await models.check() }
    .task {
      if blackBear.supported {
        await blackBear.check()
        await qwen.check()
      }
    }
  }

  @ViewBuilder private var pageContent: some View {
    switch page {
    case .method:
      Section("繁體中文") {
        Toggle("啟用", isOn: $traditional)
          .disabled(onlyTraditional)
        inputMethodRows($keyboardLayout)
      }
      // A Form's label keeps its color when disabled; these grey like their controls.
      Section("簡體中文") {
        Toggle(isOn: $simplified) {
          Text("啟用")
          Text("與繁體中文都開啟時預設輸出簡體，可用選單或快捷鍵切回繁體")
        }
        .disabled(onlySimplified)
        inputMethodRows($simplifiedKeyboardLayout, label: simplifiedLabel, sameAsTraditional: true)
          .disabled(!simplified)
      }
      Section("日文") {
        Picker(selection: Binding(get: { japanese }, set: { if $0 != 0 || chinese { japanese = $0 } })) {
          Text("關閉").tag(0)
          Text("羅馬字（shi：し）").tag(1)
          Text("注音（ㄒㄧ：し）").tag(2)
          Text("JIS かな（d：し）").tag(3)
        } label: {
          Text("日文輸入（Beta）")
          Text("多一個「あ」模式：打羅馬字、注音或かな成假名與漢字，打錯中、日模式時按 ⇥ 轉換")
        }
      }
      Section("英文") {
        Toggle(isOn: $englishMode) {
          Text("啟用")
          Text("關閉後，切換語言時會略過英文")
        }
      }
      Section("應用程式") {
        Toggle(isOn: $modePerApp) {
          Text("記住各 App 的輸入狀態")
          Text("切回 App 時恢復輸入語言、繁簡及全半形狀態")
        }
        .disabled(!canRemember)
        Toggle(isOn: $showModeOnFocus) {
          Text("聚焦時顯示輸入模式")
          Text("切換視窗或點入輸入框時，顯示目前的輸入模式")
        }
        .disabled(!showModeBadge)
      }
    case .mode:
      Section("切換語言") {
        Toggle(isOn: $shiftToggle) {
          Text("單按 ⇧ 切換語言").foregroundStyle(shiftLabel)
          Text("單按回到上次使用的語言，連按可輪流切換已啟用的語言")
        }
        .disabled(!canShift)
        Toggle(isOn: $capsLockToggle) {
          Text("⇪ 切換英文").foregroundStyle(englishLabel)
          Text("切換英文與上次使用的語言。關閉 ⇧ 切換時可輪流切換所有語言")
        }
        .disabled(!englishMode)
      }
      Section("繁簡切換") {
        Toggle(isOn: $simplifiedToggle) {
          Text("快捷鍵切換繁簡").foregroundStyle(scriptSwitchLabel)
          Text("繁體中文與簡體中文都啟用時可用")
        }
        .disabled(!canSwitchScript)
        HotkeyRecorderRow(id: "simplified", title: "繁簡切換鍵", keyCode: $simplifiedKeyCode, modifiers: $simplifiedModifiers,
                          allowLoneModifier: false, activeRecorder: $recordingTarget, labelColor: scriptKeyLabel)
          .disabled(!canSwitchScript || !simplifiedToggle)
      }
      Section("全半形") {
        Toggle(isOn: $fullWidthToggle) {
          Text("⇧ Space 切換全形")
          Text("全形時英數與符號打成全形")
        }
      }
      Section("標點符號") {
        Picker(selection: $controlPunctuation) {
          Text("⇧").tag(0)
          Text("⌃").tag(1)
        } label: {
          Text("標點組合鍵")
          Text("中文模式下搭配標點鍵輸入全形標點；選 ⌃ 時，⇧ 加標點鍵輸入半形")
        }
      }
      Section("表情符號") {
        Toggle(isOn: $emojiList) {
          Text("表情符號表")
          if emojiKeyCode == Int(kVK_ANSI_Grave) &&
             (NSEvent.ModifierFlags(rawValue: UInt(emojiModifiers)).intersection(hotkeyModifierMask) == .shift) {
            Text("按 ~ 開啟；關閉時直接打出～")
          } else {
            Text("按 \(formatHotkey(keyCode: emojiKeyCode, modifiers: emojiModifiers)) 開啟；~ 直接打出～")
          }
        }
        HotkeyRecorderRow(id: "emoji", title: "表情符號表鍵", keyCode: $emojiKeyCode, modifiers: $emojiModifiers,
                          allowLoneModifier: false, activeRecorder: $recordingTarget)
          .disabled(!emojiList)
      }
    case .typing:
      Section("注音與拼音") {
        Toggle(isOn: $digitPicks) {
          Text("拼音數字鍵選字")
          Text("顯示候選列時，數字鍵選字，空白鍵逐詞確認。此時無法用數字標聲調")
        }
        .disabled(!hasPinyin || !typingCandidates)
        Picker(selection: $compositionLimit) {
          Text("不限").tag(0)
          ForEach([2, 4, 8, 16, 32], id: \.self) { count in
            Text("\(count) 個音節").tag(count)
          }
        } label: {
          Text("拼音組字音節上限")
          Text("超過上限時，自動送出前面的完整詞，保留後面的音節供修改")
        }
        .disabled(!hasPinyin)
        Toggle(isOn: $shuangpinKeys) {
          Text("雙拼顯示按鍵")
          Text("組字區顯示按下的雙拼鍵，不展開為漢語拼音")
        }
        .disabled(!hasPinyin)
        Toggle(isOn: $boBan) {
          Text("ㄅ半模式")
          Text("輸入聲調後用方向鍵選字，接著打注音就送出反白字。數字鍵直接選字，空白鍵翻頁")
        }
        .disabled(!hasZhuyin)
        Toggle(isOn: $omitTones) {
          Text("省略聲調").foregroundStyle(sentenceLabel)
          Text("ㄕㄉㄜ 直接成「是的」")
        }
        .disabled(!canOmitTones)
        Toggle(isOn: $abbreviated) {
          Text("簡拼").foregroundStyle(sentenceLabel)
          Text("ㄨㄇ 成「我們」")
        }
        .disabled(!chineseSentence)
        Toggle(isOn: $fuzzySounds) {
          Text("近似音")
          Text("ㄓ/ㄗ、ㄣ/ㄥ 等的字也列出")
        }
        .disabled(!chinese)
      }
      Section("⇥ 轉換") {
        Toggle(isOn: $englishToZhuyin) {
          Text("英文轉中文或日文").foregroundStyle(englishLabel)
          Text("用英文輸入 ji3，按 ⇥ 成「我」，開日文時 kitte 成「切手」")
        }
        .disabled(!englishMode)
        Toggle(isOn: $zhuyinToEnglish) {
          Text("中文或日文轉英文")
          Text("中文或日文（羅馬字）模式打的 hello 按 ⇥ 成英文，注音也列入候選")
        }
        Toggle(isOn: $englishPhraseFirst) {
          Text("整段英文優先").foregroundStyle(phraseFirstLabel)
          Text("開頭可當注音時，「up next」列在「next」前")
        }
        .disabled(!zhuyinToEnglish)
        Toggle(isOn: $tabSwitchesMode) {
          Text("轉換後切換語言").foregroundStyle(tabSwitchLabel)
          Text("關閉時，按 ⇥ 轉換後留在原先輸入方式")
        }
        .disabled(!tabConverts)
        Toggle(isOn: $tabIntercept) {
          Text("防止 Electron 等 App 誤觸 ⇥")
          Text("在系統層級攔截 ⇥，避免轉換或送出時同時觸發 App 的 Tab 動作；需授予「輔助使用」權限")
        }
        .onChange(of: tabIntercept) { enabled in
          PKNotifyTabInterceptChanged()
          if enabled {
            tabPermissions.refresh()
            if !tabPermissions.accessibility { tabPermissions.requestAccess() }
          }
        }
        if tabIntercept {
          LabeledContent {
            HStack(spacing: 8) {
              PermissionBadge(granted: tabPermissions.accessibility, known: tabPermissions.known, running: tabPermissions.inputMethodRunning)
              if !tabPermissions.accessibility {
                Button("要求權限…") { tabPermissions.requestAccess() }
                Button("開啟設定") { PKOpenAccessibilitySettings() }
              }
            }
          } label: {
            Text("輔助使用權限")
            Text("僅在有組字或出現 ⇥ 轉換提示時攔截 ⇥，一般按 ⇥ 不受影響")
          }
          if !tabPermissions.accessibility {
            LabeledContent {
              HStack(spacing: 8) {
                if let appURL = PKInputMethodBundleURL() {
                  DraggableAppChip(url: appURL).fixedSize()
                  if tabPermissions.requiresManualOverrideAdd {
                    CopyPathButton(url: appURL)
                  }
                }
                Button("在 Finder 顯示") { PKRevealInputMethodInFinder() }
              }
            } label: {
              Text("快速加入")
              if tabPermissions.requiresManualOverrideAdd {
                Text("macOS 27.3 不支援直接拖進清單；請先在系統設定按「+」，再把右側圖示拖進選檔視窗，或按 ⌘⇧G 貼上路徑")
              } else {
                Text("若清單中找不到 Project Key，可直接將右側圖示拖進系統設定清單，或在 Finder 顯示")
              }
            }
          }
        }
      }
      .onAppear { tabPermissions.refresh() }
      .task(id: tabIntercept) {
        guard tabIntercept else { return }
        tabPermissions.refresh()
        while !Task.isCancelled && !tabPermissions.accessibility {
          try? await Task.sleep(nanoseconds: 1_500_000_000)
          if tabPermissions.isWindowVisible { tabPermissions.refresh() }
        }
      }
    case .voice:
      Section("錄音") {
        Toggle(isOn: $dictation) {
          Text("語音輸入（Beta）")
          Text("按住語音輸入鍵說話，放開後輸入；連按兩下則持續錄音")
        }
        .onChange(of: dictation) { _ in blackBear.reloadChosen() }
        HotkeyRecorderRow(id: "dictation", title: "語音輸入鍵", detail: "開啟語音輸入時只用來錄音，App 收不到",
                          keyCode: $dictationKeyCode, modifiers: $dictationModifiers,
                          allowLoneModifier: true, activeRecorder: $recordingTarget)
          .disabled(!dictation)
      }
      Section("辨識模型") {
        Picker(selection: $speechModel) {
          Text("台灣黑熊").tag(0)
          Text("Qwen3-ASR").tag(1)
        } label: {
          Text("語音模型")
          Text("語音輸入使用的模型；可兩個都下載，切換後立即改用")
        }
        .onChange(of: speechModel) { _ in blackBear.reloadChosen() }
        SpeechModelRow(updater: blackBear, title: "台灣黑熊 BlackBear-ASR", detail: "OpenFormosa 開發，聽得懂臺灣國語；約 1.5 GB",
                       removeTitle: "移除台灣黑熊？")
        SpeechModelRow(updater: qwen, title: "Qwen3-ASR 0.6B", detail: "約 1 GB", removeTitle: "移除 Qwen3-ASR？")
      }
    case .window:
      Section("顯示與排列") {
        Toggle(isOn: $typingCandidates) {
          Text("輸入時顯示候選字").foregroundStyle(sentenceLabel)
          Text("關閉後可按 ↓ 選字，整句預覽仍依下方設定顯示")
        }
        .disabled(!sentenceInput)
        Picker("候選字排列", selection: $vertical) {
          Text("橫式").tag(0)
          Text("直式").tag(1)
        }
        .help("直式一行一個候選字，↑↓ 選字，←→ 換頁")
        Picker("每列欄數", selection: $gridColumns) {
          ForEach(0..<4) { Text("\($0 + 6)").tag($0) }
        }
        Picker(selection: $rowWidth) {
          Text("自動").tag(0)
          Text("固定").tag(1)
        } label: {
          Text("候選列寬度")
          Text("自動隨候選字長短排列；固定時每格等寬")
        }
        .disabled(vertical != 0)
      }
      Section("顏色與效果") {
        Picker("大小", selection: Binding(get: { candidateSize > 0 }, set: { candidateSize = $0 ? 100 : 0 })) {
          Text("自動").tag(false)
          Text("自訂").tag(true)
        }
        if candidateSize > 0 {
          LabeledContent("比例") {
            HStack {
              Slider(value: Binding(get: { Double(candidateSize) }, set: { candidateSize = Int($0) }), in: 70...150, step: 10)
              Text("\(candidateSize)%").monospacedDigit().frame(width: 44, alignment: .trailing)
            }
          }
        }
        Picker("外觀", selection: $appearance) {
          Text("自動").tag(3)
          Text("淺色").tag(2)
          Text("深色").tag(0)
          if PKGlassAvailable() { Text("Liquid Glass").tag(1) }
        }
        ThemeColors(title: "主題色", choiceKey: PKThemeColorKey, customKey: PKCustomThemeColorKey)
        Toggle(isOn: $showModeBadge) {
          Text("顯示切換提示")
          Text("切換語言、全半形或繁簡時，在游標旁顯示目前的模式")
        }
        ThemeColors(title: "切換提示色", detail: "切換語言或全形時的浮動提示顏色", choiceKey: PKBadgeColorKey, customKey: PKCustomBadgeColorKey, badge: true)
          .disabled(!showModeBadge)
        Toggle(isOn: $showWidthFill) {
          Text("顯示全半形底色")
          Text("關閉後，浮動提示只顯示語言圖示，仍可切換全半形")
        }
        .disabled(!fullWidthToggle || !showModeBadge)
      }
      Section("整句預覽") {
        Picker(selection: $proofPreview) {
          Text("永遠").tag(0)
          Text("有可疑字時").tag(1)
          Text("關閉").tag(2)
        } label: {
          Text("輸入時")
          Text("候選視窗上方列出整句，標出可疑字")
        }
        .disabled(inputWindow || !doubtfulInput)
        Picker("選字時", selection: $choosingProof) {
          Text("永遠").tag(0)
          Text("有可疑字時").tag(1)
          Text("關閉").tag(2)
        }
        .disabled(inputWindow || !doubtfulInput)
        Toggle(isOn: $inputWindow) {
          Text("獨立輸入視窗")
          Text("整句只顯示在候選視窗，App 內先放一個空白")
        }
      }
    case .choose:
      Section("選字行為") {
        Picker(selection: $candidatePosition) {
          Text("游標後（Windows）").tag(0)
          Text("游標前（macOS）").tag(1)
        } label: {
          Text("選字起點")
          Text("開啟選字時，先選游標前或游標後的詞")
        }
        .disabled(!sentenceInput)
        Toggle(isOn: $nextDoubtful) {
          Text("選完跳到下一個可疑處")
          Text("選字後移到下一個可能選錯的字")
        }
        .disabled(!doubtfulInput)
        Toggle(isOn: $associatedPhrases) {
          Text("聯想詞").foregroundStyle(sentenceLabel)
          Text("送出後列出常接的詞，⇧ 加數字選取")
        }
        .disabled(!chineseSentence)
      }
      Section("操作方式") {
        Picker(selection: $selectionKeys) {
          Text("123456789").tag(0)
          Text("asdfghjkl").tag(1)
          Text("asdfgzxcvb").tag(2)
          Text("自訂").tag(3)
        } label: {
          Text("選字鍵")
          Text("選字時用這些鍵選取；設為字母時，選字中按這些字母不會接著打字")
        }
        if selectionKeys == 3 {
          LabeledContent {
            TextField("", text: $selectionKeysDraft, prompt: Text("asdfghjkl"))
              .frame(width: 140)
              .onChange(of: selectionKeysDraft) { keys in
                if !keys.isEmpty && PKSelectionKeysError(keys) == nil { customSelectionKeys = keys }
              }
          } label: {
            Text("自訂選字鍵")
            if !selectionKeysDraft.isEmpty, let error = PKSelectionKeysError(selectionKeysDraft) {
              Text(error).foregroundStyle(.red)
            }
          }
        }
        Toggle(isOn: $keypadPicks) {
          Text("數字鍵盤選字")
          Text("打字時用數字鍵盤選候選列的字")
        }
        .disabled(!canPickByKeypad)
        Toggle(isOn: $wheelScroll) {
          Text("滾輪捲動候選列")
          Text("在候選視窗上捲動時逐列移動")
        }
      }
      Section("組字與送出") {
        Picker(selection: $spaceAction) {
          Text("選字").tag(0)
          Text("輸入空白").tag(1)
          Text("送出整句").tag(2)
          Text("無動作").tag(3)
        } label: {
          Text("空白鍵").foregroundStyle(sentenceLabel)
          Text("組字時按空白鍵的動作；注音還沒打完時一律當作一聲，選「無動作」時按 ↓ 選字")
        }
        .disabled(!zhuyinSentence)
        Picker(selection: $returnAction) {
          Text("原樣送出").tag(0)
          Text("送出整句").tag(1)
        } label: {
          Text("Enter 鍵").foregroundStyle(sentenceLabel)
          Text("組字時按 Enter 的動作；送出整句會把沒加聲調的音節也換成字")
        }
        .disabled(!sentenceInput)
        Picker(selection: $addWordCursor) {
          Text("移到選取尾端").tag(0)
          Text("移到句尾").tag(1)
          Text("停在原地").tag(2)
        } label: {
          Text("加詞後游標").foregroundStyle(sentenceLabel)
          Text("組字時用 ⇧+方向鍵加入自訂詞後的游標位置")
        }
        .disabled(!sentenceInput)
      }
    case .words:
      Section("個人化學習") {
        LabeledContent {
          HStack {
            Button("清除紀錄") {
              clearChoices()
              cleared = true
            }
            .disabled(cleared)
            Toggle("記住選過的字", isOn: $rememberChoices).labelsHidden().toggleStyle(.switch)
          }
        } label: {
          Text("記住選過的字")
          Text("選過的字之後排在前面")
        }
      }
      Section("中文詞庫") {
        LabeledContent {
          Button("編輯…") { PKEditUserPhrases() }
        } label: {
          Text("自訂詞")
          Text("每行一個詞，可只寫詞或附注音／拼音，如 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ")
        }
        LabeledContent {
          Button("編輯…") { PKEditExcludedPhrases() }
        } label: {
          Text("排除詞")
          Text("選字時按 ⌦ 也會加入")
        }
      }
      if japanese != 0 {
        Section("日文詞庫") {
          LabeledContent {
            Button("編輯…") { PKEditJapanesePhrases() }
          } label: {
            Text("日文自訂詞")
            Text("每行一個詞和讀音，如 漢字 か-ん-じ")
          }
          LabeledContent {
            Button("編輯…") { PKEditJapaneseExcludedPhrases() }
          } label: {
            Text("日文排除詞")
            Text("選字時按 ⌦ 也會加入")
          }
        }
      }
      Section("資料位置") {
        LabeledContent {
          Button("顯示") { PKShowDataFolder() }
        } label: {
          Text("資料夾")
          Text("自訂詞、排除詞與選字紀錄存放處")
        }
      }
    case .stats:
      TypingStatsView()
    case .advanced:
      Section("日期") {
        Toggle(isOn: $juche) {
          Text("主體紀元")
          Text("今天、今年等日期也列出北韓紀年，如 主體115年")
        }
      }
    case .updates:
      Section {
        VStack(alignment: .leading, spacing: 10) {
          HStack(alignment: .center, spacing: 12) {
            VStack(alignment: .leading, spacing: 2) {
              switch update {
              case .checking:
                Text("正在檢查更新…").font(.headline)
                Text("目前版本 v\(currentVersion)").font(.caption).foregroundStyle(.secondary)
              case .current:
                Text("已是最新版本 v\(currentVersion)").font(.headline)
                Text("目前沒有可用的更新").font(.caption).foregroundStyle(.secondary)
              case .available(let version, _), .installable(let version, _):
                Text("有新版本可更新 v\(version)").font(.headline)
                Text("目前版本 v\(currentVersion) · \(isHomebrewCaskInstalled() ? "由 Homebrew 管理" : "直接安裝（pkg／zip）")")
                  .font(.caption).foregroundStyle(.secondary)
              case .installing(let fraction):
                Text(fraction < 1 ? "正在下載更新…" : "正在安裝並重啟輸入法…").font(.headline)
                Text(fraction < 1 ? "進度 \(Int(fraction * 100))%" : "驗證 SHA-256 並套用新版").font(.caption).foregroundStyle(.secondary)
              case .installFailed:
                Text("無法完成更新").font(.headline)
                Text("請重試，或前往下載頁手動安裝").font(.caption).foregroundStyle(.secondary)
              case .failed:
                Text("無法檢查更新").font(.headline)
                Text("無法連線至更新伺服器或達到查詢上限").font(.caption).foregroundStyle(.secondary)
              }
            }
            Spacer()
            switch update {
            case .checking:
              ProgressView().controlSize(.small)
            case .current:
              Button("檢查更新") { Task { await runUpdateCheck() } }
            case .available(let version, let page):
              Link("下載 \(version)", destination: page)
            case .installable(let version, let file):
              if isHomebrewCaskInstalled() {
                Button(copiedBrewCommand ? "已複製 brew 指令" : "複製 brew 指令") {
                  NSPasteboard.general.clearContents()
                  NSPasteboard.general.setString("brew upgrade --cask project-key", forType: .string)
                  copiedBrewCommand = true
                }
              }
              Button("更新到 \(version)") {
                update = .installing(0)
                Task { update = await installUpdate(file, progress: { update = .installing($0) }) ? .current : .installFailed }
              }
              .buttonStyle(.borderedProminent)
            case .installing:
              EmptyView()
            case .installFailed, .failed:
              Button("重試") { Task { await runUpdateCheck() } }
              Link("下載頁", destination: URL(string: "https://github.com/KoukeNeko/Project-Key/releases")!)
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
              Text("v\(newer.version) 新版有什麼").font(.subheadline.bold())
              ReleaseNotesBody(release: newer)
            }
          }
        }
      }
      Section("更新設定") {
        Toggle(isOn: $checkForUpdates) {
          Text("自動檢查更新")
          Text("每日在背景檢查新版本，有更新時於輸入法選單提示")
        }
        LabeledContent("選字模型") { ModelsState(updater: models) }
      }
      if !releases.isEmpty {
        Section("歷史更新紀錄") {
          ForEach(releases) { release in
            DisclosureGroup {
              ReleaseNotesBody(release: release)
                .padding(.top, 4)
            } label: {
              VStack(alignment: .leading, spacing: 2) {
                HStack(spacing: 6) {
                  Text("v\(release.version)").font(.body.monospaced().bold())
                  if release.version == currentVersion {
                    Text("目前版本").font(.caption2.bold())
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
    case .about:
      Section("專案資訊") {
        LabeledContent("版本", value: currentVersion)
        LabeledContent("歡迎視窗") {
          Button("開啟") { WelcomeWindow.show(models: models) }
        }
        LabeledContent("GitHub") {
          Link("KoukeNeko/Project-Key", destination: URL(string: "https://github.com/KoukeNeko/Project-Key")!)
        }
        LabeledContent("授權", value: "MIT")
        LabeledContent("引擎與詞庫") {
          Link("McBopomofo", destination: URL(string: "https://github.com/openvanilla/McBopomofo")!)
        }
      }
      if !Contributor.all.isEmpty {
        Section("貢獻者") {
          LazyVGrid(columns: [GridItem(.flexible()), GridItem(.flexible())], spacing: 12) {
            ForEach(Contributor.all) { person in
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
      Section("重設") {
        LabeledContent("恢復原廠設定") {
          if removeFailed {
            Text("無法刪除資料")
          } else {
            Button("恢復…") { restoring = true }
          }
        }
        .alert("恢復原廠設定？", isPresented: $restoring) {
          Button("恢復設定") { PKRestoreSettings() }
          Button("一併刪除資料", role: .destructive) {
            PKRestoreSettings()
            removeFailed = !PKRemoveUserWords()
            clearChoices()  // personal.txt, and the choices the input method holds in memory
            cleared = true
          }
          Button("取消", role: .cancel) {}
        } message: {
          Text("設定將改回預設值。「一併刪除資料」另刪除自訂詞、排除詞、選字紀錄與打字統計，無法復原；下載的選字模型保留。")
        }
      }
    }
  }
}

// Tracks Accessibility permissions and CGEventTap state of ProjectKey.app (both inside
// ProjectKey.app and when opened from the standalone Project Key 設定.app).
@MainActor
private final class TabPermissionState: ObservableObject {
  private static let settingsWindowIdentifier = "ProjectKeySettingsWindow"
  private static let promptCheckDelayNs: UInt64 = 250_000_000

  static var requiresManualOverrideAdd: Bool {
    let version = ProcessInfo.processInfo.operatingSystemVersion
    return version.majorVersion > 27 || (version.majorVersion == 27 && version.minorVersion >= 3)
  }

  var requiresManualOverrideAdd: Bool { Self.requiresManualOverrideAdd }

  @Published var accessibility = false
  @Published var tapActive = false
  @Published var inputMethodRunning = true
  @Published var known = false
  var isWindowVisible = true
  private var statusObserver: NSObjectProtocol?
  private var centerObservers: [NSObjectProtocol] = []
  private var requestTask: Task<Void, Never>?

  init() {
    statusObserver = DistributedNotificationCenter.default().addObserver(
      forName: .PKTabPermissionStatus,
      object: nil,
      queue: .main
    ) { [weak self] note in
      let info = note.userInfo
      let ax = (info?["accessibility"] as? NSNumber)?.boolValue ?? false
      let active = (info?["active"] as? NSNumber)?.boolValue ?? false
      Task { @MainActor [weak self] in
        guard let self else { return }
        self.accessibility = ax
        self.tapActive = active
        self.inputMethodRunning = true
        self.known = true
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
      accessibility = PKAccessibilityGranted()
      tapActive = PKTabEventTapActive()
      known = true
      return
    }
    if inputMethodRunning {
      PKQueryTabPermissions()
    } else {
      accessibility = false
      tapActive = false
      known = false
    }
  }

  // Requests system Accessibility permission and opens System Settings on macOS 27.3+,
  // where System & App Protection Override suppresses programmatic prompts.
  func requestAccess() {
    PKRequestTabPermissions()
    requestTask?.cancel()
    guard Self.requiresManualOverrideAdd else { return }
    requestTask = Task { @MainActor [weak self] in
      try? await Task.sleep(nanoseconds: Self.promptCheckDelayNs)
      guard !Task.isCancelled, let self else { return }
      self.refresh()
      // Give the async distributed-notification reply from the IME process time to arrive before opening Settings.
      try? await Task.sleep(nanoseconds: 300_000_000)
      guard !Task.isCancelled else { return }
      if !self.accessibility { PKOpenAccessibilitySettings() }
    }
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
    toolTip = TabPermissionState.requiresManualOverrideAdd
      ? "在系統設定按「+」開啟選檔視窗後，將此圖示拖進去即可定位"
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

private struct PermissionBadge: View {
  let granted: Bool
  let known: Bool
  let running: Bool

  var body: some View {
    if !known && !running {
      Text("請先切換至 Project Key").font(.caption).foregroundStyle(.secondary)
    } else if !known {
      Text("檢查中…").font(.caption).foregroundStyle(.secondary)
    } else if granted {
      Label("已授權", systemImage: "checkmark.circle.fill")
        .font(.caption)
        .foregroundStyle(.green)
    } else {
      Text("未授權").font(.caption).foregroundStyle(.orange)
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

private let currentVersion = PKInputMethodBundle()?.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? ""

private enum UpdateState {
  case checking, current, failed
  case available(String, URL)                  // only its page: the release has no macOS zip GitHub gives a SHA-256 for
  case installable(String, ModelsUpdater.File)  // its macOS zip
  case installing(Double)                       // the fraction downloaded; 1 while it is put in place
  case installFailed
}

// The newest GitHub release, which brew and scoop install from. A newer one is offered as an update.
// 主題色's or 切換提示色's swatches: (for 切換提示色, 跟隨主題色 and 白,) 跟隨系統, the presets
// (PanelMetrics.h's), and 自訂, which opens the color panel.
private struct ThemeColors: View {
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
    case Self.own: return String(format: "自訂 #%06X", custom)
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
          .help("自訂")
          .accessibilityLabel("自訂")
          .accessibilityAddTraits(choice == Self.own ? .isSelected : [])
        }
        Text(name).font(.caption).foregroundStyle(.secondary)
      }
    } label: {
      Text(title)
      if let detail { Text(detail) }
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
    .help(label)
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

private struct ChangelogSection: Decodable, Hashable {
  let title: String
  let items: [String]
}

private struct ChangelogRelease: Decodable, Identifiable {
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

private func loadBundledChangelog() -> [ChangelogRelease] {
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

private struct ReleaseDisclosureStyle: DisclosureGroupStyle {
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
        .contentShape(Rectangle())
      }
      .buttonStyle(.plain)
      .accessibilityValue(configuration.isExpanded ? "已展開" : "已收合")
      if configuration.isExpanded {
        configuration.content
      }
    }
  }
}

private struct ReleaseNotesBody: View {
  let release: ChangelogRelease

  var body: some View {
    VStack(alignment: .leading, spacing: 6) {
      ForEach(release.sections, id: \.self) { sec in
        if !sec.title.isEmpty {
          Text(sec.title).font(.caption.bold()).padding(.top, 2)
        }
        ForEach(sec.items, id: \.self) { item in
          HStack(alignment: .top, spacing: 5) {
            Text("•").foregroundStyle(.secondary)
            Text(item).font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
          }
        }
      }
      if let link = URL(string: release.url) {
        Link("在 GitHub 查看完整發行說明", destination: link).font(.caption).padding(.top, 2)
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
  let assets: [ModelsUpdater.File]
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

private func checkForUpdate() async -> (state: UpdateState, releases: [ChangelogRelease]) {
  let api = URL(string: "https://api.github.com/repos/KoukeNeko/Project-Key/releases?per_page=30")!
  guard let (data, response) = try? await URLSession.shared.data(for: requestWithUserAgent(api)),
        (response as? HTTPURLResponse)?.statusCode == 200,
        let entries = try? JSONDecoder().decode([GitHubReleaseEntry].self, from: data) else {
    return (.failed, [])
  }
  let appReleases = entries.filter { !$0.draft && !$0.prerelease && $0.tag_name.hasPrefix("v") && !$0.tag_name.contains("-") }
  guard let newest = appReleases.first else { return (.failed, []) }
  let latest = String(newest.tag_name.dropFirst())
  let history: [ChangelogRelease] = appReleases.compactMap { entry in
    let ver = String(entry.tag_name.dropFirst())
    let date = String((entry.published_at ?? "").prefix(10))
    return parseZhHantReleaseBody(entry.body ?? "", version: ver, date: date, url: entry.html_url.absoluteString)
  }
  guard latest.compare(currentVersion, options: .numeric) == .orderedDescending else { return (.current, history) }
  // Prefer the notarized user-domain pkg (installed without admin password); fall back to the macOS zip.
  if let pkg = newest.assets.first(where: { $0.name == "ProjectKey-\(latest)-macos.pkg" && $0.digest != nil }) {
    return (.installable(latest, pkg), history)
  }
  if let zip = newest.assets.first(where: { $0.name == "ProjectKey-\(latest)-macos.zip" && $0.digest != nil }) {
    return (.installable(latest, zip), history)
  }
  return (.available(latest, newest.html_url), history)
}

// Downloads the release's notarized macOS pkg (preferred) or macOS zip, checks its SHA-256,
// installs into the user's home domain (~/Library/Input Methods & ~/Applications, no admin password),
// registers it, and restarts the input method.
@MainActor
private func installUpdate(_ file: ModelsUpdater.File, progress: @escaping @MainActor (Double) -> Void) async -> Bool {
  let fileManager = FileManager.default
  guard let bundle = PKInputMethodBundle()?.bundleURL else { return false }
  do {
    // On the bundle's volume, so the new one moves into place rather than being copied.
    let work = try fileManager.url(for: .itemReplacementDirectory, in: .userDomainMask, appropriateFor: bundle, create: true)
    defer { try? fileManager.removeItem(at: work) }
    let archive = work.appendingPathComponent(file.name)
    let response = try await fetch(file.browser_download_url, to: archive) { received in
      progress(min(0.99, Double(received) / Double(max(file.size, 1))))
    }
    guard (response as? HTTPURLResponse)?.statusCode == 200,
          try await Task.detached(operation: { try sha256(of: archive) }).value == file.digest else {
      throw URLError(.badServerResponse)
    }
    progress(1)
    if file.name.hasSuffix(".pkg") {
      if let team = developerIDTeam {
        // pkgutil prints the chain it trusted, the leaf first: "1. Developer ID Installer: <name> (<team>)".
        let signature = try await run("/usr/sbin/pkgutil", ["--check-signature", archive.path])
        guard signature.contains("signed by a developer certificate issued by Apple"),
              signature.range(of: #"(?m)^\s*1\. Developer ID Installer: .*\(\#(team)\)$"#, options: .regularExpression) != nil else {
          throw CocoaError(.executableLoad)
        }
      }
      // package.sh builds a CurrentUserHomeDirectory pkg whose postinstall stops, registers, and reopens ProjectKey.app.
      try await run("/usr/sbin/installer", ["-pkg", archive.path, "-target", "CurrentUserHomeDirectory"])
      try? fileManager.removeItem(at: work)
      return true
    }
    let app = work.appendingPathComponent("ProjectKey.app")
    try await run("/usr/bin/ditto", ["-x", "-k", archive.path, work.path])
    // Verify the bundle's seal, and its signer, before stripping quarantine and replacing the installed app.
    let signer = developerIDTeam.map { ["-R=" + developerIDRequirement(team: $0)] } ?? []
    try await run("/usr/bin/codesign", ["--verify", "--deep", "--strict"] + signer + [app.path])
    // Ad-hoc signed and not notarized: Gatekeeper refuses it while quarantined (as the cask's postflight says).
    _ = try? await run("/usr/bin/xattr", ["-dr", "com.apple.quarantine", app.path])
    _ = try fileManager.replaceItemAt(bundle, withItemAt: app)
    updateSettingsApp(from: bundle, work: work)
    try await run(bundle.appendingPathComponent("Contents/MacOS/ProjectKey").path, ["--register"])
    try? fileManager.removeItem(at: work)
  } catch {
    return false
  }
  // Opened again once the old input method quits, as the cask's postflight opens it after installing.
  let reopen = Process()
  reopen.executableURL = URL(fileURLWithPath: "/bin/sh")
  reopen.arguments = ["-c", "sleep 1; /usr/bin/open -g \"$0\"", bundle.path]
  try? reopen.run()
  // The settings app: the input method quits as install.sh stops it, and this window stays.
  for app in NSRunningApplication.runningApplications(withBundleIdentifier: PKInputMethodBundleID) { app.terminate() }
  return true
}

// The settings app the input method carries (Contents/Helpers) in place of the one in ~/Applications,
// where the pkg and install.sh put it. The input method is already replaced, so a failure here is
// only logged: the old settings app still opens it.
private func updateSettingsApp(from bundle: URL, work: URL) {
  let fileManager = FileManager.default
  let helper = bundle.appendingPathComponent("Contents/Helpers/Project Key 設定.app", isDirectory: true)
  guard fileManager.fileExists(atPath: helper.path) else { return }
  let applications = fileManager.homeDirectoryForCurrentUser.appendingPathComponent("Applications", isDirectory: true)
  let settings = applications.appendingPathComponent(helper.lastPathComponent, isDirectory: true)
  let copy = work.appendingPathComponent(helper.lastPathComponent, isDirectory: true)
  do {
    try fileManager.copyItem(at: helper, to: copy)
    try fileManager.createDirectory(at: applications, withIntermediateDirectories: true)
    if fileManager.fileExists(atPath: settings.path) {
      _ = try fileManager.replaceItemAt(settings, withItemAt: copy)
    } else {
      try fileManager.moveItem(at: copy, to: settings)
    }
  } catch {
    NSLog("Project Key: cannot update %@: %@", settings.path, error.localizedDescription)
  }
}

// Code signed with a Developer ID Application certificate of `team`, as a code requirement.
private func developerIDRequirement(team: String) -> String {
  "anchor apple generic and certificate 1[field.1.2.840.113635.100.6.2.6] exists"
      + " and certificate leaf[field.1.2.840.113635.100.6.1.13] exists and certificate leaf[subject.OU] = \"\(team)\""
}

// The Developer ID team that signed this app. An update must be signed by it too, so a release
// someone else put in its place is not installed. nil for an ad-hoc or development build, which
// has no such team and updates on the SHA-256 alone.
private let developerIDTeam: String? = {
  var code: SecCode?
  var onDisk: SecStaticCode?
  var info: CFDictionary?
  guard SecCodeCopySelf([], &code) == errSecSuccess, let code,
        SecCodeCopyStaticCode(code, [], &onDisk) == errSecSuccess, let onDisk,
        SecCodeCopySigningInformation(onDisk, SecCSFlags(rawValue: kSecCSSigningInformation), &info) == errSecSuccess,
        let team = (info as NSDictionary?)?[kSecCodeInfoTeamIdentifier] as? String else { return nil }
  var requirement: SecRequirement?
  guard SecRequirementCreateWithString(developerIDRequirement(team: team) as CFString, [], &requirement) == errSecSuccess,
        let requirement, SecCodeCheckValidity(code, [], requirement) == errSecSuccess else { return nil }
  return team
}()

// Runs a program to its end and returns what it printed; throws when it fails.
@discardableResult
private func run(_ program: String, _ arguments: [String]) async throws -> String {
  try await Task.detached {
    let process = Process()
    let output = Pipe()
    process.executableURL = URL(fileURLWithPath: program)
    process.arguments = arguments
    process.standardOutput = output
    try process.run()
    let printed = output.fileHandleForReading.readDataToEndOfFile()  // before waiting: a full pipe would block the program
    process.waitUntilExit()
    guard process.terminationStatus == 0 else { throw CocoaError(.executableLoad) }
    return String(decoding: printed, as: UTF8.self)
  }.value
}

// Models (tools/bigram-trainer) newer than the ones in use, from the GitHub releases
// fetch-models.sh publishes as models-YYYY-MM-DD, downloaded when the user asks or by the welcome
// window; the advanced model (core/engine/AdvancedModel.h) from advanced-YYYY-MM-DD releases and the
// speech model (core/engine/speech/SpeechModel.h) from speech-YYYY-MM-DD ones, which can also be removed.
// GitHub gives each file's SHA-256. One of each for all settings and welcome windows, so a download
// outlives the window.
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
    case current, available(Release), downloading(Double), checkFailed, failed
  }

  // speech: in its folder, SpeechFolder's (core/engine/controller/Controller.h), from <folder>-YYYY-MM-DD releases.
  enum Kind: Equatable { case models, speech(String) }

  private static var shared: ModelsUpdater?
  private static var sharedSpeech: [String: ModelsUpdater] = [:]

  static func shared(for models: PKModels) -> ModelsUpdater {
    if let shared { return shared }
    let made = ModelsUpdater(models: models)
    shared = made
    return made
  }
  static func speech(_ folder: String, for models: PKModels) -> ModelsUpdater {
    if let made = sharedSpeech[folder] { return made }
    let made = ModelsUpdater(models: models, kind: .speech(folder))
    sharedSpeech[folder] = made
    return made
  }
  @Published private(set) var state = State.current
  private let models: PKModels
  private let kind: Kind

  init(models: PKModels, kind: Kind = .models) {
    self.models = models
    self.kind = kind
  }

  private var prefix: String {
    switch kind {
    case .models: "models-"
    case .speech(let folder): folder + "-"
    }
  }
  private var required: [String] {
    switch kind {
    case .models: ["data.txt", "bigram.bin", "chars.bin"]
    case .speech: ["speech.gguf", "speech-encoder.gguf"]
    }
  }
  private var version: String {
    switch kind {
    case .models: models.version
    case .speech(let folder): models.speechVersion(in: folder)
    }
  }
  private var downloads: URL {
    switch kind {
    case .models: models.downloads
    case .speech(let folder): models.speechDownloads(in: folder)
    }
  }
  // The advanced and speech models' rows are shown only where the input method can run what they download.
  var supported: Bool { kind == .models || models.advancedSupported }
  var removable: Bool {
    if case .downloading(_) = state { return false }
    return kind != .models && (!version.isEmpty || incomplete)
  }

  var incomplete: Bool {
    guard kind != .models, let entries = try? FileManager.default.contentsOfDirectory(atPath: downloads.path) else { return false }
    return entries.contains { $0.range(of: #"^\d{4}-\d{2}-\d{2}\.partial$"#, options: .regularExpression) != nil }
  }

  // What the row says while nothing newer is offered.
  var installed: String {
    if kind != .models {
      if !version.isEmpty { return "已下載 " + version }
      return incomplete ? "下載未完成" : "未下載"
    }
    return models.loaded ? (models.version.isEmpty ? "已安裝" : models.version) : "未安裝"
  }

  func check() async {
    switch state {
    case .current, .failed, .checkFailed: break
    case .available, .downloading: return
    }
    struct GitHubRelease: Decodable {
      let tag_name: String
      let draft: Bool
      let assets: [File]
    }
    let api = URL(string: "https://api.github.com/repos/KoukeNeko/Project-Key/releases?per_page=30")!
    guard let (data, response) = try? await URLSession.shared.data(for: requestWithUserAgent(api)),
          (response as? HTTPURLResponse)?.statusCode == 200,
          let releases = try? JSONDecoder().decode([GitHubRelease].self, from: data) else {
      if kind != .models && version.isEmpty { state = .checkFailed }
      return
    }
    // The metadata is fetched: the date and file names become paths, so they must stay inside the folder.
    func isSafe(_ file: File) -> Bool {
      !file.name.contains("/") && !file.name.contains("..") && file.browser_download_url.scheme == "https"
    }
    let complete = releases.filter { release in
      release.tag_name.hasPrefix(prefix) && !release.draft
          && String(release.tag_name.dropFirst(prefix.count)).range(of: #"^\d{4}-\d{2}-\d{2}$"#, options: .regularExpression) != nil
          && (required + Self.signing).allSatisfy { name in release.assets.contains { $0.name == name && $0.digest != nil && isSafe($0) } }
    }
    guard let newest = complete.max(by: { $0.tag_name < $1.tag_name }) else {
      if kind != .models && version.isEmpty { state = .checkFailed }
      return
    }
    let date = String(newest.tag_name.dropFirst(prefix.count))
    let verifiedFiles = newest.assets.filter { $0.digest != nil && isSafe($0) }
    state = date > version ? .available(Release(date: date, files: verifiedFiles)) : .current
  }

  // A release is taken only with SHA256SUMS, each of its other files' SHA-256, and SHA256SUMS.sig, the
  // models key's signature (ECDSA P-256, SHA-256) over the tag's line and SHA256SUMS, as
  // tools/sign-models.sh writes them: GitHub's digests say what GitHub serves, not who put it there.
  // The key's public half, X.509 in base64, as in Rows.h and MainWindow.xaml.cs.
  private static let modelsKey =
      "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEH8FghTaUHxtEnw3GrD09VWO4NqosGp0WpElXpnPLyxsv0CQYpOhfJGfLLSli8h2EvgW1hOXW/NXbFRT0qoH8zQ=="
  private static let signing = ["SHA256SUMS", "SHA256SUMS.sig"]

  // Whether the files downloaded into folder are a release the models key signed: the signature holds,
  // and SHA256SUMS gives every other file the SHA-256 its download was checked against.
  private func isSigned(_ release: Release, in folder: URL) throws -> Bool {
    let sums = try Data(contentsOf: folder.appendingPathComponent("SHA256SUMS"))
    let signature = try P256.Signing.ECDSASignature(derRepresentation: Data(contentsOf: folder.appendingPathComponent("SHA256SUMS.sig")))
    let key = try P256.Signing.PublicKey(derRepresentation: Data(base64Encoded: Self.modelsKey) ?? Data())
    guard key.isValidSignature(signature, for: Data((prefix + release.date + "\n").utf8) + sums) else { return false }
    var listed: [String: String] = [:]  // a file's name to its sha256:<hex>
    for line in String(decoding: sums, as: UTF8.self).split(separator: "\n") {
      let parts = line.components(separatedBy: "  ")
      if parts.count == 2 { listed[parts[1]] = "sha256:" + parts[0] }
    }
    return release.files.allSatisfy { file in
      Self.signing.contains(file.name) || (file.digest != nil && listed[file.name] == file.digest)
    }
  }

  // After another speech model is chosen (PKSpeechModelKey): the input method loads that one.
  func reloadChosen() { models.reloadAdvanced() }

  private func lockDownloads() -> Int32 {
    do {
      try FileManager.default.createDirectory(at: downloads.deletingLastPathComponent(), withIntermediateDirectories: true)
    } catch { return -1 }
    return Darwin.open(downloads.path + ".lock", O_CREAT | O_RDWR | O_CLOEXEC | O_EXLOCK | O_NONBLOCK, 0o600)
  }

  // Removes every advanced or speech model downloaded and has the input method drop it, then offers the
  // newest again; false when one could not be removed.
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
          done += file.size
        }
        guard try isSigned(release, in: partial) else { throw URLError(.badServerResponse) }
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
        if kind != .models {
          models.reloadAdvanced()  // it loads in the background; a file it cannot load leaves the walk's choices
          state = .current
        } else {
          state = models.reload() ? .current : .failed
        }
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
  @ObservedObject var updater: ModelsUpdater
  var current: String? = nil

  var body: some View {
    switch updater.state {
    case .current: Text(current ?? updater.installed)
    case .available(let release):
      Button("\(updater.incomplete ? "重新下載" : "下載") \(release.date)（\(release.megabytes) MB）") { updater.download(release) }
    case .downloading(let fraction): Text("下載中 \(Int(fraction * 100))%")
    case .checkFailed:
      Text(updater.installed)
      Text("檢查失敗")
      Button("重試") { Task { await updater.check() } }
    case .failed:
      Text("下載失敗")
      Button("重試") { Task { await updater.check() } }
    }
  }
}

// A speech model's row: its version or a download, and 移除 once one is downloaded.
struct SpeechModelRow: View {
  @ObservedObject var updater: ModelsUpdater
  let title: String, detail: String, removeTitle: String
  @State private var removing = false
  @State private var removeFailed = false

  var body: some View {
    LabeledContent {
      HStack {
        ModelsState(updater: updater, current: removeFailed ? "無法移除" : nil)
        if updater.removable { Button("移除") { removing = true } }
      }
    } label: {
      Text(title)
      Text(detail)
    }
    .alert(removeTitle, isPresented: $removing) {
      Button("移除", role: .destructive) { Task { removeFailed = !(await updater.remove()) } }
      Button("取消", role: .cancel) {}
    } message: {
      Text("將刪除此模型的所有版本與未完成的下載。重新下載後即可再次使用。")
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

private func formatKeyName(_ keyCode: Int, shiftHeld: Bool = false) -> String {
  if let modifier = findModifier(keyCode) { return modifier.label }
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
  default:
    return ansiKeyLabel(keyCode) ?? "Key \(keyCode)"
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
  Int(kVK_ANSI_Grave), Int(kVK_ANSI_Minus), Int(kVK_ANSI_Equal),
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
  if !allowLoneModifier && relevant == .shift && shiftSymbolKeyCodes.contains(keyCode) { return true }
  return false
}

private struct HotkeyRecorderRow: View {
  let id: String
  let title: String
  var detail: String? = nil
  @Binding var keyCode: Int
  @Binding var modifiers: Int
  let allowLoneModifier: Bool
  @Binding var activeRecorder: String?
  var labelColor: Color = .primary

  @State private var monitor: Any?
  @State private var promptText = "請按壓組合鍵"
  @State private var heldModifierKeyCodes: Set<Int> = []
  @State private var pendingLoneModifier: Int?

  private var isRecording: Bool { activeRecorder == id }

  var body: some View {
    LabeledContent {
      Button {
        if isRecording { stopRecording() } else { startRecording() }
      } label: {
        Text(isRecording ? promptText : formatHotkey(keyCode: keyCode, modifiers: modifiers))
          .frame(minWidth: 120)
      }
      .tint(isRecording ? .accentColor : nil)
    } label: {
      Text(title).foregroundStyle(labelColor)
      if let detail { Text(detail) }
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
    heldModifierKeyCodes.removeAll()
    pendingLoneModifier = nil
    promptText = "請按壓組合鍵"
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
    if let monitor {
      NSEvent.removeMonitor(monitor)
      self.monitor = nil
    }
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
          promptText = mods.isEmpty ? "請按壓組合鍵" : formatModifiersPrefix(mods) + "…"
        }
      } else {
        heldModifierKeyCodes.remove(code)
        if allowLoneModifier && pendingLoneModifier == code && heldModifierKeyCodes.isEmpty {
          keyCode = code
          modifiers = 0
          stopRecording()
        } else {
          pendingLoneModifier = nil
          promptText = mods.isEmpty ? "請按壓組合鍵" : formatModifiersPrefix(mods) + "…"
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
  @MainActor @objc static func makeView(clearChoices: @escaping () -> Void, models: PKModels) -> NSView {
    let updater = ModelsUpdater.shared(for: models)
    let view = NSHostingView(rootView: SettingsForm(models: updater, blackBear: ModelsUpdater.speech("blackbear", for: models),
                                                    qwen: ModelsUpdater.speech("speech", for: models),
                                                    clearChoices: clearChoices).defaultAppStorage(PKDefaults()))
    // The window takes its toolbar and title from the split view, as a SwiftUI window would.
    if #available(macOS 14, *) { view.sceneBridgingOptions = [.toolbars, .title] }
    return view
  }
}
