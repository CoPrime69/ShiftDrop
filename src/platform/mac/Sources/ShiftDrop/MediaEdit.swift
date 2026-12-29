import AppKit

// The video and audio tools on the Mac (the ideas of src/videotools/VideoTools, src/audiotools/AudioTools and
// src/mediaeditor/Timeline): the editor's choices as plain data, the ffmpeg command lines they become (pure,
// unit-tested), and how the job runner runs them with the bundled ffmpeg. Everything that changes the picture is
// encoded with VideoToolbox H.264 (Media.h264); an audio file keeps its format (an MP3 stays an MP3).

struct TimeRange: Equatable {
    var start: Double, end: Double   // seconds
    var length: Double { max(0, end - start) }
}

/// What the video and audio editor holds: the part kept (start...end), the parts cut out of it, the parts bleeped,
/// the speed and volume, and for video a crop of the picture as it is shown.
struct MediaEdit: Equatable {
    var duration: Double
    var start = 0.0
    var end: Double
    var cuts: [TimeRange] = []
    var bleeps: [TimeRange] = []
    var bleepSound = "tone"          // tone, silence or duck (20 dB quieter)
    var speed = 1.0
    var keepPitch = true
    var volume = 1.0                 // 0 (muted) ... 2
    var crop: CGRect?                // fractions of the picture as shown
    var aspect = "free"

    static let minPart = 0.05        // a shorter part is left out
    static let speeds = 0.25...4.0   // Windows' range (kMinSpeed, kMaxSpeed)

    init(duration: Double) {
        self.duration = max(0, duration)
        end = self.duration
    }

    /// What ends up in the result, in order: start...end without the cuts.
    func keptParts() -> [TimeRange] {
        var parts = [TimeRange(start: max(0, start), end: min(duration, end))]
        for c in cuts {
            parts = parts.flatMap { p -> [TimeRange] in
                guard c.end > p.start, c.start < p.end else { return [p] }
                return [TimeRange(start: p.start, end: c.start), TimeRange(start: c.end, end: p.end)]
            }
        }
        return parts.filter { $0.length >= Self.minPart }
    }

    /// How long the result plays.
    var outputLength: Double { keptParts().reduce(0) { $0 + $1.length } / speed }

    var isIdentity: Bool {
        var e = self
        e.aspect = "free"
        return e == MediaEdit(duration: duration)
    }

    /// `list` with `r` added; ranges that touch or overlap become one, in time order.
    static func merged(_ list: [TimeRange], adding r: TimeRange) -> [TimeRange] {
        var out: [TimeRange] = []
        for x in (list + [r]).sorted(by: { $0.start < $1.start }) where x.length > 0 {
            if let last = out.last, x.start <= last.end { out[out.count - 1].end = max(last.end, x.end) } else { out.append(x) }
        }
        return out
    }

    /// The same edit for another file `seconds` long (a drop of several): kept to its length, "to the end" staying so.
    func fitted(to seconds: Double) -> MediaEdit {
        guard seconds > 0 else { return self }
        var e = self
        let toEnd = end >= duration - 0.01
        e.duration = seconds
        e.start = min(start, seconds)
        e.end = toEnd ? seconds : min(end, seconds)
        return e
    }
}

/// ffmpeg command lines of the video and audio tools. Pure: the same input gives the same arguments.
enum MediaArgs {
    /// "1.5", "2", "-16"; at most six decimals and never an exponent.
    static func num(_ v: Double) -> String {
        let r = (v * 1_000_000).rounded() / 1_000_000
        if r == r.rounded(), abs(r) < 1e15 { return String(Int(r)) }
        var s = String(format: "%.6f", r)
        while s.hasSuffix("0") { s.removeLast() }
        return s
    }

    /// The sound at `factor` without changing its pitch: atempo filters, each within 0.5...2 (the best quality).
    static func atempoChain(_ factor: Double) -> String {
        var f = factor, parts: [String] = []
        while f > 2 { parts.append("atempo=2"); f /= 2 }
        while f < 0.5 { parts.append("atempo=0.5"); f /= 0.5 }
        parts.append("atempo=\(num(f))")
        return parts.joined(separator: ",")
    }

