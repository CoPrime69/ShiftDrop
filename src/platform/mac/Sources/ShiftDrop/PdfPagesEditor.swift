import AppKit
import PDFKit
import UniformTypeIdentifiers

// The PDF page view and Merge's file list (ports of the Windows app's src/pdf/PageView and MergeView):
// - Pages (pdf.organize): a grid of page thumbnails per PDF; drag to reorder, turn, duplicate, delete, add the
//   pages of another PDF; Save writes "name (organized).pdf".
// - Edit (pdf.edit): the same grid over one or more PDFs or documents (laid out as pages first), plus Edit page:
//   Redact, Annotate and Fill and sign (PdfMarkupEditor.swift), and Revert. Several files are merged:
//   "name (merged).pdf"; one is "name (edited).pdf".
// - Merge (pdf.merge): the dropped PDFs as a list, top to bottom; drag to reorder, leave one out; More… shows
//   every page in the page view; Merge writes "name (merged).pdf".
// Nothing touches the dropped files; every save is a new file under the app's naming (EditorShell.commit).

enum PdfEditors {
    /// The actions that open a window first: Save in it finishes the run.
    static let actions: Set<String> = ["pdf.organize", "pdf.edit", "pdf.merge"]

    static func open(_ recipe: Recipe, files: [URL], done: @escaping (JobResult) -> Void) {
        let action = recipe.steps.first?.action ?? ""
        func failed(_ title: String, _ detail: String) { done(JobResult(outcome: .failure, title: title, subtitle: detail, outputs: [])) }
        do {
            switch action {
            case "pdf.organize":
                for file in files {   // one window per PDF, each saved on its own
                    let sources = PageSources()
                    try sources.add(file)
                    PdfPagesEditor(mode: .organize, recipe: recipe, sources: sources, done: done).show()
                }
            case "pdf.edit":
                let sources = PageSources()
                for file in files { try sources.add(file) }
                PdfPagesEditor(mode: .edit, recipe: recipe, sources: sources, done: done).show()
            case "pdf.merge":
                guard files.count >= 2 else { return failed("Couldn\u{2019}t do it", "Drop two or more PDFs to merge them") }
                let sources = PageSources()
                for file in files { try sources.add(file) }
                PdfMergeList(recipe: recipe, sources: sources, done: done).show()
            default:
                failed("Not available yet", action)
            }
        } catch {
            failed("Couldn\u{2019}t open it", error.localizedDescription)
        }
    }
}

/// Where the cells of the page grid go (plain geometry, unit-tested).
struct GridLayout: Equatable {
    var cell = CGSize(width: 150, height: 196)
    var gap: CGFloat = 12
    var inset: CGFloat = 16

    func columns(width: CGFloat) -> Int { max(1, Int((width - 2 * inset + gap) / (cell.width + gap))) }

    func rows(count: Int, width: CGFloat) -> Int {
        let c = columns(width: width)
        return (count + c - 1) / c
    }

    func frame(_ i: Int, width: CGFloat) -> CGRect {
        let c = columns(width: width)
        return CGRect(x: inset + CGFloat(i % c) * (cell.width + gap), y: inset + CGFloat(i / c) * (cell.height + gap),
                      width: cell.width, height: cell.height)
    }

    func height(count: Int, width: CGFloat) -> CGFloat {
        let r = rows(count: count, width: width)
        return 2 * inset + CGFloat(r) * cell.height + CGFloat(max(0, r - 1)) * gap
    }

    /// The cell under `p`, if any.
    func index(at p: CGPoint, count: Int, width: CGFloat) -> Int? {
        let c = columns(width: width)
        let col = Int(floor((p.x - inset) / (cell.width + gap))), row = Int(floor((p.y - inset) / (cell.height + gap)))
        guard col >= 0, col < c, row >= 0 else { return nil }
        let i = row * c + col
        guard i < count, frame(i, width: width).contains(p) else { return nil }
        return i
    }

