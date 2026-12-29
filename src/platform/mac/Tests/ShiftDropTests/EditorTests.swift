import XCTest
@testable import ShiftDrop

// The pure parts of the photo, video and audio editors: crop maths, the photo edit's geometry, the sliders'
// Core Image values, the undo stack, the timeline's cut lists and the ffmpeg command lines they become.

final class CropMathTests: XCTestCase {
    func testPresetRatios() {
        XCTAssertEqual(CropMath.ratio("free", width: 4000, height: 3000), 0)
        XCTAssertEqual(CropMath.ratio("original", width: 4000, height: 3000), 4.0 / 3.0, accuracy: 1e-9)
        XCTAssertEqual(CropMath.ratio("16:9", width: 1, height: 1), 16.0 / 9.0, accuracy: 1e-9)
        XCTAssertEqual(CropMath.ratio("9:16", width: 1, height: 1), 9.0 / 16.0, accuracy: 1e-9)
        XCTAssertEqual(CropMath.ratio("nonsense", width: 1, height: 1), 0)
        XCTAssertEqual(CropMath.aspects.map(\.id), ["free", "original", "1:1", "4:5", "3:2", "16:9", "9:16"])
    }

    func testLargestCentred() {
        let r = CropMath.largestCentred(in: CGRect(x: 0, y: 0, width: 4000, height: 3000), aspect: 16.0 / 9.0)
        XCTAssertEqual(r.width, 4000, accuracy: 1e-6)
        XCTAssertEqual(r.height, 2250, accuracy: 1e-6)
        XCTAssertEqual(r.minY, 375, accuracy: 1e-6)
        let square = CropMath.largestCentred(in: CGRect(x: 0, y: 0, width: 4000, height: 3000), aspect: 1)
        XCTAssertEqual(square, CGRect(x: 500, y: 0, width: 3000, height: 3000))
        XCTAssertEqual(CropMath.largestCentred(in: CGRect(x: 0, y: 0, width: 10, height: 20), aspect: 0), CGRect(x: 0, y: 0, width: 10, height: 20))
    }

    func testTurnsAndFlips() {
        let r = CGRect(x: 0.1, y: 0.2, width: 0.3, height: 0.4)
        let once = CropMath.turnedClockwise(r)
        XCTAssertEqual(once.minX, 0.4, accuracy: 1e-9)
        XCTAssertEqual(once.minY, 0.1, accuracy: 1e-9)
        XCTAssertEqual(once.width, 0.4, accuracy: 1e-9)
        XCTAssertEqual(once.height, 0.3, accuracy: 1e-9)
        var back = r
        for _ in 0..<4 { back = CropMath.turnedClockwise(back) }
        XCTAssertEqual(back.minX, r.minX, accuracy: 1e-9)
        XCTAssertEqual(back.minY, r.minY, accuracy: 1e-9)
        XCTAssertEqual(CropMath.turnedClockwise(CGPoint(x: 0, y: 0)), CGPoint(x: 1, y: 0))   // top left goes to top right
        XCTAssertEqual(CropMath.flippedHorizontally(CGRect(x: 0.1, y: 0, width: 0.2, height: 1)).minX, 0.7, accuracy: 1e-9)
        XCTAssertEqual(CropMath.flippedVertically(CGPoint(x: 0.2, y: 0.25)), CGPoint(x: 0.2, y: 0.75))
        XCTAssertEqual(CropMath.rotatedSize(width: 400, height: 300, quarterTurns: 1), CGSize(width: 300, height: 400))
        XCTAssertEqual(CropMath.rotatedSize(width: 400, height: 300, quarterTurns: -2), CGSize(width: 400, height: 300))
    }

    func testPixelRectStaysInside() {
        XCTAssertEqual(CropMath.pixelRect(CGRect(x: 0.1, y: 0.1, width: 0.5, height: 0.5), width: 1000, height: 800), CGRect(x: 100, y: 80, width: 500, height: 400))
        XCTAssertEqual(CropMath.pixelRect(CGRect(x: 0.9, y: -1, width: 2, height: 0), width: 10, height: 10), CGRect(x: 9, y: 0, width: 1, height: 1))
    }

