import AppKit
import PDFKit

// The PDF side of the page editors (Pages, Edit, Merge, Fill and sign): the files they open, form fields, pictures
// of pages with their edits, finding text to redact, and writing the page plan (PagePlan.swift) as a new PDF.
//
// How a page goes out, as on Windows (src/pdf/PageEdits.h):
// - unchanged: the page itself, with its text, links and form fields, turned by the plan;
// - with marks or filled form fields: the page's own content drawn again with the marks over it as PDF content
//   (text stays text, pen strokes are paths), and the fields flattened into the page;
// - with redaction covers: a picture of the page at 200 dpi with the covers burnt into its pixels. Nothing of the
//   original page is in the file any more, so what was under a cover is gone, not hidden.

/// A form field on a page that Fill and sign can fill: a text field or a check box.
struct FormField {
    enum Kind { case text, check }
    var key: String        // "file:page:index", the key of its value in the editors' state
    var file: Int
    var page: Int
    var kind: Kind
    var rect: CGRect       // on the page, top-left space (PagePlan.swift)
    var original: String   // the text, or "On" / "Off"
    var multiline: Bool
    let annotation: PDFAnnotation
}

/// The files an editor works on, each as a PDF document: a PDF as it is, any other document laid out as PDF pages
/// first, the way the Convert wheel makes its PDF (Edit any document). Owned by one editor, on the main thread.
final class PageSources {
    private(set) var files: [URL] = []        // as dropped: outputs are named after the first, next to it
    private(set) var docs: [PDFDocument] = []
    private var temporary: [URL] = []
    private var fieldCache: [String: [FormField]] = [:]

    static func canOpen(_ url: URL) -> Bool { [.pdf, .document].contains(FileKinds.kind(of: url)) }

    /// Opens a file and returns its index. A document is laid out as PDF pages in a temporary file.
    @discardableResult
    func add(_ url: URL) throws -> Int {
        let doc: PDFDocument
        if FileKinds.kind(of: url) == .pdf {
            doc = try Pdf.open(url)
        } else {
            guard FileKinds.kind(of: url) == .document else { throw PipelineError("\(url.lastPathComponent) isn\u{2019}t a PDF or a document") }
            let tmp = FileManager.default.temporaryDirectory.appendingPathComponent("sd-pages-\(UUID().uuidString).pdf")
            temporary.append(tmp)
            try Documents.pdf(try Documents.read(url), to: tmp)
            doc = try Pdf.open(tmp)
        }
        files.append(url)
        docs.append(doc)
        return files.count - 1
    }

    func pageCount(_ file: Int) -> Int { file >= 0 && file < docs.count ? docs[file].pageCount : 0 }

    func page(_ ref: PageRef) -> PDFPage? {
        guard ref.file >= 0, ref.file < docs.count, ref.page >= 0, ref.page < docs[ref.file].pageCount else { return nil }
        return docs[ref.file].page(at: ref.page)
    }

    func name(_ file: Int) -> String { file >= 0 && file < files.count ? files[file].lastPathComponent : "" }

    /// Removes the laid-out pages of documents. Called when the editor closes.
    func cleanUp() {
        temporary.forEach { try? FileManager.default.removeItem(at: $0) }
        temporary.removeAll()
    }

    deinit { cleanUp() }

    // MARK: Form fields

    func fields(file: Int, page index: Int) -> [FormField] {
        let id = "\(file):\(index)"
        if let cached = fieldCache[id] { return cached }
        guard let page = self.page(PageRef(file: file, page: index)) else { return [] }
        let toTop = PageGeometry.pdfToTopLeft(crop: page.bounds(for: .cropBox), rotate: page.rotation)
        var out: [FormField] = []
        for (i, a) in page.annotations.enumerated() {
            let type = a.type ?? ""
            guard type == "Widget" || type == "/Widget", !a.isReadOnly else { continue }
            let key = "\(file):\(index):\(i)"
            let rect = a.bounds.applying(toTop)
            if a.widgetFieldType == .text {
                out.append(FormField(key: key, file: file, page: index, kind: .text, rect: rect, original: a.widgetStringValue ?? "",
                                     multiline: a.isMultiline, annotation: a))
            } else if a.widgetFieldType == .button && a.widgetControlType == .checkBoxControl {
                out.append(FormField(key: key, file: file, page: index, kind: .check, rect: rect,
                                     original: a.buttonWidgetState == .onState ? "On" : "Off", multiline: false, annotation: a))
            }
        }
        fieldCache[id] = out
        return out
    }

