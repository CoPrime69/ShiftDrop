import AppKit

/// The photo editor: Crop, Adjust, Redact and Mark up on one window, a tab each, as on Windows' picture editor.
/// The picture is edited at preview size; Save hands the edit to the job runner as the open tab's recipe (its name in
/// History, its suffix on the file), which renders it at full size into a new file next to each dropped picture.
final class PhotoEditor: NSObject {
    private static let tabs: [(title: String, recipe: String, action: String)] = [
        ("Crop", "crop", "crop.image"), ("Adjust", "edit-photos", "photo.adjust"),
        ("Redact", "redact", "redact.image"), ("Mark up", "annotate-photos", "photo.annotate"),
    ]
    static func handles(_ action: String) -> Bool { tabs.contains { $0.action == action } }

    private static let previewEdge = 1600

    private let recipe: Recipe
    private let files: [URL]
    private let done: (Recipe, [URL]) -> Void
    private let source: CGImage
    private var edit = PhotoEdit()
    private let stack = UndoStack(PhotoEdit())
    private let canvas = PhotoCanvas()
    private var chrome: MediaEditorChrome?
    private var redactStyle: Redaction.Style = .blur
    private var renderPending = false
    private var sliderInUse = -1
    private var valueLabels: [NSTextField] = []

    /// Opens the editor on the dropped pictures (the first one is shown); `done` gets the recipe to run.
    static func open(recipe: Recipe, files: [URL], done: @escaping (Recipe, [URL]) -> Void) {
        let pictures = files.filter(ImagePipeline.isImage)
        guard let first = pictures.first else { return }
        DispatchQueue.global(qos: .userInitiated).async {
            let preview = try? Self.previewImage(first)
            DispatchQueue.main.async {
                guard let preview else { NSSound.beep(); return }
                PhotoEditor(recipe: recipe, files: pictures, preview: preview, done: done).show()
            }
        }
    }

    private static func previewImage(_ url: URL) throws -> CGImage {
        let img = try ImagePipeline.load(url)
        let long = max(img.width, img.height)
        guard long > previewEdge else { return img }
        let f = Double(previewEdge) / Double(long)
        return try ImagePipeline.resize(img, to: (max(1, Int(Double(img.width) * f)), max(1, Int(Double(img.height) * f))))
    }

    private init(recipe: Recipe, files: [URL], preview: CGImage, done: @escaping (Recipe, [URL]) -> Void) {
        self.recipe = recipe
        self.files = files
        self.source = preview
        self.done = done
        super.init()
        edit = PhotoEdit.from(recipe.steps.first ?? Step(action: "", params: [:]))
    }

    private func show() {
        let start = Self.tabs.firstIndex { $0.action == recipe.steps.first?.action } ?? 0
        let title = files.count > 1 ? "\(files[0].lastPathComponent) and \(files.count - 1) more" : files[0].lastPathComponent
        let chrome = MediaEditorChrome(title: title, tabs: Self.tabs.map(\.title), selected: start, content: canvas, owner: self)
        self.chrome = chrome
        chrome.onTab = { [weak self] i in self?.showTab(i) }
        chrome.onSave = { [weak self] in self?.save() }
        chrome.setUndo(stack, undo: { [weak self] in self?.undo() }, redo: { [weak self] in self?.redo() })
        canvas.onCropBegin = { [weak self] in self?.remember() }
        canvas.onCrop = { [weak self] r in
            guard let self else { return }
            self.edit.crop = r
            self.canvas.crop = r
        }
        canvas.onRedact = { [weak self] r in
            guard let self else { return }
            self.change { $0.redactions.append(Redaction(rect: r, style: self.redactStyle)) }
        }
        canvas.onMark = { [weak self] m in self?.change { $0.marks.append(m) } }
        canvas.onText = { [weak self] p, size in self?.askText(at: p, size: size) }
        render()
        chrome.show()
    }

    // MARK: Changes, undo and the preview

    private func remember() {
        stack.remember(edit)
        chrome?.updateUndo(stack)
    }

