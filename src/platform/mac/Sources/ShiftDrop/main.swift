import AppKit

// ShiftDrop for macOS: the menu bar app, the drag gesture and the wheel, and the command-line modes the tests use.
//   run:       open ShiftDrop.app   (see scripts/build-mac-app.sh)
//   snapshot:  ShiftDrop --snapshot out.png [ring] [hotSlot] [dark|light] [files]

/// What `view` draws, at 2x, as a PNG.
func writePNG(of view: NSView, to path: String) {
    let size = view.bounds.size, scale: CGFloat = 2
    guard let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: Int(size.width * scale), pixelsHigh: Int(size.height * scale), bitsPerSample: 8,
                                     samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0) else { return }
    rep.size = size
    view.cacheDisplay(in: view.bounds, to: rep)
    try? rep.representation(using: .png, properties: [:])?.write(to: URL(fileURLWithPath: path))
    print("wrote \(path)")
}

/// Opens a real window (Settings, a page of it as "settings-wheel", History, or the editor a recipe opens for
/// `files`; "pdf-edit:Redact" goes on to that item of its Edit page menu) and writes what it shows.
/// Video frames are drawn by the window server, so a player's picture stays empty.
func writeWindowSnapshot(path: String, what: String, files: [URL]) -> Bool {
    _ = NSApplication.shared
    let history = HistoryWindowController(history: HistoryStore())
    var parts = what.components(separatedBy: ":")
    func menu(in view: NSView) -> NSPopUpButton? { (view as? NSPopUpButton) ?? view.subviews.lazy.compactMap { menu(in: $0) }.first }
    switch what {
    case let page where page.hasPrefix("settings"):
        SettingsWindowController.shared.show(SettingsPage.allCases.first { page.hasSuffix($0.title.lowercased()) })
    case "history": history.show()
    default:
        guard let recipe = WheelContents.recipes.first(where: { $0.id == parts[0] }), let first = recipe.steps.first else { return false }
        if Editors.wantsInput(recipe) { Editors.open(recipe, files: files) { _, _ in } } else { Actions.editor(for: first.action)?(recipe, files) { _ in } }
    }
    let end = Date(timeIntervalSinceNow: 10)
    var seen: Date?
    while Date() < end {
        RunLoop.current.run(mode: .default, before: Date(timeIntervalSinceNow: 0.05))
        guard let window = NSApp.windows.first(where: { $0.isVisible && $0.styleMask.contains(.titled) }), let view = window.contentView else { continue }
        if seen == nil { seen = Date() }
        guard Date().timeIntervalSince(seen!) > 1.5 else { continue }   // thumbnails and layout settle
        if parts.count > 1, let popup = menu(in: view), let i = popup.itemTitles.firstIndex(where: { $0.hasPrefix(parts[1]) }) {
            popup.menu?.performActionForItem(at: i)
            parts.removeLast()
            seen = nil
            continue
        }
        writePNG(of: window.attachedSheet?.contentView ?? view, to: path)
        return true
    }
    print("no window opened for \(what)")
    return false
}

func writeSnapshot(path: String, ring: Int, hot: Int, dark: Bool, files: Int) {
    _ = NSApplication.shared
    let side = WheelMetrics.windowSide(for: 1.15)
    let view = WheelView(frame: NSRect(x: 0, y: 0, width: side, height: side))
    view.backdrop = dark ? rgb(0x2C3140) : rgb(0xC9CED8)
    view.scale = 1.15
    let fileURLs = (0..<files).map { URL(fileURLWithPath: "/tmp/f\($0).png") }
    let realRings = WheelContents.rings(for: fileURLs)
    if !realRings.isEmpty { view.rings = realRings }
    view.snapshotState(ring: ring, hotSlot: hot, dark: dark, filesCount: files)
    writePNG(of: view, to: path)
}