    /// Where pages dropped at `p` go: before this index (count = at the end), the gap nearest the point.
    func insertion(at p: CGPoint, count: Int, width: CGFloat) -> Int {
        let c = columns(width: width), r = max(1, rows(count: count, width: width))
        let row = min(max(0, Int(floor((p.y - inset + gap / 2) / (cell.height + gap)))), r - 1)
        let col = min(max(0, Int(((p.x - inset + gap / 2) / (cell.width + gap)).rounded())), c)
        return min(row * c + col, count)
    }
}

/// The grid of page thumbnails: click, ⌘-click and ⇧-click select; drag moves the selected pages.
final class PageGridView: NSView {
    var plan: [PageRef] = [] { didSet { relayout() } }
    var selection = Set<Int>() { didSet { needsDisplay = true; onSelection?() } }
    var sources: PageSources?
    var layout = GridLayout()
    var onSelection: (() -> Void)?
    var onMove: (([Int], Int) -> Void)?
    var onDelete: (() -> Void)?
    var onRotate: ((Int) -> Void)?
    var onOpen: ((Int, NSEvent) -> Void)?
    var contextMenu: (() -> NSMenu?)?

    private var anchor: Int?
    private var press: (point: CGPoint, index: Int?, wasSelected: Bool)?
    private var dropIndex: Int?
    private var cache: [String: CGImage] = [:]

    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { true }

    func relayout() {
        setFrameSize(frame.size)
        needsDisplay = true
    }

    override func setFrameSize(_ newSize: NSSize) {
        let room = enclosingScrollView?.contentSize.height ?? 0
        super.setFrameSize(NSSize(width: newSize.width, height: max(layout.height(count: plan.count, width: newSize.width), room)))
    }

    func clearCache() {
        cache.removeAll()
        needsDisplay = true
    }

    private func thumbnail(_ ref: PageRef) -> CGImage? {
        let key = "\(ref.file):\(ref.page):\(ref.rotation):\(ref.edits.isEmpty ? 0 : "\(ref.edits)".hashValue)"
        if let hit = cache[key] { return hit }
        guard let sources, let image = Pdf.picture(ref, sources: sources, maxSide: 2 * layout.cell.width) else { return nil }
        if cache.count > 600 { cache.removeAll() }
        cache[key] = image
        return image
    }

    func scrollTo(_ i: Int) {
        guard i >= 0, i < plan.count else { return }
        scrollToVisible(layout.frame(i, width: bounds.width).insetBy(dx: 0, dy: -layout.gap))
    }

    // MARK: Drawing

    override func draw(_ dirtyRect: NSRect) {
        Palette.dynamic { $0.disc }.setFill()
        dirtyRect.fill()
        let width = bounds.width
        for i in plan.indices {
            let f = layout.frame(i, width: width)
            if f.intersects(dirtyRect) { drawCell(i, in: f) }
        }
        if let d = dropIndex {
            // The caret: at the left edge of the page it goes before, or after the last one.
            let f = d < plan.count ? layout.frame(d, width: width) : layout.frame(max(0, plan.count - 1), width: width)
            let x = d < plan.count ? f.minX - layout.gap / 2 : f.maxX + layout.gap / 2
            Palette.dynamic { $0.accent }.setFill()
            NSBezierPath(roundedRect: NSRect(x: x - 2, y: f.minY + 4, width: 4, height: f.height - 8), xRadius: 2, yRadius: 2).fill()
        }
    }