    /// Puts the editor's values into the fields (a field without one goes back to what the file had).
    func apply(_ values: [String: String]) {
        for field in fieldCache.values.joined() {
            let v = values[field.key] ?? field.original
            switch field.kind {
            case .text: if field.annotation.widgetStringValue != v { field.annotation.widgetStringValue = v }
            case .check: field.annotation.buttonWidgetState = v == "On" ? .onState : .offState
            }
        }
    }

    /// "file:page" of every page with a field the editor changed: those pages are flattened on save.
    func pagesWithFilledFields(_ values: [String: String]) -> Set<String> {
        var pages = Set<String>()
        for field in fieldCache.values.joined() {
            if let v = values[field.key], v != field.original { pages.insert("\(field.file):\(field.page)") }
        }
        return pages
    }
}

extension Pdf {
    /// The page's size as its file shows it: the crop box, turned by its /Rotate.
    static func baseSize(_ page: PDFPage) -> CGSize {
        PageGeometry.turnedSize(page.bounds(for: .cropBox).size, rotation: page.rotation)
    }

    // MARK: Drawing

    /// The page (and its edits) into `ctx`, whose user space is the page's top-left space (y down, points).
    /// Covers are drawn as black boxes here; only `rasterize` burns them into pixels for the output.
    static func drawPage(_ page: PDFPage, edits: PageEdits, in ctx: CGContext) {
        let size = baseSize(page)
        ctx.saveGState()
        ctx.translateBy(x: 0, y: size.height)
        ctx.scaleBy(x: 1, y: -1)
        page.draw(with: .cropBox, to: ctx)   // the page's own space: its crop box at (0, 0), turned by its /Rotate
        ctx.restoreGState()
        drawMarks(edits.marks, in: ctx)
        if !edits.covers.isEmpty {
            ctx.setFillColor(CGColor(gray: 0, alpha: 1))
            ctx.fill(edits.covers)
        }
    }

    /// A picture of a planned page (turned, with its edits), `maxSide` pixels on its longer side: thumbnails.
    static func picture(_ ref: PageRef, sources: PageSources, maxSide: CGFloat) -> CGImage? {
        guard let page = sources.page(ref) else { return nil }
        let base = baseSize(page), turned = PageGeometry.turnedSize(base, rotation: ref.rotation)
        let s = PageGeometry.fit(turned, in: CGSize(width: maxSide, height: maxSide))
        let w = max(1, Int((turned.width * s).rounded())), h = max(1, Int((turned.height * s).rounded()))
        guard let ctx = bitmap(w, h) else { return nil }
        ctx.translateBy(x: 0, y: CGFloat(h))
        ctx.scaleBy(x: 1, y: -1)
        ctx.scaleBy(x: s, y: s)
        ctx.concatenate(PageGeometry.turn(size: base, rotation: ref.rotation))
        drawPage(page, edits: ref.edits, in: ctx)
        return ctx.makeImage()
    }