    /// "between(t,1.5,3)+between(t,4,5)"; "0" when there are none.
    static func anyBetween(_ ranges: [TimeRange]) -> String {
        ranges.isEmpty ? "0" : ranges.map { "between(t,\(num($0.start)),\(num($0.end)))" }.joined(separator: "+")
    }

    /// [input] to [output]: the bleeped parts silenced, 20 dB quieter (duck), or silenced under a 1 kHz tone.
    static func bleepGraph(_ ranges: [TimeRange], sound: String, sampleRate: Int, input: String, output: String) -> String {
        let when = anyBetween(ranges)
        switch sound {
        case "duck": return "[\(input)]volume=volume=0.1:enable='\(when)'[\(output)]"
        case "silence": return "[\(input)]volume=volume=0:enable='\(when)'[\(output)]"
        default:
            let rate = sampleRate > 0 ? sampleRate : 48000
            return "[\(input)]volume=volume=0:enable='\(when)'[bleepmuted];"
                + "sine=frequency=1000:sample_rate=\(rate),volume=volume='0.3*(\(when))':eval=frame[bleeptone];"
                + "[bleepmuted][bleeptone]amix=inputs=2:duration=first:normalize=0[\(output)]"
        }
    }

    /// A crop in fractions as even whole pixels of a `width` x `height` picture (4:2:0 needs even sides).
    static func evenCrop(_ unit: CGRect, width: Int, height: Int) -> CGRect {
        let r = CropMath.pixelRect(unit, width: width, height: height)
        let w = max(2, Int(r.width) / 2 * 2), h = max(2, Int(r.height) / 2 * 2)
        let x = max(0, min(Int(r.minX) / 2 * 2, width - w)), y = max(0, min(Int(r.minY) / 2 * 2, height - h))
        return CGRect(x: x, y: y, width: w, height: h)
    }

    /// H.264 at edit quality: about 0.1 bits per pixel per frame, at least 2 Mbit/s.
    static func videoEncodeArgs(width: Int, height: Int, fps: Double) -> [String] {
        let rate = fps > 0 ? min(fps, 60) : 30
        return Media.h264(bps: max(2_000_000, Int64(Double(max(width, 2) * max(height, 2)) * rate * 0.1)))
    }

    /// The format an edit of `source` is written in: MP4 or MOV for video, the source's own for sound when the app
    /// writes it, else M4A.
    static func editFormat(for source: URL, video: Bool) -> MediaFormat {
        let e = source.pathExtension.lowercased()
        if video { return Media.formats.first { ($0.id == "mp4" || $0.id == "mov") && $0.aliases.contains(e) } ?? Media.format("mp4")! }
        return Media.formats.first { $0.fromAudio && $0.aliases.contains(e) } ?? Media.format("m4a")!
    }

