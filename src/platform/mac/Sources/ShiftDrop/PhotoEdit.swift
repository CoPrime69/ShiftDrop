import AppKit
import CoreImage
import ImageIO

// Crop, Edit Photos, Redact and Mark up on the Mac (the ideas of src/crop/CropMath, src/photo/Adjust,
// src/redact and src/photo/Annotations): the edit as plain data, its maths (unit-tested), and how Core Image
// and Core Graphics render it. Geometry is in fractions of the picture as turned (0...1, origin top left), so
// one edit fits every picture of a drop, and the preview and the full-size result are the same picture.

enum CropMath {
    struct Aspect { let id: String; let label: String; let w: Double; let h: Double }

    /// Windows' presets (src/crop/CropMath.cpp), less Custom.
    static let aspects: [Aspect] = [
        Aspect(id: "free", label: "Free", w: 0, h: 0), Aspect(id: "original", label: "Original", w: 0, h: 0),
        Aspect(id: "1:1", label: "1:1", w: 1, h: 1), Aspect(id: "4:5", label: "4:5", w: 4, h: 5),
        Aspect(id: "3:2", label: "3:2", w: 3, h: 2), Aspect(id: "16:9", label: "16:9", w: 16, h: 9),
        Aspect(id: "9:16", label: "9:16", w: 9, h: 16),
    ]

    /// The width/height ratio preset `id` asks for on a `width` x `height` picture; 0 = free.
    static func ratio(_ id: String, width: Double, height: Double) -> Double {
        if id == "original" { return width > 0 && height > 0 ? width / height : 0 }
        guard let a = aspects.first(where: { $0.id == id }), a.w > 0, a.h > 0 else { return 0 }
        return a.w / a.h
    }

    /// The largest rectangle of `aspect` (0: any, so all of `bounds`) centred in `bounds`.
    static func largestCentred(in bounds: CGRect, aspect: Double) -> CGRect {
        guard aspect > 0, bounds.width > 0, bounds.height > 0 else { return bounds }
        var w = bounds.width, h = w / CGFloat(aspect)
        if h > bounds.height { h = bounds.height; w = h * CGFloat(aspect) }
        return CGRect(x: bounds.midX - w / 2, y: bounds.midY - h / 2, width: w, height: h)
    }

    /// The picture's size after `quarterTurns` clockwise.
    static func rotatedSize(width: Double, height: Double, quarterTurns: Int) -> CGSize {
        ((quarterTurns % 2) + 2) % 2 == 1 ? CGSize(width: height, height: width) : CGSize(width: width, height: height)
    }

    // Where a point or a box (fractions, origin top left) is after the picture turns or flips.
    static func turnedClockwise(_ p: CGPoint) -> CGPoint { CGPoint(x: 1 - p.y, y: p.x) }
    static func turnedClockwise(_ r: CGRect) -> CGRect { CGRect(x: 1 - r.maxY, y: r.minX, width: r.height, height: r.width) }
    static func flippedHorizontally(_ p: CGPoint) -> CGPoint { CGPoint(x: 1 - p.x, y: p.y) }
    static func flippedHorizontally(_ r: CGRect) -> CGRect { CGRect(x: 1 - r.maxX, y: r.minY, width: r.width, height: r.height) }
    static func flippedVertically(_ p: CGPoint) -> CGPoint { CGPoint(x: p.x, y: 1 - p.y) }
    static func flippedVertically(_ r: CGRect) -> CGRect { CGRect(x: r.minX, y: 1 - r.maxY, width: r.width, height: r.height) }

    /// A box in fractions as whole pixels of a `width` x `height` picture, at least one pixel, inside it.
    static func pixelRect(_ r: CGRect, width: Int, height: Int) -> CGRect {
        let x0 = max(0, min(width - 1, Int((r.minX * CGFloat(width)).rounded())))
        let y0 = max(0, min(height - 1, Int((r.minY * CGFloat(height)).rounded())))
        let x1 = max(x0 + 1, min(width, Int((r.maxX * CGFloat(width)).rounded())))
        let y1 = max(y0 + 1, min(height, Int((r.maxY * CGFloat(height)).rounded())))
        return CGRect(x: x0, y: y0, width: x1 - x0, height: y1 - y0)
    }

