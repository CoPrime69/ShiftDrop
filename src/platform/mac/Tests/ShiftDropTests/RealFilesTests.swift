import AppKit
import PDFKit
import XCTest
@testable import ShiftDrop

// Real files through the editors' output code: what a redacted page still holds, where covers land on turned and
// cropped pages, flattened form fields, pictures' metadata and covers, and (with $SHIFTDROP_FFMPEG set to the
// built engine) the video and audio editor's commands.

private func temporaryFolder() throws -> URL {
    let dir = FileManager.default.temporaryDirectory.appendingPathComponent("sd-tests-\(UUID().uuidString)")
    try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
    return dir
}

/// The pixels of a picture, top row first.
private struct Pixels {
    let width: Int, height: Int
    private var bytes: [UInt8]

    init(_ image: CGImage) {
        width = image.width
        height = image.height
        bytes = [UInt8](repeating: 0, count: width * height * 4)
        let w = width, h = height
        bytes.withUnsafeMutableBytes { raw in
            let ctx = CGContext(data: raw.baseAddress, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
                                space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
            ctx?.draw(image, in: CGRect(x: 0, y: 0, width: w, height: h))
        }
    }

    func rgba(_ x: Int, _ y: Int) -> (r: Int, g: Int, b: Int, a: Int) {
        let i = (y * width + x) * 4
        return (Int(bytes[i]), Int(bytes[i + 1]), Int(bytes[i + 2]), Int(bytes[i + 3]))
    }

    /// The box around every pixel darker than `level`, in pixels from the top left.
    func darkBox(below level: Int = 128) -> CGRect {
        var box = CGRect.null
        for y in 0..<height {
            for x in 0..<width where rgba(x, y).r < level { box = box.union(CGRect(x: x, y: y, width: 1, height: 1)) }
        }
        return box
    }
}

final class RealPdfTests: XCTestCase {
    private var dir: URL!
    override func setUpWithError() throws { dir = try temporaryFolder() }
    override func tearDown() { try? FileManager.default.removeItem(at: dir) }

    /// A 400 x 300 page with `lines` of text from (60, 200) down.
    private func page(_ lines: [String], rotation: Int = 0, crop: CGRect? = nil) throws -> PageSources {
        let data = NSMutableData()
        var box = CGRect(x: 0, y: 0, width: 400, height: 300)
        let ctx = try XCTUnwrap(CGContext(consumer: try XCTUnwrap(CGDataConsumer(data: data as CFMutableData)), mediaBox: &box, nil))
        ctx.beginPDFPage(nil)
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = NSGraphicsContext(cgContext: ctx, flipped: false)
        for (i, line) in lines.enumerated() {
            (line as NSString).draw(at: CGPoint(x: 60, y: 200 - 60 * i), withAttributes: [.font: NSFont.systemFont(ofSize: 20)])
        }
        NSGraphicsContext.restoreGraphicsState()
        ctx.endPDFPage()
        ctx.closePDF()
        let doc = try XCTUnwrap(PDFDocument(data: data as Data))
        let first = try XCTUnwrap(doc.page(at: 0))
        if let crop { first.setBounds(crop, for: .cropBox) }
        first.rotation = rotation
        let url = dir.appendingPathComponent("page \(UUID().uuidString).pdf")
        XCTAssertTrue(doc.write(to: url))
        let sources = PageSources()
        try sources.add(url)
        return sources
    }