    /// The editor's filtergraph: the bleeps on the whole sound, each kept part trimmed (split first when there are
    /// several, then joined), the crop or even sides, the speed and the volume. Ends in [vout] and [aout].
    static func editGraph(_ e: MediaEdit, info: MediaInfo, video: Bool, audio: Bool) -> String {
        let parts = e.keptParts()
        let n = parts.count
        var chains: [String] = []
        let vIn = "0:v:0"
        var aIn = "0:a:0"
        if audio && !e.bleeps.isEmpty {
            chains.append(bleepGraph(e.bleeps, sound: e.bleepSound, sampleRate: info.sampleRate, input: aIn, output: "bleeped"))
            aIn = "bleeped"
        }
        if video && n > 1 { chains.append("[\(vIn)]split=\(n)" + (0..<n).map { "[vs\($0)]" }.joined()) }
        if audio && n > 1 { chains.append("[\(aIn)]asplit=\(n)" + (0..<n).map { "[as\($0)]" }.joined()) }
        var joined = ""
        for (i, p) in parts.enumerated() {
            let range = "start=\(num(p.start)):end=\(num(p.end))"
            if video {
                chains.append("[\(n > 1 ? "vs\(i)" : vIn)]trim=\(range),setpts=PTS-STARTPTS[v\(i)]")
                joined += "[v\(i)]"
            }
            if audio {
                chains.append("[\(n > 1 ? "as\(i)" : aIn)]atrim=\(range),asetpts=PTS-STARTPTS[a\(i)]")
                joined += "[a\(i)]"
            }
        }
        var v = "v0", a = "a0"
        if n > 1 {
            chains.append("\(joined)concat=n=\(n):v=\(video ? 1 : 0):a=\(audio ? 1 : 0)" + (video ? "[vc]" : "") + (audio ? "[ac]" : ""))
            v = "vc"
            a = "ac"
        }
        if video {
            var f: [String] = []
            if let c = e.crop {
                let px = evenCrop(c, width: info.shownWidth, height: info.shownHeight)
                f.append("crop=\(Int(px.width)):\(Int(px.height)):\(Int(px.minX)):\(Int(px.minY))")
            } else {
                f.append(Media.evenSize)
            }
            if e.speed != 1 { f.append("setpts=PTS/\(num(e.speed))") }
            chains.append("[\(v)]" + f.joined(separator: ",") + "[vout]")
        }
        if audio {
            var f: [String] = []
            if e.speed != 1 {
                // With the pitch following (like a tape): played at another rate, then resampled back.
                f.append(e.keepPitch || info.sampleRate <= 0 ? atempoChain(e.speed)
                         : "asetrate=\(Int((Double(info.sampleRate) * e.speed).rounded())),aresample=\(info.sampleRate)")
            }
            if e.volume != 1 { f.append("volume=\(num(e.volume))") }
            if f.isEmpty { f.append("anull") }
            chains.append("[\(a)]" + f.joined(separator: ",") + "[aout]")
        }
        return chains.joined(separator: ";")
    }

    /// The editor's whole command line. A muted video has no soundtrack at all.
    static func editArgs(input: String, edit e: MediaEdit, info: MediaInfo, format f: MediaFormat, output: String) -> [String] {
        let video = info.hasVideo && f.fromVideo && f.id != "mp3"
        let audio = info.hasAudio && !(video && e.volume == 0)
        var out = ["-filter_complex", editGraph(e, info: info, video: video, audio: audio)]
        if video {
            let size = e.crop.map { evenCrop($0, width: info.shownWidth, height: info.shownHeight).size } ?? CGSize(width: info.shownWidth, height: info.shownHeight)
            out += ["-map", "[vout]"] + videoEncodeArgs(width: Int(size.width), height: Int(size.height), fps: info.fps)
        }
        if audio { out += ["-map", "[aout]"] + Media.audioCodecArgs(video ? "mp4" : f.id) }
        return Media.ffmpegArgs(input: input, inputArgs: [], outputArgs: out + Media.muxerArgs(f.id), output: output)
    }

    /// A whole file re-encoded (a part of Split, from `-ss` for `-t`): even sides and H.264 for video, the format's own
    /// encoder for sound.
    static func encodeArgs(info: MediaInfo, format f: MediaFormat) -> [String] {
        if info.hasVideo && f.fromVideo {
            return ["-map", "0:v:0", "-map", "0:a:0?", "-vf", Media.evenSize] + videoEncodeArgs(width: info.shownWidth, height: info.shownHeight, fps: info.fps)
                + Media.audioCodecArgs("mp4") + Media.muxerArgs(f.id)
        }
        return ["-map", "0:a:0", "-vn"] + Media.audioCodecArgs(f.id) + Media.muxerArgs(f.id)
    }

    // MARK: Normalize Volume (EBU R128, two passes)

    struct Loudness: Equatable { var i, tp, lra, thresh, offset: Double }

    /// Speech -16, music -14, broadcast -23 LUFS (Windows' TargetFor).
    static func measureArgs(input: String, target: Double) -> [String] {
        Media.ffmpegArgs(input: input, inputArgs: [], outputArgs: ["-map", "0:a:0", "-af", "loudnorm=I=\(num(target)):TP=-1:LRA=11:print_format=json", "-f", "null"], output: "-")
    }

