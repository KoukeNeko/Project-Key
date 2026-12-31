// The 2-step welcome window after a fresh install (① 使用方向 → ② 啟用與試打) and the independent
// post-update What's New window shown once after an upgrade.
import AppKit
import Carbon
import SwiftUI

private let pkLastSeenVersionKey = "LastSeenVersion"
private let pkShowWhatsNewKey = "ShowWhatsNewOnUpdate"

private func pkVersionNumbers(_ version: String) -> [Int] {
  let trimmed = version.hasPrefix("v") ? String(version.dropFirst()) : version
  let parts = trimmed.split(separator: ".").compactMap { Int($0) }
  return parts.count == trimmed.split(separator: ".").count ? parts : []
}

private func pkVersionIsNewer(_ candidate: String, than baseline: String) -> Bool {
  let a = pkVersionNumbers(candidate), b = pkVersionNumbers(baseline)
  if a.isEmpty { return false }
  if b.isEmpty { return true }
  for i in 0..<max(a.count, b.count) {
    let va = i < a.count ? a[i] : 0, vb = i < b.count ? b[i] : 0
    if va != vb { return va > vb }
  }
  return false
}

// Whether Project Key is an enabled input source and the one in use, as the system reports it.
@MainActor
final class InputSourceState: ObservableObject {
  @Published private(set) var enabled = false
  @Published private(set) var selected = false
  private let bundleID = PKInputMethodBundleID
  nonisolated(unsafe) private var observers: [NSObjectProtocol] = []

  init() {
    refresh()
    for name in [kTISNotifyEnabledKeyboardInputSourcesChanged!, kTISNotifySelectedKeyboardInputSourceChanged!] {
      let token = DistributedNotificationCenter.default().addObserver(forName: Notification.Name(name as String), object: nil, queue: .main) { [weak self] _ in
        MainActor.assumeIsolated { self?.refresh() }
      }
      observers.append(token)
    }
  }

  deinit {
    let center = DistributedNotificationCenter.default()
    for token in observers { center.removeObserver(token) }
  }

  static func isEnabledNow() -> Bool {
    let filter = [kTISPropertyInputSourceID as String: PKInputMethodBundleID] as CFDictionary
    let sources = TISCreateInputSourceList(filter, true)?.takeRetainedValue() as? [TISInputSource] ?? []
    return sources.contains { Property(of: $0, kTISPropertyInputSourceIsEnabled) == true }
  }

  init(enabled: Bool, selected: Bool) {
    self.enabled = enabled
    self.selected = selected
  }

  private var sources: [TISInputSource] {
    let filter = [kTISPropertyBundleID as String: bundleID] as CFDictionary
    return TISCreateInputSourceList(filter, true)?.takeRetainedValue() as? [TISInputSource] ?? []
  }

  func refresh() {
    enabled = Self.isEnabledNow()
    selected = Property(of: TISCopyCurrentKeyboardInputSource().takeRetainedValue(), kTISPropertyBundleID) == bundleID
  }

  func enable() {
    for source in sources { TISEnableInputSource(source) }
    refresh()
  }
}

private func Property<T>(of source: TISInputSource, _ key: CFString) -> T? {
  guard let raw = TISGetInputSourceProperty(source, key) else { return nil }
  return Unmanaged<AnyObject>.fromOpaque(raw).takeUnretainedValue() as? T
}

private struct WelcomePreset: Identifiable {
  let id: Int
  let glyph: String
  let title: String
  let detail: String
}

private let welcomePresets: [WelcomePreset] = [
  WelcomePreset(id: 0, glyph: "ㄅ", title: "繁體注音（整句）", detail: "大千鍵盤、上下文選字"),
  WelcomePreset(id: 1, glyph: "半", title: "傳統注音（ㄅ半）", detail: "打完聲調逐字選字"),
  WelcomePreset(id: 2, glyph: "拼", title: "拼音／雙拼", detail: "漢語拼音、數字鍵選字"),
  WelcomePreset(id: 3, glyph: "あ", title: "中・英・日多語", detail: "繁中整句加日文羅馬字"),
]

private struct WelcomeLayoutFamily {
  let id: Int
  let name: String
  let first: Int
  let layouts: [String]
}

private let welcomeFamilies: [WelcomeLayoutFamily] = [
  WelcomeLayoutFamily(id: 0, name: "注音", first: 0, layouts: ["大千", "倚天", "許氏", "倚天 26 鍵", "IBM"]),
  WelcomeLayoutFamily(id: 1, name: "拼音（Beta）", first: 5, layouts: ["漢語拼音", "注音二式", "耶魯拼音", "華羅拼音", "通用拼音", "威妥瑪拼音", "國語羅馬字", "拉丁化新文字", "郵政式拼音", "法式拼音", "德式拼音"]),
  WelcomeLayoutFamily(id: 2, name: "雙拼", first: 16, layouts: ["微軟雙拼", "搜狗雙拼", "小鶴雙拼", "自然碼雙拼", "紫光雙拼", "智能 ABC 雙拼", "拼音加加雙拼", "國標雙拼"]),
]