    func testDraggingABox() {
        let bounds = CGRect(x: 0, y: 0, width: 100, height: 100)
        XCTAssertEqual(CropMath.box(from: CGPoint(x: 100, y: 100), to: CGPoint(x: 0, y: 50), aspect: 0, in: bounds), CGRect(x: 0, y: 50, width: 100, height: 50))
        XCTAssertEqual(CropMath.box(from: CGPoint(x: 0, y: 0), to: CGPoint(x: 80, y: 20), aspect: 1, in: bounds), CGRect(x: 0, y: 0, width: 20, height: 20))
        XCTAssertEqual(CropMath.box(from: CGPoint(x: 10, y: 10), to: CGPoint(x: 500, y: 500), aspect: 0, in: bounds), CGRect(x: 10, y: 10, width: 90, height: 90))
        XCTAssertEqual(CropMath.moved(CGRect(x: 80, y: 80, width: 40, height: 40), dx: 50, dy: 50, in: CGRect(x: 0, y: 0, width: 200, height: 100)),
                       CGRect(x: 130, y: 60, width: 40, height: 40))

        let box = CGRect(x: 0, y: 0, width: 100, height: 100)
        let corner = CropDrag.begin(at: CGPoint(x: 99, y: 98), box: box, grip: 5)
        XCTAssertEqual(corner.mode, .corner)
        XCTAssertEqual(corner.anchor, CGPoint(x: 0, y: 0))   // the opposite corner stays
        XCTAssertEqual(corner.update(to: CGPoint(x: 50, y: 80), aspect: 1, bounds: bounds), CGRect(x: 0, y: 0, width: 50, height: 50))
        let move = CropDrag.begin(at: CGPoint(x: 50, y: 50), box: CGRect(x: 20, y: 20, width: 40, height: 40), grip: 5)
        XCTAssertEqual(move.mode, .move)
        XCTAssertEqual(move.update(to: CGPoint(x: 60, y: 45), aspect: 0, bounds: bounds), CGRect(x: 30, y: 15, width: 40, height: 40))
        XCTAssertEqual(CropDrag.begin(at: CGPoint(x: 90, y: 90), box: CGRect(x: 0, y: 0, width: 10, height: 10), grip: 5).mode, .draw)
    }
}

final class PhotoEditTests: XCTestCase {
    func testTurningSwapsTheFlipsAndMovesTheGeometry() {
        var e = PhotoEdit()
        e.flipH = true
        e.crop = CGRect(x: 0, y: 0, width: 0.5, height: 0.25)
        e.marks = [Mark(kind: .arrow, points: [CGPoint(x: 0, y: 0), CGPoint(x: 1, y: 0)])]
        e.turnClockwise()
        XCTAssertEqual(e.quarterTurns, 1)
        XCTAssertFalse(e.flipH)
        XCTAssertTrue(e.flipV)
        XCTAssertEqual(e.crop!.minX, 0.75, accuracy: 1e-9)
        XCTAssertEqual(e.crop!.width, 0.25, accuracy: 1e-9)
        XCTAssertEqual(e.marks[0].points, [CGPoint(x: 1, y: 0), CGPoint(x: 1, y: 1)])
        e.turnCounterClockwise()
        XCTAssertEqual(e.quarterTurns, 0)
        XCTAssertTrue(e.flipH)
        XCTAssertEqual(e.crop!.minX, 0, accuracy: 1e-9)
    }

    func testIdentity() {
        var e = PhotoEdit()
        XCTAssertTrue(e.isIdentity)
        e.aspect = "16:9"
        XCTAssertTrue(e.isIdentity)                  // a shape alone changes nothing
        e.crop = CGRect(x: 0, y: 0, width: 1, height: 1)
        XCTAssertTrue(e.isIdentity)                  // nor does a crop of everything
        e.adjust.exposure = 0.5
        XCTAssertFalse(e.isIdentity)
    }