    static func toPixels(_ r: CGRect, _ size: CGSize) -> CGRect {
        CGRect(x: r.minX * size.width, y: r.minY * size.height, width: r.width * size.width, height: r.height * size.height)
    }

    static func toUnit(_ r: CGRect, _ size: CGSize) -> CGRect {
        guard size.width > 0, size.height > 0 else { return r }
        return CGRect(x: r.minX / size.width, y: r.minY / size.height, width: r.width / size.width, height: r.height / size.height)
    }

    /// The box dragged from `anchor` to `point` (pixels), kept to `aspect` (0: any) and inside `bounds`.
    static func box(from anchor: CGPoint, to point: CGPoint, aspect: Double, in bounds: CGRect) -> CGRect {
        let q = CGPoint(x: min(max(point.x, bounds.minX), bounds.maxX), y: min(max(point.y, bounds.minY), bounds.maxY))
        var w = abs(q.x - anchor.x), h = abs(q.y - anchor.y)
        if aspect > 0 {
            if w > h * CGFloat(aspect) { w = h * CGFloat(aspect) } else { h = w / CGFloat(aspect) }
        }
        return CGRect(x: q.x >= anchor.x ? anchor.x : anchor.x - w, y: q.y >= anchor.y ? anchor.y : anchor.y - h, width: w, height: h)
    }

    /// `r` moved by (dx, dy), kept inside `bounds`.
    static func moved(_ r: CGRect, dx: CGFloat, dy: CGFloat, in bounds: CGRect) -> CGRect {
        let x = min(max(r.minX + dx, bounds.minX), bounds.maxX - r.width)
        let y = min(max(r.minY + dy, bounds.minY), bounds.maxY - r.height)
        return CGRect(x: x, y: y, width: r.width, height: r.height)
    }

    static func corners(_ r: CGRect) -> [CGPoint] {
        [CGPoint(x: r.minX, y: r.minY), CGPoint(x: r.maxX, y: r.minY), CGPoint(x: r.minX, y: r.maxY), CGPoint(x: r.maxX, y: r.maxY)]
    }

    /// A box in fractions placed on a picture shown at `image` (view points, flipped view).
    static func viewRect(_ unit: CGRect, in image: CGRect) -> CGRect {
        CGRect(x: image.minX + unit.minX * image.width, y: image.minY + unit.minY * image.height, width: unit.width * image.width, height: unit.height * image.height)
    }

    /// Draws a crop box over a picture shown at `image` (flipped view): the rest dimmed; with `handles` (the Crop
    /// tab) also its edge, the thirds and the corner grips.
    static func drawOverlay(box: CGRect, image: CGRect, handles: Bool) {
        let dim = NSBezierPath(rect: image)
        dim.append(NSBezierPath(rect: box))
        dim.windingRule = .evenOdd
        NSColor.black.withAlphaComponent(handles ? 0.5 : 0.7).setFill()
        dim.fill()
        guard handles else { return }
        NSColor.white.withAlphaComponent(0.35).setStroke()
        for i in 1...2 {
            let f = CGFloat(i) / 3
            let thirds = NSBezierPath()
            thirds.move(to: CGPoint(x: box.minX + box.width * f, y: box.minY)); thirds.line(to: CGPoint(x: box.minX + box.width * f, y: box.maxY))
            thirds.move(to: CGPoint(x: box.minX, y: box.minY + box.height * f)); thirds.line(to: CGPoint(x: box.maxX, y: box.minY + box.height * f))
            thirds.lineWidth = 1
            thirds.stroke()
        }
        NSColor.white.setStroke()
        let edge = NSBezierPath(rect: box.insetBy(dx: 0.5, dy: 0.5))
        edge.lineWidth = 1.5
        edge.stroke()
        NSColor.white.setFill()
        for c in corners(box) { NSBezierPath(rect: CGRect(x: c.x - 5, y: c.y - 5, width: 10, height: 10)).fill() }
    }
}

/// One drag on a crop box, in the picture's pixels: from a corner it resizes the box against the opposite
/// corner, inside it moves the box, anywhere else it draws a new one.
struct CropDrag {
    enum Mode { case draw, move, corner }
    let mode: Mode
    let anchor: CGPoint
    let start: CGRect

