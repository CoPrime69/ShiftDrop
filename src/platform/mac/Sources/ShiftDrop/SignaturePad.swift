import AppKit

// The signature pad (the idea of the Windows app's SignatureView): sign with the mouse or trackpad, or type your
// name in a handwriting face. The signature can be remembered for next time; it stays on this Mac, in the app's
// defaults (key "signature"), and nowhere else.

enum SignatureInk {
    /// Strokes drawn in a view (y down) as a signature in a unit box, trimmed to the ink with a little margin.
    /// Nil when there is no ink.
    static func normalize(_ strokes: [[CGPoint]], margin: CGFloat = 2) -> Signature? {
        let points = strokes.joined()
        guard let first = points.first else { return nil }
        var box = CGRect(origin: first, size: .zero)
        for p in points { box = box.union(CGRect(origin: p, size: .zero)) }
        box = box.insetBy(dx: -margin, dy: -margin)
        let w = max(box.width, 1), h = max(box.height, 1)
        let unit = strokes.filter { !$0.isEmpty }.map { s in s.map { CGPoint(x: ($0.x - box.minX) / w, y: ($0.y - box.minY) / h) } }
        return .strokes(unit, aspect: w / h)
    }

    /// The size a signature takes when placed `width` points wide (typed ones are about 3.5 : 1).
    static func placedSize(_ signature: Signature, width: CGFloat) -> CGSize {
        switch signature {
        case .strokes(_, let aspect): return CGSize(width: width, height: width / max(aspect, 0.1))
        case .typed: return CGSize(width: width, height: width / 3.5)
        }
    }

    static var saved: Signature? {
        get {
            guard let data = UserDefaults.standard.data(forKey: "signature") else { return nil }
            return try? JSONDecoder().decode(Signature.self, from: data)
        }
        set {
            if let newValue, let data = try? JSONEncoder().encode(newValue) { UserDefaults.standard.set(data, forKey: "signature") }
            else { UserDefaults.standard.removeObject(forKey: "signature") }
        }
    }
}

/// Where you sign: strokes follow the pointer, y going down.
private final class InkView: NSView {
    var strokes: [[CGPoint]] = [] { didSet { needsDisplay = true; onChange?() } }
    var onChange: (() -> Void)?
    /// False while typing: the pad is only the white card behind the name.
    var inking = true { didSet { needsDisplay = true } }
    override var isFlipped: Bool { true }

    override func draw(_ dirtyRect: NSRect) {
        NSColor.white.setFill()
        NSBezierPath(roundedRect: bounds, xRadius: 8, yRadius: 8).fill()
        NSColor.separatorColor.setStroke()
        let line = NSBezierPath()
        line.move(to: NSPoint(x: 24, y: bounds.height * 0.72))
        line.line(to: NSPoint(x: bounds.width - 24, y: bounds.height * 0.72))
        line.stroke()
        guard inking else { return }
        if strokes.isEmpty {
            let hint = "Sign here with the mouse or trackpad" as NSString
            let attrs: [NSAttributedString.Key: Any] = [.font: NSFont.systemFont(ofSize: 13), .foregroundColor: NSColor.gray]
            let size = hint.size(withAttributes: attrs)
            hint.draw(at: NSPoint(x: bounds.midX - size.width / 2, y: bounds.height * 0.72 - size.height - 6), withAttributes: attrs)
        }
        NSColor(srgbRed: 0.07, green: 0.07, blue: 0.2, alpha: 1).setStroke()
        for s in strokes where !s.isEmpty {
            let path = NSBezierPath()
            path.lineWidth = 2.5
            path.lineCapStyle = .round
            path.lineJoinStyle = .round
            path.move(to: s[0])
            if s.count == 1 { path.line(to: s[0]) }
            for p in s.dropFirst() { path.line(to: p) }
            path.stroke()
        }
    }

    override func mouseDown(with event: NSEvent) {
        guard inking else { return }
        strokes.append([convert(event.locationInWindow, from: nil)])
    }
    override func mouseDragged(with event: NSEvent) {
        guard inking, !strokes.isEmpty else { return }
        strokes[strokes.count - 1].append(convert(event.locationInWindow, from: nil))
    }

    /// A saved signature drawn back into the pad, as large as fits.
    func show(_ unit: [[CGPoint]], aspect: CGFloat) {
        let box = bounds.insetBy(dx: 30, dy: 20)
        var w = box.width, h = w / max(aspect, 0.1)
        if h > box.height { h = box.height; w = h * aspect }
        let x0 = bounds.midX - w / 2, y0 = bounds.midY - h / 2
        strokes = unit.map { s in s.map { CGPoint(x: x0 + $0.x * w, y: y0 + $0.y * h) } }
    }
}

final class SignaturePad: NSObject, NSTextFieldDelegate {
    private let panel: NSWindow
    private let mode = NSSegmentedControl(labels: ["Draw", "Type"], trackingMode: .selectOne, target: nil, action: nil)
    private let ink = InkView()
    private let typed = NSTextField(string: "")
    private let preview = NSTextField(labelWithString: "")
    private let remember = NSButton(checkboxWithTitle: "Remember for next time", target: nil, action: nil)
    private let addButton = NSButton(title: "Add", target: nil, action: nil)
    private var done: ((Signature) -> Void)?
    private weak var parent: NSWindow?
    private static var shown: SignaturePad?   // alive while its sheet is up

    /// Opens the pad as a sheet on `window`; `done` gets the signature when Add is pressed (not on Cancel).
    static func ask(over window: NSWindow, done: @escaping (Signature) -> Void) {
        let pad = SignaturePad(parent: window)
        pad.done = done
        shown = pad
        window.beginSheet(pad.panel) { _ in SignaturePad.shown = nil }
    }