    func testCentredCrop() {
        let c = PhotoEdit.centredCrop("16:9", width: 4000, height: 3000)!
        XCTAssertEqual(c.minX, 0, accuracy: 1e-9)
        XCTAssertEqual(c.minY, 0.125, accuracy: 1e-9)
        XCTAssertEqual(c.height, 0.75, accuracy: 1e-9)
        XCTAssertNil(PhotoEdit.centredCrop("free", width: 4000, height: 3000))
    }

    func testFromARecipeFilesParams() {
        let e = PhotoEdit.from(Step(action: "photo.adjust", params: ["exposure": 5, "contrast": -50.0, "saturation": NSNumber(value: 20), "bogus": 1, "quarterTurns": 1]))
        XCTAssertEqual(e.adjust.exposure, 3)        // clamped to the slider
        XCTAssertEqual(e.adjust.contrast, -50)
        XCTAssertEqual(e.adjust.saturation, 20)
        XCTAssertEqual(e.quarterTurns, 1)
        var mine = PhotoEdit()
        mine.adjust.tint = 10
        XCTAssertEqual(PhotoEdit.from(Step(action: "photo.adjust", params: ["edit": mine])), mine)
    }

    func testCoreImageValues() {
        let none = Adjustments()
        XCTAssertTrue(none.isIdentity)
        XCTAssertEqual(none.colorControls.brightness, 0)
        XCTAssertEqual(none.colorControls.contrast, 1)
        XCTAssertEqual(none.colorControls.saturation, 1)
        XCTAssertEqual(none.highlightAmount, 1)
        XCTAssertEqual(none.neutralTemperature, 6500)
        var a = Adjustments()
        a.contrast = -100; a.saturation = 100; a.highlights = -50; a.shadows = 40; a.temperature = 50; a.vignette = 100
        XCTAssertEqual(a.colorControls.contrast, 0.5, accuracy: 1e-9)
        XCTAssertEqual(a.colorControls.saturation, 2, accuracy: 1e-9)
        XCTAssertEqual(a.highlightAmount, 0.5, accuracy: 1e-9)
        XCTAssertEqual(a.highlightLift, 0)
        XCTAssertEqual(a.shadowAmount, 0.4, accuracy: 1e-9)
        XCTAssertEqual(a.neutralTemperature, 8000, accuracy: 1e-9)   // warmer
        XCTAssertEqual(a.vignetteIntensity, 1.5, accuracy: 1e-9)
        XCTAssertEqual(Set(Adjustments.sliders.map(\.key)).count, Adjustments.sliders.count)
    }

    func testCoversAndArrows() {
        XCTAssertEqual(Redaction.blurRadius(CGSize(width: 300, height: 60)), 20, accuracy: 1e-9)
        XCTAssertEqual(Redaction.blurRadius(CGSize(width: 12, height: 12)), 10)
        XCTAssertEqual(Redaction.blockSize(CGSize(width: 300, height: 60)), 30, accuracy: 1e-9)
        let head = Mark.arrowHead(from: CGPoint(x: 0, y: 0), to: CGPoint(x: 100, y: 0), width: 5)
        XCTAssertEqual(head[0], CGPoint(x: 100, y: 0))
        XCTAssertLessThan(head[1].x, 100)
        XCTAssertEqual(head[1].y, -head[2].y, accuracy: 1e-9)   // symmetric about the line
        XCTAssertEqual(Mark.span(CGPoint(x: 5, y: 1), CGPoint(x: 1, y: 4)), CGRect(x: 1, y: 1, width: 4, height: 3))
    }