    private func drawCell(_ i: Int, in f: CGRect) {
        let ref = plan[i]
        if selection.contains(i) {
            Palette.dynamic { $0.accent.withAlphaComponent(0.25) }.setFill()
            NSBezierPath(roundedRect: f, xRadius: 8, yRadius: 8).fill()
        }
        let box = CGRect(x: f.minX + 10, y: f.minY + 10, width: f.width - 20, height: f.height - 44)
        if let image = thumbnail(ref) {
            let s = min(box.width / CGFloat(image.width), box.height / CGFloat(image.height))
            let size = CGSize(width: CGFloat(image.width) * s, height: CGFloat(image.height) * s)
            let r = CGRect(x: box.midX - size.width / 2, y: box.maxY - size.height, width: size.width, height: size.height)
            NSImage(cgImage: image, size: size).draw(in: r, from: .zero, operation: .sourceOver, fraction: 1, respectFlipped: true, hints: nil)
            NSColor.black.withAlphaComponent(0.18).setStroke()
            NSBezierPath(rect: r.insetBy(dx: 0.5, dy: 0.5)).stroke()
        }
        var label = "\(i + 1)"
        if (sources?.files.count ?? 1) > 1 || ref.page != i { label += " \u{00B7} p. \(ref.page + 1)" }
        if ref.rotation != 0 { label += " \u{00B7} \(ref.rotation)\u{00B0}" }
        if !ref.edits.isEmpty { label += " \u{00B7} edited" }
        let attrs: [NSAttributedString.Key: Any] = [.font: NSFont.systemFont(ofSize: 11), .foregroundColor: Palette.dynamic { $0.subtleText }]
        let size = (label as NSString).size(withAttributes: attrs)
        (label as NSString).draw(at: NSPoint(x: f.midX - size.width / 2, y: f.maxY - 26), withAttributes: attrs)
    }

    // MARK: Mouse

    override func mouseDown(with event: NSEvent) {
        window?.makeFirstResponder(self)
        let p = convert(event.locationInWindow, from: nil)
        let i = layout.index(at: p, count: plan.count, width: bounds.width)
        if event.clickCount == 2, let i {
            onOpen?(i, event)
            return
        }
        let wasSelected = i.map { selection.contains($0) } ?? false
        let command = event.modifierFlags.contains(.command), shift = event.modifierFlags.contains(.shift)
        if let i {
            if command {
                if wasSelected { selection.remove(i) } else { selection.insert(i) }
                anchor = i
            } else if shift, let a = anchor {
                selection = Set(min(a, i)...max(a, i))
            } else if !wasSelected {
                selection = [i]
                anchor = i
            }
        } else if !command && !shift {
            selection = []
        }
        press = (p, i, wasSelected)
    }

    override func mouseDragged(with event: NSEvent) {
        guard let pr = press, let i = pr.index, selection.contains(i) else { return }
        let p = convert(event.locationInWindow, from: nil)
        if dropIndex == nil && hypot(p.x - pr.point.x, p.y - pr.point.y) < 5 { return }
        autoscroll(with: event)
        dropIndex = layout.insertion(at: p, count: plan.count, width: bounds.width)
        needsDisplay = true
    }

    override func mouseUp(with event: NSEvent) {
        defer { press = nil; dropIndex = nil; needsDisplay = true }
        if let d = dropIndex {
            onMove?(selection.sorted(), d)
            return
        }
        if let pr = press, let i = pr.index, pr.wasSelected, event.modifierFlags.intersection([.command, .shift]).isEmpty {
            selection = [i]
            anchor = i
        }
    }

    override func menu(for event: NSEvent) -> NSMenu? {
        let p = convert(event.locationInWindow, from: nil)
        if let i = layout.index(at: p, count: plan.count, width: bounds.width), !selection.contains(i) {
            selection = [i]
            anchor = i
        }
        return selection.isEmpty ? nil : contextMenu?()
    }

    // MARK: Keys

    /// ⌘A selects every page.
    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        if window?.firstResponder === self, event.modifierFlags.intersection(.deviceIndependentFlagsMask) == .command,
           event.charactersIgnoringModifiers == "a" {
            selection = Set(plan.indices)
            return true
        }
        return super.performKeyEquivalent(with: event)
    }

    override func keyDown(with event: NSEvent) {
        let key = event.charactersIgnoringModifiers?.lowercased() ?? ""
        switch event.keyCode {
        case 51, 117:   // Delete, forward delete
            onDelete?()
        case 36, 76:    // Return, Enter
            if let i = selection.min() { onOpen?(i, event) }
        case 123, 124, 125, 126:
            guard !plan.isEmpty else { return }
            let c = layout.columns(width: bounds.width)
            let delta: Int
            switch event.keyCode {
            case 123: delta = -1
            case 124: delta = 1
            case 125: delta = c
            default: delta = -c
            }
            if event.modifierFlags.contains(.option), let lo = selection.min(), let hi = selection.max() {
                // ⌥ + arrows move the selected pages.
                let before = delta < 0 ? max(0, lo + delta) : min(plan.count, hi + 1 + delta)
                onMove?(selection.sorted(), before)
                return
            }
            let current = anchor ?? selection.min() ?? -delta
            let next = min(max(current + delta, 0), plan.count - 1)
            if event.modifierFlags.contains(.shift), let a = anchor {
                selection = Set(min(a, next)...max(a, next))
            } else {
                selection = [next]
                anchor = next
            }
            scrollTo(next)
        default:
            if key == "r" { onRotate?(event.modifierFlags.contains(.shift) ? -90 : 90) } else { super.keyDown(with: event) }
        }
    }
}