    func testARedactedPageHoldsNoTextAndIsBlackUnderTheCover() throws {
        let sources = try page(["SECRET", "public"])
        let original = try XCTUnwrap(sources.page(PageRef(file: 0, page: 0)))
        XCTAssertTrue(original.string?.contains("SECRET") == true)
        let covers = Pdf.find("secret", on: original)
        XCTAssertFalse(covers.isEmpty)
        let data = try Pdf.assemble([PageRef(file: 0, page: 0, edits: PageEdits(covers: covers))], sources: sources)
        let out = try XCTUnwrap(PDFDocument(data: data))
        XCTAssertEqual(out.pageCount, 1)
        XCTAssertEqual((out.string ?? "").trimmingCharacters(in: .whitespacesAndNewlines), "")
        let saved = try XCTUnwrap(out.page(at: 0))
        XCTAssertEqual(saved.bounds(for: .cropBox).width, 400, accuracy: 0.5)
        let shown = Pixels(try XCTUnwrap(Pdf.rasterize(saved, edits: PageEdits())))
        let s = CGFloat(shown.width) / 400
        for c in covers {
            for (x, y) in [(c.midX, c.midY), (c.minX + 1, c.minY + 1), (c.maxX - 1, c.maxY - 1)] { XCTAssertLessThan(shown.rgba(Int(x * s), Int(y * s)).r, 20) }
        }
    }

    /// The covers found for the only text on the page must hold every dark pixel of it, however the page is turned or cropped.
    func testCoversLandOnTheTextOfTurnedAndCroppedPages() throws {
        for rotation in [0, 90, 180, 270] {
            for crop in [nil, CGRect(x: 40, y: 150, width: 300, height: 120)] as [CGRect?] {
                let sources = try page(["SECRET"], rotation: rotation, crop: crop)
                let p = try XCTUnwrap(sources.page(PageRef(file: 0, page: 0)))
                let ink = Pixels(try XCTUnwrap(Pdf.rasterize(p, edits: PageEdits()))).darkBox()
                XCTAssertFalse(ink.isNull, "nothing drawn at \(rotation), \(String(describing: crop))")
                let s = PageRedaction.scale(for: Pdf.baseSize(p))
                let cover = Pdf.find("SECRET", on: p).reduce(CGRect.null) { $0.union($1) }
                let covered = CGRect(x: cover.minX * s, y: cover.minY * s, width: cover.width * s, height: cover.height * s).insetBy(dx: -2, dy: -2)
                XCTAssertTrue(covered.contains(ink), "\(rotation), \(String(describing: crop)): \(covered) does not hold \(ink)")
            }
        }
    }

    func testMarksKeepThePagesText() throws {
        let sources = try page(["Hello"], rotation: 90)
        let mark = PageMark(kind: .text, rect: CGRect(x: 20, y: 20, width: 200, height: 40), text: "Added")
        let out = try XCTUnwrap(PDFDocument(data: try Pdf.assemble([PageRef(file: 0, page: 0, edits: PageEdits(marks: [mark]))], sources: sources)))
        XCTAssertTrue(out.string?.contains("Hello") == true)
        XCTAssertTrue(out.string?.contains("Added") == true)
        XCTAssertEqual(try XCTUnwrap(out.page(at: 0)).bounds(for: .cropBox).width, 300, accuracy: 0.5)   // turned: 300 wide
    }

    func testFilledFieldsAreFlattenedIntoThePage() throws {
        let plain = try page(["Name"])
        let doc = plain.docs[0]
        let field = PDFAnnotation(bounds: CGRect(x: 60, y: 100, width: 200, height: 30), forType: .widget, withProperties: nil)
        field.widgetFieldType = .text
        field.fieldName = "name"
        field.font = .systemFont(ofSize: 16)
        doc.page(at: 0)?.addAnnotation(field)
        let url = dir.appendingPathComponent("form.pdf")
        XCTAssertTrue(doc.write(to: url))
        let sources = PageSources()
        try sources.add(url)
        let fields = sources.fields(file: 0, page: 0)
        XCTAssertEqual(fields.count, 1)
        let key = try XCTUnwrap(fields.first?.key)
        let out = try XCTUnwrap(PDFDocument(data: try Pdf.assemble([PageRef(file: 0, page: 0)], sources: sources, form: [key: "Asha Rao"])))
        let p = try XCTUnwrap(out.page(at: 0))
        XCTAssertTrue(p.annotations.isEmpty)
        let shown = Pixels(try XCTUnwrap(Pdf.rasterize(p, edits: PageEdits())))
        let s = CGFloat(shown.width) / 400
        var dark = 0   // the value's ink inside the field: 100...130 from the bottom of a 300 pt page
        for y in Int(172 * s)..<Int(198 * s) { for x in Int(62 * s)..<Int(258 * s) where shown.rgba(x, y).r < 128 { dark += 1 } }
        XCTAssertGreaterThan(dark, 50, "the filled value is missing from the flattened page")
    }

