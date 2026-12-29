import CoreGraphics
import Foundation

// The page list that Pages (pdf.organize), Edit (pdf.edit) and Merge's page view build: which page of which
// source file comes next, how much it turns, and the edits made on it (marks drawn over it, covers that redact
// it). The same model as the Windows app's PagePlan (src/pdf/PagePlan.h), with the edits kept in memory instead
// of as edited copies on disk. Plain data, so every operation is unit-tested; Pdf.assemble (PdfEdits.swift)
// turns it into a PDF.
//
// Coordinates of marks and covers are in points on the page as its own file shows it (its crop box turned by its
// /Rotate), (0, 0) at the top-left corner, y going down. The plan's extra turn (`rotation`) is applied on top,
// to the page and its edits together.

/// An sRGB colour as 0xRRGGBB.
typealias RGB = UInt32

/// A signature from the pad: strokes in a unit box ((0, 0) top-left, (1, 1) bottom-right, keeping the box's
/// aspect in `aspect`, width / height), or typed text set in a handwriting face.
enum Signature: Equatable, Codable {
    case strokes([[CGPoint]], aspect: CGFloat)
    case typed(String)
}

/// One mark drawn over a page (Annotate, Fill and sign).
struct PageMark: Equatable {
    enum Kind: String, Equatable, CaseIterable {
        case text, highlighter, pen, box, circle, arrow, tick, cross, signature
    }
    var kind: Kind
    var rect: CGRect                 // where it sits (text: its box; arrow: from origin to the opposite corner)
    var points: [CGPoint] = []       // pen, highlighter: the stroke; arrow: tail, point
    var text = ""
    var size: CGFloat = 32           // text, in points (the default size of a new text box)
    var color: RGB = 0x111111
    var width: CGFloat = 3           // pen and shapes, in points
    var signature: Signature?
}

/// What was done to one page in the editors. Empty: the page goes out as it is in its file.
struct PageEdits: Equatable {
    var marks: [PageMark] = []
    /// Redaction covers. A page with any is saved as a picture with the covers burnt in (as on Windows), so the
    /// text, drawings and pictures under them are gone from the file, not hidden.
    var covers: [CGRect] = []
    var isEmpty: Bool { marks.isEmpty && covers.isEmpty }
}

struct PageRef: Equatable {
    var file: Int            // index into the source files
    var page: Int            // 0-based page in that file
    var rotation = 0         // extra clockwise turn: 0, 90, 180 or 270
    var edits = PageEdits()
}

enum PagePlan {
    /// Every page of every file, in order (what Merge writes).
    static func all(_ pageCounts: [Int]) -> [PageRef] {
        pageCounts.enumerated().flatMap { f, n in (0..<max(0, n)).map { PageRef(file: f, page: $0) } }
    }

    /// Every page of the files in `order` (indices into pageCounts), file by file.
    static func all(_ pageCounts: [Int], order: [Int]) -> [PageRef] {
        order.filter { $0 >= 0 && $0 < pageCounts.count }.flatMap { f in (0..<pageCounts[f]).map { PageRef(file: f, page: $0) } }
    }

    /// The selection as sorted, unique, in-range indices.
    static func clean(_ selection: [Int], count: Int) -> [Int] {
        Array(Set(selection.filter { $0 >= 0 && $0 < count })).sorted()
    }

    /// Moves the selected items so they sit together, in their current order, before the item that was at
    /// `insertBefore` (count = the end). Returns their new indices.
    @discardableResult
    static func move<T>(_ items: inout [T], selection: [Int], before insertBefore: Int) -> [Int] {
        let sel = clean(selection, count: items.count)
        guard !sel.isEmpty else { return [] }
        let target = min(max(0, insertBefore), items.count)
        let chosen = Set(sel)
        let moved = sel.map { items[$0] }
        var rest: [T] = []
        var at = 0   // insertion point counted in `rest`
        for i in items.indices {
            if i == target { at = rest.count }
            if !chosen.contains(i) { rest.append(items[i]) }
        }
        if target == items.count { at = rest.count }
        rest.insert(contentsOf: moved, at: at)
        items = rest
        return Array(at..<(at + moved.count))
    }

    /// Turns the selected pages clockwise by `degrees` (a multiple of 90, may be negative).
    static func rotate(_ plan: inout [PageRef], selection: [Int], degrees: Int) {
        for i in clean(selection, count: plan.count) { plan[i].rotation = ((plan[i].rotation + degrees) % 360 + 360) % 360 }
    }

    /// Gives the selected pages back their unedited original (the turn stays).
    static func revert(_ plan: inout [PageRef], selection: [Int]) {
        for i in clean(selection, count: plan.count) { plan[i].edits = PageEdits() }
    }

    /// Puts a copy of each selected page right after it. Returns the copies' indices.
    @discardableResult
    static func duplicate(_ plan: inout [PageRef], selection: [Int]) -> [Int] {
        let sel = clean(selection, count: plan.count)
        for i in sel.reversed() { plan.insert(plan[i], at: i + 1) }   // back to front, so earlier indices stay valid
        return sel.enumerated().map { k, i in i + k + 1 }
    }

