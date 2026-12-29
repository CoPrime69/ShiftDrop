import AppKit
import AVFoundation

/// The video and audio editor: an AVPlayer preview, a timeline whose ends set what is kept and along which a part is
/// selected to cut out (or bleep), and tabs for the crop, the speed and the volume. Save hands the edit to the job
/// runner as the open tab's recipe; ffmpeg then writes it next to each dropped file (MediaTools).
final class MediaEditor: NSObject {
    enum Panel { case trim, crop, speed, volume, bleep }
    private struct Tab { let title: String; let panel: Panel; let recipe: String? }

    static func handles(_ action: String) -> Bool { ["video.trim", "video.crop", "video.speed", "audio.trim", "audio.bleep"].contains(action) }

    private static func tabs(video: Bool) -> [Tab] {
        video ? [Tab(title: "Trim", panel: .trim, recipe: "video-trim"), Tab(title: "Crop", panel: .crop, recipe: "video-crop"),
                 Tab(title: "Speed", panel: .speed, recipe: "video-speed"), Tab(title: "Volume", panel: .volume, recipe: nil)]
              : [Tab(title: "Trim", panel: .trim, recipe: "audio-trim"), Tab(title: "Volume", panel: .volume, recipe: nil),
                 Tab(title: "Bleep", panel: .bleep, recipe: "audio-bleep")]
    }

    private static let speeds: [Double] = [0.25, 0.5, 0.75, 1, 1.25, 1.5, 2, 3, 4]

    private let recipe: Recipe
    private let files: [URL]
    private let info: MediaInfo
    private let video: Bool
    private let tabs: [Tab]
    private let done: (Recipe, [URL]) -> Void
    private var edit: MediaEdit
    private let stack: UndoStack<MediaEdit>
    private let player: AVPlayer
    private let playerView = PlayerView()
    private let timeline = TimelineView()
    private let timeLabel = NSTextField(labelWithString: "0:00.0")
    private let playButton = NSButton(title: "", target: nil, action: nil)
    private var chrome: MediaEditorChrome?
    private var observer: Any?
    private var volumeLabel: NSTextField?
    private var sliderInUse = false

    /// Opens the editor on the dropped files (the first one plays); `done` gets the recipe to run.
    static func open(recipe: Recipe, files: [URL], done: @escaping (Recipe, [URL]) -> Void) {
        guard let first = files.first else { return }
        guard FfmpegEngine.shared.path != nil else { NSSound.beep(); return }
        DispatchQueue.global(qos: .userInitiated).async {
            let info = FfmpegEngine.shared.probe(first)
            DispatchQueue.main.async {
                guard info.seconds > 0, info.hasVideo || info.hasAudio else { NSSound.beep(); return }
                MediaEditor(recipe: recipe, files: files, info: info, done: done).show()
            }
        }
    }

    private init(recipe: Recipe, files: [URL], info: MediaInfo, done: @escaping (Recipe, [URL]) -> Void) {
        self.recipe = recipe
        self.files = files
        self.info = info
        self.done = done
        video = info.hasVideo && Media.kind(of: files[0]) == .video
        tabs = Self.tabs(video: video)
        player = AVPlayer(url: files[0])
        let start = MediaTools.edit(from: recipe.steps.first ?? Step(action: "", params: [:]), info: info)
        edit = start
        stack = UndoStack(start)
        super.init()
    }