    static func begin(at p: CGPoint, box: CGRect?, grip: CGFloat) -> CropDrag {
        if let box {
            let cs = CropMath.corners(box)
            if let i = cs.firstIndex(where: { hypot($0.x - p.x, $0.y - p.y) <= grip }) {
                return CropDrag(mode: .corner, anchor: cs[3 - i], start: box)   // corners are listed so 3 - i is the opposite one
            }
            if box.contains(p) { return CropDrag(mode: .move, anchor: p, start: box) }
        }
        return CropDrag(mode: .draw, anchor: p, start: .zero)
    }

    func update(to p: CGPoint, aspect: Double, bounds: CGRect) -> CGRect {
        switch mode {
        case .move: return CropMath.moved(start, dx: p.x - anchor.x, dy: p.y - anchor.y, in: bounds)
        case .draw, .corner: return CropMath.box(from: anchor, to: p, aspect: aspect, in: bounds)
        }
    }
}

/// Edit Photos' sliders: what Windows' panel has that Core Image does well (src/photo/Adjust.h), plus Brightness.
struct Adjustments: Equatable {
    var exposure = 0.0      // -3...3 EV
    var brightness = 0.0    // the rest -100...100, Sharpen and Vignette 0...100
    var contrast = 0.0
    var highlights = 0.0
    var shadows = 0.0
    var temperature = 0.0
    var tint = 0.0
    var vibrance = 0.0
    var saturation = 0.0
    var sharpen = 0.0
    var vignette = 0.0

    struct Slider {
        let key: String, label: String, group: String
        let min: Double, max: Double
        let path: WritableKeyPath<Adjustments, Double>
    }

    static let sliders: [Slider] = [
        Slider(key: "exposure", label: "Exposure", group: "Light", min: -3, max: 3, path: \.exposure),
        Slider(key: "brightness", label: "Brightness", group: "Light", min: -100, max: 100, path: \.brightness),
        Slider(key: "contrast", label: "Contrast", group: "Light", min: -100, max: 100, path: \.contrast),
        Slider(key: "highlights", label: "Highlights", group: "Light", min: -100, max: 100, path: \.highlights),
        Slider(key: "shadows", label: "Shadows", group: "Light", min: -100, max: 100, path: \.shadows),
        Slider(key: "temperature", label: "Temperature", group: "Colour", min: -100, max: 100, path: \.temperature),
        Slider(key: "tint", label: "Tint", group: "Colour", min: -100, max: 100, path: \.tint),
        Slider(key: "vibrance", label: "Vibrance", group: "Colour", min: -100, max: 100, path: \.vibrance),
        Slider(key: "saturation", label: "Saturation", group: "Colour", min: -100, max: 100, path: \.saturation),
        Slider(key: "sharpen", label: "Sharpen", group: "Detail", min: 0, max: 100, path: \.sharpen),
        Slider(key: "vignette", label: "Vignette", group: "Effects", min: 0, max: 100, path: \.vignette),
    ]

    init() {}

    /// From a recipe's params ({"exposure": 0.5, ...}): unknown keys are ignored, values clamped to their slider.
    init(params: [String: Any]) {
        for s in Self.sliders {
            if let v = Self.number(params[s.key]) { self[keyPath: s.path] = Swift.min(s.max, Swift.max(s.min, v)) }
        }
    }

    static func number(_ any: Any?) -> Double? {
        if let d = any as? Double { return d }
        if let i = any as? Int { return Double(i) }
        return (any as? NSNumber)?.doubleValue
    }

    var isIdentity: Bool { self == Adjustments() }

    // The Core Image parameters (named for the filter and key they go to).
    var colorControls: (brightness: Double, contrast: Double, saturation: Double) {
        (brightness / 100 * 0.3, 1 + contrast / 100 * 0.5, 1 + saturation / 100)
    }
    var shadowAmount: Double { shadows / 100 }                        // CIHighlightShadowAdjust, -1...1
    var highlightAmount: Double { 1 + Swift.min(0, highlights) / 100 } // 1 = as it is, 0 = highlights pulled down most
    var highlightLift: Double { Swift.max(0, highlights) / 100 * 0.12 } // CIToneCurve: the upper quarter raised
    var neutralTemperature: Double { 6500 + temperature * 30 }         // CITemperatureAndTint, read as lit at this, shown at 6500 K
    var vibranceAmount: Double { vibrance / 100 }
    var sharpness: Double { sharpen / 100 }
    var vignetteIntensity: Double { vignette / 100 * 1.5 }
}