    func testUndoStackForAnEditorThatHoldsItsState() {
        let s = UndoStack(0, limit: 2)
        XCTAssertFalse(s.canUndo)
        s.remember(1); s.remember(2); s.remember(3)   // states before each change; the oldest falls off
        XCTAssertEqual(s.undo(showing: 4), 3)
        XCTAssertEqual(s.redo(showing: 3), 4)
        XCTAssertEqual(s.undo(showing: 4), 3)
        XCTAssertEqual(s.undo(showing: 3), 2)
        XCTAssertNil(s.undo(showing: 2))              // 1 fell off
        s.remember(5)
        XCTAssertFalse(s.canRedo)                     // a new change drops what Redo had
    }
}

final class MediaEditTests: XCTestCase {
    private func info(video: Bool = true, seconds: Double = 10) -> MediaInfo {
        var i = MediaInfo()
        i.durationUs = Int64(seconds * 1e6)
        if video { i.videoCodec = "h264"; i.width = 1920; i.height = 1080; i.fps = 30 }
        i.audioCodec = "aac"
        i.sampleRate = 48000
        i.channels = 2
        return i
    }

    func testKeptPartsAndLength() {
        var e = MediaEdit(duration: 10)
        XCTAssertTrue(e.isIdentity)
        XCTAssertEqual(e.keptParts(), [TimeRange(start: 0, end: 10)])
        e.start = 1; e.end = 9
        e.cuts = [TimeRange(start: 3, end: 4), TimeRange(start: 8.98, end: 12)]
        XCTAssertEqual(e.keptParts(), [TimeRange(start: 1, end: 3), TimeRange(start: 4, end: 8.98)])
        e.speed = 2
        XCTAssertEqual(e.outputLength, 3.49, accuracy: 1e-9)
        e.cuts = [TimeRange(start: 0, end: 10)]
        XCTAssertTrue(e.keptParts().isEmpty)
    }

    func testMergingRangesAndFittingAnotherFile() {
        let m = MediaEdit.merged([TimeRange(start: 0, end: 1), TimeRange(start: 3, end: 4)], adding: TimeRange(start: 0.5, end: 3.5))
        XCTAssertEqual(m, [TimeRange(start: 0, end: 4)])
        XCTAssertEqual(MediaEdit.merged([TimeRange(start: 5, end: 6)], adding: TimeRange(start: 1, end: 2)).map(\.start), [1, 5])
        var e = MediaEdit(duration: 10)
        e.start = 2
        XCTAssertEqual(e.fitted(to: 6).end, 6)            // to the end stays to the end
        XCTAssertEqual(e.fitted(to: 20).end, 20)
        e.end = 8
        XCTAssertEqual(e.fitted(to: 6).end, 6)
        XCTAssertEqual(e.fitted(to: 20).end, 8)
    }

    func testNumbersAndTempo() {
        XCTAssertEqual(MediaArgs.num(2), "2")
        XCTAssertEqual(MediaArgs.num(-16), "-16")
        XCTAssertEqual(MediaArgs.num(0.1 + 0.2), "0.3")
        XCTAssertEqual(MediaArgs.num(1.25), "1.25")
        XCTAssertEqual(MediaArgs.atempoChain(1.5), "atempo=1.5")
        XCTAssertEqual(MediaArgs.atempoChain(4), "atempo=2,atempo=2")
        XCTAssertEqual(MediaArgs.atempoChain(0.25), "atempo=0.5,atempo=0.5")
        XCTAssertEqual(MediaArgs.anyBetween([]), "0")
        XCTAssertEqual(MediaArgs.anyBetween([TimeRange(start: 1.5, end: 3), TimeRange(start: 4, end: 5)]), "between(t,1.5,3)+between(t,4,5)")
    }

    func testOneKeptPartGraph() {
        var e = MediaEdit(duration: 10)
        e.start = 1; e.end = 4
        XCTAssertEqual(MediaArgs.editGraph(e, info: info(), video: true, audio: true),
                       "[0:v:0]trim=start=1:end=4,setpts=PTS-STARTPTS[v0];[0:a:0]atrim=start=1:end=4,asetpts=PTS-STARTPTS[a0];"
                       + "[v0]crop=trunc(iw/2)*2:trunc(ih/2)*2[vout];[a0]anull[aout]")
    }