struct WelcomeForm: View {
  @AppStorage("InterfaceLanguage", store: PKDefaults()) private var interfaceLanguage = 0
  @AppStorage(PKTraditionalChineseKey, store: PKDefaults()) private var traditional = true
  @AppStorage(PKSimplifiedKey, store: PKDefaults()) private var simplified = false
  @AppStorage(PKJapaneseKey, store: PKDefaults()) private var japanese = 0
  @AppStorage(PKKeyboardLayoutKey, store: PKDefaults()) private var keyboardLayout = 0
  @AppStorage(PKSimplifiedKeyboardLayoutKey, store: PKDefaults()) private var simplifiedKeyboardLayout = -1
  @AppStorage(PKBoBanKey, store: PKDefaults()) private var boBan = false
  @AppStorage(PKDigitPicksKey, store: PKDefaults()) private var digitPicks = false
  @AppStorage(PKMixedInputKey, store: PKDefaults()) private var mixedInput = true
  @AppStorage(PKShiftToggleKey, store: PKDefaults()) private var shiftToggle = true
  @AppStorage(PKCapsLockToggleKey, store: PKDefaults()) private var capsLockToggle = false
  @AppStorage(PKVerticalKey, store: PKDefaults()) private var vertical = false

  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }

  @ObservedObject var inputSource: InputSourceState
  let models: PKModels
  @State var page = 1  // 1: 使用方向, 2: 啟用與試打
  @State var tried = ""
  @State private var guardMessage = ""

  @FocusState private var trying: Bool
  @State private var switched = false
  let showSettings: () -> Void
  let close: () -> Void

  private enum Step: Int { case add, switchTo, tryIt, done }

  private var step: Step {
    if !inputSource.enabled { return .add }
    if !inputSource.selected && !switched { return .switchTo }
    return tried.isEmpty ? .tryIt : .done
  }

  private var hasChinese: Bool { traditional || simplified }
  private var isZhuyin: Bool { keyboardLayout < 5 }
  private var currentFamily: WelcomeLayoutFamily {
    welcomeFamilies.last { $0.first <= keyboardLayout } ?? welcomeFamilies[0]
  }
  private var switchMode: Int {
    if shiftToggle && capsLockToggle { return 2 }
    if capsLockToggle && !shiftToggle { return 1 }
    return 0
  }

  private var activePreset: Int? {
    if traditional && !simplified && japanese == 0 && keyboardLayout == 0 && !boBan && mixedInput { return 0 }
    if traditional && !simplified && japanese == 0 && keyboardLayout == 0 && boBan { return 1 }
    if !traditional && simplified && japanese == 0 && keyboardLayout == 5 && !boBan && digitPicks && mixedInput { return 2 }
    if traditional && !simplified && japanese == 1 && keyboardLayout == 0 && !boBan && mixedInput { return 3 }
    return nil
  }

  private func applyPreset(_ id: Int) {
    guardMessage = ""
    switch id {
    case 0:
      traditional = true; simplified = false; japanese = 0
      keyboardLayout = 0; boBan = false; digitPicks = false; mixedInput = true
    case 1:
      traditional = true; simplified = false; japanese = 0
      keyboardLayout = 0; boBan = true; digitPicks = false; mixedInput = false
    case 2:
      traditional = false; simplified = true; japanese = 0
      keyboardLayout = 5; simplifiedKeyboardLayout = -1
      boBan = false; digitPicks = true; mixedInput = true
    case 3:
      traditional = true; simplified = false; japanese = 1
      keyboardLayout = 0; boBan = false; digitPicks = false; mixedInput = true
    default:
      break
    }
  }

  private func toggleLanguage(_ kind: String) {
    let nextTrad = kind == "trad" ? !traditional : traditional
    let nextSimp = kind == "simp" ? !simplified : simplified
    let nextJa = kind == "ja" ? (japanese > 0 ? 0 : 1) : japanese
    if !nextTrad && !nextSimp && nextJa == 0 {
      guardMessage = ui("至少保留一種輸入語言")
      return
    }
    guardMessage = ""
    traditional = nextTrad
    simplified = nextSimp
    japanese = nextJa
    if simplified && !traditional { simplifiedKeyboardLayout = -1 }
  }

  private var tryHints: [(String, String)] {
    let switchKey = switchMode == 1 ? "Caps Lock" : "⇧"
    let switchLabel = (hasChinese && japanese > 0) ? ui("切換 中／英／日") : ui("切換語言")
    if !hasChinese && japanese > 0 {
      return [("Space", ui("轉換／選字")), ("Enter", ui("送出")), (switchKey, switchLabel)]
    }
    if isZhuyin && boBan {
      return [("↑↓", ui("選字")), ("Space", ui("翻頁")), ("Enter", ui("送出")), (switchKey, switchLabel)]
    }
    if !isZhuyin {
      if digitPicks {
        return [("1–9", ui("選字")), ("Space", ui("確認詞彙")), ("Enter", ui("送出")), (switchKey, switchLabel)]
      }
      return [("↓", ui("選字")), ("Space", ui("送出整句")), (switchKey, switchLabel)]
    }
    return [("Space", ui("選字")), ("Enter", ui("送出")), (switchKey, switchLabel)]
  }

  private var summaryLine: String {
    var langs: [String] = []
    if traditional { langs.append(ui("繁體中文")) }
    if simplified { langs.append(ui("簡體中文")) }
    if japanese > 0 {
      let mode = japanese == 2 ? ui("注音") : (japanese == 3 ? "JIS かな" : ui("羅馬字"))
      langs.append("\(ui("日文")) (\(mode))")
    }
    var parts = [langs.joined(separator: " + ")]
    if hasChinese {
      let fam = currentFamily
      let layoutName = fam.layouts[max(0, min(keyboardLayout - fam.first, fam.layouts.count - 1))]
      parts.append(ui(layoutName))
      if isZhuyin {
        parts.append(ui(boBan ? "ㄅ半逐字" : "整句選字"))
      } else if digitPicks {
        parts.append(ui("數字鍵選字"))
      }
    }
    parts.append(ui(vertical ? "直式" : "橫式"))
    return parts.joined(separator: " · ")
  }

  var body: some View {
    VStack(alignment: .leading, spacing: 18) {
      // Shared header
      HStack(spacing: 12) {
        Logo().frame(width: 44, height: 44)
        VStack(alignment: .leading, spacing: 3) {
          Text("Project Key").font(.system(size: 20, weight: .semibold))
          HStack(spacing: 6) {
            Button { withAnimation(.easeOut(duration: 0.2)) { page = 1 } } label: {
              HStack(spacing: 4) {
                Text(page == 1 ? "1" : "✓")
                  .font(.system(size: 10, weight: .bold))
                  .frame(width: 16, height: 16)
                  .background(Circle().fill(page == 1 ? Color.accentColor : Color.green))
                  .foregroundStyle(.white)
                Text(ui("使用方向"))
                  .font(.system(size: 12, weight: page == 1 ? .semibold : .regular))
                  .foregroundStyle(page == 1 ? Color.accentColor : .secondary)
              }
            }.buttonStyle(.plain)
            Text("›").font(.system(size: 11)).foregroundStyle(.tertiary)
            Button { withAnimation(.easeOut(duration: 0.2)) { page = 2 } } label: {
              HStack(spacing: 4) {
                Text("2")
                  .font(.system(size: 10, weight: .bold))
                  .frame(width: 16, height: 16)
                  .background(Circle().fill(page == 2 ? Color.accentColor : Color.secondary.opacity(0.25)))
                  .foregroundStyle(page == 2 ? .white : .secondary)
                Text(ui("啟用與試打"))
                  .font(.system(size: 12, weight: page == 2 ? .semibold : .regular))
                  .foregroundStyle(page == 2 ? Color.accentColor : .secondary)
              }
            }.buttonStyle(.plain)
          }
        }
        Spacer()
        HStack(spacing: 4) {
          Image(systemName: "globe").foregroundStyle(.secondary).font(.system(size: 12))
          InterfacePicker(language: $interfaceLanguage).labelsHidden().fixedSize()
        }
      }

      if page == 1 {
        step1Direction
      } else {
        step2Enable
      }
    }
    .padding(24)
    .frame(width: 580)
    .animation(.easeOut(duration: 0.2), value: page)
    .animation(.easeOut(duration: 0.2), value: step)
    .onChange(of: step) { newStep in
      if newStep == .tryIt && page == 2 { trying = true }
    }
    .onAppear { switched = inputSource.selected }
    .onChange(of: inputSource.selected) { selected in
      guard selected, !switched else { return }
      switched = true
      tried = ""
    }
  }

  private var step1Direction: some View {
    VStack(alignment: .leading, spacing: 14) {
      HStack(alignment: .firstTextBaseline) {
        Text(ui("先選一個最接近的使用方向")).font(.system(size: 13.5, weight: .semibold))
        Spacer()
        Text(ui("之後隨時可在設定微調")).font(.system(size: 12)).foregroundStyle(.secondary)
      }

      LazyVGrid(columns: [GridItem(.flexible(), spacing: 9), GridItem(.flexible(), spacing: 9)], spacing: 9) {
        ForEach(welcomePresets) { preset in
          let selected = activePreset == preset.id
          Button { applyPreset(preset.id) } label: {
            HStack(spacing: 10) {
              Text(preset.glyph)
                .font(.system(size: 15, weight: .bold))
                .frame(width: 32, height: 32)
                .background(RoundedRectangle(cornerRadius: 8).fill(selected ? Color.accentColor : Color.primary.opacity(0.08)))
                .foregroundStyle(selected ? .white : .secondary)
              VStack(alignment: .leading, spacing: 2) {
                Text(ui(preset.title)).font(.system(size: 13.5, weight: .semibold)).foregroundStyle(.primary).lineLimit(1)
                Text(ui(preset.detail)).font(.system(size: 11.5)).foregroundStyle(.secondary).lineLimit(1)
              }
              Spacer(minLength: 0)
            }
            .padding(.horizontal, 11)
            .padding(.vertical, 10)
            .background(RoundedRectangle(cornerRadius: 10).fill(selected ? Color.accentColor.opacity(0.12) : Color(nsColor: .controlBackgroundColor)))
            .overlay(RoundedRectangle(cornerRadius: 10).strokeBorder(selected ? Color.accentColor : Color(nsColor: .separatorColor).opacity(0.7), lineWidth: selected ? 1.5 : 1))
          }
          .buttonStyle(.plain)
        }
      }

      HStack {
        Text(ui("微調選項")).font(.system(size: 12, weight: .semibold)).foregroundStyle(.secondary)
        Spacer()
        if !guardMessage.isEmpty {
          Text(guardMessage).font(.system(size: 12)).foregroundStyle(.orange)
        }
      }

      VStack(spacing: 0) {
        // Row 1: Languages (two-line so long English labels never squeeze)
        VStack(alignment: .leading, spacing: 8) {
          Text(ui("輸入語言")).font(.system(size: 13.5)).foregroundStyle(.secondary)
          HStack(spacing: 6) {
            LangChip(label: ui("繁體中文"), active: traditional) { toggleLanguage("trad") }
            LangChip(label: ui("簡體中文"), active: simplified) { toggleLanguage("simp") }
            HStack(spacing: 0) {
              LangChip(label: ui("日文"), active: japanese > 0) { toggleLanguage("ja") }
              if japanese > 0 {
                Picker("", selection: $japanese) {
                  Text(ui("羅馬字")).tag(1)
                  Text(ui("注音")).tag(2)
                  Text("JIS かな").tag(3)
                }.labelsHidden().fixedSize().padding(.leading, 4)
              }
            }
            Spacer(minLength: 0)
          }
        }
        .padding(.horizontal, 13).padding(.vertical, 10)

        if hasChinese {
          Divider().padding(.leading, 13)
          // Row 2: Chinese input method & layout
          HStack {
            Text(ui("中文輸入方式")).font(.system(size: 13.5)).foregroundStyle(.secondary)
            Spacer()
            Picker("", selection: Binding(
              get: { currentFamily.first },
              set: { first in
                keyboardLayout = first
                if first >= 5 { boBan = false }
              }
            )) {
              ForEach(welcomeFamilies, id: \.first) { Text(ui($0.name)).tag($0.first) }
            }.labelsHidden().fixedSize()
            Picker("", selection: $keyboardLayout) {
              ForEach(currentFamily.layouts.indices, id: \.self) { i in
                Text(ui(currentFamily.layouts[i])).tag(currentFamily.first + i)
              }
            }.labelsHidden().fixedSize()
          }
          .padding(.horizontal, 13).frame(minHeight: 42)

          Divider().padding(.leading, 13)
          // Row 3: Typing style
          VStack(alignment: .leading, spacing: 3) {
            HStack {
              Text(ui(isZhuyin ? "注音手感" : "拼音手感")).font(.system(size: 13.5)).foregroundStyle(.secondary)
              Spacer()
              if isZhuyin {
                Picker("", selection: $boBan) {
                  Text(ui("整句選字")).tag(false)
                  Text(ui("ㄅ半逐字")).tag(true)
                }.pickerStyle(.segmented).labelsHidden().fixedSize()
              } else {
                Toggle(ui("數字鍵選字"), isOn: $digitPicks).toggleStyle(.switch).controlSize(.small)
              }
              Toggle(ui("中英混打"), isOn: $mixedInput)
                .toggleStyle(.switch).controlSize(.small)
                .disabled(isZhuyin && boBan)
                .padding(.leading, 6)
            }
            if !(isZhuyin && boBan) {
              Text(ui("習慣手動切換中英時，可關閉「中英混打」"))
                .font(.caption)
                .foregroundStyle(.secondary)
            }
          }
          .padding(.horizontal, 13).padding(.vertical, 6).frame(minHeight: 42)
        }

        Divider().padding(.leading, 13)
        // Row 4: Switch key & orientation
        HStack {
          Text(ui("切換與候選列")).font(.system(size: 13.5)).foregroundStyle(.secondary)
          Spacer()
          Picker("", selection: Binding(
            get: { switchMode },
            set: { mode in
              shiftToggle = mode != 1
              capsLockToggle = mode != 0
            }
          )) {
            Text(ui("單按 Shift 切換")).tag(0)
            Text(ui("Caps Lock 切換")).tag(1)
            Text(ui("Shift 與 Caps Lock")).tag(2)
          }.labelsHidden().fixedSize()
          Picker("", selection: $vertical) {
            Text(ui("橫式")).tag(false)
            Text(ui("直式")).tag(true)
          }.pickerStyle(.segmented).labelsHidden().fixedSize()
        }
        .padding(.horizontal, 13).frame(minHeight: 42)
      }
      .background(RoundedRectangle(cornerRadius: 10).fill(Color.primary.opacity(0.035)))
      .overlay(RoundedRectangle(cornerRadius: 10).strokeBorder(Color(nsColor: .separatorColor).opacity(0.6)))

      HStack {
        Button(ui("設定…"), action: showSettings).buttonStyle(.link)
        Spacer()
        Button(ui("套用並繼續")) {
          withAnimation(.easeOut(duration: 0.2)) { page = 2 }
          if step == .tryIt { trying = true }
        }
        .buttonStyle(.borderedProminent)
        .keyboardShortcut(.defaultAction)
      }
    }
  }

  private var step2Enable: some View {
    VStack(alignment: .leading, spacing: 16) {
      VStack(spacing: 0) {
        StepRow(mark: mark(.add), title: ui("加入輸入方式")) {
          if step == .add {
            Button(ui("加入")) { withAnimation(.easeOut(duration: 0.2)) { inputSource.enable() } }
              .buttonStyle(.borderedProminent)
              .keyboardShortcut(.defaultAction)
          } else {
            Text(ui("已加入")).foregroundStyle(.secondary)
          }
        }
        Divider().padding(.leading, 46)
        StepRow(mark: mark(.switchTo), title: ui("切換到 Project Key"),
                subtitle: step == .switchTo ? ui("按快捷鍵或從選單列切換") : nil) {
          if step.rawValue > Step.switchTo.rawValue {
            Text(ui("使用中")).foregroundStyle(.secondary)
          } else {
            HStack(spacing: 4) { Keycap("⌃"); Keycap("Space") }
              .opacity(step == .switchTo ? 1 : 0.55)
          }
        }
        Divider().padding(.leading, 46)
        VStack(alignment: .leading, spacing: 10) {
          StepRow(mark: mark(.tryIt), title: ui("試打")) { EmptyView() }
            .padding(.bottom, -14)
          HStack(spacing: 14) {
            ForEach(Array(tryHints.enumerated()), id: \.offset) { _, h in
              Hint(key: h.0, label: h.1)
            }
          }
          .padding(.leading, 46)
          TextEditor(text: $tried)
            .font(.system(size: 15))
            .scrollContentBackground(.hidden)
            .padding(6)
            .background(RoundedRectangle(cornerRadius: 7).fill(Color(nsColor: .textBackgroundColor)))
            .overlay(RoundedRectangle(cornerRadius: 7)
              .strokeBorder(trying ? Color.accentColor : Color(nsColor: .separatorColor), lineWidth: trying ? 2 : 1))
            .frame(height: 76)
            .focused($trying)
            .padding(.leading, 46)
            .disabled(step == .add)
          Text(summaryLine)
            .font(.system(size: 12))
            .foregroundStyle(.secondary)
            .padding(.leading, 46)
        }
        .opacity(step.rawValue >= Step.tryIt.rawValue ? 1 : (step == .switchTo ? 0.85 : 0.55))
        .padding(.trailing, 14)
        .padding(.bottom, 14)
      }
      .background(RoundedRectangle(cornerRadius: 10).fill(Color.primary.opacity(0.04)))
      .overlay(RoundedRectangle(cornerRadius: 10).strokeBorder(Color(nsColor: .separatorColor).opacity(0.6)))

      HStack {
        Text(ui("選字模型") + "：" + ui(bundledModelStatus(models)))
          .font(.system(size: 12.5))
          .foregroundStyle(.secondary)
        Spacer()
      }
      .padding(.horizontal, 4)

      HStack(spacing: 12) {
        Button("← " + ui("調整方向")) {
          withAnimation(.easeOut(duration: 0.2)) { page = 1 }
        }.buttonStyle(.plain).foregroundStyle(.secondary)
        Button(ui("設定…"), action: showSettings).buttonStyle(.link)
        Spacer()
        if step.rawValue >= Step.tryIt.rawValue {
          Button(ui("完成"), action: finish).buttonStyle(.borderedProminent).keyboardShortcut(.defaultAction)
        } else {
          Button(ui("稍後再試"), action: finish).buttonStyle(.bordered)
        }
      }
    }
  }

  private func finish() {
    if !currentVersion.isEmpty { PKDefaults().set(currentVersion, forKey: pkLastSeenVersionKey) }
    close()
  }

  private func mark(_ row: Step) -> Int {
    step.rawValue > row.rawValue ? 2 : step == row ? 1 : 0
  }
}

