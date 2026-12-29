import AppKit

// The parts every media editor (photo, video, audio) shares, and nothing about pictures or timelines:
// the window with its tool tabs, a side panel, Cancel and Save; an undo stack of whole editor states;
// and a small options prompt for the tools that only need a choice or two before they run.

/// Undo and redo for an editor whose whole state is one value: each change pushes the state before it.
struct EditStack<State> {
    private(set) var undos: [State] = []
    private(set) var redos: [State] = []
    let limit: Int

    init(limit: Int = 200) { self.limit = limit }

    var canUndo: Bool { !undos.isEmpty }
    var canRedo: Bool { !redos.isEmpty }

    mutating func push(_ before: State) {
        undos.append(before)
        if undos.count > limit { undos.removeFirst(undos.count - limit) }
        redos.removeAll()
    }

    /// The state to go back to, given the one shown now (which Redo brings back).
    mutating func undo(_ current: State) -> State? {
        guard let state = undos.popLast() else { return nil }
        redos.append(current)
        return state
    }

    mutating func redo(_ current: State) -> State? {
        guard let state = redos.popLast() else { return nil }
        undos.append(current)
        return state
    }
}

/// An editor window: tool tabs on top, the editor's view in the middle, the tab's controls on the right, and a
/// status line with Cancel and Save at the bottom. ⌘Z and ⇧⌘Z go to `onUndo` and `onRedo`, ⌘S and Return save,
/// Esc and the close button cancel. The window keeps itself alive while it is open.
final class MediaEditorChrome: NSObject, NSWindowDelegate {
    let window: NSWindow
    var onTab: ((Int) -> Void)?
    var onSave: (() -> Void)?
    var onUndo: (() -> Void)?
    var onRedo: (() -> Void)?
    var onClose: (() -> Void)?            // closed without saving

    private let tabs: NSSegmentedControl
    private let side = NSStackView()
    private let status = NSTextField(labelWithString: "")
    private let saveButton = NSButton(title: "Save", target: nil, action: nil)
    private var saved = false
    private static var open: [MediaEditorChrome] = []

    static let sideWidth: CGFloat = 250

    init(title: String, tabs names: [String], selected: Int, content: NSView) {
        let w = ChromeWindow(contentRect: NSRect(x: 0, y: 0, width: 1100, height: 720),
                             styleMask: [.titled, .closable, .resizable, .miniaturizable], backing: .buffered, defer: false)
        w.title = title
        w.minSize = NSSize(width: 760, height: 480)
        w.isReleasedWhenClosed = false
        window = w
        tabs = NSSegmentedControl(labels: names, trackingMode: .selectOne, target: nil, action: nil)
        super.init()
        tabs.selectedSegment = max(0, min(selected, names.count - 1))
        tabs.target = self
        tabs.action = #selector(tabChanged)
        tabs.isHidden = names.count < 2

        side.orientation = .vertical
        side.alignment = .leading
        side.spacing = 10
        side.edgeInsets = NSEdgeInsets(top: 4, left: 0, bottom: 4, right: 0)

        status.textColor = .secondaryLabelColor
        status.lineBreakMode = .byTruncatingTail
        let cancel = NSButton(title: "Cancel", target: self, action: #selector(cancelClicked))
        cancel.keyEquivalent = "\u{1b}"
        saveButton.target = self
        saveButton.action = #selector(saveClicked)
        saveButton.keyEquivalent = "\r"

        let root = NSView()
        for v in [tabs, content, side, status, cancel, saveButton] as [NSView] {
            v.translatesAutoresizingMaskIntoConstraints = false
            root.addSubview(v)
        }
        NSLayoutConstraint.activate([
            tabs.topAnchor.constraint(equalTo: root.topAnchor, constant: 12),
            tabs.centerXAnchor.constraint(equalTo: root.centerXAnchor),
            content.topAnchor.constraint(equalTo: tabs.isHidden ? root.topAnchor : tabs.bottomAnchor, constant: 12),
            content.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 12),
            content.trailingAnchor.constraint(equalTo: side.leadingAnchor, constant: -14),
            content.bottomAnchor.constraint(equalTo: saveButton.topAnchor, constant: -12),
            side.topAnchor.constraint(equalTo: content.topAnchor),
            side.trailingAnchor.constraint(equalTo: root.trailingAnchor, constant: -14),
            side.widthAnchor.constraint(equalToConstant: Self.sideWidth),
            side.bottomAnchor.constraint(lessThanOrEqualTo: content.bottomAnchor),
            saveButton.trailingAnchor.constraint(equalTo: root.trailingAnchor, constant: -14),
            saveButton.bottomAnchor.constraint(equalTo: root.bottomAnchor, constant: -12),
            saveButton.widthAnchor.constraint(greaterThanOrEqualToConstant: 90),
            cancel.trailingAnchor.constraint(equalTo: saveButton.leadingAnchor, constant: -8),
            cancel.centerYAnchor.constraint(equalTo: saveButton.centerYAnchor),
            cancel.widthAnchor.constraint(greaterThanOrEqualToConstant: 90),
            status.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 14),
            status.trailingAnchor.constraint(lessThanOrEqualTo: cancel.leadingAnchor, constant: -12),
            status.centerYAnchor.constraint(equalTo: saveButton.centerYAnchor),
        ])
        w.contentView = root
        w.delegate = self
        w.keys = { [weak self] event in self?.key(event) ?? false }
    }

    var selectedTab: Int {
        get { tabs.selectedSegment }
        set { tabs.selectedSegment = newValue; onTab?(newValue) }
    }

    /// The tab's controls, top to bottom.
    func setSide(_ views: [NSView]) {
        side.arrangedSubviews.forEach { side.removeArrangedSubview($0); $0.removeFromSuperview() }
        for v in views {
            side.addArrangedSubview(v)
            if v is NSSlider || v is NSPopUpButton || v is NSSegmentedControl || v is NSBox {
                v.widthAnchor.constraint(equalToConstant: Self.sideWidth).isActive = true
            }
        }
    }

    func setStatus(_ text: String) { status.stringValue = text }
    func setSaveEnabled(_ on: Bool) { saveButton.isEnabled = on }
    var saveTitle: String {
        get { saveButton.title }
        set { saveButton.title = newValue }
    }

    func show() {
        Self.open.append(self)
        window.center()
        NSApp.activate(ignoringOtherApps: true)
        window.makeKeyAndOrderFront(nil)
        onTab?(tabs.selectedSegment)
    }

    /// Closes the window after a save (no `onClose`).
    func finish() {
        saved = true
        window.close()
    }

    @objc private func tabChanged() { onTab?(tabs.selectedSegment) }
    @objc private func saveClicked() { if saveButton.isEnabled { onSave?() } }
    @objc private func cancelClicked() { window.close() }

    private func key(_ event: NSEvent) -> Bool {
        let flags = event.modifierFlags.intersection(.deviceIndependentFlagsMask)
        guard flags.contains(.command), let key = event.charactersIgnoringModifiers?.lowercased() else { return false }
        switch key {
        case "z": if flags.contains(.shift) { onRedo?() } else { onUndo?() }; return true
        case "s": saveClicked(); return true
        case "w": window.close(); return true
        default: return false
        }
    }

    func windowWillClose(_ notification: Notification) {
        if !saved { onClose?() }
        onTab = nil; onSave = nil; onUndo = nil; onRedo = nil; onClose = nil
        DispatchQueue.main.async { Self.open.removeAll { $0 === self } }
    }

    // MARK: Small controls for side panels

    static func label(_ text: String, bold: Bool = false) -> NSTextField {
        let l = NSTextField(wrappingLabelWithString: text)
        l.font = bold ? .boldSystemFont(ofSize: NSFont.systemFontSize) : .systemFont(ofSize: NSFont.smallSystemFontSize)
        if !bold { l.textColor = .secondaryLabelColor }
        l.preferredMaxLayoutWidth = sideWidth
        return l
    }

    static func button(_ title: String, _ target: AnyObject, _ action: Selector) -> NSButton {
        NSButton(title: title, target: target, action: action)
    }
}

