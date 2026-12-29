// Text snippets (#275) manager, add/edit sheet, and RFC 4180 CSV import preview for macOS Settings.
import AppKit
import SwiftUI

private var maxSnippetCount: Int { Int(PKMaxSnippetCount()) }

struct TextSnippetItem: Decodable, Identifiable, Hashable {
  let code: String
  let text: String
  var id: String { code }
}

private struct CsvPreviewRow: Decodable, Identifiable {
  let line: Int
  let code: String
  let text: String
  let existingText: String
  let kind: Int  // 0 add, 1 duplicate, 2 error
  let error: String
  var id: String { "\(line):\(code):\(kind)" }
}

private struct CsvPreviewPayload: Decodable {
  let status: Int
  let error: String
  let detectedHeader: Bool
  let addCount: Int
  let duplicateCount: Int
  let errorCount: Int
  let rows: [CsvPreviewRow]
}

private struct SnippetEditTarget: Identifiable {
  let id = UUID()
  let originalCode: String?  // nil when adding a new snippet
  let initialCode: String
  let initialText: String
}

private struct CsvImportSession: Identifiable {
  let id = UUID()
  let fileName: String
  let data: Data
  let detectedHeader: Bool
}

struct SnippetsManagerView: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }
  private func ui(_ source: String, _ args: String...) -> String {
    var result = ui(source)
    for arg in args {
      if let range = result.range(of: "%s") {
        result.replaceSubrange(range, with: arg)
      }
    }
    return result
  }

  let enabled: Bool

  @State private var snippets: [TextSnippetItem] = []
  @State private var rawOriginal = ""
  @State private var loaded = false
  @State private var query = ""
  @State private var loadError: String?
  @State private var actionError: String?
  @State private var storageUnavailable = false
  @State private var authorizingStorage = false
  @State private var editTarget: SnippetEditTarget?
  @State private var importSession: CsvImportSession?
  @State private var confirmingClear = false

  private var filtered: [TextSnippetItem] {
    let trimmed = query.trimmingCharacters(in: .whitespacesAndNewlines)
    guard !trimmed.isEmpty else { return snippets }
    return snippets.filter {
      $0.code.localizedCaseInsensitiveContains(trimmed) || $0.text.localizedCaseInsensitiveContains(trimmed)
    }
  }

  private func reload() {
    loadError = nil
    var raw: NSString = ""
    var err: NSString = ""
    if let data = PKLoadSnippets(&raw, &err),
       let decoded = try? JSONDecoder().decode([TextSnippetItem].self, from: data) {
      snippets = decoded
      rawOriginal = raw as String
      loaded = true
    } else {
      loaded = false
      snippets = []
      rawOriginal = ""
      loadError = (err as String).isEmpty ? "無法讀取文字範本" : (err as String)
    }
  }

  @discardableResult
  private func persist(_ updated: [TextSnippetItem]) -> String? {
    guard loaded else {
      reload()
      let key = loadError ?? "詞庫已在其他視窗或輸入法中更新。請先複製變更，再重新開啟詞庫。"
      actionError = key
      return key
    }
    var savedRaw: NSString = rawOriginal as NSString
    var err: NSString = ""
    let ok = PKSaveSnippets(rawOriginal, updated.map(\.code), updated.map(\.text), &savedRaw, &err)
    if ok {
      snippets = updated
      rawOriginal = savedRaw as String
      actionError = nil
      return nil
    }
    let key = (err as String).isEmpty ? "無法儲存文字範本" : (err as String)
    storageUnavailable = PKStorageUnavailable()
    actionError = key
    reload()
    return key
  }

  private func startImportCsv() {
    var fileName: NSString = ""
    var err: NSString = ""
    guard let data = PKPickAndReadCsvFile(&fileName, &err) else {
      if !(err as String).isEmpty { actionError = err as String }
      return
    }
    let detected = PKDetectSnippetCsvHeader(data)
    let previewData = PKPreviewSnippetsCsv(data, snippets.map(\.code), snippets.map(\.text), detected)
    if let previewData, let payload = try? JSONDecoder().decode(CsvPreviewPayload.self, from: previewData),
       payload.status != 0 {
      actionError = payload.error.isEmpty ? "無法讀取文字範本" : payload.error
      return
    }
    actionError = nil
    importSession = CsvImportSession(fileName: fileName as String, data: data, detectedHeader: detected)
  }

  private func exportCsv() {
    let csv = PKFormatSnippetsCsv(snippets.map(\.code), snippets.map(\.text))
    var err: NSString = ""
    if !PKSaveCsvFile(csv, "snippets.csv", &err), !(err as String).isEmpty {
      actionError = err as String
    }
  }

  private func firstLinePreview(_ text: String) -> (String, Int) {
    let lines = text.split(separator: "\n", omittingEmptySubsequences: false)
    let first = lines.first.map(String.init) ?? text
    return (first, lines.count)
  }

  var body: some View {
    Section {
      if storageUnavailable {
        HStack(spacing: 8) {
          Image(systemName: "key.fill").foregroundStyle(.orange)
          Text(ui("請先授權存取鑰匙圈，才能讀寫加密的文字範本。")).font(.callout)
          Spacer()
          Button(ui("授權存取鑰匙圈…")) {
            authorizingStorage = true
            PKRequestStorage(true) { ready in
              storageUnavailable = !ready
              authorizingStorage = false
              if ready {
                actionError = nil
                reload()
              }
            }
          }
          .buttonStyle(.borderedProminent)
          .disabled(authorizingStorage)
        }
      } else if let actionError {
        HStack(spacing: 8) {
          Image(systemName: "exclamationmark.triangle.fill").foregroundStyle(.red)
          Text(ui(actionError)).font(.callout)
          Spacer()
          Button(ui("重試")) { reload() }
        }
      }

      HStack(spacing: 8) {
        TextField("", text: $query, prompt: Text(ui("搜尋代碼或內容…")))
          .labelsHidden()
          .textFieldStyle(.roundedBorder)
        Button {
          editTarget = SnippetEditTarget(originalCode: nil, initialCode: "", initialText: "")
        } label: {
          Label(ui("新增"), systemImage: "plus")
        }
        .buttonStyle(.borderedProminent)
        .disabled(storageUnavailable || loadError != nil)
        Button(ui("匯入 CSV…"), action: startImportCsv)
          .disabled(storageUnavailable || loadError != nil)
        Menu {
          Button(ui("匯出 CSV…"), action: exportCsv).disabled(snippets.isEmpty)
          Divider()
          Button(ui("全部清除…"), role: .destructive) { confirmingClear = true }.disabled(snippets.isEmpty)
        } label: {
          Image(systemName: "ellipsis.circle")
            .accessibilityLabel(ui("更多選項"))
        }
        .menuStyle(.borderlessButton)
        .menuIndicator(.hidden)
        .fixedSize()
        .disabled(storageUnavailable || loadError != nil)
      }

      if let loadError {
        if !storageUnavailable {
          VStack(spacing: 8) {
            Text(ui(loadError)).foregroundStyle(.secondary)
            Button(ui("重試"), action: reload)
          }
          .frame(maxWidth: .infinity)
          .padding(.vertical, 20)
        }
      } else if snippets.isEmpty {
        VStack(spacing: 8) {
          Text(ui("尚未建立文字範本")).font(.headline)
          Text(ui("建立代碼與常用文字的對應，例如輸入 ad 按 Tab 即展開為完整住址。"))
            .font(.caption)
            .foregroundStyle(.secondary)
            .multilineTextAlignment(.center)
          HStack(spacing: 8) {
            Button(ui("新增文字範本")) {
              editTarget = SnippetEditTarget(originalCode: nil, initialCode: "", initialText: "")
            }
            .buttonStyle(.borderedProminent)
            .disabled(storageUnavailable)
            Button(ui("匯入 CSV…"), action: startImportCsv)
              .disabled(storageUnavailable)
          }
          .padding(.top, 4)
        }
        .frame(maxWidth: .infinity)
        .padding(.vertical, 20)
      } else if filtered.isEmpty {
        Text(ui("沒有符合的文字範本"))
          .foregroundStyle(.secondary)
          .frame(maxWidth: .infinity)
          .padding(.vertical, 16)
      } else {
        ForEach(filtered) { item in
          let (firstLine, lineCount) = firstLinePreview(item.text)
          HStack(spacing: 10) {
            Text(verbatim: item.code)
              .font(.system(.body, design: .monospaced).weight(.semibold))
              .lineLimit(1)
              .truncationMode(.tail)
              .padding(.horizontal, 8)
              .padding(.vertical, 3)
              .frame(minWidth: 72, maxWidth: 112)
              .background(Color.secondary.opacity(0.14), in: RoundedRectangle(cornerRadius: 6))
              .help(item.code)
            HStack(spacing: 6) {
              Text(verbatim: firstLine)
                .lineLimit(1)
                .truncationMode(.tail)
              if lineCount > 1 {
                Text(ui("%s 行", String(lineCount)))
                  .font(.caption2)
                  .foregroundStyle(.secondary)
                  .padding(.horizontal, 5)
                  .padding(.vertical, 1)
                  .background(Color.secondary.opacity(0.12), in: RoundedRectangle(cornerRadius: 4))
              }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            Button {
              editTarget = SnippetEditTarget(originalCode: item.code, initialCode: item.code, initialText: item.text)
            } label: {
              Image(systemName: "pencil")
            }
            .buttonStyle(.borderless)
            .help(ui("編輯"))
            .accessibilityLabel(ui("編輯"))
            Button {
              persist(snippets.filter { $0.code != item.code })
            } label: {
              Image(systemName: "trash")
            }
            .buttonStyle(.borderless)
            .help(ui("刪除"))
            .accessibilityLabel(ui("刪除"))
          }
          .contentShape(Rectangle())
          .onTapGesture(count: 2) {
            editTarget = SnippetEditTarget(originalCode: item.code, initialCode: item.code, initialText: item.text)
          }
        }
      }

      HStack {
        Text(query.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
             ? ui("共 %s 筆範本", String(snippets.count))
             : ui("顯示 %s / %s 筆", String(filtered.count), String(snippets.count)))
        Spacer()
        Text(ui("本機加密儲存"))
      }
      .font(.caption)
      .foregroundStyle(.secondary)
    } header: {
      Text(ui("範本清單"))
    }
    .opacity(enabled ? 1 : 0.65)
    .onAppear {
      storageUnavailable = PKStorageUnavailable()
      reload()
    }
    .onReceive(NotificationCenter.default.publisher(for: Notification.Name("PKStorageFinished"))) { _ in
      storageUnavailable = PKStorageUnavailable()
      if !storageUnavailable {
        actionError = nil
        reload()
      }
    }
    .sheet(item: $editTarget) { target in
      SnippetEditorSheet(target: target, existingCodes: Set(snippets.map(\.code)), existingCount: snippets.count, loaded: loaded, onReload: reload) { code, text in
        var updated = snippets
        if let original = target.originalCode, let idx = updated.firstIndex(where: { $0.code == original }) {
          updated[idx] = TextSnippetItem(code: code, text: text)
        } else {
          updated.append(TextSnippetItem(code: code, text: text))
        }
        return persist(updated)
      }
    }
    .sheet(item: $importSession) { session in
      CsvImportPreviewSheet(session: session, existing: snippets, loaded: loaded, onReload: reload) { merged in
        persist(merged)
      }
    }
    .alert(ui("清除所有文字範本？"), isPresented: $confirmingClear) {
      Button(ui("清除"), role: .destructive) { persist([]) }
      Button(ui("取消"), role: .cancel) {}
    } message: {
      Text(ui("此操作無法復原。"))
    }
  }
}