final class PdfPagesEditor: NSObject {
    enum Mode { case organize, edit, merge }

    struct State: Equatable {
        var plan: [PageRef]
        var form: [String: String] = [:]
    }

    let shell: EditorShell
    private let grid = PageGridView()
    private let sources: PageSources
    private let undo: UndoStack<State>
    private let mode: Mode
    private let recipe: Recipe
    private let dropped: Int   // files dropped on the slice (Edit with several merges them)
    private var revertButton: NSButton?
    private var note = ""      // a one-off line, such as what Add files… did

    init(mode: Mode, recipe: Recipe, sources: PageSources, plan: [PageRef]? = nil, done: @escaping (JobResult) -> Void) {
        self.mode = mode
        self.recipe = recipe
        self.sources = sources
        dropped = sources.files.count
        undo = UndoStack(State(plan: plan ?? PagePlan.all((0..<sources.files.count).map(sources.pageCount))))
        let first = sources.name(0)
        let title: String
        switch mode {
        case .organize: title = "Organize pages \u{00B7} \(first)"
        case .edit: title = sources.files.count == 1 ? "Edit PDF \u{00B7} \(first)" : "Edit \(sources.files.count) files"
        case .merge: title = "Merge \(sources.files.count) PDFs \u{00B7} every page"
        }
        shell = EditorShell(title: title, saveTitle: mode == .merge ? "Merge and export" : "Save", size: NSSize(width: 1040, height: 720))
        super.init()
        shell.owner = self
        shell.onSaved = done
        build()
        refresh()
    }

    func show() { shell.show() }

    private var state: State { undo.current }

    private var editsPages: Bool { mode != .organize }

    private func build() {
        shell.onUndo = { [weak self] in self?.step(back: true) }
        shell.onRedo = { [weak self] in self?.step(back: false) }
        shell.isDirty = { [weak self] in self?.undo.hasChanges ?? false }
        shell.addTool("Rotate left", symbol: "rotate.left", tip: "Rotate left (\u{21E7}R)") { [weak self] in self?.rotate(-90) }
        shell.addTool("Rotate right", symbol: "rotate.right", tip: "Rotate right (R)") { [weak self] in self?.rotate(90) }
        shell.addTool("Duplicate", symbol: "plus.square.on.square", tip: "Duplicate (\u{2318}D)", key: "d", modifiers: [.command]) { [weak self] in
            self?.duplicate()
        }
        shell.addTool("Delete", symbol: "trash", tip: "Delete (\u{232B})") { [weak self] in self?.delete() }
        shell.addTool("Add files\u{2026}", symbol: "doc.badge.plus", tip: "Add the pages of another PDF") { [weak self] in self?.addFiles() }
        if editsPages {
            shell.addMenu("Edit page", symbol: "pencil.tip.crop.circle", items: toolItems)
            revertButton = shell.addTool("Revert", symbol: "arrow.counterclockwise", tip: "Back to the original page") { [weak self] in self?.revert() }
        }
        shell.onSave = { [weak self] in self?.save() }
        shell.onClose = { [weak self] in self?.sources.cleanUp() }

        grid.sources = sources
        grid.onSelection = { [weak self] in self?.updateStatus() }
        grid.onMove = { [weak self] sel, before in self?.move(sel, before: before) }
        grid.onDelete = { [weak self] in self?.delete() }
        grid.onRotate = { [weak self] d in self?.rotate(d) }
        grid.onOpen = { [weak self] i, event in self?.open(i, event: event) }
        grid.contextMenu = { [weak self] in self?.contextMenu() }
        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        scroll.drawsBackground = false
        scroll.documentView = grid
        grid.autoresizingMask = [.width]
        grid.frame = NSRect(x: 0, y: 0, width: 1000, height: 600)
        shell.content = scroll
        shell.keyView = grid
    }