func writeIslandSnapshot(path: String, kind: String, dark: Bool) {
    _ = NSApplication.shared
    let size = NSSize(width: IslandMetrics.maxWidth + 2 * IslandMetrics.pad, height: IslandMetrics.maxHeight + 2 * IslandMetrics.pad)
    final class Back: NSView { var color = NSColor.gray; override func draw(_ r: NSRect) { color.setFill(); bounds.fill() } }
    let back = Back(frame: NSRect(origin: .zero, size: size)); back.color = dark ? rgb(0x2C3140) : rgb(0xC9CED8)
    back.appearance = NSAppearance(named: dark ? .darkAqua : .aqua)
    let view = IslandView(frame: back.bounds)
    back.addSubview(view)
    view.debugShow(kind)
    writePNG(of: back, to: path)
}

func writeCardSnapshot(path: String, recipeId: String, file: String, dark: Bool) {
    _ = NSApplication.shared
    let url = URL(fileURLWithPath: file)
    guard let recipe = WheelContents.recipes.first(where: { $0.id == recipeId }) else {
        print("recipe \(recipeId) not found")
        exit(1)
    }
    let card = PreviewCardView()
    card.forceDark = dark
    var predFinished: Prediction?
    Predictor.shared.request(token: 1, files: [url], slice: WheelSlice(id: recipe.id, label: recipe.label), recipe: recipe) { pred in
        if pred.isFinal { predFinished = pred }
    }
    let start = Date()
    while predFinished == nil && Date().timeIntervalSince(start) < 2.0 {
        RunLoop.current.run(mode: .default, before: Date(timeIntervalSinceNow: 0.05))
    }
    guard let prediction = predFinished else {
        print("prediction timed out")
        exit(1)
    }
    card.prediction = prediction
    let size = card.windowSize
    card.frame = NSRect(origin: .zero, size: size)
    writePNG(of: card, to: path)
}

func writeShelfSnapshot(path: String, dark: Bool, hoverBtn: String? = nil) {
    _ = NSApplication.shared
    let view = FloatShelfView(frame: NSRect(x: 0, y: 0, width: 280, height: 200))
    view.appearance = NSAppearance(named: dark ? .darkAqua : .aqua)
    view.updateLayout()
    if let btn = hoverBtn {
        view.hoveredRowIndex = 0
        view.hoveredButton = btn
    }
    let size = view.frame.size
    writePNG(of: view, to: path)
}

let args = CommandLine.arguments
// ShiftDrop --snapshot-window out.png <settings|history|recipe-id> [file]...
if let i = args.firstIndex(of: "--snapshot-window"), i + 2 < args.count {
    exit(writeWindowSnapshot(path: args[i + 1], what: args[i + 2], files: args[(i + 3)...].map { URL(fileURLWithPath: $0) }) ? 0 : 1)
}
if let i = args.firstIndex(of: "--snapshot-shelf"), i + 1 < args.count {
    let dark = (args.count > i + 2 ? args[i + 2] : "dark") != "light"
    let hover = (args.count > i + 3 && !args[i + 3].isEmpty) ? args[i + 3] : nil
    writeShelfSnapshot(path: args[i + 1], dark: dark, hoverBtn: hover)
    exit(0)
}
if let i = args.firstIndex(of: "--snapshot-card"), i + 2 < args.count {
    let outPath = args[i + 1]
    let recipeId = args[i + 2]
    let sampleFile = (args.count > i + 3 && !args[i + 3].hasPrefix("--") && args[i + 3] != "dark" && args[i + 3] != "light") ? args[i + 3] : "/tmp/sample_predict.png"
    let dark = !args.contains("light")
    writeCardSnapshot(path: outPath, recipeId: recipeId, file: sampleFile, dark: dark)
    exit(0)
}
if let i = args.firstIndex(of: "--snapshot-island"), i + 2 < args.count {
    writeIslandSnapshot(path: args[i + 1], kind: args[i + 2], dark: (args.count > i + 3 ? args[i + 3] : "dark") != "light")
    exit(0)
}
if let i = args.firstIndex(of: "--snapshot"), i + 1 < args.count {
    let a = Array(args[(i + 2)...])
    writeSnapshot(path: args[i + 1], ring: Int(a.first ?? "0") ?? 0, hot: a.count > 1 ? (Int(a[1]) ?? -2) : -2,
                  dark: (a.count > 2 ? a[2] : "dark") != "light", files: a.count > 3 ? (Int(a[3]) ?? 3) : 3)
    exit(0)
}

