// 關於's 授權, and a page for each item of it, from the bundled licenses.json (tools/licenses.py).
import AppKit
import SwiftUI

struct LicenseRun: Decodable, Hashable {
  let text: String
  let url: String?
  let bold: Bool?
}

struct LicenseItem: Decodable, Hashable {
  struct Fact: Decodable, Hashable {
    let label: String
    let value: [LicenseRun]
  }
  struct LicenseText: Decodable, Hashable {
    let title: String
    let id: String
    let open: Bool
  }
  struct Note: Decodable, Hashable {
    let bullet: Bool
    let value: [LicenseRun]
  }
  struct Record: Decodable, Hashable {
    let group: String
    let name: String
    let lines: [[LicenseRun]]
  }
  let name: String
  let use: String
  let license: String
  let facts: [Fact]
  let texts: [LicenseText]
  let notes: [Note]
  let records: [Record]
}

private struct Licenses: Decodable {
  struct Group: Decodable {
    let title: String
    let items: [LicenseItem]
  }
  let groups: [Group]
  let texts: [String: String]
  let trademarks: String

  // Nil when it cannot be read.
  static let bundled: Licenses? = {
    guard let url = Bundle.main.url(forResource: "licenses", withExtension: "json"), let data = try? Data(contentsOf: url) else { return nil }
    return try? JSONDecoder().decode(Licenses.self, from: data)
  }()
}

// Which of 關於's sub pages is open.
enum LicensePage: Hashable {
  case list, item(LicenseItem)
}

// A row that opens a page.
struct LicenseRow<Label: View>: View {
  let license: String
  let open: () -> Void
  @ViewBuilder let label: () -> Label

  var body: some View {
    Button(action: open) {
      LabeledContent {
        HStack(spacing: 6) {
          Text(license)
          Image(systemName: "chevron.right").font(.caption.bold()).accessibilityHidden(true)
        }
      } label: {
        label()
      }
      .contentShape(Rectangle())
    }
    .buttonStyle(.plain)
  }
}

// Goes back from a sub page to the one it was opened from.
struct LicenseBackButton: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  let page: LicensePage
  let open: (LicensePage?) -> Void  // nil goes back to 關於

  var body: some View {
    Button { open(page == .list ? nil : .list) } label: {
      Label(interfaceText(page == .list ? "關於" : "授權", interfaceLanguage), systemImage: "chevron.left")
    }
    .help(interfaceText("返回", interfaceLanguage))
  }
}

// The sections of the settings form while a sub page is open.
struct LicensesForm: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }
  let page: LicensePage
  let open: (LicensePage?) -> Void

  var body: some View {
    // Before macOS 14 the window does not take SwiftUI's toolbar, so the button is in the page.
    if #unavailable(macOS 14) {
      LicenseBackButton(page: page, open: open).buttonStyle(.link)
    }
    switch page {
    case .list: list
    case .item(let item): details(item)
    }
  }

  private var source: some View {
    Link(ui("在 GitHub 查看原始檔案"), destination: URL(string: "https://github.com/KoukeNeko/Project-Key/blob/main/THIRD_PARTY_NOTICES.md")!)
  }

  @ViewBuilder private var list: some View {
    if let licenses = Licenses.bundled {
      ForEach(licenses.groups, id: \.title) { group in
        Section {
          ForEach(group.items, id: \.name) { item in
            LicenseRow(license: item.license) {
              open(.item(item))
            } label: {
              Text(item.name)
              Text(ui(item.use))
            }
            .id(item.name)
          }
        } header: {
          if !group.title.isEmpty { Text(ui(group.title)) }
        }
      }
      Section {
        source
      } footer: {
        Text(licenses.trademarks).frame(maxWidth: .infinity, alignment: .leading)
      }
    } else {
      LabeledContent {
        source
      } label: {
        Text(ui("無法讀取授權內容"))
        Text(ui("檔案可能已損壞，請重新安裝 Project Key"))
      }
    }
  }

  @ViewBuilder private func details(_ item: LicenseItem) -> some View {
    Section {
      ForEach(item.facts, id: \.label) { fact in
        LabeledContent { line(fact.value).multilineTextAlignment(.trailing) } label: { Text(ui(fact.label)) }
      }
    } header: {
      Text(ui(item.use)).font(.body).foregroundStyle(.secondary)
    }
    if !item.texts.isEmpty {
      Section(ui("授權條文")) {
        ForEach(item.texts, id: \.id) { text in
          LicenseTextRow(title: text.title, text: Licenses.bundled?.texts[text.id] ?? "", expanded: text.open)
        }
      }
    }
    if !item.notes.isEmpty {
      Section(ui("說明")) {
        VStack(alignment: .leading, spacing: 8) {
          ForEach(item.notes, id: \.self) { note in
            HStack(alignment: .firstTextBaseline, spacing: 6) {
              if note.bullet { Text("•").foregroundStyle(.secondary) }
              line(note.value)
            }
          }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
      }
    }
    if !item.records.isEmpty {
      Section(ui(item.texts.isEmpty ? "項目" : "來源")) {
        ForEach(Array(item.records.enumerated()), id: \.offset) { index, record in
          VStack(alignment: .leading, spacing: 2) {
            if !record.group.isEmpty, index == 0 || item.records[index - 1].group != record.group {
              Text(record.group).font(.caption).foregroundStyle(.secondary).padding(.bottom, 4)
            }
            Text(record.name).bold().textSelection(.enabled)
            ForEach(record.lines, id: \.self) { line($0).font(.caption).foregroundStyle(.secondary) }
          }
          .frame(maxWidth: .infinity, alignment: .leading)
        }
      }
    }
  }

  private func line(_ runs: [LicenseRun]) -> some View {
    let text = runs.reduce(into: AttributedString()) { text, run in
      var piece = AttributedString(run.text)
      piece.link = run.url.flatMap { URL(string: $0) }
      if run.bold == true { piece.inlinePresentationIntent = .stronglyEmphasized }
      text += piece
    }
    return Text(text).textSelection(.enabled).fixedSize(horizontal: false, vertical: true)
  }
}

// A license's text, as the file has it line for line: a row that opens it, and the text in a row of its own.
private struct LicenseTextRow: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  let title: String
  let text: String
  @State var expanded: Bool
  @State private var copied = "複製"

  var body: some View {
    HStack(spacing: 12) {
      Button { expanded.toggle() } label: {
        HStack(spacing: 8) {
          Image(systemName: "chevron.right")
            .font(.caption.bold())
            .rotationEffect(.degrees(expanded ? 90 : 0))
            .accessibilityHidden(true)
          Text(title)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .contentShape(Rectangle())
      }
      .buttonStyle(.plain)
      .accessibilityValue(interfaceText(expanded ? "已展開" : "已收合", interfaceLanguage))
      Button(interfaceText(copied, interfaceLanguage)) {
        NSPasteboard.general.clearContents()
        copied = NSPasteboard.general.setString(text, forType: .string) ? "已複製" : "無法複製"
      }
      .controlSize(.small)
      .accessibilityHint(title)
    }
    if expanded {
      Text(verbatim: text)
        .font(.system(.caption, design: .monospaced))
        .textSelection(.enabled)
        .fixedSize(horizontal: false, vertical: true)
        .frame(maxWidth: .infinity, alignment: .leading)
    }
  }
}