    private init(parent: NSWindow) {
        self.parent = parent
        panel = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 560, height: 330), styleMask: [.titled], backing: .buffered, defer: false)
        super.init()
        panel.title = "Add a signature"
        build()
        restore()
    }

    private func build() {
        guard let root = panel.contentView else { return }
        let title = NSTextField(labelWithString: "Add a signature")
        title.font = .systemFont(ofSize: 17, weight: .semibold)
        mode.selectedSegment = 0
        mode.target = self
        mode.action = #selector(modeChanged)
        typed.placeholderString = "Your name"
        typed.delegate = self
        typed.font = .systemFont(ofSize: 15)
        preview.font = Pdf.signatureFont(size: 44)
        preview.textColor = NSColor(srgbRed: 0.07, green: 0.07, blue: 0.2, alpha: 1)
        preview.alignment = .center
        remember.state = .on
        let note = NSTextField(labelWithString: "Stays on this Mac")
        note.textColor = .secondaryLabelColor
        let clear = NSButton(title: "Clear", target: self, action: #selector(clear))
        let cancel = NSButton(title: "Cancel", target: self, action: #selector(cancel))
        cancel.keyEquivalent = "\u{1b}"
        addButton.target = self
        addButton.action = #selector(add)
        addButton.keyEquivalent = "\r"
        ink.onChange = { [weak self] in self?.updateAdd() }

        for v in [title, mode, ink, typed, preview, remember, note, clear, cancel, addButton] as [NSView] {
            v.translatesAutoresizingMaskIntoConstraints = false
            root.addSubview(v)
        }
        NSLayoutConstraint.activate([
            title.topAnchor.constraint(equalTo: root.topAnchor, constant: 16),
            title.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 20),
            mode.centerYAnchor.constraint(equalTo: title.centerYAnchor),
            mode.trailingAnchor.constraint(equalTo: root.trailingAnchor, constant: -20),
            ink.topAnchor.constraint(equalTo: title.bottomAnchor, constant: 14),
            ink.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 20),
            ink.trailingAnchor.constraint(equalTo: root.trailingAnchor, constant: -20),
            ink.heightAnchor.constraint(equalToConstant: 180),
            typed.topAnchor.constraint(equalTo: ink.topAnchor, constant: 10),
            typed.leadingAnchor.constraint(equalTo: ink.leadingAnchor, constant: 20),
            typed.trailingAnchor.constraint(equalTo: ink.trailingAnchor, constant: -20),
            preview.topAnchor.constraint(equalTo: typed.bottomAnchor, constant: 18),
            preview.leadingAnchor.constraint(equalTo: ink.leadingAnchor),
            preview.trailingAnchor.constraint(equalTo: ink.trailingAnchor),
            remember.topAnchor.constraint(equalTo: ink.bottomAnchor, constant: 12),
            remember.leadingAnchor.constraint(equalTo: ink.leadingAnchor),
            note.centerYAnchor.constraint(equalTo: remember.centerYAnchor),
            note.leadingAnchor.constraint(equalTo: remember.trailingAnchor, constant: 10),
            clear.leadingAnchor.constraint(equalTo: ink.leadingAnchor),
            clear.bottomAnchor.constraint(equalTo: root.bottomAnchor, constant: -16),
            addButton.trailingAnchor.constraint(equalTo: ink.trailingAnchor),
            addButton.bottomAnchor.constraint(equalTo: root.bottomAnchor, constant: -16),
            cancel.trailingAnchor.constraint(equalTo: addButton.leadingAnchor, constant: -8),
            cancel.bottomAnchor.constraint(equalTo: addButton.bottomAnchor),
        ])
        showMode()
    }

    private func restore() {
        panel.contentView?.layoutSubtreeIfNeeded()
        switch SignatureInk.saved {
        case .strokes(let s, let aspect)?:
            ink.show(s, aspect: aspect)
        case .typed(let text)?:
            typed.stringValue = text
            preview.stringValue = text
            mode.selectedSegment = 1
        case nil:
            break
        }
        showMode()
    }

    private var typing: Bool { mode.selectedSegment == 1 }

    private func showMode() {
        ink.inking = !typing   // the white pad is the background of both
        typed.isHidden = !typing
        preview.isHidden = !typing
        updateAdd()
    }

    private func updateAdd() {
        addButton.isEnabled = typing ? !typed.stringValue.trimmingCharacters(in: .whitespaces).isEmpty : !ink.strokes.isEmpty
    }

    func controlTextDidChange(_ obj: Notification) {
        preview.stringValue = typed.stringValue
        updateAdd()
    }

    @objc private func modeChanged() {
        showMode()
        if typing { panel.makeFirstResponder(typed) }
    }

    @objc private func clear() {
        if typing { typed.stringValue = ""; preview.stringValue = "" } else { ink.strokes = [] }
        updateAdd()
    }

    private func end() {
        parent?.endSheet(panel)
        panel.orderOut(nil)
    }

    @objc private func cancel() { end() }

    @objc private func add() {
        let text = typed.stringValue.trimmingCharacters(in: .whitespaces)
        let typingNow = typing
        // In Type mode the pad's ink is left as it was, so drawing is not mixed in.
        guard let signature = typingNow ? (text.isEmpty ? nil : Signature.typed(text)) : SignatureInk.normalize(ink.strokes) else { return }
        SignatureInk.saved = remember.state == .on ? signature : nil
        let done = self.done
        end()
        done?(signature)
    }
}
