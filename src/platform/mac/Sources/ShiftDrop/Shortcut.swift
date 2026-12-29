import AppKit
import Carbon.HIToolbox

/// A system-wide keyboard shortcut (the Carbon hot key API: no Input Monitoring or Accessibility needed).
final class GlobalShortcut {
    /// Control-Shift-Space: the wheel on Finder's selection, like Ctrl+Shift+Space on Explorer's on Windows.
    static let finderSelection = GlobalShortcut(keyCode: UInt32(kVK_Space), modifiers: UInt32(controlKey | shiftKey))
    static let finderSelectionLabel = "\u{2303}\u{21E7}Space"

    var onPress: (() -> Void)?
    private let keyCode: UInt32, modifiers: UInt32
    private let id: UInt32
    private var ref: EventHotKeyRef?

    private static var nextId: UInt32 = 1
    private static var registered: [UInt32: GlobalShortcut] = [:]
    private static var handlerInstalled = false

    init(keyCode: UInt32, modifiers: UInt32) {
        self.keyCode = keyCode
        self.modifiers = modifiers
        id = GlobalShortcut.nextId
        GlobalShortcut.nextId += 1
    }

    /// False when the shortcut could not be had (another app holds it).
    @discardableResult
    func register() -> Bool {
        guard ref == nil else { return true }
        GlobalShortcut.installHandler()
        var hotKey: EventHotKeyRef?
        let status = RegisterEventHotKey(keyCode, modifiers, EventHotKeyID(signature: OSType(0x5344_6B79), id: id),   // 'SDky'
                                         GetEventDispatcherTarget(), 0, &hotKey)
        guard status == noErr, let hotKey else {
            print("shortcut: RegisterEventHotKey failed (\(status))")
            return false
        }
        ref = hotKey
        GlobalShortcut.registered[id] = self
        return true
    }

    func unregister() {
        guard let ref else { return }
        _ = UnregisterEventHotKey(ref)
        self.ref = nil
        GlobalShortcut.registered[id] = nil
    }

    private static func installHandler() {
        guard !handlerInstalled else { return }
        handlerInstalled = true
        var spec = EventTypeSpec(eventClass: OSType(kEventClassKeyboard), eventKind: UInt32(kEventHotKeyPressed))
        _ = InstallEventHandler(GetEventDispatcherTarget(), shortcutPressed, 1, &spec, nil, nil)
    }

    fileprivate static func pressed(_ id: UInt32) {
        guard let shortcut = registered[id] else { return }
        DispatchQueue.main.async { shortcut.onPress?() }
    }
}

/// The Carbon event handler (a C function: it captures nothing).
private func shortcutPressed(_ call: EventHandlerCallRef?, _ event: EventRef?, _ data: UnsafeMutableRawPointer?) -> OSStatus {
    var hotKey = EventHotKeyID()
    let status = GetEventParameter(event, EventParamName(kEventParamDirectObject), EventParamType(typeEventHotKeyID), nil,
                                   MemoryLayout<EventHotKeyID>.size, nil, &hotKey)
    guard status == noErr else { return status }
    GlobalShortcut.pressed(hotKey.id)
    return noErr
}

/// The files selected in the front Finder window, read with AppleScript (needs the Automation permission for Finder,
/// which macOS asks for the first time; Info.plist carries NSAppleEventsUsageDescription).
enum FinderSelection {
    static let finderId = "com.apple.finder"

    static let script = """
    tell application "Finder" to set picked to selection as alias list
    set out to ""
    repeat with f in picked
        set out to out & POSIX path of (f as alias) & linefeed
    end repeat
    return out
    """

    enum Outcome: Equatable {
        case files([URL])
        case problem(String)
    }

    /// One POSIX path per line (the script's answer) as file URLs; folders keep their trailing slash.
    static func parse(_ text: String) -> [URL] {
        text.split(separator: "\n").map(String.init).filter { !$0.isEmpty }.map { URL(fileURLWithPath: $0) }
    }

    static func read() -> Outcome {
        guard let runner = NSAppleScript(source: Self.script) else { return .problem("Couldn\u{2019}t read Finder\u{2019}s selection") }
        var error: NSDictionary?
        let answer = runner.executeAndReturnError(&error)
        if let error {
            let code = error[NSAppleScript.errorNumber] as? Int ?? 0
            if code == -1743 {   // errAEEventNotPermitted: Automation is off for ShiftDrop › Finder
                return .problem("Allow ShiftDrop to control Finder: System Settings \u{203A} Privacy & Security \u{203A} Automation")
            }
            return .problem("Couldn\u{2019}t read Finder\u{2019}s selection")
        }
        return .files(parse(answer.stringValue ?? ""))
    }
}

private var clickOutsideMonitor: Any?

extension AppDelegate {
    /// Control-Shift-Space: the wheel opens at the pointer on Finder's selection, in click mode (point at a slice,
    /// click it; click outside or press Esc to close).
    func openWheelOnFinderSelection() {
        guard !controller.visible else { return }
        guard NSWorkspace.shared.frontmostApplication?.bundleIdentifier == FinderSelection.finderId else {
            showMessage("Select files in Finder, then press \(GlobalShortcut.finderSelectionLabel)")
            return
        }
        switch FinderSelection.read() {
        case .problem(let message):
            showMessage(message)
        case .files(let urls):
            guard !urls.isEmpty else {
                showMessage("Select files in Finder, then press \(GlobalShortcut.finderSelectionLabel)")
                return
            }
            controller.show(at: NSEvent.mouseLocation)
            guard controller.view.openForClick(files: urls) else {
                controller.hide()
                showMessage("Nothing on the wheel for these files")
                return
            }
            if clickOutsideMonitor == nil {
                // A click in another app closes the wheel (a global monitor sees those, never our own).
                clickOutsideMonitor = NSEvent.addGlobalMonitorForEvents(matching: [.leftMouseDown, .rightMouseDown]) { [weak self] _ in
                    self?.controller.hide()
                }
            }
        }
    }

    /// The wheel closed: stop watching for clicks in other apps.
    func endClickMode() {
        if let m = clickOutsideMonitor { NSEvent.removeMonitor(m); clickOutsideMonitor = nil }
    }
}