    /// Removes the selected items. Returns the index that should get the focus afterwards (the item after the
    /// first removed one, or the new last one), or nil when nothing is left.
    @discardableResult
    static func remove<T>(_ items: inout [T], selection: [Int]) -> Int? {
        let sel = clean(selection, count: items.count)
        guard let first = sel.first else { return items.isEmpty ? nil : 0 }
        for i in sel.reversed() { items.remove(at: i) }
        return items.isEmpty ? nil : min(first, items.count - 1)
    }

    /// Puts `pages` in before `index` (clamped). Returns their indices.
    @discardableResult
    static func insert(_ plan: inout [PageRef], _ pages: [PageRef], at index: Int) -> [Int] {
        let at = min(max(0, index), plan.count)
        plan.insert(contentsOf: pages, at: at)
        return Array(at..<(at + pages.count))
    }

    static func editedCount(_ plan: [PageRef]) -> Int { plan.filter { !$0.edits.isEmpty }.count }

    /// The plan with each `file` counted in `order` instead (Merge's list order). Pages of files not in `order` go.
    static func inListOrder(_ plan: [PageRef], order: [Int]) -> [PageRef] {
        var position: [Int: Int] = [:]
        for (i, f) in order.enumerated() where position[f] == nil { position[f] = i }
        return plan.compactMap { r in position[r.file].map { var c = r; c.file = $0; return c } }
    }

    /// "1 page", "12 pages".
    static func pages(_ n: Int) -> String { n == 1 ? "1 page" : "\(n) pages" }

    /// What the top panel says after a save, in the Windows app's words: "Saved 12 pages, 2 edited", "Merged 3 PDFs
    /// into 20 pages". `noun` is "files" when documents were among them.
    static func savedText(pages n: Int, edited: Int, merged: Int, noun: String = "PDFs") -> String {
        let base = merged > 1 ? "Merged \(merged) \(noun) into \(pages(n))" : "Saved \(pages(n))"
        return edited > 0 ? "\(base), \(edited) edited" : base
    }
}

/// Where a page and its edits land once the plan turns it, and back. Pure geometry for the thumbnails, the
/// output and the tests.
enum PageGeometry {
    /// The page's size once turned clockwise by `rotation`.
    static func turnedSize(_ size: CGSize, rotation: Int) -> CGSize {
        rotation % 180 == 0 ? size : CGSize(width: size.height, height: size.width)
    }

    /// Maps a point on the page as its file shows it (top-left origin, y down, `size`) to the page turned clockwise
    /// by `rotation` (same conventions). 90: the top-left corner goes to the top-right.
    static func turn(size: CGSize, rotation: Int) -> CGAffineTransform {
        let w = size.width, h = size.height
        switch ((rotation % 360) + 360) % 360 {
        case 90: return CGAffineTransform(a: 0, b: 1, c: -1, d: 0, tx: h, ty: 0)
        case 180: return CGAffineTransform(a: -1, b: 0, c: 0, d: -1, tx: w, ty: h)
        case 270: return CGAffineTransform(a: 0, b: -1, c: 1, d: 0, tx: 0, ty: w)
        default: return .identity
        }
    }

    /// From the PDF's own page space (y up, the crop box anywhere, as PDFKit gives annotation and text bounds) to
    /// the page's top-left space: the crop box moved to (0, 0), y turned down, then the page's /Rotate applied.
    static func pdfToTopLeft(crop: CGRect, rotate: Int) -> CGAffineTransform {
        CGAffineTransform(translationX: -crop.minX, y: -crop.minY)
            .concatenating(CGAffineTransform(a: 1, b: 0, c: 0, d: -1, tx: 0, ty: crop.height))
            .concatenating(turn(size: crop.size, rotation: rotate))
    }

    /// The scale that fits `size` inside `box` (never above `maxScale`).
    static func fit(_ size: CGSize, in box: CGSize, maxScale: CGFloat = .greatestFiniteMagnitude) -> CGFloat {
        guard size.width > 0, size.height > 0, box.width > 0, box.height > 0 else { return 1 }
        return min(box.width / size.width, box.height / size.height, maxScale)
    }
}

/// The geometry of redaction: covers drawn by hand or found in the text, and the pixels they burn.
enum PageRedaction {
    /// Pages are redacted as pictures at this resolution, never above `maxSide` pixels on a side (Windows' kEditDpi
    /// and kEditMaxSide).
    static let dpi: CGFloat = 200
    static let maxSide: CGFloat = 4800

    /// Pixels per point for a page of `size` points.
    static func scale(for size: CGSize) -> CGFloat {
        let s = dpi / 72, side = max(size.width, size.height) * s
        return side > maxSide ? s * maxSide / side : s
    }

    /// The rectangle between two points of a drag, kept on the page.
    static func box(from a: CGPoint, to b: CGPoint, page: CGSize) -> CGRect {
        CGRect(x: min(a.x, b.x), y: min(a.y, b.y), width: abs(a.x - b.x), height: abs(a.y - b.y))
            .intersection(CGRect(origin: .zero, size: page))
    }