    private var toolItems: [(String, () -> Void)] {
        [("Redact\u{2026}", { [weak self] in self?.openTool(.redact) }),
         ("Annotate\u{2026}", { [weak self] in self?.openTool(.annotate) }),
         ("Fill and sign\u{2026}", { [weak self] in self?.openTool(.sign) })]
    }

    private func contextMenu() -> NSMenu {
        var items: [(String, () -> Void)] = [
            ("Rotate right", { [weak self] in self?.rotate(90) }),
            ("Rotate left", { [weak self] in self?.rotate(-90) }),
            ("Duplicate", { [weak self] in self?.duplicate() }),
            ("Delete", { [weak self] in self?.delete() }),
        ]
        if editsPages {
            items.append(("-", {}))
            items += toolItems
            items.append(("Revert to the original", { [weak self] in self?.revert() }))
        }
        return shell.makeMenu(items)
    }

    /// Double-click or Return on a page: the Edit page menu there (Pages has nothing more to show).
    private func open(_ i: Int, event: NSEvent) {
        guard editsPages else { return }
        grid.selection = [i]
        let menu = shell.makeMenu(toolItems)
        let at = grid.convert(event.locationInWindow, from: nil)
        _ = menu.popUp(positioning: nil, at: event.type == .keyDown ? grid.layout.frame(i, width: grid.bounds.width).origin : at, in: grid)
    }

    // MARK: State

    private func push(_ s: State, select: [Int]) {
        note = ""
        if undo.pushIfChanged(s) { refresh() }
        grid.selection = Set(select)
        if let first = select.first { grid.scrollTo(first) }
    }

    private func step(back: Bool) {
        guard (back ? undo.undo() : undo.redo()) != nil else { return }
        grid.selection = grid.selection.filter { $0 < state.plan.count }
        grid.clearCache()
        refresh()
    }

    private func refresh() {
        sources.apply(state.form)
        grid.plan = state.plan
        shell.setUndo(canUndo: undo.canUndo, canRedo: undo.canRedo)
        shell.saveEnabled = !state.plan.isEmpty
        updateStatus()
    }

    private func updateStatus() {
        let plan = state.plan, selected = grid.selection.count, edited = PagePlan.editedCount(plan)
        revertButton?.isEnabled = grid.selection.contains { $0 < plan.count && !plan[$0].edits.isEmpty }
        if plan.isEmpty {
            shell.status = "No pages left. Undo (\u{2318}Z) brings them back."
            return
        }
        var parts = [editsPages ? "\(PagePlan.pages(plan.count)) in all" : PagePlan.pages(plan.count)]
        if selected > 0 { parts.append("\(selected) selected") }
        if edited > 0 { parts.append("\(edited) edited") }
        if !note.isEmpty { parts.append(note) }
        parts.append(editsPages ? "Drag pages to reorder \u{00B7} R turns \u{00B7} Delete leaves out \u{00B7} right-click to edit"
                                : "Drag to move \u{00B7} R rotates \u{00B7} \u{2318}D duplicates \u{00B7} Delete deletes")
        shell.status = parts.joined(separator: " \u{00B7} ")
    }

    private var selected: [Int] {
        let sel = grid.selection.sorted()
        if sel.isEmpty { NSSound.beep() }
        return sel
    }

    // MARK: Page operations

    private func rotate(_ degrees: Int) {
        let sel = selected
        guard !sel.isEmpty else { return }
        var s = state
        PagePlan.rotate(&s.plan, selection: sel, degrees: degrees)
        push(s, select: sel)
    }

