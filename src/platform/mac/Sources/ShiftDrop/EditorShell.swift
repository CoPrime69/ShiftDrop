import AppKit

// EditorShell: the one window every ShiftDrop editor sits in (PDF Pages and Edit, Merge, the page tools, and through
// MediaEditorChrome's tabs and side panel the photo, video and audio editors), so they share their chrome, keys, undo and save the same way.
// Port of the idea of the Windows app's EditorFrame and EditorChrome (a tool row on top, the editor in the middle,
// a status line with Cancel and Save at the bottom).
//
// The whole API:
//   let shell = EditorShell(title: "Edit PDF", saveTitle: "Save", size: NSSize(width: 1000, height: 700))
//   shell.owner = self                   kept alive while the window is open (the editor's controller)
//   shell.addTool("Rotate left", symbol: "rotate.left", key: "r", modifiers: [.shift]) { ... } -> NSButton
//   shell.addMenu("Edit page", symbol: "pencil", items: [("Redact…", { ... })]) -> NSPopUpButton
//   shell.makeMenu([("Rotate right", { ... }), ("-", {}), ...]) -> NSMenu   a context menu ("-" is a separator)
//   shell.addControl(view)               any other control in the tool row (a search field, a segmented control)
//   shell.addFlexibleSpace()             what comes after sits at the right end of the tool row
//   shell.content = view                 the editor itself, filling the middle; it gets the keyboard first
//   shell.status = "12 pages"            the line at the bottom left
//   shell.onUndo / shell.onRedo          adds Undo (⌘Z) and Redo (⇧⌘Z) to the tool row; shell.setUndo(canUndo:canRedo:)
//   shell.isDirty = { ... }              closing with changes asks first
//   shell.onSave = { shell.save { ...; return JobResult(...) } }    Save (⌘S); Cancel is Esc
//   shell.onSaved = { result in ... }    after a save, with what it made (the window is closed by then)
//   shell.onClose = { ... }              after the window closed, saved or not (clean up temporary files here)
//   shell.show()  /  shell.show(over: otherShell)  (a sheet on another editor)  /  shell.close()
// UndoStack<State> keeps snapshots of an editor's state for Undo and Redo (plain data, unit-tested).
// EditorShell.commit(source:suffix:ext:write:) writes an output under the app's naming ("name (edited).pdf",
// then "(edited 2)"...): `write` fills a staging file, which is renamed to the first free name; nothing is
// ever replaced.

/// Snapshots of an editor's state: push after each edit, undo and redo walk through them.
final class UndoStack<State> {
    private(set) var current: State
    private var past: [State] = []
    private var future: [State] = []
    let limit: Int

    init(_ initial: State, limit: Int = 200) {
        current = initial
        self.limit = max(1, limit)
    }

    var canUndo: Bool { !past.isEmpty }
    var canRedo: Bool { !future.isEmpty }
    /// Something was done since the start (or the last reset).
    var hasChanges: Bool { !past.isEmpty }

    /// The state after an edit. Redo's states are dropped; the oldest go once there are more than `limit`.
    func push(_ next: State) {
        remember(current)
        current = next
    }

    /// For an editor that holds the state itself and changes it as a drag goes on: call this with the state before
    /// the change, then Undo and Redo with the state shown at that moment.
    func remember(_ before: State) {
        past.append(before)
        if past.count > limit { past.removeFirst(past.count - limit) }
        future.removeAll()
    }

    func undo(showing state: State) -> State? {
        current = state
        return undo()
    }

    func redo(showing state: State) -> State? {
        current = state
        return redo()
    }

    @discardableResult
    func undo() -> State? {
        guard let previous = past.popLast() else { return nil }
        future.append(current)
        current = previous
        return current
    }

    @discardableResult
    func redo() -> State? {
        guard let next = future.popLast() else { return nil }
        past.append(current)
        current = next
        return current
    }

    func reset(_ state: State) {
        past.removeAll()
        future.removeAll()
        current = state
    }
}

extension UndoStack where State: Equatable {
    /// Pushes only a state that differs from the current one. True when it did.
    @discardableResult
    func pushIfChanged(_ next: State) -> Bool {
        guard next != current else { return false }
        push(next)
        return true
    }
}

/// A button's action as a closure.
private final class ClosureTarget: NSObject {
    let body: () -> Void
    init(_ body: @escaping () -> Void) { self.body = body }
    @objc func fire(_ sender: Any?) { body() }
}

final class EditorShell: NSObject, NSWindowDelegate {
    /// The open editors (a window's shell lives until it closes).
    private static var open: [EditorShell] = []

