// Types each test row into a text view through an installed macOS input method and records what it inserts.
//
//   ./build.sh                                          builds imedrive.app and imedrive-chat.app (../README.md)
//   imedrive.app/Contents/MacOS/imedrive --list         enabled input sources: id, name (listing needs no bundle id)
//   open -W -n imedrive.app --args --source <id> --rows <abs keys.tsv> --out <abs out.tsv> [--context] [--key-delay 25] [--commit return|none]
//
// Run it as an app, not as a bare `swiftc -o imedrive` executable: an input method sees a bare executable as a client
// without a bundle identifier, and some (善解 for one) then pause learning and do not read the text before the caret,
// so --context would have no effect on them. run.py launches the apps this way when --bin / --chat-bin end in .app.
//
// keys.tsv: id \t text_before \t keys, where keys are the row's reading on the standard (Daqian) layout as plain
// ASCII, the space bar for the first tone (run.py's to_keys). For every row the driver clears the view, puts
// text_before before the caret when --context is given, selects the input source, posts each key as a real key-down
// and key-up event to its own window (the path a keyboard takes: NSTextView -> NSTextInputContext -> the input
// method), presses Return to commit what is still being composed, waits until nothing is marked and the text has
// stopped changing, and writes id \t output \t ms. No candidate is ever chosen by hand.
//
// Each row is written and flushed as it finishes; ids already in the out file are skipped, so a stopped run resumes.
// Before each row the driver checks that its window is key and the input source is the one asked for; if either is
// wrong and one attempt to restore it fails, it exits 3 (someone else is using the Mac).
import AppKit
import Carbon

let usage = "usage: imedrive --list | --source <id> --rows <keys.tsv> --out <out.tsv> [--context] [--key-delay ms] [--commit return|none]"

// ANSI virtual key codes for the keys the Daqian layout uses.
let keyCodes: [Character: UInt16] = [
    "a": 0, "s": 1, "d": 2, "f": 3, "h": 4, "g": 5, "z": 6, "x": 7, "c": 8, "v": 9, "b": 11, "q": 12, "w": 13,
    "e": 14, "r": 15, "y": 16, "t": 17, "1": 18, "2": 19, "3": 20, "4": 21, "6": 22, "5": 23, "9": 25, "7": 26,
    "-": 27, "8": 28, "0": 29, "o": 31, "u": 32, "i": 34, "p": 35, "l": 37, "j": 38, "k": 40, ";": 41, ",": 43,
    "/": 44, "n": 45, "m": 46, ".": 47, " ": 49,
]
let returnKey: UInt16 = 36

func arg(_ name: String) -> String? {
    let a = CommandLine.arguments
    guard let i = a.firstIndex(of: name), i + 1 < a.count else { return nil }
    return a[i + 1]
}

func inputSources() -> [TISInputSource] {
    let list = TISCreateInputSourceList(nil, false).takeRetainedValue() as! [TISInputSource]
    return list.filter { src in
        guard let p = TISGetInputSourceProperty(src, kTISPropertyInputSourceIsSelectCapable) else { return false }
        return CFBooleanGetValue(Unmanaged<CFBoolean>.fromOpaque(p).takeUnretainedValue())
    }
}

func property(_ src: TISInputSource, _ key: CFString) -> String {
    guard let p = TISGetInputSourceProperty(src, key) else { return "" }
    return Unmanaged<CFString>.fromOpaque(p).takeUnretainedValue() as String
}

func select(_ id: String) -> Bool {
    guard let src = inputSources().first(where: { property($0, kTISPropertyInputSourceID) == id }) else { return false }
    return TISSelectInputSource(src) == noErr
}

func currentSource() -> String {
    property(TISCopyCurrentKeyboardInputSource().takeRetainedValue(), kTISPropertyInputSourceID)
}

/// Runs the main loop for `ms` milliseconds so the window and the input method can process what was posted.
// RunLoop.run(until:) alone never dequeues NSEvents, so posted keys would never reach the text view.
func pump(_ ms: Double) {
    let until = Date(timeIntervalSinceNow: ms / 1000)
    while let e = NSApp.nextEvent(matching: .any, until: until, inMode: .default, dequeue: true) { NSApp.sendEvent(e) }
}

final class Driver {
    let window: NSWindow
    let view: NSTextView

    init() {
        window = NSWindow(contentRect: NSRect(x: 200, y: 200, width: 900, height: 200),
                          styleMask: [.titled], backing: .buffered, defer: false)
        window.title = "imedrive"
        view = NSTextView(frame: window.contentView!.bounds)
        view.isRichText = false
        view.isAutomaticQuoteSubstitutionEnabled = false
        view.isAutomaticTextReplacementEnabled = false
        view.isAutomaticSpellingCorrectionEnabled = false
        view.isContinuousSpellCheckingEnabled = false
        window.contentView!.addSubview(view)
        window.makeKeyAndOrderFront(nil)
        window.makeFirstResponder(view)
        NSApp.activate(ignoringOtherApps: true)
        pump(500)
    }