    func testCutsSpeedCropAndVolumeGraph() {
        var e = MediaEdit(duration: 10)
        e.cuts = [TimeRange(start: 2, end: 3)]
        e.speed = 2
        e.volume = 0.5
        e.crop = CGRect(x: 0.1, y: 0.1, width: 0.5, height: 0.5)
        let g = MediaArgs.editGraph(e, info: info(), video: true, audio: true)
        XCTAssertTrue(g.contains("[0:v:0]split=2[vs0][vs1]"), g)
        XCTAssertTrue(g.contains("[0:a:0]asplit=2[as0][as1]"), g)
        XCTAssertTrue(g.contains("[vs0]trim=start=0:end=2,setpts=PTS-STARTPTS[v0]"), g)
        XCTAssertTrue(g.contains("[as1]atrim=start=3:end=10,asetpts=PTS-STARTPTS[a1]"), g)
        XCTAssertTrue(g.contains("[v0][a0][v1][a1]concat=n=2:v=1:a=1[vc][ac]"), g)
        XCTAssertTrue(g.contains("[vc]crop=960:540:192:108,setpts=PTS/2[vout]"), g)
        XCTAssertTrue(g.contains("[ac]atempo=2,volume=0.5[aout]"), g)
        e.keepPitch = false
        XCTAssertTrue(MediaArgs.editGraph(e, info: info(), video: true, audio: true).contains("[ac]asetrate=96000,aresample=48000,volume=0.5[aout]"))
        XCTAssertFalse(MediaArgs.editGraph(e, info: info(), video: false, audio: true).contains("[0:v:0]"))
    }

    func testBleeps() {
        var e = MediaEdit(duration: 10)
        e.bleeps = [TimeRange(start: 1, end: 2)]
        let tone = MediaArgs.editGraph(e, info: info(video: false), video: false, audio: true)
        XCTAssertTrue(tone.hasPrefix("[0:a:0]volume=volume=0:enable='between(t,1,2)'[bleepmuted];sine=frequency=1000:sample_rate=48000,"), tone)
        XCTAssertTrue(tone.contains("[bleepmuted][bleeptone]amix=inputs=2:duration=first:normalize=0[bleeped]"), tone)
        XCTAssertTrue(tone.contains("[bleeped]atrim=start=0:end=10"), tone)
        XCTAssertEqual(MediaArgs.bleepGraph([TimeRange(start: 1, end: 2)], sound: "duck", sampleRate: 0, input: "x", output: "y"),
                       "[x]volume=volume=0.1:enable='between(t,1,2)'[y]")
    }

    func testEditCommandLines() {
        var e = MediaEdit(duration: 10)
        e.start = 1
        let video = MediaArgs.editArgs(input: "/in.mov", edit: e, info: info(), format: Media.format("mov")!, output: "/out")
        XCTAssertEqual(Array(video.prefix(6)), ["-hide_banner", "-nostdin", "-protocol_whitelist", "file", "-i", "/in.mov"])
        XCTAssertTrue(video.contains("h264_videotoolbox"))
        XCTAssertEqual(video[video.firstIndex(of: "-b:v")! + 1], "6220800")   // 1920 x 1080 x 30 x 0.1
        XCTAssertTrue(video.contains("[vout]") && video.contains("[aout]"))
        XCTAssertEqual(Array(video.suffix(9)), ["-movflags", "+faststart", "-f", "mov", "-progress", "pipe:1", "-nostats", "-y", "/out"])
        e.volume = 0
        XCTAssertFalse(MediaArgs.editArgs(input: "/in.mov", edit: e, info: info(), format: Media.format("mov")!, output: "/out").contains("[aout]"))   // muted: no soundtrack

        let song = MediaArgs.editArgs(input: "/in.m4a", edit: MediaEdit(duration: 10), info: info(video: false), format: Media.format("m4a")!, output: "/out")
        XCTAssertFalse(song.contains("[vout]"))
        XCTAssertTrue(song.contains("ipod"))
        XCTAssertEqual(MediaArgs.editFormat(for: URL(fileURLWithPath: "/a.mkv"), video: true).id, "mp4")
        XCTAssertEqual(MediaArgs.editFormat(for: URL(fileURLWithPath: "/a.MOV"), video: true).id, "mov")
        XCTAssertEqual(MediaArgs.editFormat(for: URL(fileURLWithPath: "/a.mp3"), video: false).id, "mp3")
        XCTAssertEqual(MediaArgs.editFormat(for: URL(fileURLWithPath: "/a.wave"), video: false).id, "wav")
        XCTAssertEqual(MediaArgs.editFormat(for: URL(fileURLWithPath: "/a.caf"), video: false).id, "m4a")
    }

