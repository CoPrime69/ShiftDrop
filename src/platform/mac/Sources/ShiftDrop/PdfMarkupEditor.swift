import AppKit
import PDFKit

// The page tools of the PDF page view (Edit > Edit page): Redact, Annotate and Fill and sign, on one or more pages
// with Previous and Next. Port of the Windows app's page tools (src/pdf/PageEdits.h, src/redact, src/photo's
// Annotate with its Fill and sign options): the tools' names, defaults (text 32 pt) and hints follow Windows.
// The tool works on a copy of the pages' edits; Done hands them back to the page view as one undoable step.

enum PageTool {
    case redact, annotate, sign
    var title: String {
        switch self {
        case .redact: return "Redact"
        case .annotate: return "Annotate"
        case .sign: return "Fill and sign"
        }
    }
}

/// What a press on the page does.
enum MarkupTool: CaseIterable {
    case select, text, date, tick, cross, highlighter, pen, box, circle, arrow, signature

    var label: String {
        switch self {
        case .select: return "Select"
        case .text: return "Text"
        case .date: return "Date"
        case .tick: return "Tick"
        case .cross: return "Cross"
        case .highlighter: return "Highlighter"
        case .pen: return "Pen"
        case .box: return "Box"
        case .circle: return "Circle"
        case .arrow: return "Arrow"
        case .signature: return "Signature"
        }
    }

    var hint: String {
        switch self {
        case .select: return "Click a mark to change it; drag to move it. Delete removes it."
        case .text: return "Click where the text goes and type. Enter when done."
        case .date: return "Click where today\u{2019}s date goes."
        case .tick, .cross: return "Click a box on the form to mark it; drag to make the mark bigger."
        case .highlighter: return "Drag across what to mark."
        case .pen: return "Draw on the page."
        case .box, .circle: return "Drag across what to mark."
        case .arrow: return "Drag from the tail to the point."
        case .signature: return "Click where the signature goes, or drag to size it."
        }
    }

    static func tools(for tool: PageTool) -> [MarkupTool] {
        switch tool {
        case .redact: return []
        case .annotate: return [.select, .text, .highlighter, .pen, .box, .circle, .arrow]
        case .sign: return [.select, .text, .date, .tick, .cross, .signature]
        }
    }

    /// Windows' colours: six for marks, and inks for a document's page.
    static let palette: [(String, RGB)] = [("Red", 0xE81123), ("Yellow", 0xFFB900), ("Green", 0x10893E), ("Blue", 0x0078D4), ("Black", 0x111111), ("White", 0xFFFFFF)]
    static let inks: [(String, RGB)] = [("Black", 0x111111), ("Dark blue", 0x1F3A93), ("Red", 0xE81123), ("Green", 0x10893E), ("Blue", 0x0078D4)]
    static let textSizes: [CGFloat] = [8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 32, 36, 40, 48, 60, 72, 96]
    static let highlighterColor: RGB = 0xFFE14D
}

/// Pure helpers of the canvas, unit-tested.
enum Markup {
    /// The mark a tool makes from a press at `a` released at `b` (a click when they are the same), or nil.
    static func make(_ tool: MarkupTool, from a: CGPoint, to b: CGPoint, stroke: [CGPoint], color: RGB, signature: Signature?, page: CGSize) -> PageMark? {
        let box = PageRedaction.box(from: a, to: b, page: page)
        let dragged = PageRedaction.isCover(box)
        switch tool {
        case .pen, .highlighter:
            guard !stroke.isEmpty else { return nil }
            let hl = tool == .highlighter
            return PageMark(kind: hl ? .highlighter : .pen, rect: bounds(of: stroke), points: stroke, color: hl ? MarkupTool.highlighterColor : color, width: hl ? 14 : 3)
        case .box, .circle:
            guard dragged else { return nil }
            return PageMark(kind: tool == .box ? .box : .circle, rect: box, color: color)
        case .arrow:
            guard hypot(b.x - a.x, b.y - a.y) >= 6 else { return nil }
            return PageMark(kind: .arrow, rect: bounds(of: [a, b]), points: [a, b], color: color)
        case .tick, .cross:
            let side: CGFloat = 16
            let r = dragged ? box : CGRect(x: a.x - side / 2, y: a.y - side / 2, width: side, height: side)
            return PageMark(kind: tool == .tick ? .tick : .cross, rect: r, color: color, width: max(1.5, r.height / 9))
        case .signature:
            guard let signature else { return nil }
            let width = dragged ? max(40, box.width) : 160
            let size = SignatureInk.placedSize(signature, width: width)
            let origin = dragged ? box.origin : CGPoint(x: a.x - size.width / 2, y: a.y - size.height / 2)
            return PageMark(kind: .signature, rect: CGRect(origin: origin, size: size), color: color, signature: signature)
        case .select, .text, .date:
            return nil
        }
    }