    let window: NSWindow
    /// The editor's controller, kept alive with the window.
    var owner: AnyObject?
    var onSave: (() -> Void)?
    var onSaved: ((JobResult) -> Void)?
    var onClose: (() -> Void)?
    var isDirty: () -> Bool = { false }
    var onUndo: (() -> Void)? { didSet { addUndoButtons() } }
    var onRedo: (() -> Void)? { didSet { addUndoButtons() } }

    private let tools = NSStackView()
    private let middle = NSView()
    private let statusLabel = NSTextField(labelWithString: "")
    private let cancelButton = NSButton(title: "Cancel", target: nil, action: nil)
    private let saveButton: NSButton
    private var targets: [ClosureTarget] = []
    private var undoButton: NSButton?
    private var redoButton: NSButton?
    private var saving = false
    private var closing = false
    private var finished = false

    init(title: String, saveTitle: String = "Save", size: NSSize = NSSize(width: 1000, height: 700)) {
        window = NSWindow(contentRect: NSRect(origin: .zero, size: size), styleMask: [.titled, .closable, .miniaturizable, .resizable],
                          backing: .buffered, defer: false)
        saveButton = NSButton(title: saveTitle, target: nil, action: nil)
        super.init()
        window.title = title
        window.isReleasedWhenClosed = false
        window.minSize = NSSize(width: 560, height: 420)
        window.backgroundColor = Palette.dynamic { $0.disc }
        window.delegate = self
        window.center()
        build()
    }

    private func build() {
        guard let root = window.contentView else { return }
        tools.orientation = .horizontal
        tools.spacing = 6
        tools.edgeInsets = NSEdgeInsets(top: 8, left: 12, bottom: 8, right: 12)
        tools.distribution = .gravityAreas
        tools.setHuggingPriority(.init(1), for: .horizontal)   // the row spans the window; the tools keep their size

        let topLine = NSBox(), bottomLine = NSBox()
        topLine.boxType = .separator
        bottomLine.boxType = .separator

        statusLabel.textColor = Palette.dynamic { $0.subtleText }
        statusLabel.lineBreakMode = .byTruncatingTail
        statusLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        cancelButton.target = self
        cancelButton.action = #selector(cancelPressed)
        cancelButton.keyEquivalent = "\u{1b}"
        saveButton.target = self
        saveButton.action = #selector(savePressed)
        saveButton.keyEquivalent = "s"
        saveButton.keyEquivalentModifierMask = [.command]
        saveButton.bezelColor = Palette.dynamic { $0.accent }
        let bottom = NSStackView()
        bottom.orientation = .horizontal
        bottom.spacing = 8
        bottom.distribution = .gravityAreas
        bottom.setHuggingPriority(.init(1), for: .horizontal)
        for b in [cancelButton, saveButton] { b.setContentHuggingPriority(.defaultHigh, for: .horizontal) }
        bottom.addView(statusLabel, in: .leading)
        bottom.addView(cancelButton, in: .trailing)
        bottom.addView(saveButton, in: .trailing)
        bottom.edgeInsets = NSEdgeInsets(top: 8, left: 14, bottom: 10, right: 14)

        for v in [tools, topLine, middle, bottomLine, bottom] as [NSView] {
            v.translatesAutoresizingMaskIntoConstraints = false
            root.addSubview(v)
        }
        NSLayoutConstraint.activate([
            tools.topAnchor.constraint(equalTo: root.topAnchor),
            tools.leadingAnchor.constraint(equalTo: root.leadingAnchor),
            tools.trailingAnchor.constraint(equalTo: root.trailingAnchor),
            topLine.topAnchor.constraint(equalTo: tools.bottomAnchor),
            topLine.leadingAnchor.constraint(equalTo: root.leadingAnchor),
            topLine.trailingAnchor.constraint(equalTo: root.trailingAnchor),
            middle.topAnchor.constraint(equalTo: topLine.bottomAnchor),
            middle.leadingAnchor.constraint(equalTo: root.leadingAnchor),
            middle.trailingAnchor.constraint(equalTo: root.trailingAnchor),
            bottomLine.topAnchor.constraint(equalTo: middle.bottomAnchor),
            bottomLine.leadingAnchor.constraint(equalTo: root.leadingAnchor),
            bottomLine.trailingAnchor.constraint(equalTo: root.trailingAnchor),
            bottom.topAnchor.constraint(equalTo: bottomLine.bottomAnchor),
            bottom.leadingAnchor.constraint(equalTo: root.leadingAnchor),
            bottom.trailingAnchor.constraint(equalTo: root.trailingAnchor),
            bottom.bottomAnchor.constraint(equalTo: root.bottomAnchor),
        ])
    }