    /// The JSON block loudnorm prints at the end of a measuring run (the last one in the log).
    static func parseLoudnorm(_ log: [String]) -> Loudness? {
        guard let open = log.lastIndex(where: { $0.trimmingCharacters(in: .whitespaces) == "{" }),
              let close = log[open...].firstIndex(where: { $0.trimmingCharacters(in: .whitespaces) == "}" }),
              let object = try? JSONSerialization.jsonObject(with: Data(log[open...close].joined(separator: "\n").utf8)) as? [String: Any] else { return nil }
        func value(_ key: String) -> Double? { (object[key] as? String).flatMap { Double($0) } }
        guard let i = value("input_i"), let tp = value("input_tp"), let lra = value("input_lra"), let thresh = value("input_thresh") else { return nil }
        return Loudness(i: i, tp: tp, lra: lra, thresh: thresh, offset: value("target_offset") ?? 0)
    }

    /// The second pass: one gain for the whole file where the peaks allow it (linear), back at the source's rate.
    static func normalizeFilter(target: Double, measured m: Loudness, sampleRate: Int) -> String {
        "loudnorm=I=\(num(target)):TP=-1:LRA=11:measured_I=\(num(m.i)):measured_TP=\(num(m.tp)):measured_LRA=\(num(m.lra))"
            + ":measured_thresh=\(num(m.thresh)):offset=\(num(m.offset)):linear=true:print_format=summary,aresample=\(sampleRate > 0 ? sampleRate : 48000)"
    }

    // MARK: Trim Audio's silence

    static func silenceDetectArgs(input: String) -> [String] {
        Media.ffmpegArgs(input: input, inputArgs: [], outputArgs: ["-map", "0:a:0", "-af", "silencedetect=noise=-50dB:d=0.1", "-f", "null"], output: "-")
    }

    /// silencedetect's "silence_start: 1.2" and "silence_end: 3.4 | silence_duration: 2.2" lines; one still open at
    /// the end runs to `duration`.
    static func parseSilence(_ log: [String], duration: Double) -> [TimeRange] {
        var out: [TimeRange] = []
        var open: Double?
        func number(after key: String, in line: String) -> Double? {
            guard let r = line.range(of: key) else { return nil }
            return Double(line[r.upperBound...].prefix { !$0.isWhitespace && $0 != "|" })
        }
        for line in log {
            if let s = number(after: "silence_start: ", in: line) { open = max(0, s) }
            else if let e = number(after: "silence_end: ", in: line), let s = open { out.append(TimeRange(start: s, end: e)); open = nil }
        }
        if let s = open { out.append(TimeRange(start: s, end: duration)) }
        return out
    }

    /// `keep` without the silence at its start and end, a twentieth of a second kept on each side; all of it
    /// when it is all silence.
    static func trimSilence(_ keep: TimeRange, silences: [TimeRange]) -> TimeRange {
        var start = keep.start, end = keep.end
        if let lead = silences.first(where: { $0.start <= keep.start + 0.01 && $0.end > keep.start }) { start = max(keep.start, lead.end - 0.05) }
        if let tail = silences.last(where: { $0.end >= keep.end - 0.01 && $0.start < keep.end }) { end = min(keep.end, tail.start + 0.05) }
        return end - start < MediaEdit.minPart ? keep : TimeRange(start: start, end: end)
    }

    // MARK: Channels, Split, Frames, Visualizer, Join

    /// Mono, stereo, or stereo with left and right swapped; anything else is mixed down or up first.
    static func channelsFilter(_ mode: String) -> String {
        switch mode {
        case "mono": return "aformat=channel_layouts=mono"
        case "swap": return "aformat=channel_layouts=stereo,pan=stereo|c0=c1|c1=c0"
        default: return "aformat=channel_layouts=stereo"
        }
    }

    /// `parts` equal parts, or one every `every` seconds (at most 1000).
    static func splitParts(duration: Double, parts: Int, every: Double) -> [TimeRange] {
        guard duration > 0 else { return [] }
        var bounds: [Double] = []
        if parts >= 2 {
            bounds = (0...min(parts, 1000)).map { duration * Double($0) / Double(min(parts, 1000)) }
        } else if every > 0 {
            var t = 0.0
            while t < duration && bounds.count < 1000 { bounds.append(t); t += every }
            bounds.append(duration)
        } else {
            return [TimeRange(start: 0, end: duration)]
        }
        return zip(bounds, bounds.dropFirst()).map { TimeRange(start: $0, end: $1) }.filter { $0.length >= MediaEdit.minPart }
    }