    /// A text mark's box: the text's size at `size` points, its first line centred on the click.
    static func textRect(_ text: String, at p: CGPoint, size: CGFloat, measured: CGSize) -> CGRect {
        CGRect(x: p.x, y: p.y - size * 0.6, width: ceil(measured.width) + 4, height: ceil(measured.height))
    }

    static func bounds(of points: [CGPoint]) -> CGRect {
        guard let f = points.first else { return .zero }
        return points.dropFirst().reduce(CGRect(origin: f, size: .zero)) { $0.union(CGRect(origin: $1, size: .zero)) }
    }

    /// The topmost mark under `p` (a little slack for thin ones).
    static func hit(_ marks: [PageMark], at p: CGPoint, slack: CGFloat = 4) -> Int? {
        marks.indices.reversed().first { i in
            let m = marks[i]
            let r = (m.kind == .pen || m.kind == .highlighter || m.kind == .arrow) ? bounds(of: m.points) : m.rect
            return r.insetBy(dx: -slack - m.width / 2, dy: -slack - m.width / 2).contains(p)
        }
    }

    static func moved(_ m: PageMark, by d: CGVector) -> PageMark {
        var c = m
        c.rect = m.rect.offsetBy(dx: d.dx, dy: d.dy)
        c.points = m.points.map { CGPoint(x: $0.x + d.dx, y: $0.y + d.dy) }
        return c
    }

    /// Today's date the way this Mac writes short dates.
    static func today() -> String {
        let f = DateFormatter()
        f.dateStyle = .short
        f.timeStyle = .none
        return f.string(from: Date())
    }
}

/// One page, large, with its edits; presses become covers, marks and field values.
final class MarkupCanvas: NSView, NSTextFieldDelegate {
    var page: PDFPage? { didSet { endText(commit: true); selected = nil; needsDisplay = true } }
    var edits = PageEdits() { didSet { needsDisplay = true } }
    var fields: [FormField] = [] { didSet { needsDisplay = true } }
    var form: [String: String] = [:]
    var mode = PageTool.annotate
    var tool = MarkupTool.select { didSet { endText(commit: true); selected = nil; needsDisplay = true } }
    var color: RGB = 0xE81123
    var textSize: CGFloat = 32
    var signature: Signature?
    var onChange: ((PageEdits) -> Void)?       // a finished edit: one undo step
    var onFill: ((String, String) -> Void)?    // a field's new value
    var onTurnPage: ((Int) -> Void)?           // -1, +1

    private var selected: Int? { didSet { needsDisplay = true } }
    private var scale: CGFloat = 1
    private var origin = CGPoint.zero
    private var start: CGPoint?
    private var now: CGPoint?
    private var stroke: [CGPoint] = []
    private var moving: (index: Int, from: CGPoint, before: PageEdits)?
    private enum TextTarget { case new(CGPoint), mark(Int), field(FormField) }
    private var textField: NSTextField?
    private var textTarget: TextTarget?

    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { true }

    private var pageSize: CGSize { page.map(Pdf.baseSize) ?? CGSize(width: 612, height: 792) }