    private func duplicate() {
        let sel = selected
        guard !sel.isEmpty else { return }
        var s = state
        let copies = PagePlan.duplicate(&s.plan, selection: sel)
        push(s, select: copies)
    }

    private func delete() {
        let sel = selected
        guard !sel.isEmpty else { return }
        var s = state
        let focus = PagePlan.remove(&s.plan, selection: sel)
        push(s, select: focus.map { [$0] } ?? [])
    }

    private func move(_ sel: [Int], before: Int) {
        var s = state
        let now = PagePlan.move(&s.plan, selection: sel, before: before)
        push(s, select: now)
    }

    private func revert() {
        let sel = selected
        guard !sel.isEmpty else { return }
        var s = state
        PagePlan.revert(&s.plan, selection: sel)
        push(s, select: sel)
        grid.clearCache()
    }

    /// Add files…: the pages of other PDFs, after the selection (or at the end).
    private func addFiles() {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.pdf]
        panel.allowsMultipleSelection = true
        panel.prompt = "Add"
        panel.beginSheetModal(for: shell.window) { [weak self] response in
            guard let self, response == .OK else { return }
            var s = self.state, pages: [PageRef] = [], added: [String] = [], failed: [String] = []
            for url in panel.urls {
                if self.sources.files.contains(url) {
                    failed.append("\(url.lastPathComponent) is already here; Duplicate (\u{2318}D) copies pages")
                    continue
                }
                do {
                    let f = try self.sources.add(url)
                    pages += (0..<self.sources.pageCount(f)).map { PageRef(file: f, page: $0) }
                    added.append(url.lastPathComponent)
                } catch {
                    failed.append(error.localizedDescription)
                }
            }
            let at = (self.grid.selection.max() ?? s.plan.count - 1) + 1
            let now = PagePlan.insert(&s.plan, pages, at: at)
            var note = ""
            if added.count == 1 { note = "Added \(added[0]) (\(PagePlan.pages(pages.count)))" }
            else if added.count > 1 { note = "Added \(added.count) PDFs (\(PagePlan.pages(pages.count)))" }
            if let why = failed.first { note += (note.isEmpty ? "" : ". ") + "Not added: \(why)" }
            self.push(s, select: now)
            self.note = note   // until the next change
            self.updateStatus()
        }
    }

    /// Redact, Annotate or Fill and sign on the selected pages (all of them when none is selected).
    private func openTool(_ tool: PageTool) {
        guard !state.plan.isEmpty else { NSSound.beep(); return }
        let chosen = grid.selection.isEmpty ? Array(state.plan.indices) : grid.selection.sorted()
        let refs = chosen.map { state.plan[$0] }
        let editor = PdfMarkupEditor(tool, sources: sources, refs: refs, form: state.form) { [weak self] result in
            guard let self else { return }
            var s = self.state
            for (k, i) in chosen.enumerated() where i < s.plan.count && k < result.edits.count { s.plan[i].edits = result.edits[k] }
            s.form = result.form
            self.push(s, select: chosen)
        }
        editor.shell.onClose = { [weak self] in
            guard let self else { return }
            self.sources.apply(self.state.form)   // Cancel leaves the fields as the page view has them
            self.grid.clearCache()
            self.updateStatus()
        }
        editor.present(over: shell)
    }

    // MARK: Save

    private func save() {
        let s = state, sources = self.sources, mode = self.mode, dropped = self.dropped, recipe = self.recipe
        shell.save {
            let data = try Pdf.assemble(s.plan, sources: sources, form: s.form)
            let merging = mode == .merge || (mode == .edit && dropped > 1)
            let suffix = mode == .edit && dropped > 1 ? "merged" : recipe.suffix
            let url = try EditorShell.commit(source: sources.files[0], suffix: suffix, ext: "pdf") { try data.write(to: $0) }
            let documents = sources.files.contains { FileKinds.kind(of: $0) != .pdf }
            let title = PagePlan.savedText(pages: s.plan.count, edited: PagePlan.editedCount(s.plan), merged: merging ? dropped : 0,
                                           noun: documents ? "files" : "PDFs")
            return JobResult(outcome: .success, title: title, subtitle: url.lastPathComponent, outputs: [url])
        }
    }
}