private struct LangChip: View {
  let label: String
  let active: Bool
  let action: () -> Void

  var body: some View {
    Button(action: action) {
      HStack(spacing: 3) {
        if active { Image(systemName: "checkmark").font(.system(size: 10, weight: .bold)) }
        Text(label).font(.system(size: 12.5, weight: active ? .semibold : .regular))
      }
      .padding(.horizontal, 9).padding(.vertical, 5)
      .background(RoundedRectangle(cornerRadius: 7).fill(active ? Color.accentColor.opacity(0.16) : Color(nsColor: .controlBackgroundColor)))
      .overlay(RoundedRectangle(cornerRadius: 7).strokeBorder(active ? Color.accentColor : Color(nsColor: .separatorColor)))
      .foregroundStyle(active ? Color.accentColor : .primary)
    }.buttonStyle(.plain)
  }
}

// MARK: - Independent Post-Update (What's New) Window

private struct WhatsNewEntry: Identifiable {
  let id = UUID()
  let title: String
  let detail: String
  let local: Bool
  let isFix: Bool
}

private struct WhatsNewSection: Identifiable {
  let id = UUID()
  let title: String
  let items: [WhatsNewEntry]
}

private struct WhatsNewDigest {
  let versionBadge: String
  let fromVersion: String
  let date: String
  let summary: String
  let url: URL?
  let releaseCount: Int
  let localCount: Int
  let totalCount: Int
  let highlights: [WhatsNewEntry]
  let sections: [WhatsNewSection]
}