    private func layoutPage() {
        let room = bounds.insetBy(dx: 24, dy: 24).size
        scale = PageGeometry.fit(pageSize, in: room)
        origin = CGPoint(x: (bounds.width - pageSize.width * scale) / 2, y: (bounds.height - pageSize.height * scale) / 2)
    }

    private func toPage(_ event: NSEvent) -> CGPoint {
        layoutPage()
        let v = convert(event.locationInWindow, from: nil)
        let p = CGPoint(x: (v.x - origin.x) / scale, y: (v.y - origin.y) / scale)
        return CGPoint(x: min(max(p.x, 0), pageSize.width), y: min(max(p.y, 0), pageSize.height))
    }

    private func toView(_ r: CGRect) -> CGRect {
        CGRect(x: origin.x + r.minX * scale, y: origin.y + r.minY * scale, width: r.width * scale, height: r.height * scale)
    }

    // MARK: Drawing

    override func draw(_ dirtyRect: NSRect) {
        Palette.dynamic { $0.tile }.setFill()
        bounds.fill()
        guard let page, let ctx = NSGraphicsContext.current?.cgContext else { return }
        layoutPage()
        let sheet = toView(CGRect(origin: .zero, size: pageSize))
        NSGraphicsContext.saveGraphicsState()
        let shadow = NSShadow()
        shadow.shadowBlurRadius = 8
        shadow.shadowColor = NSColor.black.withAlphaComponent(0.25)
        shadow.set()
        NSColor.white.setFill()
        sheet.fill()
        NSGraphicsContext.restoreGraphicsState()

        ctx.saveGState()
        ctx.translateBy(x: origin.x, y: origin.y)
        ctx.scaleBy(x: scale, y: scale)
        Pdf.drawPage(page, edits: edits, in: ctx)
        if let m = preview { Pdf.drawMarks([m], in: ctx) }
        if mode == .redact, let a = start, let b = now, moving == nil {
            ctx.setFillColor(CGColor(gray: 0, alpha: 0.55))
            ctx.fill(PageRedaction.box(from: a, to: b, page: pageSize))
        }
        ctx.restoreGState()

        if mode == .sign {   // where the form can be filled in
            for f in fields {
                NSColor.systemBlue.withAlphaComponent(0.12).setFill()
                toView(f.rect).fill()
            }
        }
        if let i = selected, let r = selectedRect(i) {
            let path = NSBezierPath(rect: toView(r).insetBy(dx: -3, dy: -3))
            path.lineWidth = 1.5
            path.setLineDash([4, 3], count: 2, phase: 0)
            Palette.dynamic { $0.accent }.setStroke()
            path.stroke()
        }
    }

    private func selectedRect(_ i: Int) -> CGRect? {
        if mode == .redact { return i < edits.covers.count ? edits.covers[i] : nil }
        guard i < edits.marks.count else { return nil }
        let m = edits.marks[i]
        return m.points.isEmpty ? m.rect : Markup.bounds(of: m.points)
    }

    /// The mark being drawn, shown as it will be.
    private var preview: PageMark? {
        guard mode != .redact, let a = start else { return nil }
        switch tool {
        case .pen, .highlighter: return Markup.make(tool, from: a, to: now ?? a, stroke: stroke, color: color, signature: signature, page: pageSize)
        case .box, .circle, .arrow, .tick, .cross, .signature:
            guard let b = now else { return nil }
            return Markup.make(tool, from: a, to: b, stroke: [], color: color, signature: signature, page: pageSize)
        default: return nil
        }
    }

    // MARK: Pressing