    static func partArgs(input: String, part: TimeRange, info: MediaInfo, format f: MediaFormat, output: String) -> [String] {
        Media.ffmpegArgs(input: input, inputArgs: ["-ss", num(part.start), "-t", num(part.length)], outputArgs: encodeArgs(info: info, format: f), output: output)
    }

    /// Every Nth frame, or N a second.
    static func framesFilter(pick: String, every: Int, perSecond: Double) -> String {
        pick == "every" ? "select='not(mod(n,\(max(1, every))))'" : "fps=\(num(perSecond))"
    }

    /// The picked frames as full-size PNGs into `folder`, numbered from 000001.png.
    static func framesArgs(input: String, filter: String, folder: String) -> [String] {
        Media.ffmpegArgs(input: input, inputArgs: [], outputArgs: ["-map", "0:v:0", "-vf", filter, "-fps_mode", "vfr", "-c:v", "png", "-f", "image2", "-start_number", "1"],
                         output: folder + "/%06d.png")
    }

    static func visualizerSize(_ shape: String) -> (width: Int, height: Int) {
        switch shape {
        case "portrait": return (1080, 1920)
        case "square": return (1080, 1080)
        default: return (1920, 1080)
        }
    }

    /// The sound as a moving wave (showwaves) or spectrum bars (showfreqs) on black, in ShiftDrop's teal.
    static func visualizerGraph(style: String, width: Int, height: Int) -> String {
        let colour = "0x2DD4B4"
        if style == "bars" {
            return "[0:a:0]aformat=channel_layouts=mono,showfreqs=s=\(width)x\(height):mode=bar:ascale=sqrt:fscale=log:win_size=4096:colors=\(colour),fps=30,format=yuv420p[v]"
        }
        return "[0:a:0]aformat=channel_layouts=mono,showwaves=s=\(width)x\(height):mode=cline:rate=30:colors=\(colour):scale=sqrt:draw=full,format=yuv420p[v]"
    }

    static func visualizerArgs(input: String, style: String, shape: String, output: String) -> [String] {
        let size = visualizerSize(shape)
        let out = ["-filter_complex", visualizerGraph(style: style, width: size.width, height: size.height), "-map", "[v]", "-map", "0:a:0"]
            + Media.h264(bps: 3_000_000) + Media.audioCodecArgs("mp4") + ["-shortest"] + Media.muxerArgs("mp4")
        return Media.ffmpegArgs(input: input, inputArgs: [], outputArgs: out, output: output)
    }

    /// The first clip's shown size (even) and frame rate (30 when unknown, at most 60); 1920 x 1080 when unknown.
    static func joinCanvas(_ first: MediaInfo) -> (width: Int, height: Int, fps: Double) {
        let w = first.shownWidth / 2 * 2, h = first.shownHeight / 2 * 2
        let fps = first.fps > 0 ? min(first.fps, 60) : 30
        return w > 0 && h > 0 ? (w, h, fps) : (1920, 1080, fps)
    }

    /// Every clip scaled to fit the first one's picture (padded), at its frame rate, silent clips given silence,
    /// then joined in order into one H.264 + AAC MP4.
    static func joinArgs(inputs: [String], clips: [MediaInfo], output: String) -> [String] {
        let c = joinCanvas(clips.first ?? MediaInfo())
        var chains: [String] = [], pairs = ""
        for (i, info) in clips.enumerated() {
            chains.append("[\(i):v:0]scale=\(c.width):\(c.height):force_original_aspect_ratio=decrease:force_divisible_by=2,"
                          + "pad=\(c.width):\(c.height):(ow-iw)/2:(oh-ih)/2,setsar=1,fps=\(num(c.fps)),format=yuv420p[v\(i)]")
            chains.append(info.hasAudio ? "[\(i):a:0]aformat=sample_rates=48000:channel_layouts=stereo[a\(i)]"
                                        : "anullsrc=r=48000:cl=stereo,atrim=duration=\(num(max(0.1, info.seconds)))[a\(i)]")
            pairs += "[v\(i)][a\(i)]"
        }
        chains.append("\(pairs)concat=n=\(clips.count):v=1:a=1[v][a]")
        let out = ["-filter_complex", chains.joined(separator: ";"), "-map", "[v]", "-map", "[a]"]
            + videoEncodeArgs(width: c.width, height: c.height, fps: c.fps) + Media.audioCodecArgs("mp4") + Media.muxerArgs("mp4")
        return Media.ffmpegArgs(inputs: inputs, inputArgs: [], outputArgs: out, output: output)
    }
}