/// A box covered for good: blurred, pixelated or filled black.
struct Redaction: Equatable {
    enum Style: String, CaseIterable { case blur, pixelate, box }
    var rect: CGRect
    var style: Style

    /// Strong enough that text as tall as the box can't be read back (pixels).
    static func blurRadius(_ size: CGSize) -> Double { Swift.max(10, Double(Swift.min(size.width, size.height)) / 3) }
    /// About ten blocks across the longer side, at least 8 pixels each.
    static func blockSize(_ size: CGSize) -> Double { Swift.max(8, Double(Swift.max(size.width, size.height)) / 10) }
}

/// One mark of Mark up. Widths and text sizes are fractions of the picture's longer side.
struct Mark: Equatable {
    enum Kind: String, CaseIterable { case pen, arrow, line, rectangle, ellipse, text }
    var kind: Kind
    var points: [CGPoint]
    var color: UInt32 = 0xE8504F
    var width = 0.004
    var text = ""
    var size = 0.0

    static let textPoints: CGFloat = 32   // text is 32 pt as it is shown when it is placed

    var cgColor: CGColor {
        CGColor(srgbRed: CGFloat((color >> 16) & 0xFF) / 255, green: CGFloat((color >> 8) & 0xFF) / 255, blue: CGFloat(color & 0xFF) / 255, alpha: 1)
    }

    /// An arrow's head (tip, then the two back corners) for a line from `a` to `b` drawn `width` wide.
    static func arrowHead(from a: CGPoint, to b: CGPoint, width: CGFloat) -> [CGPoint] {
        let angle = atan2(b.y - a.y, b.x - a.x)
        let length = Swift.max(width * 4, 10), spread = CGFloat.pi / 7
        return [b,
                CGPoint(x: b.x - length * cos(angle - spread), y: b.y - length * sin(angle - spread)),
                CGPoint(x: b.x - length * cos(angle + spread), y: b.y - length * sin(angle + spread))]
    }

    /// The box two points span (rectangle, ellipse).
    static func span(_ a: CGPoint, _ b: CGPoint) -> CGRect {
        CGRect(x: Swift.min(a.x, b.x), y: Swift.min(a.y, b.y), width: abs(b.x - a.x), height: abs(b.y - a.y))
    }
}

/// Everything the photo editor does to a picture. Applied in this order: turns and flips, light and colour,
/// covers, marks, then the crop.
struct PhotoEdit: Equatable {
    var quarterTurns = 0          // clockwise
    var flipH = false, flipV = false
    var crop: CGRect?             // fractions of the turned picture
    var aspect = "free"
    var adjust = Adjustments()
    var redactions: [Redaction] = []
    var marks: [Mark] = []

    var isIdentity: Bool {
        var e = self
        e.aspect = "free"
        if let c = e.crop, c.minX <= 0.0005, c.minY <= 0.0005, c.maxX >= 0.9995, c.maxY >= 0.9995 { e.crop = nil }
        return e == PhotoEdit()
    }

    private mutating func mapGeometry(_ point: (CGPoint) -> CGPoint, _ rect: (CGRect) -> CGRect) {
        crop = crop.map(rect)
        for i in redactions.indices { redactions[i].rect = rect(redactions[i].rect) }
        for i in marks.indices { marks[i].points = marks[i].points.map(point) }   // text stays upright; its corner moves
    }

    /// Turning a flipped picture is flipping the turned one the other way, so the flips trade places.
    mutating func turnClockwise() {
        quarterTurns = (quarterTurns + 1) % 4
        let h = flipH
        flipH = flipV
        flipV = h
        mapGeometry(CropMath.turnedClockwise, CropMath.turnedClockwise)
    }

    mutating func turnCounterClockwise() { for _ in 0..<3 { turnClockwise() } }