/// Merge's list: the PDFs top to bottom.
private final class MergeTable: NSTableView {
    var onDelete: (() -> Void)?
    var onNudge: ((Int) -> Void)?
    override func keyDown(with event: NSEvent) {
        let option = event.modifierFlags.contains(.option)
        switch event.keyCode {
        case 51, 117: onDelete?()
        case 126 where option: onNudge?(-1)   // ⌥↑
        case 125 where option: onNudge?(1)    // ⌥↓
        default: super.keyDown(with: event)
        }
    }
}

final class PdfMergeList: NSObject, NSTableViewDataSource, NSTableViewDelegate {
    private static let rowType = NSPasteboard.PasteboardType("dev.shiftdrop.mac.merge-row")

    let shell: EditorShell
    private let table = MergeTable()
    private let sources: PageSources
    private let undo: UndoStack<[Int]>
    private let recipe: Recipe
    private let done: (JobResult) -> Void
    private var handedOver = false

    init(recipe: Recipe, sources: PageSources, done: @escaping (JobResult) -> Void) {
        self.recipe = recipe
        self.sources = sources
        self.done = done
        undo = UndoStack(Array(0..<sources.files.count))
        shell = EditorShell(title: "Merge PDFs", saveTitle: "Merge", size: NSSize(width: 640, height: 520))
        super.init()
        shell.owner = self
        shell.onSaved = done
        build()
        refresh()
    }

    func show() { shell.show() }

    private var order: [Int] { undo.current }

    private func build() {
        shell.onUndo = { [weak self] in if self?.undo.undo() != nil { self?.refresh() } }
        shell.onRedo = { [weak self] in if self?.undo.redo() != nil { self?.refresh() } }
        shell.isDirty = { [weak self] in self?.undo.hasChanges ?? false }
        shell.addTool("Move up", symbol: "arrow.up", tip: "Move up (\u{2325}\u{2191})") { [weak self] in self?.nudge(-1) }
        shell.addTool("Move down", symbol: "arrow.down", tip: "Move down (\u{2325}\u{2193})") { [weak self] in self?.nudge(1) }
        shell.addTool("Leave out", symbol: "minus.circle", tip: "Leave out (\u{232B})") { [weak self] in self?.remove() }
        shell.addFlexibleSpace()
        shell.addTool("More\u{2026}", symbol: "square.grid.2x2", tip: "Every page: reorder, turn and edit pages") { [weak self] in self?.more() }
        shell.onSave = { [weak self] in self?.merge() }
        shell.onClose = { [weak self] in
            guard let self, !self.handedOver else { return }
            self.sources.cleanUp()
        }

        let column = NSTableColumn(identifier: NSUserInterfaceItemIdentifier("file"))
        column.resizingMask = .autoresizingMask
        table.addTableColumn(column)
        table.headerView = nil
        table.rowHeight = 34
        table.allowsMultipleSelection = true
        table.style = .inset
        table.dataSource = self
        table.delegate = self
        table.registerForDraggedTypes([Self.rowType])
        table.setDraggingSourceOperationMask(.move, forLocal: true)
        table.onDelete = { [weak self] in self?.remove() }
        table.onNudge = { [weak self] d in self?.nudge(d) }
        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        scroll.documentView = table
        shell.content = scroll
        shell.keyView = table
    }

    private func refresh() {
        let sel = table.selectedRowIndexes
        table.reloadData()
        table.selectRowIndexes(sel.filteredIndexSet { $0 < order.count }, byExtendingSelection: false)
        shell.setUndo(canUndo: undo.canUndo, canRedo: undo.canRedo)
        shell.saveEnabled = order.count >= 2
        let pages = order.reduce(0) { $0 + sources.pageCount($1) }
        shell.status = order.count < 2
            ? "Merge needs two or more PDFs. Undo (\u{2318}Z) brings one back."
            : "Merge \(order.count) PDFs, top to bottom \u{00B7} \(pages) pages in all \u{00B7} Drag to reorder \u{00B7} \u{2325}\u{2191}/\u{2193} moves \u{00B7} Delete leaves one out \u{00B7} More\u{2026} shows every page"
    }

