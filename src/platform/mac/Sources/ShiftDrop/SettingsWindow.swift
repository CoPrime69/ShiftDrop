import AppKit

// The Settings window: the pages, cards and wording of the Windows one (src/SettingsPages.cpp, SettingsWindow.cpp),
// with what applies on the Mac. Navigation on the left, a page of cards on the right. Every change applies at once
// (Prefs), and the window follows changes made from the menu bar menu (Prefs.didChange).

enum SettingsPage: Int, CaseIterable {
    case general, appearance, wheel, output, advanced, about

    var title: String {
        switch self {
        case .general: return "General"
        case .appearance: return "Appearance"
        case .wheel: return "Wheel"
        case .output: return "Output"
        case .advanced: return "Advanced"
        case .about: return "About"
        }
    }

    var symbol: String {
        switch self {
        case .general: return "gearshape"
        case .appearance: return "paintpalette"
        case .wheel: return "circle.hexagongrid"
        case .output: return "doc"
        case .advanced: return "slider.horizontal.3"
        case .about: return "info.circle"
        }
    }
}

private extension NSView {
    var isDark: Bool { effectiveAppearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua }

    /// Draws again with the current accent (the palette's colours are resolved when drawn).
    func redrawAll() {
        needsDisplay = true
        subviews.forEach { $0.redrawAll() }
    }
}

/// A card of the page: the palette's tile colour, rounded.
private final class CardView: NSView {
    override func draw(_ dirtyRect: NSRect) {
        let path = NSBezierPath(roundedRect: bounds.insetBy(dx: 0.5, dy: 0.5), xRadius: 8, yRadius: 8)
        Palette.dynamic { $0.tile }.setFill()
        path.fill()
        Palette.dynamic { $0.tileLine }.setStroke()
        path.lineWidth = 1
        path.stroke()
    }
}

/// A page in the navigation column; the chosen one in the accent colour.
private final class NavItem: NSView {
    var onPick: (() -> Void)?
    var selected = false { didSet { restyle() } }
    private let icon: NSImageView
    private let label: NSTextField

    init(title: String, symbol: String) {
        icon = NSImageView(image: NSImage(systemSymbolName: symbol, accessibilityDescription: nil) ?? NSImage())
        label = NSTextField(labelWithString: title)
        super.init(frame: .zero)
        label.font = .systemFont(ofSize: 13, weight: .medium)
        let row = NSStackView(views: [icon, label])
        row.spacing = 10
        row.translatesAutoresizingMaskIntoConstraints = false
        addSubview(row)
        NSLayoutConstraint.activate([
            row.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 12),
            row.centerYAnchor.constraint(equalTo: centerYAnchor),
            heightAnchor.constraint(equalToConstant: 34),
            icon.widthAnchor.constraint(equalToConstant: 18),
        ])
        setAccessibilityElement(true)
        setAccessibilityRole(.button)
        setAccessibilityLabel(title)
        restyle()
    }
    required init?(coder: NSCoder) { fatalError() }

    private func restyle() {
        let colour = selected ? NSColor.white : Palette.dynamic { $0.text }
        label.textColor = colour
        icon.contentTintColor = colour
        needsDisplay = true
    }

    override func draw(_ dirtyRect: NSRect) {
        guard selected else { return }
        Palette.dynamic { $0.accent }.setFill()
        NSBezierPath(roundedRect: bounds, xRadius: 7, yRadius: 7).fill()
    }

    override func mouseDown(with event: NSEvent) { onPick?() }
    override func accessibilityPerformPress() -> Bool { onPick?(); return true }
}

/// An accent preset: a dot in its colour, ringed when chosen.
private final class SwatchView: NSView {
    let id: String
    var onPick: (() -> Void)?
    var selected = false { didSet { needsDisplay = true; setAccessibilityValue(selected) } }

    init(id: String) {
        self.id = id
        super.init(frame: .zero)
        toolTip = Accent.name(id)
        setAccessibilityElement(true)
        setAccessibilityRole(.radioButton)
        setAccessibilityLabel(Accent.name(id))
        NSLayoutConstraint.activate([widthAnchor.constraint(equalToConstant: 36), heightAnchor.constraint(equalToConstant: 36)])
    }
    required init?(coder: NSCoder) { fatalError() }

