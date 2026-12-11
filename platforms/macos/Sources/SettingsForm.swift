// The settings content: a grouped form for each page, as in System Settings.
import AppKit
import CryptoKit
import SwiftUI

struct SettingsForm: View {
  @AppStorage(PKOmitTonesKey) private var omitTones = false
  @AppStorage(PKAbbreviatedKey) private var abbreviated = false
  @AppStorage(PKFuzzySoundsKey) private var fuzzySounds = false
  @AppStorage(PKEmojiListKey) private var emojiList = false
  @AppStorage(PKAssociatedPhrasesKey) private var associatedPhrases = false
  @AppStorage(PKKeypadPicksKey) private var keypadPicks = true
  @AppStorage(PKWheelScrollKey) private var wheelScroll = true
  @AppStorage(PKSpaceActionKey) private var spaceAction = 0
  @AppStorage(PKReturnActionKey) private var returnAction = 0
  @AppStorage(PKRememberChoicesKey) private var rememberChoices = true
  @AppStorage(PKEnglishModeKey) private var englishMode = true
  @AppStorage(PKShiftToggleKey) private var shiftToggle = true
  @AppStorage(PKFullWidthToggleKey) private var fullWidthToggle = true
  @AppStorage(PKModePerAppKey) private var modePerApp = false
  @AppStorage(PKCapsLockToggleKey) private var capsLockToggle = false
  @AppStorage(PKJapaneseKey) private var japanese = 0
  @AppStorage(PKEnglishToZhuyinKey) private var englishToZhuyin = true
  @AppStorage(PKZhuyinToEnglishKey) private var zhuyinToEnglish = true
  @AppStorage(PKTabInterceptKey) private var tabIntercept = false
  @AppStorage(PKDictationKey) private var dictation = false
  @AppStorage(PKSpeechModelKey) private var speechModel = 0
  @AppStorage(PKSimplifiedKey) private var simplified = false
  @AppStorage(PKSimplifiedToggleKey) private var simplifiedToggle = false
  @AppStorage(PKCheckForUpdatesKey) private var checkForUpdates = true
  @AppStorage(PKAppearanceKey) private var appearance = 3
  @AppStorage(PKProofPreviewKey) private var proofPreview = 1
  @AppStorage(PKChoosingProofKey) private var choosingProof = 1
  @AppStorage(PKInputWindowKey) private var inputWindow = false
  @AppStorage(PKCandidatePositionKey) private var candidatePosition = 1
  @AppStorage(PKNextDoubtfulKey) private var nextDoubtful = true
  @AppStorage(PKGridColumnsKey) private var gridColumns = 0
  @AppStorage(PKRowWidthKey) private var rowWidth = 0
  @AppStorage(PKVerticalKey) private var vertical = 0
  @AppStorage(PKCandidateSizeKey) private var candidateSize = 0
  @AppStorage(PKKeyboardLayoutKey) private var keyboardLayout = 0
  @AppStorage(PKSimplifiedKeyboardLayoutKey) private var simplifiedKeyboardLayout = -1
  @State private var cleared = false
  @State private var restoring = false
  @State private var removeFailed = false
  @State private var update = UpdateState.checking
  @StateObject private var tabPermissions = TabPermissionState()
  @ObservedObject var models: ModelsUpdater
  // The speech models PKSpeechModelKey chooses between, in its order.
  @ObservedObject var blackBear: ModelsUpdater
  @ObservedObject var qwen: ModelsUpdater
  let clearChoices: () -> Void

  // The pages, listed in a sidebar as on the other platforms; 語音輸入 only where it is supported.
  private enum Page: String, CaseIterable {
    case method = "輸入方式", mode = "中英與全形", typing = "打字", voice = "語音輸入"
    case window = "候選視窗", choose = "選字", words = "詞庫"
    case about = "關於"
    static let runs: [[Page]] = [[.method, .mode, .typing, .voice], [.window, .choose, .words], [.about]]