private struct SnippetEditorSheet: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }
  private func ui(_ source: String, _ arg: String) -> String {
    ui(source).replacingOccurrences(of: "%s", with: arg)
  }

  @Environment(\.dismiss) private var dismiss
  let target: SnippetEditTarget
  let existingCodes: Set<String>
  let existingCount: Int
  let loaded: Bool
  let onReload: () -> Void
  let onSave: (String, String) -> String?

  @State private var code: String
  @State private var text: String
  @State private var saveErrorKey: String?

  init(target: SnippetEditTarget, existingCodes: Set<String>, existingCount: Int, loaded: Bool,
       onReload: @escaping () -> Void, onSave: @escaping (String, String) -> String?) {
    self.target = target
    self.existingCodes = existingCodes
    self.existingCount = existingCount
    self.loaded = loaded
    self.onReload = onReload
    self.onSave = onSave
    _code = State(initialValue: target.initialCode)
    _text = State(initialValue: target.initialText)
  }

  private var atLimit: Bool { target.originalCode == nil && existingCount >= maxSnippetCount }

  private var normalizedCode: String { PKNormalizeSnippetCode(code) }

  private var codeError: String? {
    if atLimit { return ui("已達範本數量上限（5,000 筆）") }
    if let err = PKValidateSnippetCode(code) { return ui(err) }
    if normalizedCode != target.originalCode && existingCodes.contains(normalizedCode) {
      return ui("代碼「%s」已存在", normalizedCode)
    }
    return nil
  }

  private var textError: String? {
    guard let err = PKValidateSnippetText(text) else { return nil }
    return ui(err)
  }

  private var canSave: Bool { loaded && codeError == nil && textError == nil }

  var body: some View {
    VStack(alignment: .leading, spacing: 14) {
      Text(ui(target.originalCode == nil ? "新增文字範本" : "編輯文字範本"))
        .font(.headline)

      VStack(alignment: .leading, spacing: 4) {
        Text(ui("代碼")).font(.subheadline.weight(.medium))
        TextField("", text: $code, prompt: Text(ui("例如 ad、mail、;addr")))
          .labelsHidden()
          .font(.system(.body, design: .monospaced))
          .textFieldStyle(.roundedBorder)
        if (atLimit || !code.isEmpty), let err = codeError {
          Text(err).font(.caption).foregroundStyle(.red)
        } else {
          Text(ui("限 1–64 字元英數與半形符號，不可含空白；不分大小寫"))
            .font(.caption).foregroundStyle(.secondary)
        }
      }

      VStack(alignment: .leading, spacing: 4) {
        Text(ui("範本內容")).font(.subheadline.weight(.medium))
        TextEditor(text: $text)
          .font(.body)
          .frame(minHeight: 130)
          .overlay(RoundedRectangle(cornerRadius: 6).stroke(Color.secondary.opacity(0.25)))
        HStack {
          if !text.isEmpty, let err = textError {
            Text(err).foregroundStyle(.red)
          } else {
            Text(ui("支援多行文字、中英文與表情符號")).foregroundStyle(.secondary)
          }
          Spacer()
          Text("\(text.utf8.count) / 4096").foregroundStyle(.secondary).monospacedDigit()
        }
        .font(.caption)
      }

      if let saveErrorKey {
        Text(ui(saveErrorKey)).font(.caption).foregroundStyle(.red)
      }

      HStack {
        if !loaded {
          Button(ui("重試")) {
            onReload()
            saveErrorKey = nil
          }
        }
        Spacer()
        Button(ui("取消")) { dismiss() }.keyboardShortcut(.cancelAction)
        Button(ui("儲存")) {
          guard canSave else { return }
          if let err = onSave(normalizedCode, text) {
            saveErrorKey = err
          } else {
            dismiss()
          }
        }
        .buttonStyle(.borderedProminent)
        .disabled(!canSave)
        .keyboardShortcut(.defaultAction)
      }
    }
    .padding(20)
    .frame(width: 480)
  }
}