    mutating func flipHorizontally() { flipH.toggle(); mapGeometry(CropMath.flippedHorizontally, CropMath.flippedHorizontally) }
    mutating func flipVertically() { flipV.toggle(); mapGeometry(CropMath.flippedVertically, CropMath.flippedVertically) }

    /// The crop preset `aspectId` asks for, as large as it goes and centred, on a `width` x `height` picture; nil for free.
    static func centredCrop(_ aspectId: String, width: Double, height: Double) -> CGRect? {
        let ratio = CropMath.ratio(aspectId, width: width, height: height)
        guard ratio > 0, width > 0, height > 0 else { return nil }
        let size = CGSize(width: width, height: height)
        return CropMath.toUnit(CropMath.largestCentred(in: CGRect(origin: .zero, size: size), aspect: ratio), size)
    }

    /// A recipe step's edit: the editor's own, or the plain keys of a recipe file (the sliders' keys,
    /// "quarterTurns", and an "aspect" cropped centred).
    static func from(_ step: Step) -> PhotoEdit {
        if let e = step.params["edit"] as? PhotoEdit { return e }
        var e = PhotoEdit()
        e.adjust = Adjustments(params: step.params)
        if let t = Adjustments.number(step.params["quarterTurns"]) {
            for _ in 0..<((Int(t) % 4 + 4) % 4) { e.turnClockwise() }
        }
        e.aspect = step.string("aspect", "free")
        return e
    }
}

enum PhotoRender {
    static let context = CIContext(options: [.cacheIntermediates: false])

    /// The edited picture. `crop` false leaves the crop out (the editor shows it as an overlay instead).
    static func render(_ source: CGImage, _ edit: PhotoEdit, crop: Bool = true) throws -> CGImage {
        var img = source
        let turns = ((edit.quarterTurns % 4) + 4) % 4
        if turns != 0 { img = try ImagePipeline.rotate(img, degrees: turns * 90) }
        if edit.flipH { img = try ImagePipeline.flip(img, horizontal: true) }
        if edit.flipV { img = try ImagePipeline.flip(img, horizontal: false) }
        img = adjusted(img, edit.adjust)
        if !edit.redactions.isEmpty || !edit.marks.isEmpty { img = try drawn(img, redactions: edit.redactions, marks: edit.marks) }
        if crop, let c = edit.crop, let out = img.cropping(to: CropMath.pixelRect(c, width: img.width, height: img.height)) { img = out }
        return img
    }

    static func adjusted(_ image: CGImage, _ a: Adjustments) -> CGImage {
        guard !a.isIdentity else { return image }
        var ci = CIImage(cgImage: image)
        let extent = ci.extent
        func apply(_ name: String, _ values: [String: Any]) {
            guard let f = CIFilter(name: name) else { return }
            f.setValue(ci, forKey: kCIInputImageKey)
            for (k, v) in values { f.setValue(v, forKey: k) }
            if let out = f.outputImage { ci = out }
        }
        if a.exposure != 0 { apply("CIExposureAdjust", [kCIInputEVKey: a.exposure]) }
        if a.temperature != 0 || a.tint != 0 {
            apply("CITemperatureAndTint", ["inputNeutral": CIVector(x: CGFloat(a.neutralTemperature), y: CGFloat(a.tint)),
                                           "inputTargetNeutral": CIVector(x: 6500, y: 0)])
        }
        if a.highlights < 0 || a.shadows != 0 {
            apply("CIHighlightShadowAdjust", ["inputHighlightAmount": a.highlightAmount, "inputShadowAmount": a.shadowAmount])
        }
        if a.highlightLift > 0 { apply("CIToneCurve", ["inputPoint3": CIVector(x: 0.75, y: CGFloat(0.75 + a.highlightLift))]) }
        if a.brightness != 0 || a.contrast != 0 || a.saturation != 0 {
            let c = a.colorControls
            apply("CIColorControls", [kCIInputBrightnessKey: c.brightness, kCIInputContrastKey: c.contrast, kCIInputSaturationKey: c.saturation])
        }
        if a.vibrance != 0 { apply("CIVibrance", ["inputAmount": a.vibranceAmount]) }
        if a.sharpen > 0 { apply("CISharpenLuminance", [kCIInputSharpnessKey: a.sharpness]) }
        if a.vignette > 0 { apply("CIVignette", [kCIInputIntensityKey: a.vignetteIntensity, kCIInputRadiusKey: 1.5]) }
        return context.createCGImage(ci.cropped(to: extent), from: extent) ?? image
    }