    private func change(_ f: (inout PhotoEdit) -> Void) {
        remember()
        f(&edit)
        render()
    }

    private func undo() { if let e = stack.undo(showing: edit) { show(e) } }
    private func redo() { if let e = stack.redo(showing: edit) { show(e) } }

    private func show(_ e: PhotoEdit) {
        edit = e
        chrome?.updateUndo(stack)
        render()
    }

    private func render() {
        guard let shown = try? PhotoRender.render(source, edit, crop: false) else { return }
        canvas.image = shown
        canvas.crop = edit.crop
        canvas.aspect = CropMath.ratio(edit.aspect, width: Double(shown.width), height: Double(shown.height))
        chrome?.setStatus(files.count > 1 ? "The same edit goes to all \(files.count) pictures, each saved as a copy"
                                          : "Saved as a copy next to the original")
    }

    /// Slider moves render once per pass of the run loop, however many arrive.
    private func scheduleRender() {
        guard !renderPending else { return }
        renderPending = true
        DispatchQueue.main.async { [weak self] in
            self?.renderPending = false
            self?.render()
        }
    }

    private func save() {
        guard !edit.isIdentity else { chrome?.setStatus("Nothing has changed yet"); NSSound.beep(); return }
        let tab = Self.tabs[chrome?.selectedTab ?? 0]
        var r = RecipeStore.find(tab.recipe) ?? recipe
        if r.steps.isEmpty { r = recipe }
        guard !r.steps.isEmpty else { return }
        r.steps[0].params["edit"] = edit
        r.steps[0].params["ask"] = false
        chrome?.finish()
        done(r, files)
    }

    // MARK: Tabs

    private func showTab(_ i: Int) {
        canvas.mode = [PhotoCanvas.Mode.crop, .adjust, .redact, .markup][max(0, min(i, 3))]
        let views: [NSView]
        switch canvas.mode {
        case .crop: views = cropPanel()
        case .adjust: views = adjustPanel()
        case .redact: views = redactPanel()
        case .markup: views = markupPanel()
        }
        chrome?.setSide(views)
    }