    func testAShortDocumentStartsAtTheTopOfItsPage() throws {
        let md = dir.appendingPathComponent("short.md")
        try "# Hello\n\nOne line.\n".write(to: md, atomically: true, encoding: .utf8)
        let sources = PageSources()
        try sources.add(md)
        let p = try XCTUnwrap(sources.page(PageRef(file: 0, page: 0)))
        let ink = Pixels(try XCTUnwrap(Pdf.rasterize(p, edits: PageEdits()))).darkBox()
        XCTAssertLessThan(ink.maxY / PageRedaction.scale(for: Pdf.baseSize(p)), 160)
    }

    func testPagesFromTwoFilesAreWrittenInOrder() throws {
        let a = try page(["First"]), b = try page(["Second"])
        let sources = PageSources()
        try sources.add(a.files[0])
        try sources.add(b.files[0])
        let plan = [PageRef(file: 1, page: 0, rotation: 90), PageRef(file: 0, page: 0), PageRef(file: 1, page: 0)]
        let out = try XCTUnwrap(PDFDocument(data: try Pdf.assemble(plan, sources: sources)))
        XCTAssertEqual((0..<out.pageCount).map { out.page(at: $0)?.string?.trimmingCharacters(in: .whitespacesAndNewlines) }, ["Second", "First", "Second"])
        XCTAssertEqual((0..<out.pageCount).map { out.page(at: $0)?.rotation }, [90, 0, 0])
    }
}

final class RealPictureTests: XCTestCase {
    private func picture(_ width: Int = 200, _ height: Int = 100, draw: (CGContext) -> Void) throws -> CGImage {
        let ctx = try XCTUnwrap(CGContext(data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                          bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue))
        draw(ctx)
        return try XCTUnwrap(ctx.makeImage())
    }

    /// Fine black stripes on see-through: none may stay sharp under a cover, whatever its style.
    func testCoversLeaveNothingOfASeeThroughPicture() throws {
        let stripes = try picture { ctx in
            ctx.setFillColor(CGColor(gray: 0, alpha: 1))
            for x in stride(from: 0, to: 200, by: 4) { ctx.fill(CGRect(x: x, y: 0, width: 2, height: 100)) }
        }
        for style in Redaction.Style.allCases {
            var edit = PhotoEdit()
            edit.redactions = [Redaction(rect: CGRect(x: 0.25, y: 0.2, width: 0.5, height: 0.6), style: style)]
            let out = Pixels(try PhotoRender.render(stripes, edit))
            XCTAssertEqual(out.rgba(0, 50).a, 255)   // outside: as it was
            XCTAssertEqual(out.rgba(2, 50).a, 0)
            // 40 pixels held 20 stripe edges; only the pixelated blocks' own edges (one per 10 pixels) may be left.
            let edges = (80..<120).filter { abs(out.rgba($0, 50).a - out.rgba($0 + 1, 50).a) > 60 }.count
            XCTAssertLessThanOrEqual(edges, 4, "\(style): the stripes still show")
        }
    }

    func testWarmerIsRedderAndHighlightsUpIsBrighter() throws {
        let grey = try picture { $0.setFillColor(CGColor(srgbRed: 0.6, green: 0.6, blue: 0.6, alpha: 1)); $0.fill(CGRect(x: 0, y: 0, width: 200, height: 100)) }
        var warm = Adjustments()
        warm.temperature = 60
        let w = Pixels(PhotoRender.adjusted(grey, warm)).rgba(100, 50)
        XCTAssertGreaterThan(w.r, w.b + 5, "Temperature up must be warmer")
        var up = Adjustments()
        up.highlights = 80
        XCTAssertGreaterThan(Pixels(PhotoRender.adjusted(grey, up)).rgba(100, 50).r, 153)
        var tint = Adjustments()
        tint.tint = 60
        let t = Pixels(PhotoRender.adjusted(grey, tint)).rgba(100, 50)
        XCTAssertLessThan(t.g, t.r, "Tint up must be more magenta")
    }