/// The video and audio tools as the job runner runs them (video.* and audio.*).
enum MediaTools {
    static func handles(_ action: String) -> Bool { action.hasPrefix("video.") || action.hasPrefix("audio.") }
    static func isBatch(_ action: String) -> Bool { action == "video.join" }

    /// What a tool asks before it runs, when it asks something and opens no editor.
    static func options(for action: String) -> (message: String, options: [EditorOption])? {
        switch action {
        case "audio.normalize":
            return ("How loud should it be? Peaks stay at \u{2212}1 dBTP.",
                    [EditorOption(key: "target", label: "Loudness", kind: .choice([("-16", "Speech, \u{2212}16 LUFS"), ("-14", "Music, \u{2212}14 LUFS"),
                                                                                   ("-23", "Broadcast, \u{2212}23 LUFS")], initial: "-16"))])
        case "audio.channels":
            return ("The sound's channels.",
                    [EditorOption(key: "mode", label: "Channels", kind: .choice([("stereo", "Stereo"), ("mono", "Mono"), ("swap", "Stereo, left and right swapped")], initial: "stereo"))])
        case "audio.visualizer":
            return ("An MP4 as long as the sound.",
                    [EditorOption(key: "style", label: "Style", kind: .choice([("waveform", "Wave"), ("bars", "Bars")], initial: "waveform")),
                     EditorOption(key: "shape", label: "Shape", kind: .choice([("landscape", "Landscape, 1920 \u{00D7} 1080"), ("portrait", "Portrait, 1080 \u{00D7} 1920"),
                                                                               ("square", "Square, 1080 \u{00D7} 1080")], initial: "landscape"))])
        case "video.split":
            return ("Into equal parts, or a part every so many seconds.",
                    [EditorOption(key: "mode", label: "Split", kind: .choice([("parts", "Into equal parts"), ("every", "Every so many seconds")], initial: "parts")),
                     EditorOption(key: "parts", label: "Parts", kind: .number(initial: 2, min: 2, max: 100)),
                     EditorOption(key: "every", label: "Seconds", kind: .number(initial: 60, min: 1, max: 86_400))])
        case "video.frames":
            return ("Every Nth frame, or so many a second, at full size.",
                    [EditorOption(key: "pick", label: "Frames", kind: .choice([("every", "Every Nth frame"), ("rate", "So many a second")], initial: "every")),
                     EditorOption(key: "every", label: "N", kind: .number(initial: 30, min: 1, max: 100_000)),
                     EditorOption(key: "rate", label: "A second", kind: .number(initial: 1, min: 0.01, max: 60)),
                     EditorOption(key: "format", label: "Format", kind: .choice([("png", "PNG"), ("jpg", "JPG"), ("webp", "WebP")], initial: "png"))])
        default:
            return nil
        }
    }

    private static func number(_ step: Step, _ key: String) -> Double? {
        Adjustments.number(step.params[key]) ?? (step.params[key] as? String).flatMap { Double($0) }
    }