    func testEvenCrop() {
        XCTAssertEqual(MediaArgs.evenCrop(CGRect(x: 0.1, y: 0.1, width: 0.5, height: 0.5), width: 1920, height: 1080), CGRect(x: 192, y: 108, width: 960, height: 540))
        XCTAssertEqual(MediaArgs.evenCrop(CGRect(x: 0, y: 0, width: 0.5, height: 0.5), width: 101, height: 101), CGRect(x: 0, y: 0, width: 50, height: 50))
        let edge = MediaArgs.evenCrop(CGRect(x: 0.99, y: 0.99, width: 0.01, height: 0.01), width: 101, height: 101)
        XCTAssertLessThanOrEqual(edge.maxX, 101)
        XCTAssertEqual(Int(edge.width) % 2, 0)
    }

    func testRecipeFileParams() {
        let cut = MediaTools.edit(from: Step(action: "video.trim", params: ["start": 2, "end": 5, "part": "remove"]), info: info())
        XCTAssertEqual(cut.cuts, [TimeRange(start: 2, end: 5)])
        XCTAssertEqual(cut.keptParts(), [TimeRange(start: 0, end: 2), TimeRange(start: 5, end: 10)])
        let keep = MediaTools.edit(from: Step(action: "audio.trim", params: ["start": 2, "end": 5]), info: info(video: false))
        XCTAssertEqual(keep.keptParts(), [TimeRange(start: 2, end: 5)])
        let fast = MediaTools.edit(from: Step(action: "video.speed", params: ["factor": 9, "pitch": false]), info: info())
        XCTAssertEqual(fast.speed, 4)
        XCTAssertFalse(fast.keepPitch)
        let square = MediaTools.edit(from: Step(action: "video.crop", params: ["aspect": "1:1"]), info: info())
        XCTAssertEqual(square.crop!.width, 1080.0 / 1920.0, accuracy: 1e-9)
    }

    func testLoudnessAndSilence() {
        let log = ["[Parsed_loudnorm_0 @ 0x600] ", "{", "\t\"input_i\" : \"-27.61\",", "\t\"input_tp\" : \"-4.47\",", "\t\"input_lra\" : \"18.06\",",
                   "\t\"input_thresh\" : \"-39.20\",", "\t\"output_i\" : \"-16.58\",", "\t\"normalization_type\" : \"dynamic\",", "\t\"target_offset\" : \"0.58\"", "}"]
        let m = MediaArgs.parseLoudnorm(log)
        XCTAssertEqual(m, MediaArgs.Loudness(i: -27.61, tp: -4.47, lra: 18.06, thresh: -39.2, offset: 0.58))
        XCTAssertNil(MediaArgs.parseLoudnorm(["no json here"]))
        XCTAssertEqual(MediaArgs.normalizeFilter(target: -16, measured: m!, sampleRate: 44100),
                       "loudnorm=I=-16:TP=-1:LRA=11:measured_I=-27.61:measured_TP=-4.47:measured_LRA=18.06:measured_thresh=-39.2:offset=0.58:linear=true:print_format=summary,aresample=44100")
        XCTAssertTrue(MediaArgs.measureArgs(input: "/a.mp3", target: -23).contains("loudnorm=I=-23:TP=-1:LRA=11:print_format=json"))

        let silence = ["[silencedetect @ 0x1] silence_start: 0", "[silencedetect @ 0x1] silence_end: 1.5 | silence_duration: 1.5",
                       "[silencedetect @ 0x1] silence_start: 8.25"]
        let found = MediaArgs.parseSilence(silence, duration: 10)
        XCTAssertEqual(found, [TimeRange(start: 0, end: 1.5), TimeRange(start: 8.25, end: 10)])
        let kept = MediaArgs.trimSilence(TimeRange(start: 0, end: 10), silences: found)
        XCTAssertEqual(kept.start, 1.45, accuracy: 1e-9)
        XCTAssertEqual(kept.end, 8.3, accuracy: 1e-9)
        let all = TimeRange(start: 0, end: 10)
        XCTAssertEqual(MediaArgs.trimSilence(all, silences: [all]), all)   // all silence: nothing to trim
    }