    /// The covers, then the marks, drawn into the picture.
    static func drawn(_ image: CGImage, redactions: [Redaction], marks: [Mark]) throws -> CGImage {
        let w = image.width, h = image.height
        guard let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { throw PipelineError("Out of memory") }
        ctx.draw(image, in: CGRect(x: 0, y: 0, width: w, height: h))
        let source = CIImage(cgImage: image)
        for r in redactions {
            let px = CropMath.pixelRect(r.rect, width: w, height: h)
            let area = CGRect(x: px.minX, y: CGFloat(h) - px.maxY, width: px.width, height: px.height)   // Core Graphics counts from the bottom
            // Black first, whatever the style: if a filter fails, the area is still covered.
            ctx.setFillColor(CGColor(gray: 0, alpha: 1))
            ctx.fill(area)
            guard r.style != .box, let f = CIFilter(name: r.style == .blur ? "CIGaussianBlur" : "CIPixellate") else { continue }
            f.setValue(source.cropped(to: area).clampedToExtent(), forKey: kCIInputImageKey)
            if r.style == .blur {
                f.setValue(Redaction.blurRadius(area.size), forKey: kCIInputRadiusKey)
            } else {
                f.setValue(Redaction.blockSize(area.size), forKey: kCIInputScaleKey)
                f.setValue(CIVector(x: area.minX, y: area.minY), forKey: kCIInputCenterKey)
            }
            guard let out = f.outputImage, let covered = context.createCGImage(out.cropped(to: area), from: area) else { continue }
            ctx.clear(area)   // nothing of the original may show through a see-through picture's blur
            ctx.draw(covered, in: area)
        }

        let long = CGFloat(max(w, h))
        func point(_ p: CGPoint) -> CGPoint { CGPoint(x: p.x * CGFloat(w), y: CGFloat(h) - p.y * CGFloat(h)) }
        for m in marks {
            let pts = m.points.map(point)
            guard let a = pts.first, let b = pts.last else { continue }
            let lineWidth = max(1, CGFloat(m.width) * long)
            ctx.setStrokeColor(m.cgColor)
            ctx.setFillColor(m.cgColor)
            ctx.setLineWidth(lineWidth)
            ctx.setLineCap(.round)
            ctx.setLineJoin(.round)
            switch m.kind {
            case .pen:
                ctx.beginPath()
                ctx.move(to: a)
                for p in pts.dropFirst() { ctx.addLine(to: p) }
                if pts.count == 1 { ctx.addLine(to: a) }
                ctx.strokePath()
            case .line:
                ctx.strokeLineSegments(between: [a, b])
            case .arrow:
                let head = Mark.arrowHead(from: a, to: b, width: lineWidth)
                let base = CGPoint(x: (head[1].x + head[2].x) / 2, y: (head[1].y + head[2].y) / 2)
                ctx.strokeLineSegments(between: [a, base])
                ctx.beginPath()
                ctx.addLines(between: head)
                ctx.closePath()
                ctx.fillPath()
            case .rectangle:
                ctx.stroke(Mark.span(a, b))
            case .ellipse:
                ctx.strokeEllipse(in: Mark.span(a, b))
            case .text:
                let attrs: [NSAttributedString.Key: Any] = [.font: NSFont.systemFont(ofSize: max(6, CGFloat(m.size) * long), weight: .semibold),
                                                            .foregroundColor: NSColor(cgColor: m.cgColor) ?? NSColor.red]
                let text = m.text as NSString
                let size = text.size(withAttributes: attrs)
                NSGraphicsContext.saveGraphicsState()
                NSGraphicsContext.current = NSGraphicsContext(cgContext: ctx, flipped: false)
                text.draw(at: CGPoint(x: a.x, y: a.y - size.height), withAttributes: attrs)   // the point is the text's top left
                NSGraphicsContext.restoreGraphicsState()
            }
        }
        guard let out = ctx.makeImage() else { throw PipelineError("Drawing failed") }
        return out
    }
}