    private func show() {
        let action = recipe.steps.first?.action ?? ""
        let start = tabs.firstIndex { t in t.recipe.flatMap { RecipeStore.find($0)?.steps.first?.action } == action } ?? 0
        let content = NSView()
        let setStart = NSButton(title: "Set start", target: self, action: #selector(setStartHere))
        let setEnd = NSButton(title: "Set end", target: self, action: #selector(setEndHere))
        playButton.target = self
        playButton.action = #selector(playPause)
        playButton.bezelStyle = .rounded
        timeLabel.font = .monospacedDigitSystemFont(ofSize: NSFont.systemFontSize, weight: .regular)
        let spacer = NSView()
        spacer.setContentHuggingPriority(.init(1), for: .horizontal)
        for v in [playButton, timeLabel, setStart, setEnd] as [NSView] { v.setContentHuggingPriority(.defaultHigh, for: .horizontal) }
        let transport = NSStackView(views: [playButton, timeLabel, spacer, setStart, setEnd])
        transport.orientation = .horizontal
        transport.distribution = .fill
        transport.spacing = 8
        for v in [playerView, transport, timeline] as [NSView] {
            v.translatesAutoresizingMaskIntoConstraints = false
            content.addSubview(v)
        }
        NSLayoutConstraint.activate([
            playerView.topAnchor.constraint(equalTo: content.topAnchor),
            playerView.leadingAnchor.constraint(equalTo: content.leadingAnchor),
            playerView.trailingAnchor.constraint(equalTo: content.trailingAnchor),
            transport.topAnchor.constraint(equalTo: playerView.bottomAnchor, constant: 8),
            transport.leadingAnchor.constraint(equalTo: content.leadingAnchor),
            transport.trailingAnchor.constraint(equalTo: content.trailingAnchor),
            timeline.topAnchor.constraint(equalTo: transport.bottomAnchor, constant: 6),
            timeline.leadingAnchor.constraint(equalTo: content.leadingAnchor),
            timeline.trailingAnchor.constraint(equalTo: content.trailingAnchor),
            timeline.heightAnchor.constraint(equalToConstant: 64),
            timeline.bottomAnchor.constraint(equalTo: content.bottomAnchor),
        ])

        playerView.player = player
        playerView.shownSize = CGSize(width: info.shownWidth, height: info.shownHeight)
        playerView.caption = video ? nil : files[0].lastPathComponent
        playerView.onCropBegin = { [weak self] in self?.remember() }
        playerView.onCrop = { [weak self] r in
            guard let self else { return }
            self.edit.crop = r
            self.refresh()
        }
        timeline.onBegin = { [weak self] in self?.remember() }
        timeline.onEdit = { [weak self] e in
            guard let self else { return }
            self.edit = e
            self.refresh()
        }
        timeline.onSeek = { [weak self] t in self?.seek(t) }
        observer = player.addPeriodicTimeObserver(forInterval: CMTime(seconds: 0.05, preferredTimescale: 600), queue: .main) { [weak self] t in
            self?.tick(t.seconds)
        }

        let title = files.count > 1 ? "\(files[0].lastPathComponent) and \(files.count - 1) more" : files[0].lastPathComponent
        let chrome = MediaEditorChrome(title: title, tabs: tabs.map(\.title), selected: start, content: content, owner: self)
        self.chrome = chrome
        chrome.onTab = { [weak self] i in self?.showTab(i) }
        chrome.onSave = { [weak self] in self?.save() }
        chrome.setUndo(stack, undo: { [weak self] in self?.undo() }, redo: { [weak self] in self?.redo() })
        chrome.onClose = { [weak self] in self?.teardown() }
        updatePlayButton()
        refresh()
        chrome.show()
    }

    private func teardown() {
        player.pause()
        if let observer { player.removeTimeObserver(observer) }
        observer = nil
    }

    // MARK: Changes and undo

    private func remember() {
        stack.remember(edit)
        chrome?.updateUndo(stack)
    }

    private func change(_ f: (inout MediaEdit) -> Void) {
        remember()
        f(&edit)
        refresh()
    }

    private func undo() { if let e = stack.undo(showing: edit) { show(e) } }
    private func redo() { if let e = stack.redo(showing: edit) { show(e) } }

    private func show(_ e: MediaEdit) {
        edit = e
        chrome?.updateUndo(stack)
        refresh()
    }

    private func refresh() {
        timeline.edit = edit
        playerView.crop = edit.crop
        playerView.aspect = CropMath.ratio(edit.aspect, width: Double(info.shownWidth), height: Double(info.shownHeight))
        player.volume = Float(min(1, edit.volume))
        player.isMuted = edit.volume == 0
        player.currentItem?.audioTimePitchAlgorithm = edit.keepPitch ? .spectral : .varispeed
        if player.rate != 0 { player.rate = Float(video ? edit.speed : 1) }
        let parts = edit.keptParts()
        var text = parts.isEmpty ? "Nothing is left to keep" : "Result: \(Self.clock(edit.outputLength)) of \(Self.clock(edit.duration))"
        if files.count > 1 { text += " \u{2014} the same edit goes to all \(files.count) files" }
        chrome?.setStatus(text)
    }

    static func clock(_ seconds: Double) -> String {
        let s = max(0, seconds)
        let m = Int(s) / 60
        return String(format: "%ld:%04.1f", m, s - Double(m * 60))
    }

    // MARK: Playback

    private func seek(_ t: Double) {
        player.seek(to: CMTime(seconds: t, preferredTimescale: 600), toleranceBefore: .zero, toleranceAfter: .zero)
        timeline.time = t
        timeLabel.stringValue = Self.clock(t)
    }

    /// Plays what the result will hold: from start to end, jumping over the cuts.
    private func tick(_ t: Double) {
        guard t.isFinite else { return }
        timeline.time = t
        timeLabel.stringValue = Self.clock(t)
        guard player.rate != 0 else { return }
        if t >= edit.end - 0.02 {
            player.pause()
            seek(edit.start)
            updatePlayButton()
        } else if let c = edit.cuts.first(where: { t >= $0.start && t < $0.end - 0.02 }) {
            seek(c.end)
        }
    }

    @objc private func playPause() {
        if player.rate != 0 {
            player.pause()
        } else {
            let t = player.currentTime().seconds
            if !t.isFinite || t < edit.start || t >= edit.end - 0.05 { seek(edit.start) }
            player.playImmediately(atRate: Float(video ? edit.speed : 1))
        }
        updatePlayButton()
    }

    private func updatePlayButton() {
        let playing = player.rate != 0
        playButton.image = NSImage(systemSymbolName: playing ? "pause.fill" : "play.fill", accessibilityDescription: playing ? "Pause" : "Play")
    }

    private var now: Double {
        let t = player.currentTime().seconds
        return t.isFinite ? min(max(0, t), edit.duration) : 0
    }

    @objc private func setStartHere() {
        let t = now
        guard t < edit.end - MediaEdit.minPart else { NSSound.beep(); return }
        change { $0.start = t }
    }

    @objc private func setEndHere() {
        let t = now
        guard t > edit.start + MediaEdit.minPart else { NSSound.beep(); return }
        change { $0.end = t }
    }

    // MARK: Tabs

    private func showTab(_ i: Int) {
        let panel = tabs[max(0, min(i, tabs.count - 1))].panel
        playerView.cropMode = panel == .crop
        let views: [NSView]
        switch panel {
        case .trim:
            var v: [NSView] = [MediaEditorChrome.label("Keep", bold: true),
                               MediaEditorChrome.label("Drag the ends of the bar, or play to a point and use Set start and Set end."),
                               MediaEditorChrome.label("Cut out", bold: true),
                               MediaEditorChrome.label("Drag along the bar to select a part, then cut it out; the rest is joined."),
                               MediaEditorChrome.button("Cut out selection", self, #selector(cutSelection)),
                               MediaEditorChrome.button("Put cuts back", self, #selector(clearCuts))]
            if !video {
                v += [MediaEditorChrome.label("Silence", bold: true), MediaEditorChrome.button("Trim silence at the ends", self, #selector(trimSilence))]
            }
            views = v
        case .crop:
            let shape = NSPopUpButton(frame: .zero, pullsDown: false)
            shape.addItems(withTitles: CropMath.aspects.map(\.label))
            shape.selectItem(at: CropMath.aspects.firstIndex { $0.id == edit.aspect } ?? 0)
            shape.target = self
            shape.action = #selector(aspectChanged(_:))
            views = [MediaEditorChrome.label("Shape", bold: true), shape,
                     MediaEditorChrome.label("Drag on the picture: a corner resizes the box, inside moves it, outside draws a new one."),
                     MediaEditorChrome.button("Reset crop", self, #selector(resetCrop))]
        case .speed:
            let pop = NSPopUpButton(frame: .zero, pullsDown: false)
            pop.addItems(withTitles: Self.speeds.map { "\(MediaArgs.num($0))\u{00D7}" })
            pop.selectItem(at: Self.speeds.firstIndex { abs($0 - edit.speed) < 0.001 } ?? 3)
            pop.target = self
            pop.action = #selector(speedChanged(_:))
            let pitch = NSButton(checkboxWithTitle: "Keep the pitch", target: self, action: #selector(pitchChanged(_:)))
            pitch.state = edit.keepPitch ? .on : .off
            views = [MediaEditorChrome.label("Speed", bold: true), pop, pitch,
                     MediaEditorChrome.label("Off, the sound plays faster or slower like a tape, higher or lower with it.")]
        case .volume:
            let label = MediaEditorChrome.label(volumeText())
            volumeLabel = label
            let slider = NSSlider(value: edit.volume * 100, minValue: 0, maxValue: 200, target: self, action: #selector(volumeChanged(_:)))
            slider.isContinuous = true
            let mute = NSButton(checkboxWithTitle: video ? "Mute (no soundtrack)" : "Mute", target: self, action: #selector(muteChanged(_:)))
            mute.state = edit.volume == 0 ? .on : .off
            views = [MediaEditorChrome.label("Volume", bold: true), label, slider, mute]
        case .bleep:
            let pop = NSPopUpButton(frame: .zero, pullsDown: false)
            pop.addItems(withTitles: ["A tone", "Silence", "Quieter (\u{2212}20 dB)"])
            pop.selectItem(at: ["tone", "silence", "duck"].firstIndex(of: edit.bleepSound) ?? 0)
            pop.target = self
            pop.action = #selector(bleepSoundChanged(_:))
            views = [MediaEditorChrome.label("Over the marked parts", bold: true), pop,
                     MediaEditorChrome.label("Drag along the bar to select a part, then mark it."),
                     MediaEditorChrome.button("Bleep selection", self, #selector(bleepSelection)),
                     MediaEditorChrome.button("Clear bleeps", self, #selector(clearBleeps))]
        }
        chrome?.setSide(views)
    }

    private func volumeText() -> String { edit.volume == 0 ? "Muted" : "\(Int((edit.volume * 100).rounded()))%" }

    // MARK: Controls

    private func selected() -> TimeRange? {
        guard let s = timeline.selection, s.length >= MediaEdit.minPart else {
            chrome?.setStatus("Drag along the bar to select a part first")
            NSSound.beep()
            return nil
        }
        return s
    }

    @objc private func cutSelection() {
        guard let s = selected() else { return }
        timeline.selection = nil
        change { $0.cuts = MediaEdit.merged($0.cuts, adding: s) }
    }

    @objc private func clearCuts() { if !edit.cuts.isEmpty { change { $0.cuts = [] } } }

    @objc private func bleepSelection() {
        guard let s = selected() else { return }
        timeline.selection = nil
        change { $0.bleeps = MediaEdit.merged($0.bleeps, adding: s) }
    }

    @objc private func clearBleeps() { if !edit.bleeps.isEmpty { change { $0.bleeps = [] } } }

    @objc private func bleepSoundChanged(_ p: NSPopUpButton) {
        let sound = ["tone", "silence", "duck"][max(0, min(2, p.indexOfSelectedItem))]
        change { $0.bleepSound = sound }
    }

    @objc private func trimSilence() {
        chrome?.setStatus("Finding the silence\u{2026}")
        let src = files[0], duration = info.seconds
        DispatchQueue.global(qos: .userInitiated).async {
            var lines: [String] = []
            _ = FfmpegEngine.shared.run(MediaArgs.silenceDetectArgs(input: src.path), log: &lines)
            let silences = MediaArgs.parseSilence(lines, duration: duration)
            DispatchQueue.main.async { [weak self] in
                guard let self else { return }
                let kept = MediaArgs.trimSilence(TimeRange(start: self.edit.start, end: self.edit.end), silences: silences)
                self.change { $0.start = kept.start; $0.end = kept.end }
            }
        }
    }

    @objc private func aspectChanged(_ p: NSPopUpButton) {
        let a = CropMath.aspects[max(0, p.indexOfSelectedItem)]
        let box = PhotoEdit.centredCrop(a.id, width: Double(info.shownWidth), height: Double(info.shownHeight))
        change { e in
            e.aspect = a.id
            if let box { e.crop = box }
        }
    }

    @objc private func resetCrop() { change { $0.crop = nil; $0.aspect = "free" }; showTab(chrome?.selectedTab ?? 0) }

    @objc private func speedChanged(_ p: NSPopUpButton) {
        let f = Self.speeds[max(0, min(Self.speeds.count - 1, p.indexOfSelectedItem))]
        change { $0.speed = f }
    }

    @objc private func pitchChanged(_ b: NSButton) {
        let on = b.state == .on
        change { $0.keepPitch = on }
    }

    @objc private func volumeChanged(_ s: NSSlider) {
        // One undo step per drag of the slider.
        if !sliderInUse || NSApp.currentEvent?.type == .leftMouseDown { remember() }
        sliderInUse = NSApp.currentEvent?.type != .leftMouseUp
        edit.volume = (s.doubleValue / 5).rounded() * 5 / 100
        volumeLabel?.stringValue = volumeText()
        refresh()
    }

    @objc private func muteChanged(_ b: NSButton) {
        let muted = b.state == .on
        change { $0.volume = muted ? 0 : 1 }
        showTab(chrome?.selectedTab ?? 0)
    }

    private func save() {
        guard !edit.keptParts().isEmpty else { chrome?.setStatus("Nothing is left to keep"); NSSound.beep(); return }
        guard !edit.isIdentity else { chrome?.setStatus("Nothing has changed yet"); NSSound.beep(); return }
        let tab = tabs[max(0, min(chrome?.selectedTab ?? 0, tabs.count - 1))]
        var r = tab.recipe.flatMap { RecipeStore.find($0) } ?? recipe
        if r.steps.isEmpty { r = recipe }
        guard !r.steps.isEmpty else { return }
        r.steps[0].params["edit"] = edit
        r.steps[0].params["ask"] = false
        teardown()
        chrome?.finish()
        done(r, files)
    }
}

/// The video (an AVPlayerLayer) with the crop box drawn over it, or the file's name for sound.
final class PlayerView: NSView {
    var player: AVPlayer? {
        get { video.playerLayer.player }
        set { video.playerLayer.player = newValue }
    }
    var shownSize = CGSize.zero { didSet { overlay.needsDisplay = true } }
    var crop: CGRect? { didSet { overlay.needsDisplay = true } }
    var cropMode = false { didSet { overlay.needsDisplay = true } }
    var caption: String? { didSet { overlay.needsDisplay = true } }
    var aspect = 0.0
    var onCropBegin: (() -> Void)?
    var onCrop: ((CGRect) -> Void)?

    private let video = VideoLayerView()
    private let overlay = CropOverlayView()

    override init(frame: NSRect) {
        super.init(frame: frame)
        wantsLayer = true
        for v in [video, overlay] as [NSView] {
            v.translatesAutoresizingMaskIntoConstraints = false
            addSubview(v)
            NSLayoutConstraint.activate([v.topAnchor.constraint(equalTo: topAnchor), v.bottomAnchor.constraint(equalTo: bottomAnchor),
                                         v.leadingAnchor.constraint(equalTo: leadingAnchor), v.trailingAnchor.constraint(equalTo: trailingAnchor)])
        }
        overlay.owner = self
    }

    required init?(coder: NSCoder) { fatalError("not used") }

    /// Where the picture is, inside the view (AVPlayerLayer fits it the same way).
    var videoRect: CGRect {
        guard shownSize.width > 0, shownSize.height > 0 else { return .zero }
        return AVMakeRect(aspectRatio: shownSize, insideRect: bounds)
    }
}

private final class VideoLayerView: NSView {
    let playerLayer = AVPlayerLayer()

    override init(frame: NSRect) {
        super.init(frame: frame)
        playerLayer.videoGravity = .resizeAspect
        playerLayer.backgroundColor = NSColor.black.cgColor
        wantsLayer = true
    }

    required init?(coder: NSCoder) { fatalError("not used") }

    override func makeBackingLayer() -> CALayer { playerLayer }
}

private final class CropOverlayView: NSView {
    weak var owner: PlayerView?
    private var drag: CropDrag?
    private var changed = false

    override var isFlipped: Bool { true }

    override func hitTest(_ point: NSPoint) -> NSView? { owner?.cropMode == true ? super.hitTest(point) : nil }

    override func draw(_ dirtyRect: NSRect) {
        guard let owner else { return }
        if let caption = owner.caption {
            let attrs: [NSAttributedString.Key: Any] = [.font: NSFont.systemFont(ofSize: 18, weight: .medium), .foregroundColor: NSColor.white.withAlphaComponent(0.7)]
            let size = (caption as NSString).size(withAttributes: attrs)
            (caption as NSString).draw(at: CGPoint(x: bounds.midX - size.width / 2, y: bounds.midY - size.height / 2), withAttributes: attrs)
            return
        }
        let r = owner.videoRect
        guard r.width > 0 else { return }
        if let c = owner.crop { CropMath.drawOverlay(box: CropMath.viewRect(c, in: r), image: r, handles: owner.cropMode) }
        else if owner.cropMode { CropMath.drawOverlay(box: r, image: r, handles: true) }
    }

    private func pixel(_ p: CGPoint) -> CGPoint {
        guard let owner else { return .zero }
        let r = owner.videoRect
        guard r.width > 0, r.height > 0 else { return .zero }
        return CGPoint(x: (p.x - r.minX) / r.width * owner.shownSize.width, y: (p.y - r.minY) / r.height * owner.shownSize.height)
    }

    override func mouseDown(with event: NSEvent) {
        guard let owner, owner.cropMode, owner.videoRect.width > 0 else { return }
        let size = owner.shownSize
        let box = owner.crop.map { CropMath.toPixels($0, size) } ?? CGRect(origin: .zero, size: size)
        drag = CropDrag.begin(at: pixel(convert(event.locationInWindow, from: nil)), box: box, grip: 12 * size.width / owner.videoRect.width)
        changed = false
    }

    override func mouseDragged(with event: NSEvent) {
        guard let owner, let d = drag else { return }
        let size = owner.shownSize
        let r = d.update(to: pixel(convert(event.locationInWindow, from: nil)), aspect: owner.aspect, bounds: CGRect(origin: .zero, size: size))
        guard r.width >= 8, r.height >= 8 else { return }
        if !changed { changed = true; owner.onCropBegin?() }
        owner.onCrop?(CropMath.toUnit(r, size))
    }

    override func mouseUp(with event: NSEvent) { drag = nil }
}

/// The timeline: the whole file as a bar, the kept part lit between its two ends, the cuts in red, the bleeps in
/// orange, the selection and the playhead. Dragging an end moves it; dragging elsewhere selects; a click seeks.
final class TimelineView: NSView {
    var edit: MediaEdit? { didSet { needsDisplay = true } }
    var time = 0.0 { didSet { needsDisplay = true } }
    var selection: TimeRange? { didSet { needsDisplay = true } }
    var onSeek: ((Double) -> Void)?
    var onBegin: (() -> Void)?
    var onEdit: ((MediaEdit) -> Void)?

    private enum Drag { case start, end, select(Double) }
    private var drag: Drag?
    private var moved = false

    override var isFlipped: Bool { true }

    private var track: CGRect { bounds.insetBy(dx: 10, dy: 10) }
    private var duration: Double { max(edit?.duration ?? 0, 0.001) }

    private func x(_ t: Double) -> CGFloat { track.minX + CGFloat(t / duration) * track.width }
    private func t(_ x: CGFloat) -> Double { min(duration, max(0, Double((x - track.minX) / max(1, track.width)) * duration)) }

    override func draw(_ dirtyRect: NSRect) {
        guard let e = edit else { return }
        let bar = track
        NSColor.black.withAlphaComponent(0.35).setFill()
        NSBezierPath(roundedRect: bar, xRadius: 6, yRadius: 6).fill()
        func span(_ r: TimeRange, _ color: NSColor, inset: CGFloat = 0) {
            color.setFill()
            NSBezierPath(rect: CGRect(x: x(r.start), y: bar.minY + inset, width: max(1, x(r.end) - x(r.start)), height: bar.height - inset * 2)).fill()
        }
        span(TimeRange(start: e.start, end: e.end), NSColor.controlAccentColor.withAlphaComponent(0.45))
        for c in e.cuts { span(c, NSColor.systemRed.withAlphaComponent(0.7), inset: 6) }
        for b in e.bleeps { span(b, NSColor.systemOrange.withAlphaComponent(0.8), inset: 12) }
        if let s = selection { span(s, NSColor.white.withAlphaComponent(0.3)) }
        NSColor.controlAccentColor.setFill()
        for end in [e.start, e.end] { NSBezierPath(roundedRect: CGRect(x: x(end) - 3, y: bar.minY - 4, width: 6, height: bar.height + 8), xRadius: 2, yRadius: 2).fill() }
        NSColor.labelColor.setFill()
        NSBezierPath(rect: CGRect(x: x(time) - 1, y: bounds.minY + 2, width: 2, height: bounds.height - 4)).fill()
    }

    override func mouseDown(with event: NSEvent) {
        guard let e = edit else { return }
        let p = convert(event.locationInWindow, from: nil)
        moved = false
        if abs(p.x - x(e.start)) <= 6 { drag = .start }
        else if abs(p.x - x(e.end)) <= 6 { drag = .end }
        else { drag = .select(t(p.x)); onSeek?(t(p.x)) }
    }

    override func mouseDragged(with event: NSEvent) {
        guard var e = edit, let d = drag else { return }
        let at = t(convert(event.locationInWindow, from: nil).x)
        if !moved {
            if case .select = d {} else { onBegin?() }   // moving an end is one undo step
        }
        moved = true
        switch d {
        case .start:
            e.start = min(at, e.end - MediaEdit.minPart)
            onEdit?(e)
            onSeek?(e.start)
        case .end:
            e.end = max(at, e.start + MediaEdit.minPart)
            onEdit?(e)
            onSeek?(e.end)
        case .select(let from):
            selection = TimeRange(start: min(from, at), end: max(from, at))
            onSeek?(at)
        }
    }

    override func mouseUp(with event: NSEvent) {
        if case .select? = drag, !moved { selection = nil }
        drag = nil
    }
}