    /// The editor's edit, or one from a recipe file's own params (start, end, part, factor, pitch, aspect).
    static func edit(from step: Step, info: MediaInfo) -> MediaEdit {
        if let e = step.params["edit"] as? MediaEdit { return e.fitted(to: info.seconds) }
        var e = MediaEdit(duration: info.seconds)
        let start = number(step, "start") ?? 0, end = number(step, "end") ?? 0
        if step.action == "video.trim" && step.string("part", "keep") == "remove" && end > start {
            e.cuts = [TimeRange(start: start, end: end)]
        } else {
            e.start = min(start, e.duration)
            if end > start { e.end = min(end, e.duration) }
        }
        if step.action == "video.speed" {
            e.speed = min(MediaEdit.speeds.upperBound, max(MediaEdit.speeds.lowerBound, number(step, "factor") ?? 2))
            e.keepPitch = (step.params["pitch"] as? Bool) ?? true
        }
        if step.action == "video.crop" {
            e.aspect = step.string("aspect", "free")
            e.crop = PhotoEdit.centredCrop(e.aspect, width: Double(info.shownWidth), height: Double(info.shownHeight))
        }
        return e
    }

    private static func ffmpeg(_ args: [String], seconds: Double, progress: @escaping (Double) -> Void, isCancelled: @escaping () -> Bool,
                               log: UnsafeMutablePointer<[String]>? = nil) throws {
        let r = FfmpegEngine.shared.run(args, durationUs: Int64(max(0, seconds) * 1e6), progress: progress, isCancelled: isCancelled, log: log)
        if r.cancelled || isCancelled() { throw CancelledError() }
        guard r.ok else { throw PipelineError(r.error) }
    }

