// The host app: how to turn the keyboard on, its settings, and a field to try it in.
import SwiftUI

@main
struct ProjectKeyApp: App {
  // KeepKeyboardLayout (core/engine/controller/Environment.h), which a keyboard without full access cannot save.
  init() {
    if sharedDefaults?.integer(forKey: "KeyboardLayout") == 23 { sharedDefaults?.set(18, forKey: "KeyboardLayout") }
  }

  var body: some Scene {
    WindowGroup { ContentView() }
  }
}

// The app group the keyboard reads its settings from, as the keyboard's Info.plist names it.
private let sharedDefaults: UserDefaults? = {
  guard let keyboard = Bundle.main.builtInPlugInsURL?.appendingPathComponent("Keyboard.appex"),
    let group = Bundle(url: keyboard)?.object(forInfoDictionaryKey: "PKAppGroup") as? String
  else { return nil }
  return UserDefaults(suiteName: group)
}()

struct ContentView: View {
  @State private var text = ""
  @State private var cleared = false
  // The names and defaults of the engine's settings (core/engine/common/Settings.cpp, Settings::Name and
  // DefaultValue), except 簡拼, on by default here as the keyboard has it.
  // Setting::kKeyboardLayout: 大千, which the Zhuyin keys are, or a romanization, 5 on in Romanization's order.
  @AppStorage("KeyboardLayout", store: sharedDefaults) private var keyboardLayout = 0
  @AppStorage("OmitTones", store: sharedDefaults) private var omitTones = false
  @AppStorage("Abbreviated", store: sharedDefaults) private var abbreviated = true
  @AppStorage("FuzzySounds", store: sharedDefaults) private var fuzzySounds = false
  @AppStorage("MixedInput", store: sharedDefaults) private var mixedInput = true
  @AppStorage("CjkSpacing", store: sharedDefaults) private var cjkSpacing = false
  @AppStorage("ZhuyinReconversion", store: sharedDefaults) private var zhuyinReconversion = false
  @AppStorage("RememberChoices", store: sharedDefaults) private var rememberChoices = true
  @AppStorage("JapanesePrivate", store: sharedDefaults) private var japanesePrivate = false
  @AppStorage("JapaneseTraditional", store: sharedDefaults) private var japaneseTraditional = false
  @AppStorage("Japanese", store: sharedDefaults) private var japanese = 0  // Setting::kJapanese: 1 romaji, 2 Zhuyin
  @AppStorage("IOS18Style", store: sharedDefaults) private var ios18Style = false  // the keyboard's kIOS18StyleKey
  @AppStorage("Haptics", store: sharedDefaults) private var haptics = 1  // kHapticsKey: 0 off, 1 light, 2 medium, 3 heavy
  @AppStorage("CharacterPreview", store: sharedDefaults) private var characterPreview = true  // kCharacterPreviewKey
  @AppStorage("GlideTyping", store: sharedDefaults) private var glideTyping = true  // kGlideTypingKey
  // One item a line, with the keyboard's default (kCustomSymbolsKey).
  @AppStorage("CustomSymbols", store: sharedDefaults) private var customSymbols =
    "(´・ω・`)\n(╯°□°)╯︵ ┻━┻\n¯\\_(ツ)_/¯\n(｡•̀ᴗ-)✧\nಠ_ಠ"

  // 輸入方式 and the 方案 under it, which make up Setting::kKeyboardLayout (#12): a method's layouts
  // are the values from its first on.
  private struct InputMethod {
    let name: String
    let first: Int
    let layouts: [String]
  }
  private static let inputMethods = [
    InputMethod(name: "注音", first: 0, layouts: ["大千"]),
    InputMethod(name: "拼音（Beta）", first: 5, layouts: ["漢語拼音", "注音二式", "耶魯拼音", "華羅拼音", "通用拼音", "威妥瑪拼音", "國語羅馬字", "拉丁化新文字", "郵政式拼音", "法式拼音", "德式拼音"]),
    InputMethod(name: "雙拼", first: 16, layouts: ["微軟", "搜狗", "國標", "自然碼", "紫光", "智能 ABC", "拼音加加"]),
  ]
  private static func method(of layout: Int) -> InputMethod { inputMethods.last { $0.first <= layout } ?? inputMethods[0] }