private func isIssueOnlyLine(_ text: String) -> Bool {
  let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
  guard trimmed.hasPrefix("#") else { return false }
  let allowed = CharacterSet(charactersIn: "#0123456789 ,·")
  return trimmed.unicodeScalars.allSatisfy { allowed.contains($0) }
}

private func isMacLocalItem(_ text: String) -> Bool {
  for tag in ["macOS", "Windows", "Linux", "iOS"] {
    if text.hasPrefix(tag + "｜") { return tag == "macOS" }
  }
  return true
}

private func splitWhatsNewEntry(_ raw: String, local: Bool, isFix: Bool) -> WhatsNewEntry {
  for sep in [" — ", "：", ": "] {
    if let range = raw.range(of: sep) {
      let title = String(raw[..<range.lowerBound]).trimmingCharacters(in: .whitespaces)
      let detail = String(raw[range.upperBound...]).trimmingCharacters(in: .whitespaces)
      if !title.isEmpty && title.count < 45 {
        return WhatsNewEntry(title: title, detail: detail, local: local, isFix: isFix)
      }
    }
  }
  return WhatsNewEntry(title: raw, detail: "", local: local, isFix: isFix)
}

private func buildMacWhatsNewDigest(releases: [ChangelogRelease], lastSeen: String, current: String) -> WhatsNewDigest {
  var included: [ChangelogRelease] = []
  let limit = lastSeen.isEmpty ? 1 : 5
  for rel in releases {
    if !current.isEmpty && pkVersionIsNewer(rel.version, than: current) { continue }
    if !lastSeen.isEmpty && !pkVersionIsNewer(rel.version, than: lastSeen) { break }
    included.append(rel)
    if included.count >= limit { break }
  }
  if included.isEmpty, let first = releases.first { included = [first] }
  guard let newest = included.first else {
    return WhatsNewDigest(versionBadge: current.isEmpty ? "" : "v\(current)", fromVersion: "", date: "",
                          summary: "", url: nil, releaseCount: 0, localCount: 0, totalCount: 0, highlights: [], sections: [])
  }
  let fromVer = (!lastSeen.isEmpty && pkVersionIsNewer(newest.version, than: lastSeen)) ? "v\(lastSeen)" : ""
  let badge = (included.count > 1 && !fromVer.isEmpty) ? "\(fromVer) → v\(newest.version)" : "v\(newest.version)"
  var features: [WhatsNewEntry] = [], fixes: [WhatsNewEntry] = []
  var sections: [WhatsNewSection] = []
  var localCount = 0, totalCount = 0

  for rel in included {
    for sec in rel.sections {
      let isFix = sec.title.contains("修正") || sec.title.contains("安全")
      let isMaint = sec.title.contains("維護") || sec.title.contains("測試")
      var entries: [WhatsNewEntry] = []
      for raw in sec.items where !isIssueOnlyLine(raw) {
        let isHeadline = raw.contains(" — ") || raw.contains("：") || raw.contains("｜")
        let local = isMacLocalItem(raw)
        let entry = splitWhatsNewEntry(raw, local: local, isFix: isFix)
        if isHeadline || entries.isEmpty {
          entries.append(entry)
          totalCount += 1
          if local { localCount += 1 }
          if local && !isMaint && !entry.title.isEmpty {
            if !isFix { features.append(entry) } else { fixes.append(entry) }
          }
        }
      }
      if !entries.isEmpty {
        let secTitle = included.count > 1 ? "v\(rel.version) · \(sec.title)" : sec.title
        sections.append(WhatsNewSection(title: secTitle, items: entries))
      }
    }
  }
  let highlights = Array((features + fixes).prefix(3))
  return WhatsNewDigest(versionBadge: badge, fromVersion: fromVer, date: newest.date, summary: newest.summary,
                        url: URL(string: newest.url), releaseCount: included.count, localCount: localCount,
                        totalCount: totalCount, highlights: highlights, sections: sections)
}