    override func draw(_ dirtyRect: NSRect) {
        guard let v = Accent.presets.first(where: { $0.id == id })?.v else { return }
        rgb(isDark ? v.dark : v.light).setFill()
        NSBezierPath(ovalIn: bounds.insetBy(dx: 6, dy: 6)).fill()
        if selected {
            let ring = NSBezierPath(ovalIn: bounds.insetBy(dx: 1.5, dy: 1.5))
            ring.lineWidth = 2
            Palette.dynamic { $0.text }.setStroke()
            ring.stroke()
        }
    }

    override func mouseDown(with event: NSEvent) { onPick?() }
    override func accessibilityPerformPress() -> Bool { onPick?(); return true }
}

/// Target-action for a closure.
private final class ControlAction: NSObject {
    let run: (NSControl) -> Void
    init(_ run: @escaping (NSControl) -> Void) { self.run = run }
    @objc func fire(_ sender: NSControl) { run(sender) }
}

final class FlippedView: NSView {
    override var isFlipped: Bool { true }
}

final class SettingsWindowController: NSObject, NSWindowDelegate {
    static let shared = SettingsWindowController()

    private var window: NSWindow?
    private var page = SettingsPage.general
    private var nav: [NavItem] = []
    private let heading = NSTextField(labelWithString: "")
    private let pageStack = NSStackView()
    private let scroll = NSScrollView()
    private var actions: [ControlAction] = []
    private var syncs: [() -> Void] = []

    func show(_ wanted: SettingsPage? = nil) {
        if window == nil { build() }
        select(wanted ?? page)
        NSApp.activate(ignoringOtherApps: true)
        window?.makeKeyAndOrderFront(nil)
    }

    // MARK: Window

    private func build() {
        let w = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 900, height: 640),
                         styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
        w.title = "ShiftDrop Settings"
        w.isReleasedWhenClosed = false
        w.minSize = NSSize(width: 640, height: 440)
        w.backgroundColor = Palette.dynamic { $0.disc }
        w.delegate = self
        w.center()
        guard let content = w.contentView else { return }

        // Navigation: the app's name and version, then the pages.
        let appName = NSTextField(labelWithString: "ShiftDrop")
        appName.font = .systemFont(ofSize: 17, weight: .semibold)
        appName.textColor = Palette.dynamic { $0.text }
        let version = NSTextField(labelWithString: "Version \(Self.version)")
        version.font = .systemFont(ofSize: 11)
        version.textColor = Palette.dynamic { $0.subtleText }
        let navStack = NSStackView()
        navStack.orientation = .vertical
        navStack.alignment = .leading
        navStack.spacing = 4
        navStack.addArrangedSubview(appName)
        navStack.addArrangedSubview(version)
        navStack.setCustomSpacing(18, after: version)
        for p in SettingsPage.allCases {
            let item = NavItem(title: p.title, symbol: p.symbol)
            item.onPick = { [weak self] in self?.select(p) }
            navStack.addArrangedSubview(item)
            item.widthAnchor.constraint(equalTo: navStack.widthAnchor).isActive = true
            nav.append(item)
        }

        heading.font = .systemFont(ofSize: 24, weight: .semibold)
        heading.textColor = Palette.dynamic { $0.text }

        pageStack.orientation = .vertical
        pageStack.alignment = .leading
        pageStack.spacing = 6
        let doc = FlippedView()
        doc.translatesAutoresizingMaskIntoConstraints = false
        pageStack.translatesAutoresizingMaskIntoConstraints = false
        doc.addSubview(pageStack)
        scroll.documentView = doc
        scroll.hasVerticalScroller = true
        scroll.drawsBackground = false
        scroll.borderType = .noBorder