    private func set(_ next: [Int], select: [Int]) {
        if undo.pushIfChanged(next) { refresh() }
        table.selectRowIndexes(IndexSet(select), byExtendingSelection: false)
    }

    private func nudge(_ d: Int) {
        let sel = Array(table.selectedRowIndexes)
        guard let lo = sel.min(), let hi = sel.max() else { NSSound.beep(); return }
        var o = order
        let now = PagePlan.move(&o, selection: sel, before: d < 0 ? max(0, lo - 1) : min(o.count, hi + 2))
        set(o, select: now)
    }

    private func remove() {
        let sel = Array(table.selectedRowIndexes)
        guard !sel.isEmpty else { NSSound.beep(); return }
        var o = order
        let focus = PagePlan.remove(&o, selection: sel)
        set(o, select: focus.map { [$0] } ?? [])
    }

    /// More…: every page of the list's files, in its order, in the page view; it saves the merge from there.
    private func more() {
        guard !order.isEmpty else { NSSound.beep(); return }
        let plan = PagePlan.all((0..<sources.files.count).map(sources.pageCount), order: order)
        let pages = PdfPagesEditor(mode: .merge, recipe: recipe, sources: sources, plan: plan, done: done)
        handedOver = true
        shell.close()
        pages.show()
    }

    private func merge() {
        let plan = PagePlan.all((0..<sources.files.count).map(sources.pageCount), order: order)
        let sources = self.sources, recipe = self.recipe, count = order.count, first = order.first ?? 0
        shell.save {
            let data = try Pdf.assemble(plan, sources: sources)
            let url = try EditorShell.commit(source: sources.files[first], suffix: recipe.suffix, ext: "pdf") { try data.write(to: $0) }
            return JobResult(outcome: .success, title: PagePlan.savedText(pages: plan.count, edited: 0, merged: count), subtitle: url.lastPathComponent,
                             outputs: [url])
        }
    }

    // MARK: Table

    func numberOfRows(in tableView: NSTableView) -> Int { order.count }

    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        guard row < order.count else { return nil }
        let f = order[row]
        let cell = NSTableCellView()
        let label = NSTextField(labelWithString: "\(row + 1).  \(sources.name(f))  \u{00B7}  \(PagePlan.pages(sources.pageCount(f)))")
        label.lineBreakMode = .byTruncatingMiddle
        label.translatesAutoresizingMaskIntoConstraints = false
        cell.addSubview(label)
        cell.textField = label
        NSLayoutConstraint.activate([
            label.centerYAnchor.constraint(equalTo: cell.centerYAnchor),
            label.leadingAnchor.constraint(equalTo: cell.leadingAnchor, constant: 8),
            label.trailingAnchor.constraint(lessThanOrEqualTo: cell.trailingAnchor, constant: -8),
        ])
        return cell
    }

    func tableView(_ tableView: NSTableView, pasteboardWriterForRow row: Int) -> NSPasteboardWriting? {
        let item = NSPasteboardItem()
        item.setString(String(row), forType: Self.rowType)
        return item
    }

    func tableView(_ tableView: NSTableView, validateDrop info: NSDraggingInfo, proposedRow row: Int,
                   proposedDropOperation dropOperation: NSTableView.DropOperation) -> NSDragOperation {
        guard (info.draggingSource as? NSTableView) === tableView else { return [] }
        if dropOperation == .on { tableView.setDropRow(row, dropOperation: .above) }
        return .move
    }

    func tableView(_ tableView: NSTableView, acceptDrop info: NSDraggingInfo, row: Int, dropOperation: NSTableView.DropOperation) -> Bool {
        let rows = (info.draggingPasteboard.pasteboardItems ?? []).compactMap { $0.string(forType: Self.rowType).flatMap { Int($0) } }
        guard !rows.isEmpty else { return false }
        var o = order
        let now = PagePlan.move(&o, selection: rows, before: row)
        set(o, select: now)
        return true
    }
}