    func testRemoveMetadataLeavesNoPlaceOrCamera() throws {
        let dir = try temporaryFolder()
        defer { try? FileManager.default.removeItem(at: dir) }
        let img = try picture { $0.setFillColor(CGColor(srgbRed: 1, green: 0, blue: 0, alpha: 1)); $0.fill(CGRect(x: 0, y: 0, width: 200, height: 100)) }
        let url = dir.appendingPathComponent("photo.jpg")
        let dest = try XCTUnwrap(CGImageDestinationCreateWithURL(url as CFURL, "public.jpeg" as CFString, 1, nil))
        let props: [CFString: Any] = [
            kCGImagePropertyOrientation: 6,
            kCGImagePropertyGPSDictionary: [kCGImagePropertyGPSLatitude: 28.6, kCGImagePropertyGPSLatitudeRef: "N", kCGImagePropertyGPSLongitude: 77.2, kCGImagePropertyGPSLongitudeRef: "E"] as [CFString: Any],
            kCGImagePropertyTIFFDictionary: [kCGImagePropertyTIFFMake: "TestCamera"] as [CFString: Any],
            kCGImagePropertyExifDictionary: [kCGImagePropertyExifDateTimeOriginal: "2026:01:02 03:04:05"] as [CFString: Any],
        ]
        CGImageDestinationAddImage(dest, try ImagePipeline.flattened(img), props as CFDictionary)
        XCTAssertTrue(CGImageDestinationFinalize(dest))
        XCTAssertFalse(PhotoTools.isClean(try Data(contentsOf: url)))
        let (data, ext) = try PhotoTools.removeMetadata(url)
        XCTAssertEqual(ext, "jpg")
        XCTAssertTrue(PhotoTools.isClean(data))
        XCTAssertNil(data.range(of: Data("TestCamera".utf8)))
        XCTAssertNil(data.range(of: Data("2026:01:02".utf8)))
        let clean = dir.appendingPathComponent("clean.jpg")
        try data.write(to: clean)
        let shown = try ImagePipeline.load(clean)
        XCTAssertEqual([shown.width, shown.height], [100, 200])   // still the right way up
    }
}

/// The video and audio editor's commands on ShiftDrop's own ffmpeg.
final class RealMediaTests: XCTestCase {
    private var dir: URL!
    private var video: URL!
    private var sound: URL!

    override func setUpWithError() throws {
        guard FfmpegEngine.shared.path != nil else { throw XCTSkip("SHIFTDROP_FFMPEG is not set") }
        dir = try temporaryFolder()
        // A picture and a tone made here: the bundled ffmpeg has no test sources.
        sound = dir.appendingPathComponent("tone.wav")
        try Self.wave(seconds: 4).write(to: sound)
        let still = dir.appendingPathComponent("still.png")
        let ctx = try XCTUnwrap(CGContext(data: nil, width: 320, height: 240, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                          bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue))
        ctx.setFillColor(CGColor(srgbRed: 0.2, green: 0.5, blue: 0.8, alpha: 1))
        ctx.fill(CGRect(x: 0, y: 0, width: 320, height: 240))
        try ImagePipeline.encode(try XCTUnwrap(ctx.makeImage()), as: .png, quality: 100).write(to: still)
        video = dir.appendingPathComponent("clip.mp4")
        let args = ["-y", "-loop", "1", "-framerate", "30", "-i", still.path, "-i", sound.path, "-t", "4"]
            + MediaArgs.videoEncodeArgs(width: 320, height: 240, fps: 30) + ["-c:a", "aac", "-shortest", video.path]
        let r = FfmpegEngine.shared.run(args)
        XCTAssertTrue(r.ok, r.error)
    }

    override func tearDown() { if let dir { try? FileManager.default.removeItem(at: dir) } }