struct WhatsNewForm: View {
  @AppStorage("InterfaceLanguage", store: PKDefaults()) private var interfaceLanguage = 0
  @State private var autoShow = PKDefaults().object(forKey: pkShowWhatsNewKey) as? Bool ?? true
  @State private var expanded = false
  @State private var localOnly = true
  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }

  fileprivate let digest: WhatsNewDigest
  let showSettings: () -> Void
  let close: () -> Void

  var body: some View {
    VStack(alignment: .leading, spacing: 14) {
      HStack(spacing: 12) {
        Logo().frame(width: 44, height: 44)
        VStack(alignment: .leading, spacing: 3) {
          HStack(spacing: 8) {
            Text(ui("已更新至 Project Key")).font(.system(size: 19, weight: .semibold))
            if !digest.versionBadge.isEmpty {
              Text(digest.versionBadge)
                .font(.system(size: 12, weight: .semibold, design: .monospaced))
                .padding(.horizontal, 8).padding(.vertical, 2)
                .background(Capsule().fill(Color.accentColor.opacity(0.15)))
                .foregroundStyle(Color.accentColor)
            }
          }
          let sub = subtitleText
          if !sub.isEmpty {
            Text(sub).font(.system(size: 12.5)).foregroundStyle(.secondary)
          }
        }
        Spacer()
      }

      if !digest.summary.isEmpty {
        Text(digest.summary).font(.system(size: 13.5)).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
      }

      VStack(spacing: 0) {
        if digest.highlights.isEmpty {
          Text(ui("本次更新沒有可顯示的摘要。")).font(.system(size: 13.5)).foregroundStyle(.secondary).padding(14)
        } else {
          ForEach(Array(digest.highlights.enumerated()), id: \.element.id) { idx, item in
            if idx > 0 { Divider().padding(.leading, 55) }
            HStack(alignment: .top, spacing: 11) {
              Image(systemName: item.isFix ? "checkmark.circle" : (idx == 0 ? "character.cursor.ibeam" : "keyboard"))
                .font(.system(size: 14, weight: .medium))
                .frame(width: 30, height: 30)
                .background(RoundedRectangle(cornerRadius: 8).fill(item.isFix ? Color.primary.opacity(0.06) : Color.accentColor.opacity(0.12)))
                .foregroundStyle(item.isFix ? .secondary : Color.accentColor)
              VStack(alignment: .leading, spacing: 3) {
                Text(item.title).font(.system(size: 14, weight: item.isFix ? .medium : .semibold))
                if !item.detail.isEmpty {
                  Text(item.detail).font(.system(size: 12.5)).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                }
              }
              Spacer(minLength: 0)
            }
            .padding(.horizontal, 14).padding(.vertical, 12)
            .background(item.isFix ? Color.primary.opacity(0.025) : Color.clear)
          }
        }
      }
      .background(RoundedRectangle(cornerRadius: 10).fill(Color(nsColor: .controlBackgroundColor)))
      .overlay(RoundedRectangle(cornerRadius: 10).strokeBorder(Color(nsColor: .separatorColor).opacity(0.6)))

      if digest.totalCount > 0 {
        DisclosureGroup(isExpanded: $expanded) {
          VStack(alignment: .leading, spacing: 8) {
            HStack {
              Picker("", selection: $localOnly) {
                Text("\(ui("共通與本機")) \(digest.localCount)").tag(true)
                Text("\(ui("全部平台")) \(digest.totalCount)").tag(false)
              }.pickerStyle(.segmented).labelsHidden().fixedSize()
              Spacer()
              if let url = digest.url {
                Link(ui("在 GitHub 查看完整發行說明"), destination: url).font(.system(size: 12))
              }
            }.padding(.top, 8)
            ScrollView {
              VStack(alignment: .leading, spacing: 10) {
                ForEach(digest.sections) { sec in
                  let items = localOnly ? sec.items.filter(\.local) : sec.items
                  if !items.isEmpty {
                    VStack(alignment: .leading, spacing: 5) {
                      Text(sec.title).font(.system(size: 12, weight: .semibold)).foregroundStyle(.secondary)
                      ForEach(items) { entry in
                        Text("• \(entry.title)\(entry.detail.isEmpty ? "" : "：\(entry.detail)")")
                          .font(.system(size: 12.5)).foregroundStyle(.secondary)
                          .fixedSize(horizontal: false, vertical: true)
                      }
                    }
                  }
                }
              }
              .frame(maxWidth: .infinity, alignment: .leading)
              .padding(.bottom, 10)
            }
            .frame(maxHeight: 210)
          }
          .padding(.bottom, 10)
        } label: {
          HStack(spacing: 8) {
            Text(ui("查看完整修正與改進")).font(.system(size: 13, weight: .medium))
            let countText = digest.localCount < digest.totalCount
              ? String(format: ui("本機 %s 項 · 共 %s 項").replacingOccurrences(of: "%s", with: "%d"), digest.localCount, digest.totalCount)
              : ui("%s 項").replacingOccurrences(of: "%s", with: "\(digest.totalCount)")
            Text(countText)
              .font(.system(size: 11.5)).foregroundStyle(.secondary)
          }
        }
        .disclosureGroupStyle(ReleaseDisclosureStyle(inset: 14))
        .background(RoundedRectangle(cornerRadius: 10).fill(Color.primary.opacity(0.035)))
        .overlay(RoundedRectangle(cornerRadius: 10).strokeBorder(Color(nsColor: .separatorColor).opacity(0.6)))
      }

      HStack(spacing: 12) {
        Toggle(ui("更新後自動顯示"), isOn: $autoShow).toggleStyle(.checkbox).font(.system(size: 12.5))
        Divider().frame(height: 13)
        Button(ui("偏好設定…"), action: showSettings).buttonStyle(.link)
        Spacer()
        Button(ui("知道了")) {
          PKDefaults().set(autoShow, forKey: pkShowWhatsNewKey)
          if !currentVersion.isEmpty { PKDefaults().set(currentVersion, forKey: pkLastSeenVersionKey) }
          close()
        }
        .buttonStyle(.borderedProminent)
        .keyboardShortcut(.defaultAction)
      }
    }
    .padding(24)
    .frame(width: 580)
  }

  private var subtitleText: String {
    var parts: [String] = []
    if digest.releaseCount > 1 {
      parts.append(ui("涵蓋 %s 個版本更新").replacingOccurrences(of: "%s", with: "\(digest.releaseCount)"))
    } else if !digest.fromVersion.isEmpty {
      parts.append(ui("從 %s 升級").replacingOccurrences(of: "%s", with: digest.fromVersion))
    }
    if !digest.date.isEmpty { parts.append(digest.date) }
    return parts.joined(separator: " · ")
  }
}