/// The picture tools' actions as the job runner runs them, one picture at a time.
enum PhotoTools {
    static let actions: Set<String> = ["photo.adjust", "photo.annotate", "crop.image", "redact.image", "metadata.remove"]
    static func handles(_ action: String) -> Bool { actions.contains(action) }

    /// The result's bytes and extension: the source's format (a GIF becomes a PNG).
    static func run(_ step: Step, input: URL) throws -> (Data, String) {
        if step.action == "metadata.remove" { return try removeMetadata(input) }
        let image = try ImagePipeline.load(input)
        var edit = PhotoEdit.from(step)
        if edit.crop == nil {
            let size = CropMath.rotatedSize(width: Double(image.width), height: Double(image.height), quarterTurns: edit.quarterTurns)
            edit.crop = PhotoEdit.centredCrop(edit.aspect, width: Double(size.width), height: Double(size.height))
        }
        guard !edit.isIdentity else { throw PipelineError("Nothing was changed") }
        let format = ImageFormat.same(as: input)
        return (try ImagePipeline.encode(try PhotoRender.render(image, edit), as: format, quality: 92), format.ext)
    }

    /// A copy without EXIF, GPS, IPTC or XMP. Image I/O copies the picture's data as it is (no new compression),
    /// with only the orientation kept; when it can't (WebP) or something stayed behind, the pixels are encoded again.
    static func removeMetadata(_ input: URL) throws -> (Data, String) {
        guard let src = CGImageSourceCreateWithURL(input as CFURL, nil), CGImageSourceGetCount(src) > 0 else {
            throw PipelineError("Can\u{2019}t read \(input.lastPathComponent)")
        }
        let data = NSMutableData()
        if CGImageSourceGetCount(src) == 1, let type = CGImageSourceGetType(src), let dest = CGImageDestinationCreateWithData(data, type, 1, nil) {
            let meta = CGImageMetadataCreateMutable()
            let props = CGImageSourceCopyPropertiesAtIndex(src, 0, nil) as? [CFString: Any]
            if let o = props?[kCGImagePropertyOrientation] as? Int, o != 1 {
                _ = CGImageMetadataSetValueMatchingImageProperty(meta, kCGImagePropertyTIFFDictionary, kCGImagePropertyTIFFOrientation, NSNumber(value: o))
            }
            let options: [CFString: Any] = [kCGImageDestinationMetadata: meta, kCGImageDestinationMergeMetadata: false,
                                            kCGImageMetadataShouldExcludeXMP: true, kCGImageMetadataShouldExcludeGPS: true]
            if CGImageDestinationCopyImageSource(dest, src, options as CFDictionary, nil), isClean(data as Data) {
                return (data as Data, input.pathExtension.lowercased())
            }
        }
        let format = ImageFormat.same(as: input)
        return (try ImagePipeline.encode(try ImagePipeline.load(input), as: format, quality: 95), format.ext)
    }

    /// No location, camera, date, IPTC or EXIF fields beyond the picture's size and colour space.
    static func isClean(_ data: Data) -> Bool {
        guard let s = CGImageSourceCreateWithData(data as CFData, nil), let p = CGImageSourceCopyPropertiesAtIndex(s, 0, nil) as? [CFString: Any] else { return false }
        if p[kCGImagePropertyGPSDictionary] != nil || p[kCGImagePropertyIPTCDictionary] != nil { return false }
        if let tiff = p[kCGImagePropertyTIFFDictionary] as? [CFString: Any],
           tiff[kCGImagePropertyTIFFMake] != nil || tiff[kCGImagePropertyTIFFModel] != nil || tiff[kCGImagePropertyTIFFDateTime] != nil { return false }
        if let exif = p[kCGImagePropertyExifDictionary] as? [CFString: Any] {
            let allowed: Set<String> = [kCGImagePropertyExifPixelXDimension as String, kCGImagePropertyExifPixelYDimension as String,
                                        kCGImagePropertyExifColorSpace as String]
            if exif.keys.contains(where: { !allowed.contains($0 as String) }) { return false }
        }
        return true
    }
}