private final class ChromeWindow: NSWindow {
    var keys: ((NSEvent) -> Bool)?
    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        if keys?(event) == true { return true }
        return super.performKeyEquivalent(with: event)
    }
}

/// One question of a tool that runs straight away once it is answered (Normalize's loudness, Split's parts...).
struct EditorOption {
    enum Kind {
        case choice([(id: String, label: String)], initial: String)
        case number(initial: Double, min: Double, max: Double)
    }
    let key: String
    let label: String
    let kind: Kind
}

enum EditorPrompt {
    /// Asks every option in one small window; nil when cancelled. Choices come back as their id, numbers as Double
    /// (clamped to their range).
    static func ask(title: String, message: String, options: [EditorOption], confirm: String = "Save") -> [String: Any]? {
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = message
        alert.addButton(withTitle: confirm)
        alert.addButton(withTitle: "Cancel")
        var reads: [(String, () -> Any)] = []
        var rows: [[NSView]] = []
        for o in options {
            let name = NSTextField(labelWithString: o.label)
            switch o.kind {
            case let .choice(items, initial):
                let pop = NSPopUpButton(frame: .zero, pullsDown: false)
                pop.addItems(withTitles: items.map(\.label))
                if let i = items.firstIndex(where: { $0.id == initial }) { pop.selectItem(at: i) }
                reads.append((o.key, { items[max(0, pop.indexOfSelectedItem)].id }))
                rows.append([name, pop])
            case let .number(initial, lo, hi):
                let field = NSTextField(string: Self.format(initial))
                field.widthAnchor.constraint(equalToConstant: 90).isActive = true
                reads.append((o.key, { min(hi, max(lo, Double(field.stringValue.replacingOccurrences(of: ",", with: ".")) ?? initial)) }))
                rows.append([name, field])
            }
        }
        if !rows.isEmpty {
            let grid = NSGridView(views: rows)
            grid.rowSpacing = 8
            grid.columnSpacing = 10
            grid.column(at: 0).xPlacement = .trailing
            grid.frame.size = grid.fittingSize
            alert.accessoryView = grid
        }
        NSApp.activate(ignoringOtherApps: true)
        guard alert.runModal() == .alertFirstButtonReturn else { return nil }
        var values: [String: Any] = [:]
        for (key, read) in reads { values[key] = read() }
        return values
    }

    static func format(_ v: Double) -> String { v == v.rounded() ? String(Int(v)) : String(v) }
}