    /// A drag this small is a click, not a cover.
    static func isCover(_ r: CGRect) -> Bool { !r.isNull && r.width >= 2 && r.height >= 2 }

    /// A cover in whole pixels of a picture of the page at `scale`: rounded outwards, so no partly covered pixel
    /// keeps any of what was under it, and kept inside the picture (`pixels`).
    static func pixelRect(_ cover: CGRect, scale: CGFloat, pixels: CGSize) -> CGRect {
        let x0 = floor(cover.minX * scale), y0 = floor(cover.minY * scale)
        let x1 = ceil(cover.maxX * scale), y1 = ceil(cover.maxY * scale)
        return CGRect(x: x0, y: y0, width: x1 - x0, height: y1 - y0).intersection(CGRect(origin: .zero, size: pixels))
    }

    /// Text found on a page, as covers: each match's box grown by `pad` points so ascenders, descenders and
    /// anti-aliasing are inside, and boxes that overlap merged into one.
    static func covers(for boxes: [CGRect], pad: CGFloat = 1.5, page: CGSize) -> [CGRect] {
        var out: [CGRect] = []
        for b in boxes where !b.isNull && !b.isEmpty {
            var r = b.insetBy(dx: -pad, dy: -pad).intersection(CGRect(origin: .zero, size: page))
            guard !r.isNull else { continue }
            while let i = out.firstIndex(where: { $0.intersects(r) }) { r = r.union(out.remove(at: i)) }
            out.append(r)
        }
        return out
    }
}

/// Personal details in a page's text: email addresses, phone numbers, card numbers (Luhn) and IBANs (ISO 13616),
/// the same rules as the Windows app's Find personal info (src/redact/Pii.cpp).
enum PersonalInfo {
    enum Kind: String { case email = "Email", phone = "Phone", card = "Card number", iban = "IBAN" }
    struct Match: Equatable { var kind: Kind; var range: NSRange }

    static func luhnValid(_ digits: String) -> Bool {
        var sum = 0, n = 0, twice = false
        for c in digits.reversed() {
            if c == " " || c == "-" { continue }
            guard let d0 = c.wholeNumberValue, c.isASCII else { return false }
            var d = d0
            if twice { d *= 2; if d > 9 { d -= 9 } }
            sum += d; twice.toggle(); n += 1
        }
        return n >= 12 && sum % 10 == 0
    }

    static func ibanValid(_ iban: String) -> Bool {
        let s = Array(iban.uppercased().filter { $0 != " " })
        guard s.count >= 15, s.count <= 34, s[0].isLetter, s[1].isLetter, s[2].isNumber, s[3].isNumber else { return false }
        var rest = 0
        for c in s[4...] + s[..<4] {
            if let d = c.wholeNumberValue, c.isASCII { rest = (rest * 10 + d) % 97 }
            else if let a = c.asciiValue, a >= 65, a <= 90 { rest = (rest * 100 + Int(a) - 55) % 97 }
            else { return false }
        }
        return rest == 1
    }

    private static let iban = try! NSRegularExpression(pattern: #"\b[A-Za-z]{2}[0-9]{2}(?: ?[A-Za-z0-9]){11,30}\b"#)
    private static let email = try! NSRegularExpression(pattern: #"[A-Za-z0-9._%+\-]+@[A-Za-z0-9\-]+(?:\.[A-Za-z0-9\-]+)*\.[A-Za-z]{2,}"#)
    private static let digits = try! NSRegularExpression(pattern: #"\+?\(?[0-9][0-9 ().\-/]{6,}[0-9]"#)
    private static let date = try! NSRegularExpression(pattern: #"^[0-9]{1,4}[-./][0-9]{1,2}[-./][0-9]{1,4}$"#)

    static func find(in text: String) -> [Match] {
        let ns = text as NSString, all = NSRange(location: 0, length: ns.length)
        var out: [Match] = []
        func free(_ r: NSRange) -> Bool { !out.contains { NSIntersectionRange($0.range, r).length > 0 } }
        for m in iban.matches(in: text, range: all) where free(m.range) && ibanValid(ns.substring(with: m.range)) {
            out.append(Match(kind: .iban, range: m.range))
        }
        for m in email.matches(in: text, range: all) where free(m.range) { out.append(Match(kind: .email, range: m.range)) }
        for m in digits.matches(in: text, range: all) where free(m.range) {
            let s = ns.substring(with: m.range), d = s.filter { $0.isASCII && $0.isNumber }
            if (13...19).contains(d.count) && luhnValid(d) { out.append(Match(kind: .card, range: m.range)) }
            else if (9...15).contains(d.count) && date.firstMatch(in: s, range: NSRange(location: 0, length: (s as NSString).length)) == nil {
                out.append(Match(kind: .phone, range: m.range))
            }
        }
        return out.sorted { $0.range.location < $1.range.location }
    }
}