// MARK: - Shared Welcome Components & Window Controllers

private struct Logo: View {
  private static let svg = Bundle.main.url(forResource: "fcitx-projectkey", withExtension: "svg")
    .flatMap { try? String(contentsOf: $0, encoding: .utf8) } ?? ""

  private static func attribute(_ name: String) -> String {
    guard let range = svg.range(of: name + "=\"([^\"]*)\"", options: .regularExpression) else { return "" }
    return String(svg[range].dropFirst(name.count + 2).dropLast())
  }

  private static let fill: Color = {
    let hex = Int(attribute("fill").dropFirst(), radix: 16) ?? 0
    return Color(red: Double(hex >> 16 & 0xff) / 255, green: Double(hex >> 8 & 0xff) / 255, blue: Double(hex & 0xff) / 255)
  }()

  var body: some View {
    GeometryReader { box in
      RoundedRectangle(cornerRadius: box.size.width / 5)
        .fill(Logo.fill)
        .overlay(Glyph(outline: Logo.attribute("d")).fill(.white))
    }
  }

  private struct Glyph: Shape {
    let outline: String

    func path(in rect: CGRect) -> Path {
      var path = Path()
      let scale = rect.width / 64
      let scanner = Scanner(string: outline)
      scanner.charactersToBeSkipped = CharacterSet(charactersIn: " ,")
      func point() -> CGPoint? {
        guard let x = scanner.scanDouble(), let y = scanner.scanDouble() else { return nil }
        return CGPoint(x: x * scale, y: y * scale)
      }
      var command = "M"
      while !scanner.isAtEnd {
        if let next = scanner.scanCharacters(from: CharacterSet(charactersIn: "MLCZ")) {
          if next.hasSuffix("Z") { path.closeSubpath() }
          command = String(next.last!)
          continue
        }
        switch command {
        case "M": guard let p = point() else { return path }; path.move(to: p)
        case "L": guard let p = point() else { return path }; path.addLine(to: p)
        case "C":
          guard let c1 = point(), let c2 = point(), let p = point() else { return path }
          path.addCurve(to: p, control1: c1, control2: c2)
        default: return path
        }
      }
      return path
    }
  }
}