    func testSplitFramesChannelsVisualsAndJoin() {
        XCTAssertEqual(MediaArgs.splitParts(duration: 10, parts: 4, every: 0).map(\.length), [2.5, 2.5, 2.5, 2.5])
        XCTAssertEqual(MediaArgs.splitParts(duration: 10, parts: 0, every: 3).map(\.start), [0, 3, 6, 9])
        XCTAssertEqual(MediaArgs.splitParts(duration: 10, parts: 0, every: 0).count, 1)
        let part = MediaArgs.partArgs(input: "/a.mp4", part: TimeRange(start: 2.5, end: 5), info: info(), format: Media.format("mp4")!, output: "/p")
        XCTAssertEqual(Array(part[4...9]), ["-ss", "2.5", "-t", "2.5", "-i", "/a.mp4"])

        XCTAssertEqual(MediaArgs.framesFilter(pick: "every", every: 30, perSecond: 1), "select='not(mod(n,30))'")
        XCTAssertEqual(MediaArgs.framesFilter(pick: "rate", every: 30, perSecond: 0.5), "fps=0.5")
        XCTAssertEqual(MediaArgs.framesArgs(input: "/a.mp4", filter: "fps=1", folder: "/out").last, "/out/%06d.png")

        XCTAssertEqual(MediaArgs.channelsFilter("mono"), "aformat=channel_layouts=mono")
        XCTAssertEqual(MediaArgs.channelsFilter("swap"), "aformat=channel_layouts=stereo,pan=stereo|c0=c1|c1=c0")
        XCTAssertEqual(MediaArgs.channelsFilter("anything"), "aformat=channel_layouts=stereo")

        XCTAssertTrue(MediaArgs.visualizerGraph(style: "bars", width: 1080, height: 1920).contains("showfreqs=s=1080x1920"))
        XCTAssertTrue(MediaArgs.visualizerArgs(input: "/a.mp3", style: "waveform", shape: "square", output: "/v").contains("-shortest"))
        XCTAssertTrue(MediaArgs.visualizerArgs(input: "/a.mp3", style: "waveform", shape: "square", output: "/v").joined(separator: " ").contains("showwaves=s=1080x1080"))

        var silent = info()
        silent.audioCodec = ""
        silent.width = 1280; silent.height = 720
        let join = MediaArgs.joinArgs(inputs: ["/a.mp4", "/b.mp4"], clips: [info(), silent], output: "/j")
        XCTAssertEqual(join.filter { $0 == "-i" }.count, 2)
        let graph = join[join.firstIndex(of: "-filter_complex")! + 1]
        XCTAssertTrue(graph.contains("[1:v:0]scale=1920:1080:force_original_aspect_ratio=decrease"), graph)
        XCTAssertTrue(graph.contains("anullsrc=r=48000:cl=stereo,atrim=duration=10[a1]"), graph)
        XCTAssertTrue(graph.hasSuffix("[v0][a0][v1][a1]concat=n=2:v=1:a=1[v][a]"), graph)
        XCTAssertEqual(MediaArgs.joinCanvas(MediaInfo()).width, 1920)
    }