    // Input Method Kit ignores events made with NSEvent.keyEvent(with:...); events backed by a CGEvent reach the input method.
    // They are posted to this app's own queue, so no Accessibility permission is needed.
    let eventSource = CGEventSource(stateID: .hidSystemState)
    func post(_ code: UInt16) {
        for down in [true, false] {
            let cg = CGEvent(keyboardEventSource: eventSource, virtualKey: code, keyDown: down)!
            cg.flags = []
            NSApp.postEvent(NSEvent(cgEvent: cg)!, atStart: false)
        }
    }

    /// Waits until the text and what of it is marked (being composed) have not changed for 500 ms, at most 4 s.
    func settle() {
        func state() -> String { view.string + "\u{0}" + NSStringFromRange(view.markedRange()) }
        let start = Date()
        var last = state(), since = Date()
        while Date().timeIntervalSince(start) < 4 {
            pump(10)
            let now = state()
            if now != last { last = now; since = Date() }
            if Date().timeIntervalSince(since) >= 0.5 { return }
        }
    }

    /// True when this window is key and `source` is the input source; otherwise tries once to make them so.
    func ready(for source: String) -> Bool {
        func ok() -> Bool { NSApp.isActive && window.isKeyWindow && currentSource() == source }
        if ok() { return true }
        NSApp.activate(ignoringOtherApps: true)
        window.makeKeyAndOrderFront(nil)
        window.makeFirstResponder(view)
        if currentSource() != source { _ = select(source) }
        pump(300)
        return ok()
    }

    func type(before: String, keys: String, delay: Double, commit: Bool) -> String {
        view.inputContext?.discardMarkedText()
        view.string = before
        view.setSelectedRange(NSRange(location: (before as NSString).length, length: 0))
        pump(30)
        for k in keys {
            guard let code = keyCodes[k] else { fatalError("no key code for \(k)") }
            post(code)
            pump(delay)
        }
        if commit {
            settle()
            if view.hasMarkedText() { post(returnKey); pump(delay) }
        }
        settle()
        var out = view.string
        if out.hasPrefix(before) { out.removeFirst(before.count) }
        return out.replacingOccurrences(of: "\n", with: "").replacingOccurrences(of: "\t", with: " ")
    }
}

let app = NSApplication.shared
app.setActivationPolicy(.regular)
app.finishLaunching()

if CommandLine.arguments.contains("--list") {
    for src in inputSources() {
        print("\(property(src, kTISPropertyInputSourceID))\t\(property(src, kTISPropertyLocalizedName))")
    }
    exit(0)
}
guard let source = arg("--source"), let rowsPath = arg("--rows"), let outPath = arg("--out") else {
    FileHandle.standardError.write((usage + "\n").data(using: .utf8)!)
    exit(2)
}
let delay = Double(arg("--key-delay") ?? "25")!
let commit = (arg("--commit") ?? "return") == "return"
let withContext = CommandLine.arguments.contains("--context")

let driver = Driver()
guard select(source) else { FileHandle.standardError.write("cannot select input source \(source)\n".data(using: .utf8)!); exit(1) }
pump(300)

let lines = try! String(contentsOfFile: rowsPath, encoding: .utf8).split(separator: "\n", omittingEmptySubsequences: true)
// A run stopped earlier left its finished rows here: keep them and type only the rest.
let previous = (try? String(contentsOfFile: outPath, encoding: .utf8)) ?? ""
let done = Set(previous.split(separator: "\n").dropFirst().map { String($0.prefix(while: { $0 != "\t" })) })
if previous.isEmpty { FileManager.default.createFile(atPath: outPath, contents: "id\toutput\tms\n".data(using: .utf8)) }
let out = FileHandle(forWritingAtPath: outPath)!
out.seekToEndOfFile()
if !done.isEmpty { FileHandle.standardError.write("resuming: \(done.count) rows already in \(outPath)\n".data(using: .utf8)!) }
for (n, line) in lines.enumerated() {
    let f = line.split(separator: "\t", omittingEmptySubsequences: false).map(String.init)
    if f[0] == "id" || done.contains(f[0]) { continue }
    guard driver.ready(for: source) else {
        let msg = "guard: before \(f[0]) the window is \(driver.window.isKeyWindow ? "" : "not ")key, app \(NSApp.isActive ? "" : "not ")active, source \(currentSource())\n"
        FileHandle.standardError.write(msg.data(using: .utf8)!)
        exit(3)
    }
    let t0 = Date()
    let text = driver.type(before: withContext ? f[1] : "", keys: f[2], delay: delay, commit: commit)
    let ms = Int(Date().timeIntervalSince(t0) * 1000)
    out.write("\(f[0])\t\(text)\t\(ms)\n".data(using: .utf8)!)
    out.synchronizeFile()
    if n % 50 == 0 { FileHandle.standardError.write("\(n)/\(lines.count) \(f[0]) \(text)\n".data(using: .utf8)!) }
}
out.closeFile()