    // MARK: Tool row

    private func button(_ title: String, symbol: String?, tip: String?, key: String, modifiers: NSEvent.ModifierFlags,
                        action: @escaping () -> Void) -> NSButton {
        let target = ClosureTarget(action)
        targets.append(target)
        let b: NSButton
        if let symbol, let image = NSImage(systemSymbolName: symbol, accessibilityDescription: title) {
            b = NSButton(title: title, image: image, target: target, action: #selector(ClosureTarget.fire(_:)))
            b.imagePosition = .imageLeading
        } else {
            b = NSButton(title: title, target: target, action: #selector(ClosureTarget.fire(_:)))
        }
        b.toolTip = tip ?? title
        b.setContentHuggingPriority(.defaultHigh, for: .horizontal)
        if !key.isEmpty {
            b.keyEquivalent = key
            b.keyEquivalentModifierMask = modifiers
        }
        return b
    }

    @discardableResult
    func addTool(_ title: String, symbol: String? = nil, tip: String? = nil, key: String = "", modifiers: NSEvent.ModifierFlags = [],
                 action: @escaping () -> Void) -> NSButton {
        let b = button(title, symbol: symbol, tip: tip, key: key, modifiers: modifiers, action: action)
        addControl(b)
        return b
    }

    /// A pull-down button: its title, and one item per (title, action).
    @discardableResult
    func addMenu(_ title: String, symbol: String? = nil, items: [(String, () -> Void)]) -> NSPopUpButton {
        let popup = NSPopUpButton(frame: .zero, pullsDown: true)
        let head = NSMenuItem(title: title, action: nil, keyEquivalent: "")
        if let symbol { head.image = NSImage(systemSymbolName: symbol, accessibilityDescription: title) }
        let menu = makeMenu(items)
        menu.insertItem(head, at: 0)
        popup.menu = menu
        addControl(popup)
        return popup
    }

    /// A menu whose items run closures; "-" makes a separator. The shell keeps the actions alive.
    func makeMenu(_ items: [(String, () -> Void)]) -> NSMenu {
        let menu = NSMenu()
        for (name, body) in items {
            if name == "-" {
                menu.addItem(.separator())
                continue
            }
            let target = ClosureTarget(body)
            targets.append(target)
            let item = NSMenuItem(title: name, action: #selector(ClosureTarget.fire(_:)), keyEquivalent: "")
            item.target = target
            menu.addItem(item)
        }
        return menu
    }

    private var atRight = false

    func addControl(_ view: NSView) {
        view.setContentHuggingPriority(.defaultHigh, for: .horizontal)
        tools.addView(view, in: atRight ? .trailing : .leading)
    }

    /// The tools added after this sit at the right end of the row.
    func addFlexibleSpace() { atRight = true }

    private func addUndoButtons() {
        guard undoButton == nil, onUndo != nil || onRedo != nil else { return }
        let u = button("Undo", symbol: "arrow.uturn.backward", tip: "Undo (⌘Z)", key: "z", modifiers: [.command]) { [weak self] in self?.onUndo?() }
        let r = button("Redo", symbol: "arrow.uturn.forward", tip: "Redo (⇧⌘Z)", key: "z", modifiers: [.command, .shift]) { [weak self] in self?.onRedo?() }
        tools.insertView(r, at: 0, in: .leading)
        tools.insertView(u, at: 0, in: .leading)
        undoButton = u
        redoButton = r
        setUndo(canUndo: false, canRedo: false)
    }

    func setUndo(canUndo: Bool, canRedo: Bool) {
        undoButton?.isEnabled = canUndo
        redoButton?.isEnabled = canRedo
    }

    // MARK: Content and status

    var content: NSView? {
        didSet {
            oldValue?.removeFromSuperview()
            guard let v = content else { return }
            v.translatesAutoresizingMaskIntoConstraints = false
            middle.addSubview(v)
            NSLayoutConstraint.activate([
                v.topAnchor.constraint(equalTo: middle.topAnchor), v.bottomAnchor.constraint(equalTo: middle.bottomAnchor),
                v.leadingAnchor.constraint(equalTo: middle.leadingAnchor), v.trailingAnchor.constraint(equalTo: middle.trailingAnchor),
            ])
        }
    }

    /// The view that should get the keys (the content by default).
    var keyView: NSView?

    var status: String {
        get { statusLabel.stringValue }
        set { statusLabel.stringValue = newValue }
    }

    var saveEnabled: Bool {
        get { saveButton.isEnabled }
        set { saveButton.isEnabled = newValue }
    }

    var saveTitle: String {
        get { saveButton.title }
        set { saveButton.title = newValue }
    }

    // MARK: Showing and closing

    func show() {
        Self.installEditMenu()
        if !Self.open.contains(where: { $0 === self }) { Self.open.append(self) }
        NSApp.activate(ignoringOtherApps: true)
        window.makeKeyAndOrderFront(nil)
        if let v = keyView ?? content { window.makeFirstResponder(v) }
    }

    /// Shows the editor as a sheet on another editor's window (a page tool over the page view), nearly as large.
    func show(over parent: EditorShell) {
        Self.installEditMenu()
        if !Self.open.contains(where: { $0 === self }) { Self.open.append(self) }
        let room = parent.window.frame.size
        window.setContentSize(NSSize(width: max(window.minSize.width, room.width - 40), height: max(window.minSize.height, room.height - 60)))
        parent.window.beginSheet(window) { _ in }
        if let v = keyView ?? content { window.makeFirstResponder(v) }
    }

    /// Closes the window without asking (after a save, or when the editor gives up).
    func close() {
        closing = true
        if let parent = window.sheetParent {
            parent.endSheet(window)
            window.orderOut(nil)
            didClose()
        } else {
            window.close()
        }
    }

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        if closing { return true }
        if saving { return false }
        return confirmDiscard()
    }

    func windowWillClose(_ notification: Notification) { didClose() }

    private func didClose() {
        guard !finished else { return }
        finished = true
        onClose?()
        onClose = nil
        DispatchQueue.main.async {   // after AppKit is done with the window
            Self.open.removeAll { $0 === self }
            self.owner = nil   // the editor and its shell go together
        }
    }

    private func confirmDiscard() -> Bool {
        guard isDirty() else { return true }
        let alert = NSAlert()
        alert.messageText = "Close without saving?"
        alert.informativeText = "Your changes are not saved. The original file is not changed either way."
        alert.addButton(withTitle: "Keep editing")
        alert.addButton(withTitle: "Close")
        return alert.runModal() == .alertSecondButtonReturn
    }

    @objc private func cancelPressed() {
        if confirmDiscard() { close() }
    }

    @objc private func savePressed() {
        guard !saving, saveButton.isEnabled else { return }
        onSave?()
    }

    /// Runs a save: the window shows "Saving…" and takes no input, then `work` runs on the main thread (editors
    /// own their PDFKit and AppKit objects there). On success the window closes and `onSaved` gets the result;
    /// on failure the error shows in the status line and the editor stays open with nothing lost.
    func save(_ work: @escaping () throws -> JobResult) {
        guard !saving else { return }
        saving = true
        status = "Saving\u{2026}"
        window.displayIfNeeded()
        DispatchQueue.main.async { [self] in   // after "Saving…" is on screen
            let result = Result { try work() }
            saving = false
            switch result {
            case .success(let job):
                onSaved?(job)
                close()
            case .failure(let error):
                status = "Not saved: \(error.localizedDescription)"
                NSSound.beep()
            }
        }
    }

    // MARK: Output

    /// Writes an output next to `source` under the app's naming, never over an existing file: `write` fills a
    /// staging file, which is then renamed to the first free name. Returns where it went.
    static func commit(source: URL, suffix: String, ext: String, write: (URL) throws -> Void) throws -> URL {
        try Actions.commit(source: source, suffix: suffix, ext: ext, build: write)
    }

    /// Cut, Copy, Paste and Select All for text fields and the editors (a menu-bar app has no Edit menu of its own;
    /// the menu is never shown, its keys just work).
    private static func installEditMenu() {
        guard NSApp.mainMenu == nil else { return }
        let main = NSMenu()
        let appItem = NSMenuItem()
        appItem.submenu = NSMenu()
        main.addItem(appItem)
        let fileItem = NSMenuItem()
        let file = NSMenu(title: "File")
        file.addItem(withTitle: "Close", action: #selector(NSWindow.performClose(_:)), keyEquivalent: "w")
        fileItem.submenu = file
        main.addItem(fileItem)
        let editItem = NSMenuItem()
        let edit = NSMenu(title: "Edit")
        edit.addItem(withTitle: "Cut", action: #selector(NSText.cut(_:)), keyEquivalent: "x")
        edit.addItem(withTitle: "Copy", action: #selector(NSText.copy(_:)), keyEquivalent: "c")
        edit.addItem(withTitle: "Paste", action: #selector(NSText.paste(_:)), keyEquivalent: "v")
        edit.addItem(withTitle: "Select All", action: #selector(NSText.selectAll(_:)), keyEquivalent: "a")
        editItem.submenu = edit
        main.addItem(editItem)
        NSApp.mainMenu = main
    }
}