private struct CsvImportPreviewSheet: View {
  @AppStorage("InterfaceLanguage") private var interfaceLanguage = 0
  private func ui(_ source: String) -> String { interfaceText(source, interfaceLanguage) }
  private func ui(_ source: String, _ args: String...) -> String {
    var result = ui(source)
    for arg in args {
      if let range = result.range(of: "%s") {
        result.replaceSubrange(range, with: arg)
      }
    }
    return result
  }

  @Environment(\.dismiss) private var dismiss
  let session: CsvImportSession
  let existing: [TextSnippetItem]
  let loaded: Bool
  let onReload: () -> Void
  let onImport: ([TextSnippetItem]) -> String?

  @State private var skipHeader: Bool
  @State private var policy = 0  // 0 skip, 1 overwrite, 2 replaceAll
  @State private var preview: CsvPreviewPayload?
  @State private var importErrorKey: String?

  init(session: CsvImportSession, existing: [TextSnippetItem], loaded: Bool,
       onReload: @escaping () -> Void, onImport: @escaping ([TextSnippetItem]) -> String?) {
    self.session = session
    self.existing = existing
    self.loaded = loaded
    self.onReload = onReload
    self.onImport = onImport
    _skipHeader = State(initialValue: session.detectedHeader)
  }

  private func recompute() {
    guard let data = PKPreviewSnippetsCsv(session.data, existing.map(\.code), existing.map(\.text), skipHeader),
          let decoded = try? JSONDecoder().decode(CsvPreviewPayload.self, from: data) else {
      preview = nil
      return
    }
    preview = decoded
  }