    func testProbeReadsTurnRateAndChannels() {
        let info = Media.parseInfo([
            "  Duration: 00:00:05.00, start: 0.000000, bitrate: 100 kb/s",
            "  Stream #0:0[0x1](und): Video: hevc (Main) (hvc1 / 0x31637668), yuv420p(tv, bt709), 1920x1080, 9000 kb/s, 29.97 fps, 30 tbr, 600 tbn (default)",
            "      Side data:",
            "        displaymatrix: rotation of -90.00 degrees",
            "  Stream #0:1[0x2](und): Audio: aac (LC) (mp4a / 0x6134706D), 44100 Hz, stereo, fltp, 128 kb/s (default)",
        ])
        XCTAssertEqual(info.rotation, -90)
        XCTAssertEqual(info.shownWidth, 1080)
        XCTAssertEqual(info.shownHeight, 1920)
        XCTAssertEqual(info.sampleRate, 44100)
        XCTAssertEqual(info.channels, 2)
        XCTAssertEqual(Media.channelCount("Audio: ac3, 48000 Hz, 5.1(side), fltp, 384 kb/s"), 6)
        XCTAssertEqual(Media.channelCount("Audio: pcm_s16le, 8000 Hz, mono, s16"), 1)
        XCTAssertEqual(Media.parseInfo(["  Stream #0:0: Video: h264, yuv420p, 640x480, 25 fps"]).rotation, 0)
    }

    func testSeveralInputs() {
        let args = Media.ffmpegArgs(inputs: ["/a", "/b"], inputArgs: ["-hwaccel", "videotoolbox"], outputArgs: ["-f", "null"], output: "-")
        XCTAssertEqual(Array(args[4...]), ["-hwaccel", "videotoolbox", "-i", "/a", "-hwaccel", "videotoolbox", "-i", "/b", "-f", "null",
                                           "-progress", "pipe:1", "-nostats", "-y", "-"])
        XCTAssertEqual(Media.ffmpegArgs(input: "/a", inputArgs: [], outputArgs: [], output: "/o"),
                       ["-hide_banner", "-nostdin", "-protocol_whitelist", "file", "-i", "/a", "-progress", "pipe:1", "-nostats", "-y", "/o"])
    }

    func testTheEditorsSlicesOnTheMac() {
        XCTAssertEqual(RecipeStore.find("crop")?.icon, "crop")
        XCTAssertEqual(RecipeStore.find("video-trim")?.steps.first?.action, "video.trim")
        XCTAssertEqual(RecipeStore.find("edit-photos")?.suffix, "edited")
        XCTAssertEqual(RecipeStore.find("redact")?.detail, "Cover areas with blur, pixels or a box, for good")
        XCTAssertEqual(RecipeStore.find("remove-metadata")?.ring, "files")
        for id in ["video-redact", "share-safe", "add-background", "collage"] { XCTAssertNil(RecipeStore.find(id), id) }
        // Every tool slice the Mac shows runs here: an editor, a question, or straight away.
        for r in RecipeStore.all where r.ring == "tools" {
            guard let a = r.steps.first?.action, a.hasPrefix("video.") || a.hasPrefix("audio.") || PhotoTools.handles(a) else { continue }
            XCTAssertNotNil(r.icon, r.id)
            XCTAssertTrue(PhotoEditor.handles(a) || MediaEditor.handles(a) || MediaTools.options(for: a) != nil || a == "video.join", r.id)
        }
        XCTAssertTrue(Editors.wantsInput(RecipeStore.find("audio-normalize")!))
        XCTAssertFalse(Editors.wantsInput(RecipeStore.find("video-join")!))
        var preset = RecipeStore.find("video-speed")!
        preset.steps[0].params["ask"] = false
        XCTAssertFalse(Editors.wantsInput(preset))   // a recipe of your own with "ask": false runs straight away
    }
}