    override func mouseDown(with event: NSEvent) {
        window?.makeFirstResponder(self)   // ends any typing first
        guard page != nil else { return }
        let p = toPage(event)
        start = nil; now = nil; stroke = []
        if mode == .redact {
            if let i = edits.covers.indices.reversed().first(where: { edits.covers[$0].contains(p) }) {
                selected = i
                moving = (i, p, edits)
            } else {
                selected = nil
                start = p
            }
            return
        }
        if mode == .sign && tool != .signature, let f = fields.last(where: { $0.rect.contains(p) }) {
            switch f.kind {
            case .check: onFill?(f.key, (form[f.key] ?? f.original) == "On" ? "Off" : "On")
            case .text: beginText(.field(f), text: form[f.key] ?? f.original, rect: f.rect, size: min(max(f.rect.height * 0.6, 8), 14))
            }
            return
        }
        switch tool {
        case .select:
            if let i = Markup.hit(edits.marks, at: p) {
                selected = i
                if event.clickCount == 2 && edits.marks[i].kind == .text {
                    let m = edits.marks[i]
                    beginText(.mark(i), text: m.text, rect: m.rect, size: m.size)
                } else {
                    moving = (i, p, edits)
                }
            } else {
                selected = nil
            }
        case .text:
            if let i = Markup.hit(edits.marks, at: p), edits.marks[i].kind == .text {
                let m = edits.marks[i]
                beginText(.mark(i), text: m.text, rect: m.rect, size: m.size)
            } else {
                beginText(.new(p), text: "", rect: CGRect(x: p.x, y: p.y - textSize * 0.6, width: textSize * 6, height: textSize * 1.25), size: textSize)
            }
        case .date:
            add(textMark(Markup.today(), at: p))
        case .pen, .highlighter:
            start = p
            stroke = [p]
        default:
            start = p
        }
    }

    override func mouseDragged(with event: NSEvent) {
        let p = toPage(event)
        if let mv = moving {
            let d = CGVector(dx: p.x - mv.from.x, dy: p.y - mv.from.y)
            var e = mv.before
            if mode == .redact { e.covers[mv.index] = e.covers[mv.index].offsetBy(dx: d.dx, dy: d.dy) }
            else { e.marks[mv.index] = Markup.moved(e.marks[mv.index], by: d) }
            edits = e
            return
        }
        guard start != nil else { return }
        if tool == .pen || tool == .highlighter { stroke.append(p) }
        now = p
        needsDisplay = true
    }

    override func mouseUp(with event: NSEvent) {
        defer { start = nil; now = nil; stroke = []; moving = nil; needsDisplay = true }
        if let mv = moving {
            if edits != mv.before { onChange?(edits) }
            return
        }
        guard let a = start else { return }
        let b = now ?? a
        if mode == .redact {
            let box = PageRedaction.box(from: a, to: b, page: pageSize)
            if PageRedaction.isCover(box) {
                var e = edits
                e.covers.append(box)
                selected = e.covers.count - 1
                edits = e
                onChange?(e)
            }
            return
        }
        if let m = Markup.make(tool, from: a, to: b, stroke: stroke, color: color, signature: signature, page: pageSize) { add(m) }
    }

    private func add(_ m: PageMark) {
        var e = edits
        e.marks.append(m)
        edits = e
        selected = tool == .select ? e.marks.count - 1 : nil
        onChange?(e)
    }

    private func textMark(_ text: String, at p: CGPoint) -> PageMark {
        var m = PageMark(kind: .text, rect: .zero, text: text, size: textSize, color: color)
        m.rect = Markup.textRect(text, at: p, size: textSize, measured: (text as NSString).size(withAttributes: Pdf.textAttributes(m)))
        return m
    }

    // MARK: Keys

    override func keyDown(with event: NSEvent) {
        let step: CGFloat = event.modifierFlags.contains(.shift) ? 10 : 1
        switch event.keyCode {
        case 51, 117:   // Delete, forward delete
            guard let i = selected else { NSSound.beep(); return }
            var e = edits
            if mode == .redact { if i < e.covers.count { e.covers.remove(at: i) } } else if i < e.marks.count { e.marks.remove(at: i) }
            selected = nil
            edits = e
            onChange?(e)
        case 123, 124, 125, 126:   // arrows: nudge the selected mark, or turn the page
            let d: CGVector
            switch event.keyCode {
            case 123: d = CGVector(dx: -step, dy: 0)
            case 124: d = CGVector(dx: step, dy: 0)
            case 125: d = CGVector(dx: 0, dy: step)
            default: d = CGVector(dx: 0, dy: -step)
            }
            guard let i = selected else {
                if event.keyCode == 123 || event.keyCode == 126 { onTurnPage?(-1) } else { onTurnPage?(1) }
                return
            }
            var e = edits
            if mode == .redact { e.covers[i] = e.covers[i].offsetBy(dx: d.dx, dy: d.dy) } else { e.marks[i] = Markup.moved(e.marks[i], by: d) }
            edits = e
            onChange?(e)
        default:
            super.keyDown(with: event)
        }
    }

