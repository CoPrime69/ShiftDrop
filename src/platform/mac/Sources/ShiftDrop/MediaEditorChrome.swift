import AppKit

// The parts every media editor (photo, video, audio) shares, and nothing about pictures or timelines:
// the shared editor window (EditorShell) with tool tabs and a side panel, and a small options prompt for the tools that only need a choice or two before they run.

/// EditorShell with tool tabs in its tool row and the open tab's controls in a panel at the right.
final class MediaEditorChrome {
    var onTab: ((Int) -> Void)?

    private let shell: EditorShell
    private let tabs: NSSegmentedControl
    private let side = NSStackView()

    static let sideWidth: CGFloat = 250

    /// `owner` is the editor's controller; it lives as long as the window. Its callbacks should hold it weakly.
    init(title: String, tabs names: [String], selected: Int, content: NSView, owner: AnyObject) {
        shell = EditorShell(title: title, size: NSSize(width: 1100, height: 760))
        shell.window.minSize = NSSize(width: 760, height: 480)
        shell.owner = owner
        tabs = NSSegmentedControl(labels: names, trackingMode: .selectOne, target: nil, action: nil)
        tabs.selectedSegment = max(0, min(selected, names.count - 1))
        tabs.target = self
        tabs.action = #selector(tabChanged)
        if names.count > 1 { shell.addControl(tabs) }

        side.orientation = .vertical
        side.alignment = .leading
        side.spacing = 10
        side.edgeInsets = NSEdgeInsets(top: 4, left: 0, bottom: 4, right: 0)

        // The panel scrolls when the window is lower than its controls.
        let page = FlippedView()
        let panel = NSScrollView()
        panel.drawsBackground = false
        panel.hasVerticalScroller = true
        panel.autohidesScrollers = true
        panel.scrollerStyle = .overlay
        panel.documentView = page
        page.translatesAutoresizingMaskIntoConstraints = false
        side.translatesAutoresizingMaskIntoConstraints = false
        page.addSubview(side)

        let middle = NSView()
        for v in [content, panel] as [NSView] {
            v.translatesAutoresizingMaskIntoConstraints = false
            middle.addSubview(v)
        }
        NSLayoutConstraint.activate([
            content.topAnchor.constraint(equalTo: middle.topAnchor, constant: 12),
            content.bottomAnchor.constraint(equalTo: middle.bottomAnchor, constant: -12),
            content.leadingAnchor.constraint(equalTo: middle.leadingAnchor, constant: 12),
            content.trailingAnchor.constraint(equalTo: panel.leadingAnchor, constant: -14),
            panel.topAnchor.constraint(equalTo: content.topAnchor),
            panel.bottomAnchor.constraint(equalTo: content.bottomAnchor),
            panel.trailingAnchor.constraint(equalTo: middle.trailingAnchor, constant: -14),
            panel.widthAnchor.constraint(equalToConstant: Self.sideWidth),
            page.topAnchor.constraint(equalTo: panel.contentView.topAnchor),
            page.leadingAnchor.constraint(equalTo: panel.contentView.leadingAnchor),
            page.widthAnchor.constraint(equalToConstant: Self.sideWidth),
            side.topAnchor.constraint(equalTo: page.topAnchor),
            side.bottomAnchor.constraint(equalTo: page.bottomAnchor),
            side.leadingAnchor.constraint(equalTo: page.leadingAnchor),
            side.widthAnchor.constraint(equalToConstant: Self.sideWidth),
        ])
        shell.content = middle
        shell.keyView = content
    }

    var onSave: (() -> Void)? {
        get { shell.onSave }
        set { shell.onSave = newValue }
    }

    /// After the window closed, saved or not.
    var onClose: (() -> Void)? {
        get { shell.onClose }
        set { shell.onClose = newValue }
    }

    /// Undo and Redo of an editor that holds its state itself; closing with changes asks first.
    func setUndo<State>(_ stack: UndoStack<State>, undo: @escaping () -> Void, redo: @escaping () -> Void) {
        shell.onUndo = undo
        shell.onRedo = redo
        shell.isDirty = { stack.hasChanges }
        updateUndo(stack)
    }

    func updateUndo<State>(_ stack: UndoStack<State>) { shell.setUndo(canUndo: stack.canUndo, canRedo: stack.canRedo) }

    var selectedTab: Int { max(0, tabs.selectedSegment) }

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

    func setStatus(_ text: String) { shell.status = text }

    func show() {
        shell.show()
        onTab?(selectedTab)
    }

    /// Closes the window without asking, after a save.
    func finish() { shell.close() }

    @objc private func tabChanged() { onTab?(selectedTab) }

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