    /// Runs one tool on `files` (one file, or all of them for Join); returns what it made.
    static func run(_ recipe: Recipe, _ step: Step, _ files: [URL], progress: @escaping (Double) -> Void, isCancelled: @escaping () -> Bool) throws -> [URL] {
        guard FfmpegEngine.shared.path != nil else { throw PipelineError("FFmpeg is missing from this build") }
        guard let src = files.first else { throw PipelineError("No files") }
        let suffix = recipe.suffix

        if step.action == "video.join" {
            guard files.count >= 2 else { throw PipelineError("Drop two or more videos to join them") }
            let clips = files.map { FfmpegEngine.shared.probe($0) }
            if let bad = clips.firstIndex(where: { !$0.hasVideo }) { throw PipelineError("\(files[bad].lastPathComponent) has no picture") }
            let total = clips.reduce(0) { $0 + $1.seconds }
            let url = try Actions.commit(source: src, suffix: suffix, ext: "mp4") { out in
                try ffmpeg(MediaArgs.joinArgs(inputs: files.map(\.path), clips: clips, output: out.path), seconds: total, progress: progress, isCancelled: isCancelled)
            }
            return [url]
        }

        let info = FfmpegEngine.shared.probe(src)
        if isCancelled() { throw CancelledError() }
        guard info.seconds > 0 else { throw PipelineError("cannot tell how long this file is") }
        let isVideo = info.hasVideo && Media.kind(of: src) == .video
        guard isVideo || info.hasAudio else { throw PipelineError("no sound or picture found") }
        let format = MediaArgs.editFormat(for: src, video: isVideo)

        switch step.action {
        case "video.trim", "video.crop", "video.speed", "audio.trim", "audio.bleep":
            var e = edit(from: step, info: info)
            if step.action == "audio.trim", (step.params["silence"] as? Bool) == true {
                var lines: [String] = []
                try ffmpeg(MediaArgs.silenceDetectArgs(input: src.path), seconds: 0, progress: { _ in }, isCancelled: isCancelled, log: &lines)
                let kept = MediaArgs.trimSilence(TimeRange(start: e.start, end: e.end), silences: MediaArgs.parseSilence(lines, duration: info.seconds))
                e.start = kept.start
                e.end = kept.end
            }
            guard !e.keptParts().isEmpty else { throw PipelineError("nothing is left to keep") }
            guard !e.isIdentity else { throw PipelineError("Nothing was changed") }
            let url = try Actions.commit(source: src, suffix: suffix, ext: format.ext) { out in
                try ffmpeg(MediaArgs.editArgs(input: src.path, edit: e, info: info, format: format, output: out.path), seconds: e.outputLength,
                           progress: progress, isCancelled: isCancelled)
            }
            return [url]

        case "audio.normalize":
            guard info.hasAudio else { throw PipelineError("no sound to normalize") }
            let target = number(step, "target") ?? -16
            var lines: [String] = []
            try ffmpeg(MediaArgs.measureArgs(input: src.path, target: target), seconds: info.seconds, progress: { progress($0 / 2) }, isCancelled: isCancelled, log: &lines)
            guard let measured = MediaArgs.parseLoudnorm(lines) else { throw PipelineError("couldn\u{2019}t measure how loud it is") }
            guard measured.i.isFinite else { throw PipelineError("it is silent") }
            let filter = MediaArgs.normalizeFilter(target: target, measured: measured, sampleRate: info.sampleRate)
            let url = try Actions.commit(source: src, suffix: suffix, ext: format.ext) { out in
                let args = Media.ffmpegArgs(input: src.path, inputArgs: [], outputArgs: ["-map", "0:a:0", "-af", filter] + Media.audioCodecArgs(format.id) + Media.muxerArgs(format.id),
                                            output: out.path)
                try ffmpeg(args, seconds: info.seconds, progress: { progress(0.5 + $0 / 2) }, isCancelled: isCancelled)
            }
            return [url]

        case "audio.channels":
            let url = try Actions.commit(source: src, suffix: suffix, ext: format.ext) { out in
                let args = Media.ffmpegArgs(input: src.path, inputArgs: [], outputArgs: ["-map", "0:a:0", "-af", MediaArgs.channelsFilter(step.string("mode", "stereo"))]
                                            + Media.audioCodecArgs(format.id) + Media.muxerArgs(format.id), output: out.path)
                try ffmpeg(args, seconds: info.seconds, progress: progress, isCancelled: isCancelled)
            }
            return [url]

        case "audio.visualizer":
            let url = try Actions.commit(source: src, suffix: suffix, ext: "mp4") { out in
                try ffmpeg(MediaArgs.visualizerArgs(input: src.path, style: step.string("style", "waveform"), shape: step.string("shape", "landscape"), output: out.path),
                           seconds: info.seconds, progress: progress, isCancelled: isCancelled)
            }
            return [url]

        case "video.split":
            let every = step.string("mode", "parts") == "every"
            let parts = MediaArgs.splitParts(duration: info.seconds, parts: every ? 0 : Int(number(step, "parts") ?? 2), every: every ? (number(step, "every") ?? 60) : 0)
            guard parts.count >= 2 else { throw PipelineError("too short to split that way") }
            let stem = FileKinds.stem(src)
            let url = try Actions.commit(source: src, suffix: suffix, ext: "") { dir in
                try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
                for (i, p) in parts.enumerated() {
                    let out = dir.appendingPathComponent("\(stem) part \(i + 1).\(format.ext)")
                    try ffmpeg(MediaArgs.partArgs(input: src.path, part: p, info: info, format: format, output: out.path), seconds: p.length,
                               progress: { progress((Double(i) + $0) / Double(parts.count)) }, isCancelled: isCancelled)
                }
            }
            return [url]

        case "video.frames":
            let filter = MediaArgs.framesFilter(pick: step.string("pick", "every"), every: Int(number(step, "every") ?? 30), perSecond: number(step, "rate") ?? 1)
            let target = ImageFormat(rawValue: step.string("format", "png")) ?? .png
            let url = try Actions.commit(source: src, suffix: suffix, ext: "") { dir in
                try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
                try ffmpeg(MediaArgs.framesArgs(input: src.path, filter: filter, folder: dir.path), seconds: info.seconds,
                           progress: { progress(target == .png ? $0 : $0 * 0.8) }, isCancelled: isCancelled)
                guard target != .png else { return }
                let pngs = try FileManager.default.contentsOfDirectory(at: dir, includingPropertiesForKeys: nil).filter { $0.pathExtension == "png" }
                for (i, png) in pngs.enumerated() {
                    if isCancelled() { throw CancelledError() }
                    let data = try ImagePipeline.encode(try ImagePipeline.load(png), as: target, quality: target == .jpg ? 92 : 85)
                    try data.write(to: png.deletingPathExtension().appendingPathExtension(target.ext), options: .withoutOverwriting)
                    try FileManager.default.removeItem(at: png)
                    progress(0.8 + 0.2 * Double(i + 1) / Double(pngs.count))
                }
            }
            return [url]

        default:
            throw PipelineError("Not available yet: \(step.action)")
        }
    }
}