    private func cropPanel() -> [NSView] {
        let shape = NSPopUpButton(frame: .zero, pullsDown: false)
        shape.addItems(withTitles: CropMath.aspects.map(\.label))
        shape.selectItem(at: CropMath.aspects.firstIndex { $0.id == edit.aspect } ?? 0)
        shape.target = self
        shape.action = #selector(aspectChanged(_:))
        return [MediaEditorChrome.label("Shape", bold: true), shape,
                MediaEditorChrome.label("Drag a corner to resize, inside to move, outside to draw a new box."),
                MediaEditorChrome.label("Turn and flip", bold: true),
                MediaEditorChrome.button("Rotate left", self, #selector(rotateLeft)), MediaEditorChrome.button("Rotate right", self, #selector(rotateRight)),
                MediaEditorChrome.button("Flip horizontally", self, #selector(flipH)), MediaEditorChrome.button("Flip vertically", self, #selector(flipV)),
                MediaEditorChrome.button("Reset crop", self, #selector(resetCrop))]
    }

    private func adjustPanel() -> [NSView] {
        var views: [NSView] = []
        valueLabels = []
        var group = ""
        for (i, s) in Adjustments.sliders.enumerated() {
            if s.group != group { group = s.group; views.append(MediaEditorChrome.label(group, bold: true)) }
            let value = MediaEditorChrome.label(sliderText(s))
            valueLabels.append(value)
            let slider = NSSlider(value: edit.adjust[keyPath: s.path], minValue: s.min, maxValue: s.max, target: self, action: #selector(sliderMoved(_:)))
            slider.tag = i
            slider.isContinuous = true
            views += [value, slider]
        }
        views.append(MediaEditorChrome.button("Reset", self, #selector(resetAdjust)))
        return views
    }

    private func sliderText(_ s: Adjustments.Slider) -> String {
        let v = edit.adjust[keyPath: s.path]
        let shown = s.key == "exposure" ? String(format: "%+.2f EV", v) : (v == 0 ? "0" : String(format: "%+.0f", v))
        return "\(s.label)  \(shown)"
    }

    private func redactPanel() -> [NSView] {
        let styles = NSSegmentedControl(labels: ["Blur", "Pixelate", "Box"], trackingMode: .selectOne, target: self, action: #selector(styleChanged(_:)))
        styles.selectedSegment = Redaction.Style.allCases.firstIndex(of: redactStyle) ?? 0
        return [MediaEditorChrome.label("Cover with", bold: true), styles,
                MediaEditorChrome.label("Drag over what to hide. The saved copy is covered for good; the original stays as it is."),
                MediaEditorChrome.button("Remove last", self, #selector(removeLastRedaction))]
    }

    private func markupPanel() -> [NSView] {
        let symbols = ["pencil.tip", "arrow.up.right", "line.diagonal", "rectangle", "circle", "textformat"]
        let names = ["Pen", "Arrow", "Line", "Rectangle", "Ellipse", "Text"]
        let kinds = NSSegmentedControl(labels: Array(repeating: "", count: symbols.count), trackingMode: .selectOne, target: self, action: #selector(markKindChanged(_:)))
        for (i, s) in symbols.enumerated() {
            kinds.setImage(NSImage(systemSymbolName: s, accessibilityDescription: names[i]), forSegment: i)
            kinds.setToolTip(names[i], forSegment: i)
        }
        kinds.selectedSegment = Mark.Kind.allCases.firstIndex(of: canvas.markKind) ?? 1
        let well = NSColorWell()
        well.color = canvas.markColor
        well.target = self
        well.action = #selector(colorChanged(_:))
        well.widthAnchor.constraint(equalToConstant: 44).isActive = true
        let width = NSPopUpButton(frame: .zero, pullsDown: false)
        width.addItems(withTitles: ["Thin", "Medium", "Thick"])
        width.selectItem(at: canvas.markWidth <= 2 ? 0 : (canvas.markWidth <= 4 ? 1 : 2))
        width.target = self
        width.action = #selector(widthChanged(_:))
        return [MediaEditorChrome.label("Tool", bold: true), kinds, MediaEditorChrome.label("Colour", bold: true), well,
                MediaEditorChrome.label("Line", bold: true), width,
                MediaEditorChrome.label("Drag to draw. With Text, click where it starts; it is \(Int(Mark.textPoints)) pt as you see it now."),
                MediaEditorChrome.button("Remove last", self, #selector(removeLastMark))]
    }

    // MARK: Controls

    @objc private func aspectChanged(_ p: NSPopUpButton) {
        let a = CropMath.aspects[max(0, p.indexOfSelectedItem)]
        change { e in
            e.aspect = a.id
            if let img = canvas.image, let box = PhotoEdit.centredCrop(a.id, width: Double(img.width), height: Double(img.height)) { e.crop = box }
        }
    }

    @objc private func rotateLeft() { change { $0.turnCounterClockwise() } }
    @objc private func rotateRight() { change { $0.turnClockwise() } }
    @objc private func flipH() { change { $0.flipHorizontally() } }
    @objc private func flipV() { change { $0.flipVertically() } }
    @objc private func resetCrop() { change { $0.crop = nil; $0.aspect = "free" }; showTab(0) }

    @objc private func sliderMoved(_ slider: NSSlider) {
        let s = Adjustments.sliders[slider.tag]
        // One undo step per drag of a slider.
        if sliderInUse != slider.tag || NSApp.currentEvent?.type == .leftMouseDown { remember() }
        sliderInUse = NSApp.currentEvent?.type == .leftMouseUp ? -1 : slider.tag
        edit.adjust[keyPath: s.path] = slider.doubleValue
        if slider.tag < valueLabels.count { valueLabels[slider.tag].stringValue = sliderText(s) }
        scheduleRender()
    }

    @objc private func resetAdjust() { change { $0.adjust = Adjustments() }; showTab(1) }

    @objc private func styleChanged(_ c: NSSegmentedControl) { redactStyle = Redaction.Style.allCases[max(0, c.selectedSegment)] }
    @objc private func removeLastRedaction() { if !edit.redactions.isEmpty { change { $0.redactions.removeLast() } } }

    @objc private func markKindChanged(_ c: NSSegmentedControl) { canvas.markKind = Mark.Kind.allCases[max(0, c.selectedSegment)] }
    @objc private func colorChanged(_ w: NSColorWell) { canvas.markColor = w.color }
    @objc private func widthChanged(_ p: NSPopUpButton) { canvas.markWidth = [CGFloat(2), 4, 8][max(0, min(2, p.indexOfSelectedItem))] }
    @objc private func removeLastMark() { if !edit.marks.isEmpty { change { $0.marks.removeLast() } } }

    private func askText(at point: CGPoint, size: Double) {
        let alert = NSAlert()
        alert.messageText = "Text"
        alert.addButton(withTitle: "Add")
        alert.addButton(withTitle: "Cancel")
        let field = NSTextField(frame: NSRect(x: 0, y: 0, width: 280, height: 24))
        alert.accessoryView = field
        alert.window.initialFirstResponder = field
        guard alert.runModal() == .alertFirstButtonReturn else { return }
        let text = field.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty else { return }
        let mark = Mark(kind: .text, points: [point], color: PhotoCanvas.hex(canvas.markColor), width: 0, text: text, size: size)
        change { $0.marks.append(mark) }
    }
}

/// The picture with what is being drawn on it. Points are turned into fractions of the picture here, so the
/// editor only ever sees the edit's own coordinates.
final class PhotoCanvas: NSView {
    enum Mode { case crop, adjust, redact, markup }

    var mode: Mode = .crop { didSet { needsDisplay = true; window?.invalidateCursorRects(for: self) } }
    var image: CGImage? { didSet { needsDisplay = true } }
    var crop: CGRect? { didSet { needsDisplay = true } }
    var aspect = 0.0
    var markKind: Mark.Kind = .arrow
    var markColor: NSColor = rgb(0xE8504F)
    var markWidth: CGFloat = 4   // points as shown

    var onCropBegin: (() -> Void)?
    var onCrop: ((CGRect) -> Void)?
    var onRedact: ((CGRect) -> Void)?
    var onMark: ((Mark) -> Void)?
    var onText: ((CGPoint, Double) -> Void)?

    private var drag: CropDrag?
    private var cropChanged = false
    private var trail: [CGPoint] = []   // view points of the drag

    override var isFlipped: Bool { true }

    static func hex(_ c: NSColor) -> UInt32 {
        let s = c.usingColorSpace(.sRGB) ?? NSColor.red
        func b(_ v: CGFloat) -> UInt32 { UInt32((max(0, min(1, v)) * 255).rounded()) }
        return b(s.redComponent) << 16 | b(s.greenComponent) << 8 | b(s.blueComponent)
    }

    private var pixelSize: CGSize { image.map { CGSize(width: $0.width, height: $0.height) } ?? CGSize(width: 1, height: 1) }

    /// Where the picture is shown: as large as fits, centred.
    var imageRect: CGRect {
        let area = bounds.insetBy(dx: 12, dy: 12)
        let size = pixelSize
        guard area.width > 0, area.height > 0 else { return .zero }
        let s = min(area.width / size.width, area.height / size.height)
        let w = size.width * s, h = size.height * s
        return CGRect(x: area.midX - w / 2, y: area.midY - h / 2, width: w, height: h)
    }

    private func clamped(_ p: CGPoint) -> CGPoint {
        let r = imageRect
        return CGPoint(x: min(max(p.x, r.minX), r.maxX), y: min(max(p.y, r.minY), r.maxY))
    }

    private func unit(_ p: CGPoint) -> CGPoint {
        let r = imageRect
        guard r.width > 0, r.height > 0 else { return .zero }
        return CGPoint(x: (p.x - r.minX) / r.width, y: (p.y - r.minY) / r.height)
    }

    private func pixel(_ p: CGPoint) -> CGPoint {
        let u = unit(p), size = pixelSize
        return CGPoint(x: u.x * size.width, y: u.y * size.height)
    }

    override func resetCursorRects() {
        if mode != .adjust { addCursorRect(imageRect, cursor: .crosshair) }
    }

    override func draw(_ dirtyRect: NSRect) {
        NSColor(white: 0.12, alpha: 1).setFill()
        bounds.fill()
        guard let image else { return }
        let r = imageRect
        NSImage(cgImage: image, size: .zero).draw(in: r, from: .zero, operation: .sourceOver, fraction: 1, respectFlipped: true, hints: nil)
        if let c = crop { CropMath.drawOverlay(box: CropMath.viewRect(c, in: r), image: r, handles: mode == .crop) }
        else if mode == .crop { CropMath.drawOverlay(box: r, image: r, handles: true) }

        guard let a = trail.first, let b = trail.last else { return }
        switch mode {
        case .redact:
            NSColor.white.setStroke()
            let box = NSBezierPath(rect: Mark.span(a, b))
            box.setLineDash([5, 3], count: 2, phase: 0)
            box.lineWidth = 1.5
            box.stroke()
        case .markup:
            markColor.setStroke()
            let path = NSBezierPath()
            path.lineWidth = markWidth
            path.lineCapStyle = .round
            path.lineJoinStyle = .round
            switch markKind {
            case .pen:
                path.move(to: a)
                for p in trail.dropFirst() { path.line(to: p) }
            case .line, .arrow:
                path.move(to: a)
                path.line(to: b)
            case .rectangle: path.appendRect(Mark.span(a, b))
            case .ellipse: path.appendOval(in: Mark.span(a, b))
            case .text: break
            }
            path.stroke()
        default:
            break
        }
    }

    override func mouseDown(with event: NSEvent) {
        guard image != nil else { return }
        let p = convert(event.locationInWindow, from: nil)
        switch mode {
        case .crop:
            let size = pixelSize
            let box = crop.map { CropMath.toPixels($0, size) } ?? CGRect(origin: .zero, size: size)
            let grip = 12 * size.width / max(1, imageRect.width)   // 12 points around a corner
            drag = CropDrag.begin(at: pixel(p), box: box, grip: grip)
            cropChanged = false
        case .redact, .markup:
            trail = [clamped(p)]
        case .adjust:
            break
        }
    }

    override func mouseDragged(with event: NSEvent) {
        let p = convert(event.locationInWindow, from: nil)
        switch mode {
        case .crop:
            guard let d = drag else { return }
            let size = pixelSize
            let r = d.update(to: pixel(p), aspect: aspect, bounds: CGRect(origin: .zero, size: size))
            guard r.width >= 4, r.height >= 4 else { return }
            if !cropChanged { cropChanged = true; onCropBegin?() }
            onCrop?(CropMath.toUnit(r, size))
        case .redact, .markup:
            guard !trail.isEmpty else { return }
            trail.append(clamped(p))
            needsDisplay = true
        case .adjust:
            break
        }
    }

    override func mouseUp(with event: NSEvent) {
        defer { trail = []; drag = nil; needsDisplay = true }
        guard let a = trail.first, let b = trail.last else { return }
        let shown = imageRect
        let long = Double(max(shown.width, shown.height))
        guard long > 0 else { return }
        switch mode {
        case .redact:
            let box = Mark.span(a, b)
            guard box.width >= 3, box.height >= 3 else { return }
            onRedact?(CGRect(origin: unit(box.origin), size: CGSize(width: box.width / shown.width, height: box.height / shown.height)))
        case .markup:
            if markKind == .text { onText?(unit(a), Double(Mark.textPoints) / long); return }
            let moved = hypot(b.x - a.x, b.y - a.y)
            guard markKind == .pen || moved >= 3 else { return }
            let points = markKind == .pen ? trail.map(unit) : [unit(a), unit(b)]
            onMark?(Mark(kind: markKind, points: points, color: Self.hex(markColor), width: Double(markWidth) / long))
        default:
            break
        }
    }
}