    private static func bitmap(_ w: Int, _ h: Int) -> CGContext? {
        guard let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return nil }
        ctx.setFillColor(CGColor(red: 1, green: 1, blue: 1, alpha: 1))
        ctx.fill(CGRect(x: 0, y: 0, width: w, height: h))
        ctx.interpolationQuality = .high
        return ctx
    }

    /// The page with its marks as a picture at Redaction.dpi, and the covers filled in whole pixels, rounded
    /// outwards, with no smoothing: not one pixel of what was under a cover is left.
    static func rasterize(_ page: PDFPage, edits: PageEdits) -> CGImage? {
        let size = baseSize(page), s = Redaction.scale(for: size)
        let w = max(1, Int((size.width * s).rounded(.up))), h = max(1, Int((size.height * s).rounded(.up)))
        guard let ctx = bitmap(w, h) else { return nil }
        ctx.saveGState()
        ctx.translateBy(x: 0, y: CGFloat(h))
        ctx.scaleBy(x: 1, y: -1)
        ctx.scaleBy(x: s, y: s)
        drawPage(page, edits: PageEdits(marks: edits.marks, covers: []), in: ctx)
        ctx.restoreGState()
        ctx.setShouldAntialias(false)
        ctx.setFillColor(CGColor(gray: 0, alpha: 1))
        for cover in edits.covers {
            let p = Redaction.pixelRect(cover, scale: s, pixels: CGSize(width: w, height: h))
            guard !p.isNull, !p.isEmpty else { continue }
            ctx.fill(CGRect(x: p.minX, y: CGFloat(h) - p.maxY, width: p.width, height: p.height))   // the bitmap's y goes up
        }
        return ctx.makeImage()
    }

    // MARK: Marks

    static func nsColor(_ c: RGB, alpha: CGFloat = 1) -> NSColor { rgb(c, alpha) }

    /// A handwriting face for typed signatures (both come with macOS), else the system's italic.
    static func signatureFont(size: CGFloat) -> NSFont {
        NSFont(name: "SnellRoundhand", size: size) ?? NSFont(name: "Apple-Chancery", size: size)
            ?? NSFontManager.shared.convert(.systemFont(ofSize: size), toHaveTrait: .italicFontMask)
    }

    /// Marks into `ctx` (the page's top-left space). Text goes in as text, the rest as paths.
    static func drawMarks(_ marks: [Mark], in ctx: CGContext) {
        guard !marks.isEmpty else { return }
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = NSGraphicsContext(cgContext: ctx, flipped: true)
        defer { NSGraphicsContext.restoreGraphicsState() }
        for m in marks { draw(m, in: ctx) }
    }

    static func textAttributes(_ m: Mark) -> [NSAttributedString.Key: Any] {
        [.font: NSFont.systemFont(ofSize: m.size), .foregroundColor: nsColor(m.color)]
    }

    private static func stroke(_ path: NSBezierPath, _ m: Mark, alpha: CGFloat = 1) {
        path.lineWidth = m.width
        path.lineCapStyle = .round
        path.lineJoinStyle = .round
        nsColor(m.color, alpha: alpha).setStroke()
        path.stroke()
    }

    private static func polyline(_ points: [CGPoint]) -> NSBezierPath {
        let path = NSBezierPath()
        guard let first = points.first else { return path }
        path.move(to: first)
        if points.count == 1 { path.line(to: first) }   // a dot
        for p in points.dropFirst() { path.line(to: p) }
        return path
    }

    static func draw(_ m: Mark, in ctx: CGContext) {
        let r = m.rect
        switch m.kind {
        case .text:
            (m.text as NSString).draw(in: r, withAttributes: textAttributes(m))
        case .highlighter:
            ctx.saveGState()
            ctx.setBlendMode(.multiply)   // the text under it stays readable
            stroke(polyline(m.points), m, alpha: 0.45)
            ctx.restoreGState()
        case .pen:
            stroke(polyline(m.points), m)
        case .box:
            stroke(NSBezierPath(rect: r), m)
        case .circle:
            stroke(NSBezierPath(ovalIn: r), m)
        case .arrow:
            guard m.points.count == 2 else { return }
            let a = m.points[0], b = m.points[1]
            let path = NSBezierPath()
            path.move(to: a)
            path.line(to: b)
            let angle = atan2(b.y - a.y, b.x - a.x), head = max(10, m.width * 4)
            for side in [CGFloat.pi * 0.83, -CGFloat.pi * 0.83] {
                path.move(to: b)
                path.line(to: CGPoint(x: b.x + head * cos(angle + side), y: b.y + head * sin(angle + side)))
            }
            stroke(path, m)
        case .tick:
            let path = NSBezierPath()
            path.move(to: CGPoint(x: r.minX + r.width * 0.12, y: r.minY + r.height * 0.55))
            path.line(to: CGPoint(x: r.minX + r.width * 0.4, y: r.minY + r.height * 0.85))
            path.line(to: CGPoint(x: r.minX + r.width * 0.9, y: r.minY + r.height * 0.15))
            stroke(path, m)
        case .cross:
            let path = NSBezierPath(), i = r.insetBy(dx: r.width * 0.15, dy: r.height * 0.15)
            path.move(to: CGPoint(x: i.minX, y: i.minY)); path.line(to: CGPoint(x: i.maxX, y: i.maxY))
            path.move(to: CGPoint(x: i.maxX, y: i.minY)); path.line(to: CGPoint(x: i.minX, y: i.maxY))
            stroke(path, m)
        case .signature:
            switch m.signature {
            case .strokes(let strokes, _)?:
                var sm = m
                sm.width = max(1, r.height * 0.035)
                for s in strokes {
                    stroke(polyline(s.map { CGPoint(x: r.minX + $0.x * r.width, y: r.minY + $0.y * r.height) }), sm)
                }
            case .typed(let text)?:
                let font = signatureFont(size: r.height * 0.62)
                let attrs: [NSAttributedString.Key: Any] = [.font: font, .foregroundColor: nsColor(m.color)]
                let size = (text as NSString).size(withAttributes: attrs)
                (text as NSString).draw(at: CGPoint(x: r.minX, y: r.midY - size.height / 2), withAttributes: attrs)
            case nil:
                break
            }
        }
    }

    // MARK: Finding text to redact

    /// Every place `text` is on the page (case and accents ignored), as covers in the page's top-left space.
    static func find(_ text: String, on page: PDFPage) -> [CGRect] {
        let query = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !query.isEmpty, let content = page.string, !content.isEmpty else { return [] }
        var boxes: [CGRect] = []
        let ns = content as NSString
        var from = 0
        while from < ns.length {
            let r = ns.range(of: query, options: [.caseInsensitive, .diacriticInsensitive], range: NSRange(location: from, length: ns.length - from))
            guard r.location != NSNotFound, r.length > 0 else { break }
            boxes += lineBoxes(page.selection(for: r), on: page)
            from = r.location + r.length
        }
        return Redaction.covers(for: boxes, page: baseSize(page))
    }

    /// Email addresses, phone numbers, card numbers and IBANs in the page's text, as covers.
    static func findPersonalInfo(on page: PDFPage) -> [CGRect] {
        guard let content = page.string, !content.isEmpty else { return [] }
        let boxes = PersonalInfo.find(in: content).flatMap { lineBoxes(page.selection(for: $0.range), on: page) }
        return Redaction.covers(for: boxes, page: baseSize(page))
    }

    private static func lineBoxes(_ selection: PDFSelection?, on page: PDFPage) -> [CGRect] {
        guard let selection else { return [] }
        let toTop = PageGeometry.pdfToTopLeft(crop: page.bounds(for: .cropBox), rotate: page.rotation)
        return selection.selectionsByLine().map { $0.bounds(for: page).applying(toTop) }.filter { !$0.isEmpty }
    }

    // MARK: Writing the plan

    /// A one-page document of the page drawn again: with its marks (and filled fields) over its own content, or,
    /// when it has covers, as a picture with them burnt in.
    static func composed(_ page: PDFPage, edits: PageEdits) throws -> PDFDocument {
        let size = baseSize(page)
        let data = NSMutableData()
        var box = CGRect(origin: .zero, size: size)
        guard let consumer = CGDataConsumer(data: data as CFMutableData), let ctx = CGContext(consumer: consumer, mediaBox: &box, nil) else {
            throw PipelineError("Out of memory")
        }
        ctx.beginPDFPage(nil)
        if edits.covers.isEmpty {
            ctx.translateBy(x: 0, y: size.height)
            ctx.scaleBy(x: 1, y: -1)
            drawPage(page, edits: edits, in: ctx)
        } else {
            guard let picture = rasterize(page, edits: edits) else { throw PipelineError("Couldn\u{2019}t draw a redacted page") }
            ctx.interpolationQuality = .high
            ctx.draw(picture, in: box)
        }
        ctx.endPDFPage()
        ctx.closePDF()
        guard let doc = PDFDocument(data: data as Data), doc.pageCount == 1 else { throw PipelineError("Couldn\u{2019}t write an edited page") }
        return doc
    }

    /// The plan as a new PDF. `form`: Fill and sign's field values (their pages are flattened).
    static func assemble(_ plan: [PageRef], sources: PageSources, form: [String: String] = [:]) throws -> Data {
        guard !plan.isEmpty else { throw PipelineError("No pages left to save") }
        sources.apply(form)
        let filled = sources.pagesWithFilledFields(form)
        let out = PDFDocument()
        var drawn: [PDFDocument] = []   // kept until the file is written
        for ref in plan {
            guard let page = sources.page(ref) else { throw PipelineError("Page \(ref.page + 1) of \(sources.name(ref.file)) doesn\u{2019}t exist") }
            if ref.edits.isEmpty && !filled.contains("\(ref.file):\(ref.page)") {
                guard let copy = page.copy() as? PDFPage else { throw PipelineError("Couldn\u{2019}t copy a page") }
                copy.rotation = (page.rotation + ref.rotation) % 360
                out.insert(copy, at: out.pageCount)
            } else {
                let one = try composed(page, edits: ref.edits)
                drawn.append(one)
                guard let p = one.page(at: 0) else { throw PipelineError("Couldn\u{2019}t write an edited page") }
                p.rotation = ref.rotation
                out.insert(p, at: out.pageCount)
            }
        }
        let bytes = try data(out)
        drawn.removeAll()
        return bytes
    }
}