    var symbol: String {
      switch self {
      case .method: "keyboard.fill"
      case .mode: "globe"
      case .typing: "wand.and.stars"
      case .voice: "mic.fill"
      case .window: "rectangle.split.3x1.fill"
      case .choose: "checklist"
      case .words: "books.vertical.fill"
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
  private var englishLabel: Color { englishMode ? .primary : Color(nsColor: .disabledControlTextColor) }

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
    .task { update = await checkForUpdate() }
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
        inputMethodRows($keyboardLayout)
      }
      // A Form's label keeps its color when disabled; these grey like their controls.
      Section("簡體中文") {
        Toggle(isOn: $simplified) {
          Text("啟用繁簡輸出切換")
          Text("開啟後預設輸出簡體，可用選單或快捷鍵切回繁體")
        }
        inputMethodRows($simplifiedKeyboardLayout, label: simplifiedLabel, sameAsTraditional: true)
          .disabled(!simplified)
        Toggle(isOn: $simplifiedToggle) {
          Text("⌃⇧F 切換繁簡").foregroundStyle(simplifiedLabel)
        }
        .disabled(!simplified)
      }
    case .mode:
      Section("英文模式") {
        Toggle(isOn: $englishMode) {
          Text("啟用")
          Text("關閉時只打中文（Beta）")
        }
        Toggle(isOn: $capsLockToggle) {
          Text("⇪ 切換中英").foregroundStyle(englishLabel)
          Text("在英文和上次的中文或日文間切換，開啟時大寫用 ⇧")
        }
        .disabled(!englishMode)
        Toggle(isOn: $shiftToggle) {
          Text("單按 ⇧ 切換中英").foregroundStyle(englishLabel)
          Text("打字後按一下回到上一個模式，連按輪流切換")
        }
        .disabled(!englishMode)
      }
      Section {
        Toggle(isOn: $fullWidthToggle) {
          Text("⇧ Space 切換全形")
          Text("全形時英數與符號打成全形")
        }
        Toggle(isOn: $modePerApp) {
          Text("各 App 分開記住中英與全形")
          Text("切回 App 時恢復它上次的狀態")
        }
        Picker(selection: $japanese) {
          Text("關閉").tag(0)
          Text("羅馬字（shi：し）").tag(1)
          Text("注音（ㄒㄧ：し）").tag(2)
        } label: {
          Text("日文輸入（Beta）")
          Text("多一個「あ」模式：打羅馬字或注音成假名與漢字，打錯中、日模式時按 ⇥ 轉換。沒開單按 ⇧ 時，⇪ 依序切換中、英、日")
        }
      }
      Section("⇥ 轉換") {
        Toggle(isOn: $englishToZhuyin) {
          Text("英文轉注音").foregroundStyle(englishLabel)
          Text("英文模式打的 ji3 按 ⇥ 成「我」，開日文時 kitte 成「切手」")
        }
        .disabled(!englishMode)
        Toggle(isOn: $zhuyinToEnglish) {
          Text("注音轉英文")
          Text("中文或日文（羅馬字）模式打的 hello 按 ⇥ 成英文")
        }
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
    case .typing:
      Section {
        Toggle(isOn: $omitTones) {
          Text("省略聲調")
          Text("ㄕㄉㄜ 直接成「是的」")
        }
        Toggle(isOn: $abbreviated) {
          Text("簡拼")
          Text("ㄨㄇ 成「我們」")
        }
        Toggle(isOn: $fuzzySounds) {
          Text("近似音")
          Text("ㄓ/ㄗ、ㄣ/ㄥ 等的字也列出")
        }
        Toggle(isOn: $emojiList) {
          Text("表情符號表")
          Text("按 ~ 開啟；關閉時直接打出～")
        }
      }
    case .voice:
      Section {
        Toggle(isOn: $dictation) {
          Text("語音輸入（Beta）")
          Text("按住右 ⌥ 說話，放開後輸入；連按兩下則持續錄音")
        }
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
      Section {
        Picker(selection: $candidatePosition) {
          Text("游標後（Windows）").tag(0)
          Text("游標前（macOS）").tag(1)
        } label: {
          Text("位置")
          Text("開啟候選時選游標後或游標前的詞")
        }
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
        ThemeColors(title: "切換提示色", detail: "切換中英或全形時的浮動提示顏色", choiceKey: PKBadgeColorKey, customKey: PKCustomBadgeColorKey, badge: true)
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
        Picker("選字時", selection: $choosingProof) {
          Text("永遠").tag(0)
          Text("有可疑字時").tag(1)
          Text("關閉").tag(2)
        }
        Toggle(isOn: $inputWindow) {
          Text("獨立輸入視窗")
          Text("整句只顯示在候選視窗，App 內先放一個空白")
        }
      }
    case .choose:
      Section {
        Toggle(isOn: $nextDoubtful) {
          Text("選完跳到下一個可疑處")
          Text("選字後移到下一個可能選錯的字")
        }
        Toggle(isOn: $associatedPhrases) {
          Text("聯想詞")
          Text("送出後列出常接的詞，⇧ 加數字選取")
        }
        Toggle(isOn: $keypadPicks) {
          Text("數字鍵盤選字")
          Text("打字時用數字鍵盤選候選列的字")
        }
        Toggle(isOn: $wheelScroll) {
          Text("滾輪捲動候選列")
          Text("在候選視窗上捲動時逐列移動")
        }
        Picker(selection: $spaceAction) {
          Text("選字").tag(0)
          Text("輸入空白").tag(1)
          Text("送出整句").tag(2)
          Text("無動作").tag(3)
        } label: {
          Text("空白鍵")
          Text("組字時按空白鍵的動作；注音還沒打完時一律當作一聲，選「無動作」時按 ↓ 選字")
        }
        Picker(selection: $returnAction) {
          Text("原樣送出").tag(0)
          Text("送出整句").tag(1)
        } label: {
          Text("Enter 鍵")
          Text("組字時按 Enter 的動作；送出整句會把沒加聲調的音節也換成字")
        }
      }
    case .words:
      Section {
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
      Section {
        LabeledContent {
          Button("編輯…") { PKEditUserPhrases() }
        } label: {
          Text("自訂詞")
          Text("每行一個詞和注音或拼音，如 小鍵 ㄒㄧㄠˇ-ㄐㄧㄢˋ")
        }
        LabeledContent {
          Button("編輯…") { PKEditExcludedPhrases() }
        } label: {
          Text("排除詞")
          Text("選字時按 ⌦ 也會加入")
        }
        LabeledContent {
          Button("顯示") { PKShowDataFolder() }
        } label: {
          Text("資料夾")
          Text("自訂詞、排除詞與選字紀錄存放處")
        }
      }
    case .about:
      Section {
        LabeledContent("版本", value: currentVersion)
        LabeledContent("更新") {
          switch update {
          case .checking: Text("檢查中…")
          case .current: Text("已是最新版本")
          case .available(let version, let page): Link("下載 \(version)", destination: page)
          case .installable(let version, let file):
            Button("更新到 \(version)") {
              update = .installing(0)
              Task { update = await installUpdate(file, progress: { update = .installing($0) }) ? .current : .installFailed }
            }
          case .installing(let fraction): Text(fraction < 1 ? "下載中 \(Int(fraction * 100))%" : "安裝中…")
          case .installFailed: Text("無法更新")
          case .failed: Text("無法檢查")
          }
        }
        Toggle("自動檢查更新", isOn: $checkForUpdates)
        LabeledContent("選字模型") { ModelsState(updater: models) }
        LabeledContent("歡迎視窗") {
          Button("開啟") { WelcomeWindow.show(models: models) }
        }
        LabeledContent("授權", value: "MIT")
        LabeledContent("引擎與詞庫") {
          Link("McBopomofo", destination: URL(string: "https://github.com/openvanilla/McBopomofo")!)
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
          Text("設定將改回預設值。「一併刪除資料」另刪除自訂詞、排除詞與選字紀錄，無法復原；下載的選字模型保留。")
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

private func checkForUpdate() async -> UpdateState {
  struct Release: Decodable {
    let tag_name: String
    let html_url: URL
    let assets: [ModelsUpdater.File]
  }
  let api = URL(string: "https://api.github.com/repos/KoukeNeko/Project-Key/releases/latest")!
  guard let (data, response) = try? await URLSession.shared.data(from: api),
        (response as? HTTPURLResponse)?.statusCode == 200,
        let release = try? JSONDecoder().decode(Release.self, from: data) else {
    return .failed
  }
  let latest = release.tag_name.hasPrefix("v") ? String(release.tag_name.dropFirst()) : release.tag_name
  guard latest.compare(currentVersion, options: .numeric) == .orderedDescending else { return .current }
  if let zip = release.assets.first(where: { $0.name == "ProjectKey-\(latest)-macos.zip" && $0.digest != nil }) {
    return .installable(latest, zip)
  }
  return .available(latest, release.html_url)
}

// Downloads the release's macOS zip, checks it against GitHub's SHA-256, puts its ProjectKey.app in
// place of the installed one, as the Homebrew cask installs it, and registers it. Then the running
// input method quits and the new one opens; false when it could not be updated, and nothing was replaced.
// shortcut: written without a Mac to run it on; check it on one before relying on it.
@MainActor
private func installUpdate(_ zip: ModelsUpdater.File, progress: @escaping @MainActor (Double) -> Void) async -> Bool {
  let fileManager = FileManager.default
  guard let bundle = PKInputMethodBundle()?.bundleURL else { return false }
  do {
    // On the bundle's volume, so the new one moves into place rather than being copied.
    let work = try fileManager.url(for: .itemReplacementDirectory, in: .userDomainMask, appropriateFor: bundle, create: true)
    defer { try? fileManager.removeItem(at: work) }
    let archive = work.appendingPathComponent(zip.name)
    let response = try await fetch(zip.browser_download_url, to: archive) { received in
      progress(min(0.99, Double(received) / Double(max(zip.size, 1))))
    }
    guard (response as? HTTPURLResponse)?.statusCode == 200,
          try await Task.detached(operation: { try sha256(of: archive) }).value == zip.digest else {
      throw URLError(.badServerResponse)
    }
    progress(1)
    let app = work.appendingPathComponent("ProjectKey.app")
    try await run("/usr/bin/ditto", ["-x", "-k", archive.path, work.path])
    // Ad-hoc signed and not notarized: Gatekeeper refuses it while quarantined (as the cask's postflight says).
    try? await run("/usr/bin/xattr", ["-dr", "com.apple.quarantine", app.path])
    _ = try fileManager.replaceItemAt(bundle, withItemAt: app)
    updateSettingsApp(from: bundle, work: work)
    try await run(bundle.appendingPathComponent("Contents/MacOS/ProjectKey").path, ["--register"])
    try? fileManager.removeItem(at: work)  // exit(0) below does not run the defer
  } catch {
    return false
  }
  // Opened again once this process has quit, as the cask's postflight opens it after installing.
  let reopen = Process()
  reopen.executableURL = URL(fileURLWithPath: "/bin/sh")
  reopen.arguments = ["-c", "sleep 1; /usr/bin/open -g \"$0\"", bundle.path]
  try? reopen.run()
  if Bundle.main.bundleURL == bundle { exit(0) }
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

// Runs a program to its end; throws when it fails.
private func run(_ program: String, _ arguments: [String]) async throws {
  try await Task.detached {
    let process = Process()
    process.executableURL = URL(fileURLWithPath: program)
    process.arguments = arguments
    try process.run()
    process.waitUntilExit()
    guard process.terminationStatus == 0 else { throw CocoaError(.executableLoad) }
  }.value
}

// Models (tools/bigram-trainer) newer than the ones in use, from the GitHub releases
// fetch-models.sh publishes as models-YYYY-MM-DD, downloaded when the user asks or by the welcome
// window; the advanced model (core/engine/AdvancedModel.h) from advanced-YYYY-MM-DD releases and the
// speech model (core/engine/SpeechModel.h) from speech-YYYY-MM-DD ones, which can also be removed.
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
    case current, available(Release), downloading(Double), failed
  }

  // speech: in its folder, SpeechFolder's (core/engine/Controller.h), from <folder>-YYYY-MM-DD releases.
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
    return kind != .models && !version.isEmpty
  }

  // What the row says while nothing newer is offered.
  var installed: String {
    if kind != .models { return version.isEmpty ? "未安裝" : version }
    return models.loaded ? (models.version.isEmpty ? "已安裝" : models.version) : "未安裝"
  }

  func check() async {
    switch state {
    case .current, .failed: break
    case .available, .downloading: return
    }
    struct GitHubRelease: Decodable {
      let tag_name: String
      let draft: Bool
      let assets: [File]
    }
    let api = URL(string: "https://api.github.com/repos/KoukeNeko/Project-Key/releases?per_page=30")!
    guard let (data, response) = try? await URLSession.shared.data(from: api),
          (response as? HTTPURLResponse)?.statusCode == 200,
          let releases = try? JSONDecoder().decode([GitHubRelease].self, from: data) else {
      return  // the 更新 row already says when GitHub cannot be reached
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
    guard let newest = complete.max(by: { $0.tag_name < $1.tag_name }) else { return }
    let date = String(newest.tag_name.dropFirst(prefix.count))
    state = date > version ? .available(Release(date: date, files: newest.assets.filter(isSafe))) : .current
  }

  // After another speech model is chosen (PKSpeechModelKey): the input method loads that one.
  func reloadChosen() { models.reloadAdvanced() }

  // Removes every advanced or speech model downloaded and has the input method drop it, then offers the
  // newest again; false when one could not be removed.
  func remove() async -> Bool {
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
      let partial = downloads.appendingPathComponent(release.date + ".partial", isDirectory: true)
      do {
        for left in (try? fileManager.contentsOfDirectory(at: downloads, includingPropertiesForKeys: nil)) ?? []
        where left.pathExtension == "partial" {
          try fileManager.removeItem(at: left)  // a download cut short
        }
        try fileManager.createDirectory(at: partial, withIntermediateDirectories: true)
        let total = Double(max(release.files.reduce(0) { $0 + $1.size }, 1))  // a file without a size must not divide by zero
        var done: Int64 = 0
        for file in release.files {
          let target = partial.appendingPathComponent(file.name)
          let base = done
          let response = try await fetch(file.browser_download_url, to: target) { received in
            self.state = .downloading(Double(base + received) / total)
          }
          guard (response as? HTTPURLResponse)?.statusCode == 200,
                try await Task.detached(operation: { try sha256(of: target) }).value == file.digest else {
            throw URLError(.badServerResponse)
          }
          done += file.size
        }
        // Written last: a folder with it is complete (core/engine/Models.h).
        try Data((release.date + "\n").utf8).write(to: partial.appendingPathComponent("models-version.txt"))
        let target = downloads.appendingPathComponent(release.date, isDirectory: true)
        try? fileManager.removeItem(at: target)
        try fileManager.moveItem(at: partial, to: target)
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
    case .available(let release): Button("下載 \(release.date)（\(release.megabytes) MB）") { updater.download(release) }
    case .downloading(let fraction): Text("下載中 \(Int(fraction * 100))%")
    case .failed: Text("無法下載")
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
      Text("選用它時，按住右 ⌥ 不再錄音輸入。")
    }
  }
}

// Downloads url into target, reporting the bytes received so far every quarter second.
private func fetch(_ url: URL, to target: URL, received: @escaping @MainActor (Int64) -> Void) async throws -> URLResponse {
  final class Download: @unchecked Sendable {
    var task: URLSessionDownloadTask?
  }
  let download = Download()
  let poll = Task { @MainActor in
    while !Task.isCancelled {
      if let task = download.task { received(task.countOfBytesReceived) }
      try? await Task.sleep(nanoseconds: 250_000_000)
    }
  }
  defer { poll.cancel() }
  return try await withCheckedThrowingContinuation { continuation in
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
    download.task = task
    task.resume()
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