    /// 440 Hz, stereo, 48 kHz, with half a second of silence at each end.
    private static func wave(seconds: Int) -> Data {
        let rate = 48000, frames = rate * seconds
        var d = Data()
        func u32(_ v: Int) { withUnsafeBytes(of: UInt32(v).littleEndian) { d.append(contentsOf: $0) } }
        func u16(_ v: Int) { withUnsafeBytes(of: UInt16(v).littleEndian) { d.append(contentsOf: $0) } }
        d.append(Data("RIFF".utf8)); u32(36 + frames * 4); d.append(Data("WAVEfmt ".utf8))
        u32(16); u16(1); u16(2); u32(rate); u32(rate * 4); u16(4); u16(16)
        d.append(Data("data".utf8)); u32(frames * 4)
        for i in 0..<frames {
            let quiet = i < rate / 2 || i >= frames - rate / 2
            let v = quiet ? 0 : Int16(6000 * sin(2 * Double.pi * 440 * Double(i) / Double(rate)))
            for _ in 0..<2 { withUnsafeBytes(of: v.littleEndian) { d.append(contentsOf: $0) } }
        }
        return d
    }

    @discardableResult
    private func run(_ id: String, _ files: [URL], _ params: [String: Any] = [:]) throws -> [URL] {
        var recipe = try XCTUnwrap(RecipeStore.find(id), id)
        recipe.steps[0].params.merge(params) { _, new in new }
        let out = try MediaTools.run(recipe, recipe.steps[0], files, progress: { _ in }, isCancelled: { false })
        XCTAssertFalse(out.isEmpty)
        return out
    }

    private func seconds(_ url: URL) -> Double { FfmpegEngine.shared.probe(url).seconds }

    func testVideoEdits() throws {
        var e = MediaEdit(duration: 4)
        e.start = 0.5
        e.cuts = [TimeRange(start: 1, end: 2)]
        XCTAssertEqual(seconds(try run("video-trim", [video], ["edit": e])[0]), 2.5, accuracy: 0.2)
        e = MediaEdit(duration: 4)
        e.speed = 2
        XCTAssertEqual(seconds(try run("video-speed", [video], ["edit": e])[0]), 2, accuracy: 0.2)
        e = MediaEdit(duration: 4)
        e.crop = CGRect(x: 0.25, y: 0, width: 0.5, height: 1)
        let cropped = FfmpegEngine.shared.probe(try run("video-crop", [video], ["edit": e])[0])
        XCTAssertEqual([cropped.width, cropped.height], [160, 240])
        e = MediaEdit(duration: 4)
        e.volume = 0
        XCTAssertTrue(FfmpegEngine.shared.probe(try run("video-trim", [video], ["edit": e])[0]).hasVideo)
    }

    func testVideoTools() throws {
        XCTAssertEqual(seconds(try run("video-join", [video, video])[0]), 8, accuracy: 0.3)
        let parts = try FileManager.default.contentsOfDirectory(atPath: try run("video-split", [video], ["mode": "parts", "parts": 2.0])[0].path)
        XCTAssertEqual(parts.count, 2)
        let frames = try FileManager.default.contentsOfDirectory(atPath: try run("video-frames", [video], ["pick": "rate", "rate": 1.0])[0].path)
        XCTAssertGreaterThanOrEqual(frames.count, 3)
    }

    func testSoundTools() throws {
        for id in ["audio-normalize", "audio-channels"] { XCTAssertEqual(seconds(try run(id, [sound])[0]), 4, accuracy: 0.2, id) }
        for sort in ["tone", "silence", "duck"] {
            var e = MediaEdit(duration: 4)
            e.bleeps = [TimeRange(start: 1, end: 2)]
            e.bleepSound = sort
            XCTAssertEqual(seconds(try run("audio-bleep", [sound], ["edit": e])[0]), 4, accuracy: 0.2, sort)
        }
        XCTAssertEqual(seconds(try run("audio-trim", [sound], ["silence": true])[0]), 3, accuracy: 0.3)
        for style in ["waveform", "bars"] {
            XCTAssertTrue(FfmpegEngine.shared.probe(try run("audio-visualizer", [sound], ["style": style])[0]).hasVideo, style)
        }
    }
}