  private var writeCount: Int {
    guard let preview, preview.status == 0 else { return 0 }
    return policy == 0 ? preview.addCount : preview.addCount + preview.duplicateCount
  }

  private var exceedsLimit: Bool {
    guard let preview, preview.status == 0 else { return false }
    let resultingCount = policy == 2 ? (preview.addCount + preview.duplicateCount)
                                     : (existing.count + preview.addCount)
    return resultingCount > maxSnippetCount
  }

  private var omittedRowCount: Int {
    guard let preview, preview.status == 0 else { return 0 }
    let total = preview.addCount + preview.duplicateCount + preview.errorCount
    return max(0, total - preview.rows.count)
  }

  private func badgeText(for row: CsvPreviewRow) -> (String, Color) {
    switch row.kind {
    case 0: return (ui("新增"), .green)
    case 1:
      if policy == 0 { return (ui("略過"), .secondary) }
      if policy == 1 { return (ui("覆蓋"), .orange) }
      return (ui("取代"), .orange)
    default: return (ui("錯誤"), .red)
    }
  }

  var body: some View {
    VStack(alignment: .leading, spacing: 12) {
      VStack(alignment: .leading, spacing: 2) {
        Text(ui("匯入 CSV 預覽")).font(.headline)
        Text(verbatim: session.fileName).font(.caption).foregroundStyle(.secondary)
      }

      if let preview {
        if preview.status == 0 || preview.status == 3 {
          Toggle(ui("略過首列標題"), isOn: $skipHeader)
        }
        if preview.status != 0 {
          Text(ui(preview.error)).foregroundStyle(.red)
        } else {
          HStack(spacing: 8) {
            Text(ui("可新增 %s 筆", String(preview.addCount)))
              .font(.caption.weight(.semibold))
              .padding(.horizontal, 8).padding(.vertical, 3)
              .background(Color.green.opacity(0.16), in: RoundedRectangle(cornerRadius: 6))
              .foregroundStyle(.green)
            if preview.duplicateCount > 0 {
              Text(ui("代碼重複 %s 筆", String(preview.duplicateCount)))
                .font(.caption.weight(.semibold))
                .padding(.horizontal, 8).padding(.vertical, 3)
                .background(Color.orange.opacity(0.16), in: RoundedRectangle(cornerRadius: 6))
                .foregroundStyle(.orange)
            }
            if preview.errorCount > 0 {
              Text(ui("格式略過 %s 筆", String(preview.errorCount)))
                .font(.caption.weight(.semibold))
                .padding(.horizontal, 8).padding(.vertical, 3)
                .background(Color.red.opacity(0.14), in: RoundedRectangle(cornerRadius: 6))
                .foregroundStyle(.red)
            }
          }

          VStack(alignment: .leading, spacing: 8) {
            if preview.duplicateCount > 0 || !existing.isEmpty {
              Picker(ui("遇到重複代碼時的處理方式"), selection: $policy) {
                Text(ui("略過重複（保留現有）")).tag(0)
                Text(ui("覆蓋現有項目")).tag(1)
                Text(ui("取代全部現有範本")).tag(2)
              }
            }
            if exceedsLimit {
              Text(ui("已達範本數量上限（5,000 筆）"))
                .font(.caption)
                .foregroundStyle(.red)
            } else if policy == 2 && !existing.isEmpty {
              Text(ui("將清除目前既有的 %s 筆範本，僅保留此次匯入的有效項目。", String(existing.count)))
                .font(.caption)
                .foregroundStyle(.orange)
            }
          }

          List {
            ForEach(preview.rows) { row in
              let (label, color) = badgeText(for: row)
              HStack(spacing: 8) {
                Text(label)
                  .font(.caption2.weight(.semibold))
                  .foregroundStyle(color)
                  .padding(.horizontal, 6).padding(.vertical, 2)
                  .background(color.opacity(0.14), in: Capsule())
                  .frame(width: 52)
                Text(verbatim: row.code.isEmpty ? "—" : row.code)
                  .font(.system(.callout, design: .monospaced).weight(.semibold))
                  .lineLimit(1)
                  .frame(width: 84, alignment: .leading)
                VStack(alignment: .leading, spacing: 2) {
                  if row.kind == 2 {
                    Text(ui("第 %s 行：%s", String(row.line), ui(row.error)))
                      .font(.callout)
                      .foregroundStyle(.red)
                  } else {
                    Text(verbatim: row.text.replacingOccurrences(of: "\n", with: " ↵ "))
                      .font(.callout)
                      .lineLimit(1)
                    if row.kind == 1 && !row.existingText.isEmpty {
                      let prefix = policy == 0 ? "保留：%s" : "原：%s"
                      Text(ui(prefix, row.existingText.replacingOccurrences(of: "\n", with: " ↵ ")))
                        .font(.caption)
                        .foregroundStyle(.secondary)
                        .lineLimit(1)
                    }
                  }
                }
              }
            }
            if omittedRowCount > 0 {
              Text(ui("尚有 %s 筆未顯示", String(omittedRowCount)))
                .font(.caption)
                .foregroundStyle(.secondary)
                .frame(maxWidth: .infinity, alignment: .center)
            }
          }
          .frame(minHeight: 220)
        }
      }

      if let importErrorKey {
        Text(ui(importErrorKey)).font(.caption).foregroundStyle(.red)
      }

      HStack {
        if !loaded {
          Button(ui("重試")) {
            onReload()
            importErrorKey = nil
          }
        }
        Spacer()
        Button(ui("取消")) { dismiss() }.keyboardShortcut(.cancelAction)
        Button(ui(policy == 2 ? "取代並匯入 %s 筆範本" : "匯入 %s 筆範本", String(writeCount))) {
          guard loaded else { return }
          guard let data = PKApplySnippetsCsvImport(session.data, existing.map(\.code), existing.map(\.text), skipHeader, policy),
                let merged = try? JSONDecoder().decode([TextSnippetItem].self, from: data) else {
            importErrorKey = exceedsLimit ? "已達範本數量上限（5,000 筆）" : "無法儲存文字範本"
            return
          }
          if let err = onImport(merged) {
            importErrorKey = err
          } else {
            dismiss()
          }
        }
        .buttonStyle(.borderedProminent)
        .disabled(!loaded || writeCount == 0 || exceedsLimit)
        .keyboardShortcut(.defaultAction)
      }
    }
    .padding(20)
    .frame(width: 560, height: 520)
    .onAppear(perform: recompute)
    .onChange(of: skipHeader) { _ in recompute() }
    .onChange(of: existing) { _ in recompute() }
    .onChange(of: loaded) { _ in recompute() }
  }
}