private struct StepRow<Trailing: View>: View {
  let mark: Int
  let title: String
  var subtitle: String? = nil
  @ViewBuilder let trailing: () -> Trailing

  var body: some View {
    HStack(spacing: 12) {
      ZStack {
        switch mark {
        case 2:
          Image(systemName: "checkmark.circle.fill")
            .font(.system(size: 18))
            .foregroundStyle(.white, .green)
            .transition(.scale(scale: 0.6).combined(with: .opacity))
        case 1:
          Circle().strokeBorder(Color.accentColor, lineWidth: 2).frame(width: 18, height: 18)
          Circle().fill(Color.accentColor).frame(width: 8, height: 8)
        default:
          Circle().strokeBorder(Color.secondary.opacity(0.5), lineWidth: 1.5).frame(width: 18, height: 18)
        }
      }
      .frame(width: 20, height: 20)
      VStack(alignment: .leading, spacing: 2) {
        Text(title).font(.system(size: 14)).foregroundStyle(mark == 0 ? .secondary : .primary)
        if let subtitle {
          Text(subtitle).font(.system(size: 11.5)).foregroundStyle(.secondary)
        }
      }
      Spacer()
      trailing()
    }
    .padding(.horizontal, 14)
    .frame(minHeight: 50)
  }
}

private struct Keycap: View {
  let label: String
  init(_ label: String) { self.label = label }

  var body: some View {
    Text(label)
      .font(.system(size: 11, weight: .medium, design: .rounded))
      .padding(.horizontal, 6)
      .frame(minWidth: 22, minHeight: 20)
      .background(RoundedRectangle(cornerRadius: 5).fill(Color(nsColor: .controlBackgroundColor)))
      .overlay(RoundedRectangle(cornerRadius: 5).strokeBorder(Color(nsColor: .separatorColor)))
  }
}

private struct Hint: View {
  let key: String
  let label: String