// ShiftDrop --rings <file>...   prints the wheel sections and slices offered for these files
if let i = args.firstIndex(of: "--rings"), i + 1 < args.count {
    let files = args[(i + 1)...].map { URL(fileURLWithPath: $0) }
    for ring in WheelContents.rings(for: files) {
        print("[\(ring.title)] " + ring.slices.map { ($0.enabled ? "" : "(") + $0.label + ($0.enabled ? "" : ")") }.joined(separator: " "))
    }
    exit(0)
}

// ShiftDrop --run <recipe-id> <file>...   runs a recipe headlessly (for tests), through the same runner as the app
if let i = args.firstIndex(of: "--run"), i + 2 < args.count {
    _ = NSApplication.shared
    let id = args[i + 1]
    guard let recipe = WheelContents.recipes.first(where: { $0.id == id }) else { print("no recipe \(id)"); exit(2) }
    let files = args[(i + 2)...].map { URL(fileURLWithPath: $0) }
    var finished: JobResult?
    JobRunner().run(recipe: recipe, files: files, progress: { _ in }, done: { finished = $0 })
    while finished == nil { RunLoop.current.run(mode: .default, before: Date(timeIntervalSinceNow: 0.05)) }
    let r = finished!
    print("\(r.outcome == .success ? "OK" : (r.outcome == .partial ? "PARTIAL" : "FAIL")) \(r.title)\(r.subtitle.isEmpty ? "" : " | " + r.subtitle)")
    for o in r.outputs { print("  -> \(o.lastPathComponent)") }
    exit(r.outcome == .failure ? 1 : 0)
}

final class WheelController {
    let panel: NSPanel
    let view: WheelView
    private(set) var visible = false
    var logLine: (String) -> Void = { print($0) }

    init() {
        let side = WheelMetrics.windowSide(for: 1.5)
        view = WheelView(frame: NSRect(x: 0, y: 0, width: side, height: side))
        panel = NSPanel(contentRect: view.frame, styleMask: [.borderless, .nonactivatingPanel], backing: .buffered, defer: false)
        // Glass style: a blur under the wheel, masked to its plate (the wheel sizes it as it opens).
        let container = NSView(frame: view.frame)
        let blur = NSVisualEffectView(frame: .zero)
        blur.material = .hudWindow
        blur.blendingMode = .behindWindow
        blur.state = .active
        blur.maskImage = .circleMask
        blur.isHidden = true
        container.addSubview(blur)
        container.addSubview(view)
        view.glass = blur
        panel.contentView = container
        panel.acceptsMouseMovedEvents = true   // click mode highlights under the pointer
        panel.isOpaque = false
        panel.backgroundColor = .clear
        panel.hasShadow = false                       // the wheel draws its own shadow
        panel.level = .screenSaver
        panel.isFloatingPanel = true
        panel.hidesOnDeactivate = false
        panel.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .stationary]
        view.onFinished = { [weak self] in self?.hide() }
    }

    func show(at p: NSPoint) {
        let screen = NSScreen.screens.first(where: { NSMouseInRect(p, $0.frame, false) }) ?? NSScreen.main
        view.scale = Prefs.wheelScale(on: screen)   // Settings › Size: Auto follows this screen
        let side = WheelMetrics.windowSide(for: view.scale)
        var origin = NSPoint(x: p.x - side / 2, y: p.y - side / 2)
        if let screen {
            // Keep the tiles (not the shadow margin) inside the visible area.
            let room = (WheelMetrics.margin + 8) * view.scale
            let f = screen.visibleFrame
            origin.x = min(max(origin.x, f.minX - room), f.maxX - side + room)
            origin.y = min(max(origin.y, f.minY - room), f.maxY - side + room)
        }
        view.reset()
        panel.setFrame(NSRect(origin: origin, size: NSSize(width: side, height: side)), display: false)
        view.frame = NSRect(origin: .zero, size: NSSize(width: side, height: side))
        panel.orderFrontRegardless()
        visible = true
    }

    func hide() {
        guard visible else { return }
        visible = false
        panel.orderOut(nil)
        view.reset()
        onHidden?()
    }
    var onHidden: (() -> Void)?

    var centerPoint: NSPoint {
        NSPoint(x: panel.frame.midX, y: panel.frame.midY)
    }
    var outerRadius: CGFloat {
        (view.currentOuterRadius + 8) * view.scale
    }
}