    // MARK: Typing

    private func beginText(_ target: TextTarget, text: String, rect: CGRect, size: CGFloat) {
        endText(commit: true)
        layoutPage()
        let f = NSTextField(string: text)
        f.isBordered = true
        f.drawsBackground = true
        f.backgroundColor = NSColor.white.withAlphaComponent(0.9)
        f.textColor = rgb(color)
        f.font = .systemFont(ofSize: max(6, size * scale))
        f.delegate = self
        f.target = self
        f.action = #selector(textEntered(_:))
        var frame = toView(rect)
        frame.size.width = max(frame.width, 140)
        frame.size.height = max(frame.height, (f.font?.boundingRectForFont.height ?? 16) + 6)
        f.frame = frame
        addSubview(f)
        textField = f
        textTarget = target
        window?.makeFirstResponder(f)
    }

    @objc private func textEntered(_ sender: NSTextField) { endText(commit: true) }

    func controlTextDidEndEditing(_ obj: Notification) { endText(commit: true) }

    /// Ends typing; with `commit`, the text becomes a mark, changes one, or fills the field.
    func endText(commit: Bool) {
        guard let f = textField, let target = textTarget else { return }
        textField = nil
        textTarget = nil
        let text = f.stringValue
        window?.makeFirstResponder(self)
        f.removeFromSuperview()
        guard commit else { return }
        switch target {
        case .new(let p):
            if !text.trimmingCharacters(in: .whitespaces).isEmpty { add(textMark(text, at: p)) }
        case .mark(let i):
            guard i < edits.marks.count else { return }
            var e = edits
            if text.trimmingCharacters(in: .whitespaces).isEmpty {
                e.marks.remove(at: i)
                selected = nil
            } else {
                let old = e.marks[i]
                var m = old
                m.text = text
                m.rect = Markup.textRect(text, at: CGPoint(x: old.rect.minX, y: old.rect.minY + old.size * 0.6), size: old.size,
                                         measured: (text as NSString).size(withAttributes: Pdf.textAttributes(old)))
                e.marks[i] = m
            }
            if e != edits { edits = e; onChange?(e) }
        case .field(let field):
            if text != (form[field.key] ?? field.original) { onFill?(field.key, text) }
        }
    }
}

final class PdfMarkupEditor: NSObject {
    struct State: Equatable {
        var edits: [PageEdits]
        var form: [String: String]
    }

    let shell: EditorShell
    private let canvas = MarkupCanvas()
    private let sources: PageSources
    private let refs: [PageRef]
    private let pageTool: PageTool
    private let undo: UndoStack<State>
    private let done: (State) -> Void
    private var index = 0
    private let tools: [MarkupTool]
    private var toolControl: NSSegmentedControl?
    private let find = NSSearchField()
    private var lastHint = ""

    /// `refs`: the pages to work on (with the edits they have); `form`: the page view's field values.
    init(_ tool: PageTool, sources: PageSources, refs: [PageRef], form: [String: String], done: @escaping (State) -> Void) {
        pageTool = tool
        self.sources = sources
        self.refs = refs
        self.done = done
        tools = MarkupTool.tools(for: tool)
        undo = UndoStack(State(edits: refs.map(\.edits), form: form))
        shell = EditorShell(title: tool.title, saveTitle: "Done", size: NSSize(width: 980, height: 760))
        super.init()
        shell.owner = self
        canvas.mode = tool
        canvas.color = tool == .sign ? MarkupTool.inks[0].1 : MarkupTool.palette[0].1
        if let first = tools.first { canvas.tool = tool == .sign ? .text : first }
        build()
        showPage()
    }