  var body: some View {
    HStack(spacing: 5) {
      Keycap(key)
      Text(label).font(.system(size: 12)).foregroundStyle(.secondary)
    }
  }
}

@objc(PKWhatsNew)
final class WhatsNewWindow: NSObject {
  @MainActor private static var window: NSWindow?

  @MainActor static func shouldShowAuto() -> Bool {
    let show = PKDefaults().object(forKey: pkShowWhatsNewKey) as? Bool ?? true
    guard show, !currentVersion.isEmpty else { return false }
    let lastSeen = PKDefaults().string(forKey: pkLastSeenVersionKey) ?? ""
    if lastSeen.isEmpty { return true }
    return pkVersionIsNewer(currentVersion, than: lastSeen)
  }

  @MainActor @objc static func show() {
    if let window {
      NSApp.activate(ignoringOtherApps: true)
      window.makeKeyAndOrderFront(nil)
      return
    }
    let lastSeen = PKDefaults().string(forKey: pkLastSeenVersionKey) ?? ""
    let digest = buildMacWhatsNewDigest(releases: loadBundledChangelog(), lastSeen: lastSeen, current: currentVersion)
    let window = NSWindow(contentRect: .zero, styleMask: [.titled, .closable, .fullSizeContentView], backing: .buffered, defer: true)
    window.titlebarAppearsTransparent = true
    window.titleVisibility = .hidden
    window.title = "Project Key"
    window.isReleasedWhenClosed = false
    window.contentView = NSHostingView(rootView: WhatsNewForm(
      digest: digest,
      showSettings: { PKShowSettings() },
      close: { WhatsNewWindow.window?.close(); WhatsNewWindow.window = nil }))
    window.setContentSize(window.contentView!.fittingSize)
    window.center()
    self.window = window
    NSApp.activate(ignoringOtherApps: true)
    window.makeKeyAndOrderFront(nil)
  }
}

@objc(PKWelcome)
final class WelcomeWindow: NSObject {
  @MainActor private static var window: NSWindow?

  // Fresh install opens the 2-step welcome window; upgrades open the independent What's New window once.
  @MainActor @objc static func showIfNeeded(models: PKModels) {
    if !InputSourceState.isEnabledNow() {
      show(models: models)
    } else if WhatsNewWindow.shouldShowAuto() {
      WhatsNewWindow.show()
    }
  }

  @MainActor static func show(models: PKModels) {
    if let window {
      NSApp.activate(ignoringOtherApps: true)
      window.makeKeyAndOrderFront(nil)
      return
    }
    let inputSource = InputSourceState()
    let window = NSWindow(contentRect: .zero, styleMask: [.titled, .closable, .fullSizeContentView], backing: .buffered, defer: true)
    window.titlebarAppearsTransparent = true
    window.titleVisibility = .hidden
    window.title = "Project Key"
    window.isReleasedWhenClosed = false
    window.contentView = NSHostingView(rootView: WelcomeForm(inputSource: inputSource, models: models,
                                                            showSettings: { PKShowSettings() },
                                                            close: { WelcomeWindow.window?.close(); WelcomeWindow.window = nil }))
    window.setContentSize(window.contentView!.fittingSize)
    window.center()
    self.window = window
    NSApp.activate(ignoringOtherApps: true)
    window.makeKeyAndOrderFront(nil)
  }

  @MainActor @objc static func preview(into dir: String, models: PKModels) {
    let states: [(String, Int, Bool, Bool, String)] = [
      ("welcome-direction", 1, false, false, ""),
      ("welcome-add", 2, false, false, ""),
      ("welcome-switch", 2, true, false, ""),
      ("welcome-try", 2, true, true, ""),
      ("welcome-done", 2, true, true, "我們把舊的程式重構成模組"),
    ]
    for (name, page, enabled, selected, tried) in states {
      let form = WelcomeForm(inputSource: InputSourceState(enabled: enabled, selected: selected), models: models,
                             page: page, tried: tried, showSettings: {}, close: {})
      let view = NSHostingView(rootView: form.background(Color(nsColor: .windowBackgroundColor)).environment(\.controlActiveState, .key))
      let window = NSWindow(contentRect: .zero, styleMask: .borderless, backing: .buffered, defer: false)
      window.contentView = view
      window.setContentSize(view.fittingSize)
      view.layoutSubtreeIfNeeded()
      RunLoop.current.run(until: Date().addingTimeInterval(0.3))
      guard let rep = view.bitmapImageRepForCachingDisplay(in: view.bounds) else { continue }
      view.cacheDisplay(in: view.bounds, to: rep)
      try? rep.representation(using: .png, properties: [:])?.write(to: URL(fileURLWithPath: dir).appendingPathComponent(name + ".png"))
    }
    let digest = buildMacWhatsNewDigest(releases: loadBundledChangelog(), lastSeen: "0.21.1", current: currentVersion)
    let whatsView = NSHostingView(rootView: WhatsNewForm(digest: digest, showSettings: {}, close: {})
      .background(Color(nsColor: .windowBackgroundColor)).environment(\.controlActiveState, .key))
    let whatsWin = NSWindow(contentRect: .zero, styleMask: .borderless, backing: .buffered, defer: false)
    whatsWin.contentView = whatsView
    whatsWin.setContentSize(whatsView.fittingSize)
    whatsView.layoutSubtreeIfNeeded()
    RunLoop.current.run(until: Date().addingTimeInterval(0.3))
    if let rep = whatsView.bitmapImageRepForCachingDisplay(in: whatsView.bounds) {
      whatsView.cacheDisplay(in: whatsView.bounds, to: rep)
      try? rep.representation(using: .png, properties: [:])?.write(to: URL(fileURLWithPath: dir).appendingPathComponent("whats-new.png"))
    }
  }
}