final class AppDelegate: NSObject, NSApplicationDelegate {
    let controller = WheelController()
    let island = IslandController()
    let previewCard = PreviewCardController()
    let gesture = Gesture()
    let runner = JobRunner()
    let history = HistoryStore()
    var status: NSStatusItem!
    var statusMenu: StatusMenu!
    lazy var historyWindow = HistoryWindowController(history: history)
    let finderShortcut = GlobalShortcut.finderSelection

    func currentScreen() -> NSScreen? {
        let p = NSEvent.mouseLocation
        return NSScreen.screens.first { NSMouseInRect(p, $0.frame, false) } ?? NSScreen.main
    }

    func applicationWillTerminate(_ n: Notification) { FfmpegEngine.shared.terminateAll() }

    func applicationDidFinishLaunching(_ n: Notification) {
        setvbuf(stdout, nil, _IONBF, 0)
        status = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
        status.button?.image = NSImage(systemSymbolName: "circle.hexagongrid", accessibilityDescription: "ShiftDrop")
        statusMenu = StatusMenu(app: self)
        status.menu = statusMenu.menu
        FloatShelf.shared.onVisibilityChanged = { shown in
            if Prefs.shelfShown != shown { Prefs.shelfShown = shown }   // Show Float shelf is remembered
        }
        if Prefs.shelfShown { FloatShelf.shared.show() }
        Prefs.theme.apply()
        LoginItem.turnOnOnce()   // Start at login is on by default
        finderShortcut.onPress = { [weak self] in self?.openWheelOnFinderSelection() }
        syncPrefs()
        NotificationCenter.default.addObserver(forName: Prefs.didChange, object: nil, queue: .main) { [weak self] _ in self?.syncPrefs() }

        // The wheel: content comes from the dragged files; the top panel follows it.
        controller.view.contentProvider = { files in WheelContents.rings(for: files) }
        controller.view.onHighlightChanged = { [weak self] files, slice, recipe in
            guard let self = self else { return }
            self.previewCard.update(files: files, slice: slice, recipe: recipe,
                                    wheelCenter: self.controller.centerPoint,
                                    wheelRadius: self.controller.outerRadius,
                                    screen: self.currentScreen())
        }
        controller.view.onShown = { [weak self] rings, index in self?.island.showSwitcher(rings: rings, index: index, screen: self?.currentScreen()) }
        controller.view.onRingChanged = { [weak self] i in self?.island.setRing(i) }
        controller.view.onDrop = { [weak self] files, slice, _ in
            self?.previewCard.hideNow()
            DispatchQueue.main.async { self?.run(slice: slice, files: files) }   // after the drag session has ended
        }
        controller.onHidden = { [weak self] in
            self?.endClickMode()
            self?.gesture.markHidden()
            self?.island.hideSwitcher()
            self?.previewCard.hideNow()
        }
        gesture.onShow = { [weak self] p in self?.controller.show(at: p) }
        gesture.onMouseUp = { [weak self] in   // a drop is delivered after the button goes up: give it time
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.7) { self?.controller.hide() }
        }
        gesture.onScroll = { [weak self] step in
            guard let v = self?.controller.view else { return }
            v.setRing(v.ringIndex + step)
        }
        gesture.onSelectRing = { [weak self] ring in
            guard let v = self?.controller.view, ring < v.rings.count else { return }
            v.setRing(ring)
        }
        gesture.onCancel = { [weak self] in
            guard self?.controller.visible == true else { return }
            self?.controller.hide()
            self?.previewCard.hideNow()
        }
        gesture.isWheelShown = { [weak self] in self?.controller.visible ?? false }