    private func build() {
        shell.onUndo = { [weak self] in self?.step(back: true) }
        shell.onRedo = { [weak self] in self?.step(back: false) }
        shell.isDirty = { [weak self] in self?.undo.hasChanges ?? false }
        shell.onSave = { [weak self] in
            guard let self else { return }
            self.canvas.endText(commit: true)
            self.done(self.undo.current)
            self.shell.close()
        }
        if refs.count > 1 {
            shell.addTool("Previous", symbol: "chevron.left", tip: "Previous page (←)") { [weak self] in self?.turn(-1) }
            shell.addTool("Next", symbol: "chevron.right", tip: "Next page (→)") { [weak self] in self?.turn(1) }
        }
        switch pageTool {
        case .redact:
            find.placeholderString = "Find text to cover"
            find.sendsWholeSearchString = true
            find.target = self
            find.action = #selector(findText)
            find.widthAnchor.constraint(equalToConstant: 220).isActive = true
            shell.addControl(find)
            shell.addTool("Personal info", symbol: "person.text.rectangle", tip: "Cover email addresses, phone numbers, card numbers and IBANs") { [weak self] in
                self?.coverPersonalInfo()
            }
        case .annotate, .sign:
            let control = NSSegmentedControl(labels: tools.map(\.label), trackingMode: .selectOne, target: self, action: #selector(toolChanged(_:)))
            for (i, t) in tools.enumerated() { control.setToolTip(t.hint, forSegment: i) }
            control.selectedSegment = tools.firstIndex(of: canvas.tool) ?? 0
            shell.addControl(control)
            toolControl = control
            if pageTool == .sign {
                shell.addTool("Signature\u{2026}", symbol: "signature", tip: "Draw or type your signature, then click where it goes") { [weak self] in
                    self?.askSignature()
                }
            }
            let colours = pageTool == .sign ? MarkupTool.inks : MarkupTool.palette
            let colourPopup = NSPopUpButton(frame: .zero, pullsDown: false)
            for (name, value) in colours {
                colourPopup.addItem(withTitle: name)
                colourPopup.lastItem?.image = swatch(value)
            }
            colourPopup.target = self
            colourPopup.action = #selector(colourChanged(_:))
            colourPopup.toolTip = "Colour"
            shell.addControl(colourPopup)
            let sizePopup = NSPopUpButton(frame: .zero, pullsDown: false)
            for s in MarkupTool.textSizes { sizePopup.addItem(withTitle: "\(Int(s)) pt") }
            sizePopup.selectItem(withTitle: "32 pt")
            sizePopup.target = self
            sizePopup.action = #selector(sizeChanged(_:))
            sizePopup.toolTip = "Text size"
            shell.addControl(sizePopup)
        }
        canvas.onChange = { [weak self] e in self?.changePage(e) }
        canvas.onFill = { [weak self] key, value in self?.fill(key, value) }
        canvas.onTurnPage = { [weak self] d in self?.turn(d) }
        shell.content = canvas
        shell.keyView = canvas
    }

    private func swatch(_ c: RGB) -> NSImage {
        NSImage(size: NSSize(width: 14, height: 14), flipped: false) { r in
            rgb(c).setFill()
            NSColor.gray.setStroke()
            let p = NSBezierPath(ovalIn: r.insetBy(dx: 1, dy: 1))
            p.fill()
            p.stroke()
            return true
        }
    }

    func present(over parent: EditorShell) { shell.show(over: parent) }

    // MARK: State

    private func push(_ s: State) {
        if undo.pushIfChanged(s) { showPage() }
    }

    private func changePage(_ e: PageEdits) {
        var s = undo.current
        s.edits[index] = e
        push(s)
    }

    private func fill(_ key: String, _ value: String) {
        var s = undo.current
        s.form[key] = value
        push(s)
    }

    private func step(back: Bool) {
        canvas.endText(commit: false)
        if (back ? undo.undo() : undo.redo()) != nil { showPage() }
    }

    private func turn(_ d: Int) {
        let next = index + d
        guard next >= 0, next < refs.count else { NSSound.beep(); return }
        canvas.endText(commit: true)
        index = next
        showPage()
    }

    private func showPage() {
        let s = undo.current, ref = refs[index]
        sources.apply(s.form)
        if canvas.page !== sources.page(ref) { canvas.page = sources.page(ref) }
        canvas.fields = pageTool == .sign ? sources.fields(file: ref.file, page: ref.page) : []
        canvas.form = s.form
        canvas.edits = s.edits[index]
        canvas.needsDisplay = true
        shell.setUndo(canUndo: undo.canUndo, canRedo: undo.canRedo)
        updateStatus()
    }

    private func updateStatus() {
        let ref = refs[index]
        var parts: [String] = []
        if refs.count > 1 { parts.append("Page \(index + 1) of \(refs.count)") }
        parts.append("\(sources.name(ref.file)) page \(ref.page + 1)")
        switch pageTool {
        case .redact:
            parts.append(lastHint.isEmpty ? "Drag over what to hide; a redacted page is saved as a picture, so nothing under a cover stays in the file" : lastHint)
        case .annotate, .sign:
            if pageTool == .sign && !canvas.fields.isEmpty { parts.append("Click a field to fill it in") }
            parts.append(canvas.tool.hint)
        }
        shell.status = parts.joined(separator: " \u{00B7} ")
    }

    // MARK: Tools

    @objc private func toolChanged(_ sender: NSSegmentedControl) {
        let t = tools[max(0, min(tools.count - 1, sender.selectedSegment))]
        if t == .signature && canvas.signature == nil {
            askSignature()
            return
        }
        canvas.tool = t
        updateStatus()
    }

    @objc private func colourChanged(_ sender: NSPopUpButton) {
        let colours = pageTool == .sign ? MarkupTool.inks : MarkupTool.palette
        let i = sender.indexOfSelectedItem
        if i >= 0 && i < colours.count { canvas.color = colours[i].1 }
    }

    @objc private func sizeChanged(_ sender: NSPopUpButton) {
        let i = sender.indexOfSelectedItem
        if i >= 0 && i < MarkupTool.textSizes.count { canvas.textSize = MarkupTool.textSizes[i] }
    }

    private func askSignature() {
        SignaturePad.ask(over: shell.window) { [weak self] signature in
            guard let self else { return }
            self.canvas.signature = signature
            self.canvas.tool = .signature
            self.toolControl?.selectedSegment = self.tools.firstIndex(of: .signature) ?? 0
            self.updateStatus()
        }
        // Until a signature is made, the tool row shows the tool in use.
        toolControl?.selectedSegment = tools.firstIndex(of: canvas.tool) ?? 0
    }

    /// Covers every place the text is, on all the pages this tool has open.
    @objc private func findText() {
        let query = find.stringValue
        guard !query.trimmingCharacters(in: .whitespaces).isEmpty else { return }
        cover("\u{201C}\(query)\u{201D}") { Pdf.find(query, on: $0) }
    }

    private func coverPersonalInfo() { cover("personal details") { Pdf.findPersonalInfo(on: $0) } }

    private func cover(_ what: String, _ finder: (PDFPage) -> [CGRect]) {
        canvas.endText(commit: true)
        var s = undo.current, found = 0
        for (i, ref) in refs.enumerated() {
            guard let page = sources.page(ref) else { continue }
            let new = finder(page).filter { box in !s.edits[i].covers.contains { $0.contains(box) } }
            found += new.count
            s.edits[i].covers += new
        }
        lastHint = found == 0 ? "No \(what) found" : "\(found) \(found == 1 ? "place" : "places") covered \u{00B7} review them, Delete removes one"
        push(s)
        updateStatus()
    }
}