  var body: some View {
    NavigationStack {
      Form {
        Section {
          Text("設定 > 一般 > 鍵盤 > 鍵盤 > 新增鍵盤 > Project Key")
          Text("設定 > 一般 > 鍵盤 > 鍵盤 > Project Key > 允許完整取用")
          Button("打開設定") {
            if let url = URL(string: UIApplication.openSettingsURLString) { UIApplication.shared.open(url) }
          }
        } header: {
          Text("啟用鍵盤")
        } footer: {
          Text("完整取用用來讀寫下列設定，以及從 GIPHY 載入 GIF；只有打開 GIF 面板時才會連網。")
        }
        Section("中文輸入方式") {
          Picker("輸入方式", selection: Binding(get: { Self.method(of: keyboardLayout).first }, set: { keyboardLayout = $0 })) {
            ForEach(Self.inputMethods, id: \.first) { Text($0.name).tag($0.first) }
          }
          // 注音 has only 大千, which needs no row.
          let method = Self.method(of: keyboardLayout)
          if method.layouts.count > 1 {
            Picker(method.first == 5 ? "拼音方案" : "雙拼方案", selection: $keyboardLayout) {
              ForEach(method.layouts.indices, id: \.self) { Text(method.layouts[$0]).tag(method.first + $0) }
            }
          }
        }
        .disabled(sharedDefaults == nil)
        Section("注音") {
          Toggle(isOn: $omitTones) {
            Text("省略聲調")
            Text("開啟時拼完整音節可直接打下一個，ㄕㄉㄜ 為「是的」；關閉時按到已有注音的位置會換掉它，ㄋㄧ 再按 ㄨ 為 ㄋㄨ")
          }
          Toggle("送出後重選注音詞", isOn: $zhuyinReconversion)
        }
        .disabled(sharedDefaults == nil)
        Section("中文共用") {
          Toggle(isOn: $abbreviated) {
            Text("簡拼")
            Text("開啟時 ㄨㄇ 為「我們」，可省略聲調連打；關閉時同一般注音")
          }
          Toggle(isOn: $fuzzySounds) {
            Text("近似音")
            Text("開啟時，ㄓ/ㄗ、ㄔ/ㄘ、ㄕ/ㄙ、ㄣ/ㄥ、ㄢ/ㄤ 的字也會列出，排在原音之後")
          }
          Toggle(isOn: $mixedInput) {
            Text("中英混打")
            Text("中文模式直接輸入英文與中英混合詞，如 USB線、CP值、GitHub。關閉後不自動辨識英文")
          }
          Toggle("中英間加空格", isOn: $cjkSpacing)
        }
        .disabled(sharedDefaults == nil)
        Section("日文") {
          Link("專名資料 © EDRDG · JMnedict", destination: URL(string: "https://www.edrdg.org/enamdict/enamdict_doc.html")!)
          Link("JMnedict 授權 · CC BY-SA 4.0", destination: URL(string: "https://www.edrdg.org/edrdg/licence.html")!)
          Link("日文語言模型 · CC BY-SA 4.0（維基百科、青空文庫、維基新聞、Tatoeba）", destination: URL(string: "https://github.com/KoukeNeko/Project-Key/blob/main/core/data/JAPANESE-SENTENCE-NOTICE.txt")!)
          Toggle("日文隱私模式", isOn: $japanesePrivate)
          Toggle("日文傳統變換", isOn: $japaneseTraditional)
          Picker(selection: $japanese) {
            Text("關閉").tag(0)
            Text("羅馬字（shi：し）").tag(1)
            Text("注音（ㄒㄧ：し）").tag(2)
          } label: {
            Text("日文輸入（Beta）")
            Text("鍵盤多一個「あ」鍵：打羅馬字或注音成假名與漢字；注音只適用注音鍵盤")
          }
        }
        .disabled(sharedDefaults == nil)
        Section("鍵盤與選字") {
          Toggle("記住選過的字", isOn: $rememberChoices)
          Toggle(isOn: $ios18Style) {
            Text("iOS 18 樣式")
            Text("開啟時縮短候選字下方的空間；iOS 26 起從其他鍵盤切換過來時，上方可能多出一條空白")
          }
          Picker("觸覺回饋", selection: $haptics) {
            Text("關閉").tag(0)
            Text("輕").tag(1)
            Text("中").tag(2)
            Text("重").tag(3)
          }
          Toggle("字元預覽", isOn: $characterPreview)
          Toggle(isOn: $glideTyping) {
            Text("滑動輸入")
            Text("在注音、拼音或英文鍵盤上滑動即可輸入，短距離滑動仍可微調按鍵")
          }
          NavigationLink {
            ItemListView(title: "自訂符號", lines: $customSymbols)
          } label: {
            LabeledContent("自訂符號", value: "\(splitLines(customSymbols).count) 項")
          }
          LabeledContent("選字紀錄") {
            Button("清除") {
              sharedDefaults?.set((sharedDefaults?.integer(forKey: "ClearChoicesRequest") ?? 0) + 1, forKey: "ClearChoicesRequest")
              cleared = true
            }
            .disabled(cleared)
          }
        }
        .disabled(sharedDefaults == nil)
        Section("試打") {
          TextField("輸入文字", text: $text, axis: .vertical)
            .lineLimit(3...8)
        }
        Section {
          Link("贊助 Project Key · Buy Me a Coffee", destination: URL(string: "https://buymeacoffee.com/doeshing")!)
        }
      }
      .navigationTitle("Project Key")
    }
  }
}

private func splitLines(_ lines: String) -> [String] {
  lines.isEmpty ? [] : lines.components(separatedBy: "\n")
}

// A list the keyboard reads one item a line: added at the bottom, removed and reordered in Edit.
struct ItemListView: View {
  let title: String
  @Binding var lines: String
  @State private var newItem = ""

  var body: some View {
    List {
      ForEach(splitLines(lines), id: \.self) { Text($0) }
        .onDelete { offsets in
          var items = splitLines(lines)
          items.remove(atOffsets: offsets)
          lines = items.joined(separator: "\n")
        }
        .onMove { offsets, destination in
          var items = splitLines(lines)
          items.move(fromOffsets: offsets, toOffset: destination)
          lines = items.joined(separator: "\n")
        }
      TextField("新增項目", text: $newItem)
        .onSubmit {
          let item = newItem.trimmingCharacters(in: .whitespacesAndNewlines)
          newItem = ""
          guard !item.isEmpty, !splitLines(lines).contains(item) else { return }  // an item is its own id
          lines = (splitLines(lines) + [item]).joined(separator: "\n")
        }
    }
    .navigationTitle(title)
    .toolbar { EditButton() }
  }
}