        let listen = CGPreflightListenEventAccess()
        print("Input Monitoring: \(listen)")
        if !listen { CGRequestListenEventAccess() }
        let watching = gesture.start()
        if !watching { print("event tap failed") }
        statusMenu.setWatching(watching)
    }

    /// Follows what the Settings window or the menu changed.
    func syncPrefs() {
        if Prefs.finderShortcut { finderShortcut.register() } else { finderShortcut.unregister() }
    }

    // MARK: Running a slice

    private func run(slice: WheelSlice, files: [URL]) {
        guard let recipe = WheelContents.recipes.first(where: { $0.id == slice.id }) else { return }
        // The editors (Crop, Edit, Trim...) and the tools that ask something first run once they are answered.
        if Editors.wantsInput(recipe) {
            Editors.open(recipe, files: files) { [weak self] chosen, files in self?.start(chosen, files: files) }
            return
        }
        start(recipe, files: files)
    }

    private func start(_ recipe: Recipe, files: [URL]) {
        guard let first = recipe.steps.first else { return }
        let screen = currentScreen()
        if let openEditor = Actions.editor(for: first.action) {   // a window first (Pages, Edit, Merge): its Save finishes the run
            openEditor(recipe, files) { [weak self] result in self?.finish(result, recipe: recipe, screen: screen) }
            return
        }
        if first.action.hasPrefix("file.") {
            let result = FileActions.run(first, recipe: recipe, files: files)
            finish(result, recipe: recipe, screen: screen)
            return
        }
        let n = files.count
        island.showProgress(title: "\(recipe.suffix == "converted" ? "Converting" : (recipe.suffix == "compressed" || recipe.suffix == "reduced" ? "Compressing" : "Working on")) \(JobRunner.plural(n, "file"))\u{2026}", total: n,
                            onCancel: { [weak self] in self?.runner.cancel() }, screen: screen)
        runner.run(recipe: recipe, files: files,
                         progress: { [weak self] done in self?.island.setProgress(done) },
                         done: { [weak self] result in self?.finish(result, recipe: recipe, screen: screen) })
    }

    private func finish(_ result: JobResult, recipe: Recipe, screen: NSScreen?) {
        history.record(recipe, result)   // what Undo can take back, if anything
        historyWindow.reloadIfShown()
        let outs = result.outputs
        var actions = IslandView.Actions()
        if !outs.isEmpty {
            actions.open = { outs.forEach { NSWorkspace.shared.open($0) } }
            actions.reveal = { NSWorkspace.shared.activateFileViewerSelecting(outs) }
            actions.copy = { NSPasteboard.general.clearContents(); NSPasteboard.general.writeObjects(outs as [NSURL]) }
            actions.float = { FloatShelf.shared.add(outs); FloatShelf.shared.show() }
        }
        island.showResult(result, actions: actions, screen: screen)
        if result.outcome == .failure { Sounds.error() }
        else if !outs.isEmpty { Sounds.success() }   // something was saved
        print("RESULT \(result.title) \(outs.map(\.path))")
    }

    // MARK: Menu commands (StatusMenu)

    @objc func undoLast() {
        guard let e = history.lastUndoable else { return }
        showMessage(history.undo(e.id))
        historyWindow.reloadIfShown()
    }

    /// A short line in the top panel ("Undone: ...", "Not undone: ...").
    func showMessage(_ message: String) {
        island.showResult(JobResult(outcome: message.hasPrefix("Undone") ? .success : .failure, title: message, subtitle: "", outputs: []),
                          actions: IslandView.Actions(), screen: currentScreen())
    }

    @objc func openRecipes() {
        try? FileManager.default.createDirectory(at: RecipeStore.userFolder, withIntermediateDirectories: true)
        NSWorkspace.shared.open(RecipeStore.userFolder)
    }

    @objc func openSettings() {
        SettingsWindowController.shared.show()
    }

    @objc func openHistory() {
        historyWindow.show()
    }
}

let app = NSApplication.shared
app.setActivationPolicy(.accessory)
let delegate = AppDelegate()
app.delegate = delegate
app.run()