        for v in [navStack, heading, scroll] as [NSView] {
            v.translatesAutoresizingMaskIntoConstraints = false
            content.addSubview(v)
        }
        NSLayoutConstraint.activate([
            navStack.topAnchor.constraint(equalTo: content.topAnchor, constant: 20),
            navStack.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 14),
            navStack.widthAnchor.constraint(equalToConstant: 200),
            heading.topAnchor.constraint(equalTo: content.topAnchor, constant: 18),
            heading.leadingAnchor.constraint(equalTo: navStack.trailingAnchor, constant: 28),
            scroll.topAnchor.constraint(equalTo: heading.bottomAnchor, constant: 14),
            scroll.leadingAnchor.constraint(equalTo: heading.leadingAnchor),
            scroll.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -20),
            scroll.bottomAnchor.constraint(equalTo: content.bottomAnchor),
            doc.topAnchor.constraint(equalTo: scroll.contentView.topAnchor),
            doc.leadingAnchor.constraint(equalTo: scroll.contentView.leadingAnchor),
            doc.trailingAnchor.constraint(equalTo: scroll.contentView.trailingAnchor),
            pageStack.topAnchor.constraint(equalTo: doc.topAnchor),
            pageStack.leadingAnchor.constraint(equalTo: doc.leadingAnchor),
            pageStack.trailingAnchor.constraint(equalTo: doc.trailingAnchor),
            pageStack.bottomAnchor.constraint(equalTo: doc.bottomAnchor, constant: -20),
        ])
        window = w
        NotificationCenter.default.addObserver(self, selector: #selector(prefsChanged), name: Prefs.didChange, object: nil)
    }

    static var version: String {
        let info = Bundle.main.infoDictionary
        return (info?["CFBundleShortVersionString"] as? String) ?? (info?["CFBundleVersion"] as? String) ?? "dev"
    }

    @objc private func prefsChanged() {
        guard window?.isVisible == true else { return }
        syncs.forEach { $0() }
        window?.contentView?.redrawAll()
    }

    private func select(_ p: SettingsPage) {
        page = p
        for (i, item) in nav.enumerated() { item.selected = i == p.rawValue }
        heading.stringValue = p.title
        pageStack.arrangedSubviews.forEach { $0.removeFromSuperview() }
        actions = []
        syncs = []
        switch p {
        case .general: buildGeneral()
        case .appearance: buildAppearance()
        case .wheel: buildWheel()
        case .output: buildOutput()
        case .advanced: buildAdvanced()
        case .about: buildAbout()
        }
        syncs.forEach { $0() }
        scroll.contentView.scroll(to: .zero)
        scroll.reflectScrolledClipView(scroll.contentView)
    }

    // MARK: Building blocks

    private func bind(_ control: NSControl, _ run: @escaping (NSControl) -> Void) {
        let action = ControlAction(run)
        actions.append(action)
        control.target = action
        control.action = #selector(ControlAction.fire(_:))
    }

    private func label(_ text: String, size: CGFloat = 13, weight: NSFont.Weight = .regular, dim: Bool = false) -> NSTextField {
        let l = NSTextField(wrappingLabelWithString: text)
        l.font = .systemFont(ofSize: size, weight: weight)
        l.textColor = dim ? Palette.dynamic { $0.subtleText } : Palette.dynamic { $0.text }
        l.isSelectable = false
        l.preferredMaxLayoutWidth = 420
        l.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        return l
    }

    /// A card: icon, title and the line under it, its control on the right, and anything more below.
    @discardableResult
    private func card(_ title: String, _ detail: String?, icon: String?, control: NSView? = nil, below: [NSView] = []) -> NSView {
        let card = CardView()
        var lines: [NSView] = [label(title, weight: .medium)]
        if let detail { lines.append(label(detail, size: 11.5, dim: true)) }
        let texts = NSStackView(views: lines)
        texts.orientation = .vertical
        texts.alignment = .leading
        texts.spacing = 2
        texts.setHuggingPriority(.init(1), for: .horizontal)   // the text takes the room, the control sits at the right
        var headerViews: [NSView] = []
        if let icon, let image = NSImage(systemSymbolName: icon, accessibilityDescription: nil) {
            let iv = NSImageView(image: image)
            iv.contentTintColor = Palette.dynamic { $0.text }
            iv.widthAnchor.constraint(equalToConstant: 22).isActive = true
            headerViews.append(iv)
        }
        headerViews.append(texts)
        if let control {
            control.setContentHuggingPriority(.required, for: .horizontal)
            control.setContentCompressionResistancePriority(.required, for: .horizontal)
            headerViews.append(control)
        }
        let header = NSStackView(views: headerViews)
        header.orientation = .horizontal
        header.alignment = .centerY
        header.distribution = .fill
        header.spacing = 14
        let body = NSStackView(views: [header as NSView] + below)
        body.orientation = .vertical
        body.alignment = .leading
        body.spacing = 12
        body.translatesAutoresizingMaskIntoConstraints = false
        card.addSubview(body)
        pageStack.addArrangedSubview(card)
        NSLayoutConstraint.activate([
            card.widthAnchor.constraint(equalTo: pageStack.widthAnchor),
            body.topAnchor.constraint(equalTo: card.topAnchor, constant: 14),
            body.bottomAnchor.constraint(equalTo: card.bottomAnchor, constant: -14),
            body.leadingAnchor.constraint(equalTo: card.leadingAnchor, constant: 16),
            body.trailingAnchor.constraint(equalTo: card.trailingAnchor, constant: -16),
            header.widthAnchor.constraint(equalTo: body.widthAnchor),
            header.heightAnchor.constraint(greaterThanOrEqualToConstant: 40),
        ])
        return card
    }

    private func toggle(_ read: @escaping () -> Bool, _ write: @escaping (Bool) -> Void) -> NSSwitch {
        let s = NSSwitch()
        bind(s) { write(($0 as? NSSwitch)?.state == .on) }
        syncs.append { s.state = read() ? .on : .off }
        return s
    }

    private func segments(_ labels: [String], _ read: @escaping () -> Int, _ write: @escaping (Int) -> Void) -> NSSegmentedControl {
        let s = NSSegmentedControl(labels: labels, trackingMode: .selectOne, target: nil, action: nil)
        bind(s) { write(($0 as? NSSegmentedControl)?.selectedSegment ?? 0) }
        syncs.append { s.selectedSegment = read() }
        return s
    }

    private func button(_ title: String, symbol: String? = nil, _ run: @escaping () -> Void) -> NSButton {
        let b = NSButton(title: title, target: nil, action: nil)
        if let symbol {
            b.image = NSImage(systemSymbolName: symbol, accessibilityDescription: nil)
            b.imagePosition = .imageLeading
        }
        bind(b) { _ in run() }
        return b
    }

    // MARK: Pages

    private func buildGeneral() {
        card("Start at login", "Open ShiftDrop in the menu bar when you log in", icon: "power",
             control: toggle({ LoginItem.isOn }, { _ = LoginItem.set($0) }))

        let languages = NSPopUpButton(frame: .zero, pullsDown: false)
        let ids = [""] + OCR.languages
        for id in ids {
            languages.addItem(withTitle: OCR.languageName(id))
            languages.lastItem?.representedObject = id
        }
        bind(languages) { c in Prefs.ocrLanguage = ((c as? NSPopUpButton)?.selectedItem?.representedObject as? String) ?? "" }
        syncs.append { languages.selectItem(at: max(0, ids.firstIndex(of: Prefs.ocrLanguage) ?? 0)) }
        card("Text recognition language", "Used by Copy text from images", icon: "textformat", control: languages)

        card("Show Float shelf", "Keep the shelf docked to the screen edge", icon: "pin",
             control: toggle({ FloatShelf.shared.isVisible }, { $0 ? FloatShelf.shared.show() : FloatShelf.shared.hide() }))
        card("Wheel on Finder\u{2019}s selection", "Select files in Finder and press \(GlobalShortcut.finderSelectionLabel) to open the wheel on them",
             icon: "keyboard", control: toggle({ Prefs.finderShortcut }, { Prefs.finderShortcut = $0 }))
        card("Sounds", "A soft tick as you move over the wheel, a chime when a file is saved", icon: "speaker.wave.2",
             control: toggle({ Prefs.sounds }, { on in
                 Prefs.sounds = on
                 if on { Sounds.section() }
             }))
    }

    private func buildAppearance() {
        card("Theme", "Light, dark, or follow macOS", icon: "circle.lefthalf.filled",
             control: segments(ThemeChoice.allCases.map(\.title), { ThemeChoice.allCases.firstIndex(of: Prefs.theme) ?? 0 },
                               { Prefs.theme = ThemeChoice.allCases[$0] }))
        card("Style", "Glass blurs the desktop behind the wheel", icon: "square.on.circle",
             control: segments(WheelStyle.allCases.map(\.title), { WheelStyle.allCases.firstIndex(of: Prefs.style) ?? 0 },
                               { Prefs.style = WheelStyle.allCases[$0] }))

        // Size: Auto or a preset, and the slider for any percent between.
        let sizes = segments(["Auto"] + WheelSizing.presets.map { $0.title }, { WheelSizing.menuIndex(Prefs.wheelSize) ?? -1 }, { i in
            Prefs.wheelSize = i == 0 ? .auto : .percent(WheelSizing.presets[i - 1].percent)
        })
        let slider = NSSlider(value: 100, minValue: Double(WheelSizing.minPercent), maxValue: Double(WheelSizing.maxPercent), target: nil, action: nil)
        slider.isContinuous = true
        slider.setAccessibilityLabel("Size")
        let value = label("", weight: .medium)
        let low = label("\(WheelSizing.minPercent)%", size: 11, dim: true), high = label("\(WheelSizing.maxPercent)%", size: 11, dim: true)
        bind(slider) { c in
            let step = WheelSizing.stepPercent
            let p = Int((c.doubleValue / Double(step)).rounded()) * step
            if Prefs.wheelSize != .percent(p) { Prefs.wheelSize = .percent(p) }
        }
        syncs.append {
            let size = Prefs.wheelSize
            let percent: Int
            switch size {
            case .auto: percent = Int((Prefs.wheelScale(on: nil) * 100).rounded())
            case .percent(let p): percent = WheelSizing.clamp(p)
            }
            if abs(slider.doubleValue - Double(percent)) >= Double(WheelSizing.stepPercent) / 2 { slider.doubleValue = Double(percent) }
            value.stringValue = size == .auto ? "Auto (\(percent)%)" : "\(percent)%"
        }
        let sliderRow = NSStackView(views: [low, slider, high, value])
        sliderRow.spacing = 8
        slider.widthAnchor.constraint(equalToConstant: 300).isActive = true
        card("Size", "How big the wheel opens; Auto fits the screen",
             icon: "arrow.up.left.and.arrow.down.right", control: sizes, below: [sliderRow])

        // Accent colour: the presets (Tide first), and the Mac's own accent colour, the default.
        var swatches: [SwatchView] = []
        for preset in Accent.presets {
            let s = SwatchView(id: preset.id)
            s.onPick = { Prefs.accent = preset.id }
            swatches.append(s)
        }
        syncs.append {
            let id = Prefs.accent
            for s in swatches { s.selected = s.id == id }
        }
        let swatchRow = NSStackView(views: swatches)
        swatchRow.spacing = 4
        let system = toggle({ Accent.presets.first { $0.id == Prefs.accent } == nil }, { on in
            Prefs.accent = on ? "system" : (Accent.presets.first?.id ?? "tide")
        })
        let systemRow = NSStackView(views: [label("Use my Mac accent colour"), system])
        systemRow.spacing = 12
        card("Accent colour", "Used for the hovered tile, the active section and progress", icon: "paintpalette", below: [swatchRow, systemRow])
    }

    /// The slices' labels, told apart by what they work on where a section has a label more than once
    /// ("TXT (PDF)", "TXT (subtitles)").
    static func names(of recipes: [Recipe]) -> [String] {
        let counts = Dictionary(recipes.map { ($0.label, 1) }, uniquingKeysWith: +)
        return recipes.map { r in
            guard counts[r.label, default: 0] > 1, let action = r.steps.first?.action else { return r.label }
            let source: String
            switch action {
            case "pdf.from_images": source = "pictures"
            case "archive.compress": source = "files and folders"
            default:
                switch action.prefix(while: { $0 != "." }) {
                case "image", "photo", "crop", "redact": source = "pictures"
                case "media": source = "video and sound"
                case "video": source = "video"
                case "audio": source = "sound"
                case "pdf": source = "PDF"
                case "docs": source = "documents"
                case "sheets": source = "tables"
                case "subtitles": source = "subtitles"
                case "archive": source = "archives"
                default: return r.label
                }
            }
            return "\(r.label) (\(source))"
        }
    }

    private func buildWheel() {
        card("Wheel contents", "Turn sections and actions on or off", icon: "circle.hexagongrid",
             control: button("Reset to default", symbol: "arrow.counterclockwise") { Prefs.features = Features() })
        let recipes = WheelContents.recipes
        for section in WheelContents.sections {
            let key = section.key
            let onOff = button("") {
                var f = Prefs.features
                if f.sectionOn(key) { f.sectionsOff.insert(key) } else { f.sectionsOff.remove(key) }
                Prefs.features = f
            }
            let sectionRecipes = recipes.filter { $0.ring == key }
            var boxes: [NSButton] = []
            for (r, name) in zip(sectionRecipes, Self.names(of: sectionRecipes)) {
                let id = r.id
                let box = NSButton(checkboxWithTitle: name, target: nil, action: nil)
                box.toolTip = r.detail
                bind(box) { c in
                    var f = Prefs.features
                    if (c as? NSButton)?.state == .on { f.slicesOff.remove(id) } else { f.slicesOff.insert(id) }
                    Prefs.features = f
                }
                boxes.append(box)
            }
            syncs.append {
                let f = Prefs.features
                let on = f.sectionOn(key)
                // The last section on stays on: a wheel with no section cannot open.
                onOff.title = on ? "Turn off this section" : "Turn on this section"
                onOff.isEnabled = !on || WheelContents.sections.filter { f.sectionOn($0.key) }.count > 1
                for (box, r) in zip(boxes, sectionRecipes) {
                    box.state = f.slicesOff.contains(r.id) ? .off : .on
                    box.isEnabled = on
                }
            }
            let columns = 3
            var rows: [[NSView]] = []
            for start in stride(from: 0, to: boxes.count, by: columns) {
                var row: [NSView] = boxes[start..<min(start + columns, boxes.count)].map { $0 as NSView }
                while row.count < columns { row.append(NSGridCell.emptyContentView) }
                rows.append(row)
            }
            let grid = NSGridView(views: rows)
            grid.columnSpacing = 18
            grid.rowSpacing = 6
            for i in 0..<grid.numberOfColumns { grid.column(at: i).width = 200 }
            card(section.title, "\(boxes.count) actions", icon: section.icon, control: onOff, below: rows.isEmpty ? [] : [grid])
        }
    }

    private func buildOutput() {
        var radios: [NSButton] = []
        var rows: [NSView] = []
        for naming in OutputNaming.allCases {
            let radio = NSButton(radioButtonWithTitle: naming.title, target: nil, action: nil)
            bind(radio) { _ in Prefs.naming = naming }
            radios.append(radio)
            var views: [NSView] = [radio]
            if !naming.detail.isEmpty { views.append(label(naming.detail, size: 11.5, dim: true)) }
            let row = NSStackView(views: views)
            row.spacing = 10
            rows.append(row)
        }
        let example = label("", size: 12, dim: true)
        syncs.append {
            let current = Prefs.naming
            for (radio, naming) in zip(radios, OutputNaming.allCases) { radio.state = naming == current ? .on : .off }
            example.stringValue = current.example
        }
        card("Output naming", "How copies are named. The original is never renamed.", icon: "doc", below: rows + [example])
    }

    private func buildAdvanced() {
        card("Recipes folder", "Custom actions you\u{2019}ve added to the wheel", icon: "folder",
             control: button("Open recipes folder", symbol: "arrow.up.forward.app") {
                 try? FileManager.default.createDirectory(at: RecipeStore.userFolder, withIntermediateDirectories: true)
                 NSWorkspace.shared.open(RecipeStore.userFolder)
             })
        let permissions = NSStackView(views: [
            button("Input Monitoring\u{2026}") { SystemSettings.open(.inputMonitoring) },
            button("Accessibility\u{2026}") { SystemSettings.open(.accessibility) },
            button("Automation\u{2026}") { SystemSettings.open(.automation) },
        ])
        permissions.spacing = 8
        card("Permissions", "Input Monitoring sees Shift during a drag. Accessibility keeps the wheel\u{2019}s keys from the app in front. "
             + "Automation lets the shortcut read Finder\u{2019}s selection.", icon: "lock.shield", below: [permissions])
    }

    private func buildAbout() {
        card("Version", nil, icon: "info.circle", control: label(Self.version))
        card("Source code", "github.com/CoPrime69/ShiftDrop", icon: "chevron.left.forwardslash.chevron.right",
             control: button("Open the source code on GitHub") {
                 if let url = URL(string: "https://github.com/CoPrime69/ShiftDrop") { NSWorkspace.shared.open(url) }
             })
        card("Private \u{00B7} No account \u{00B7} No telemetry", "Your files never leave this Mac. ShiftDrop doesn\u{2019}t go online.", icon: "lock")
    }
}
