import AppKit
import ServiceManagement
import Vision

// What the Settings window and the menu bar menu change, kept in UserDefaults (domain dev.shiftdrop.mac).
// The Mac's side of src/Settings.h, Features.h and OutputPath.h. Keys from earlier builds stay as they were:
// accent, wheelScale, soundsOn. Every change posts Prefs.didChange, so the menu and the windows follow.

/// How big the wheel opens: Auto (from the screen's size), or a percent from 50% to 300%.
enum WheelSize: Equatable {
    case auto
    case percent(Int)
}

enum WheelSizing {
    static let minPercent = 50, maxPercent = 300, stepPercent = 5
    /// The menu's choices, as on Windows (Settings.cpp SizeScale): Small 85%, Medium 100%, Large 120%.
    static let presets: [(title: String, percent: Int)] = [("Small", 85), ("Medium", 100), ("Large", 120)]

    static func clamp(_ percent: Int) -> Int { min(max(percent, minPercent), maxPercent) }

    /// Auto: 1 on a screen 900 points high (a 13-inch MacBook), growing with the screen's height,
    /// between 0.9 and 1.3, like Windows' Auto grows from a 1080-row screen.
    static func autoScale(screenHeight: CGFloat) -> CGFloat {
        guard screenHeight > 0 else { return 1 }
        return min(max(screenHeight / 900, 0.9), 1.3)
    }

    static func scale(_ size: WheelSize, screenHeight: CGFloat) -> CGFloat {
        switch size {
        case .auto: return autoScale(screenHeight: screenHeight)
        case .percent(let p): return CGFloat(clamp(p)) / 100
        }
    }

    /// The menu's choice that `size` is: 0 Auto, 1...3 Small, Medium, Large, or nil for another percent.
    static func menuIndex(_ size: WheelSize) -> Int? {
        switch size {
        case .auto: return 0
        case .percent(let p): return presets.firstIndex { $0.percent == clamp(p) }.map { $0 + 1 }
        }
    }
}

/// Solid, or Glass: a frosted, blurred plate behind the wheel.
enum WheelStyle: String, CaseIterable {
    case solid, glass
    var title: String { self == .solid ? "Solid" : "Glass" }
}

/// Light, dark, or follow the Mac.
enum ThemeChoice: String, CaseIterable {
    case system, light, dark
    var title: String {
        switch self {
        case .system: return "System"
        case .light: return "Light"
        case .dark: return "Dark"
        }
    }
    func apply() {
        switch self {
        case .system: NSApp.appearance = nil
        case .light: NSApp.appearance = NSAppearance(named: .aqua)
        case .dark: NSApp.appearance = NSAppearance(named: .darkAqua)
        }
    }
}

/// How outputs are named (OutputPath.h). Every style keeps the never-overwrite rule: a taken name gets the next number.
enum OutputNaming: String, CaseIterable {
    case parentheses, dash, underscore, subfolder

    static let subfolderName = "ShiftDrop"

    /// The n-th candidate name (n = 1 is the first choice). `ext` has no dot; empty for none (a folder).
    /// A suffix with spaces takes the style's separator in the dash and underscore styles. An empty suffix
    /// gives the stem alone, then the stem numbered in the style's way.
    func name(stem: String, suffix: String, ext: String, n: Int) -> String {
        let dotExt = ext.isEmpty ? "" : ".\(ext)"
        let sep = self == .dash ? "-" : "_"
        if suffix.isEmpty {
            if n <= 1 { return stem + dotExt }
            if self == .dash || self == .underscore { return "\(stem)\(sep)\(n)\(dotExt)" }
            return "\(stem) (\(n))\(dotExt)"
        }
        switch self {
        case .dash, .underscore:
            let joined = suffix.replacingOccurrences(of: " ", with: sep)
            return n <= 1 ? "\(stem)\(sep)\(joined)\(dotExt)" : "\(stem)\(sep)\(joined)\(sep)\(n)\(dotExt)"
        case .subfolder:
            return n <= 1 ? stem + dotExt : "\(stem) (\(n))\(dotExt)"
        case .parentheses:
            return n <= 1 ? "\(stem) (\(suffix))\(dotExt)" : "\(stem) (\(suffix) \(n))\(dotExt)"
        }
    }

    /// The folder outputs go to inside `base`: `base` itself, or its "ShiftDrop" folder in the Subfolder style
    /// (not added again inside one). `create` makes that folder when it is not there yet.
    func folder(_ base: URL, create: Bool) -> URL {
        guard self == .subfolder, base.lastPathComponent.caseInsensitiveCompare(Self.subfolderName) != .orderedSame else { return base }
        let sub = base.appendingPathComponent(Self.subfolderName, isDirectory: true)
        if create { try? FileManager.default.createDirectory(at: sub, withIntermediateDirectories: true) }
        return sub
    }

    /// The Settings window's label for the style: an example name, or "ShiftDrop folder".
    var title: String { self == .subfolder ? "\(Self.subfolderName) folder" : name(stem: "photo", suffix: "converted", ext: "jpg", n: 1) }
    var detail: String {
        switch self {
        case .parentheses: return "Default"
        case .subfolder: return "Copies go in a \(Self.subfolderName) folder next to the original"
        default: return ""
        }
    }
    /// "photo.jpg  →  photo (converted).jpg", the example under the choices.
    var example: String {
        let out = name(stem: "photo", suffix: "converted", ext: "jpg", n: 1)
        return "photo.jpg  \u{2192}  " + (self == .subfolder ? "\(Self.subfolderName)/\(out)" : out)
    }
}

/// Which sections and slices the wheel shows (Features.h): every one is on unless turned off.
struct Features: Equatable {
    var sectionsOff: Set<String> = []   // ring keys: convert, tools, reduce, files
    var slicesOff: Set<String> = []     // recipe ids

    func sectionOn(_ key: String) -> Bool { !sectionsOff.contains(key) }
    func recipeOn(_ r: Recipe) -> Bool { sectionOn(r.ring) && !slicesOff.contains(r.id) }

    /// A wheel with no section cannot open: with all of `sections` off, the first one is on.
    func normalized(sections: [String]) -> Features {
        guard let first = sections.first, sections.allSatisfy({ sectionsOff.contains($0) }) else { return self }
        var f = self
        f.sectionsOff.remove(first)
        return f
    }
}

enum Prefs {
    static let didChange = Notification.Name("dev.shiftdrop.prefsDidChange")
    static var store = UserDefaults.standard

    enum Key {
        static let accent = "accent", wheelSize = "wheelSize", wheelScale = "wheelScale", style = "style", theme = "theme"
        static let ocrLanguage = "ocrLanguage", sectionsOff = "sectionsOff", slicesOff = "slicesOff", naming = "outputNaming"
        static let shelfShown = "floatShelfShown", finderShortcut = "finderShortcut", loginOffered = "startAtLoginOffered"
    }

    static func changed() { NotificationCenter.default.post(name: didChange, object: nil) }

    /// Accent: "system" (the Mac's accent colour, the default) or a preset id (Accent.presets, Tide first).
    static var accent: String {
        get { store.string(forKey: Key.accent)?.lowercased() ?? "system" }
        set { store.set(newValue, forKey: Key.accent); changed() }
    }

    /// Auto by default. Builds before the Settings window kept only "wheelScale" (a scale, 1.15 = 115%): that is read as a percent.
    static var wheelSize: WheelSize {
        get {
            if store.string(forKey: Key.wheelSize) == "auto" { return .auto }
            guard let scale = store.object(forKey: Key.wheelScale) as? Double, scale > 0 else { return .auto }
            return .percent(WheelSizing.clamp(Int((scale * 100).rounded())))
        }
        set {
            switch newValue {
            case .auto:
                store.set("auto", forKey: Key.wheelSize)
            case .percent(let p):
                store.set("custom", forKey: Key.wheelSize)
                store.set(Double(WheelSizing.clamp(p)) / 100, forKey: Key.wheelScale)
            }
            changed()
        }
    }

    /// The wheel's scale on `screen` (Auto follows its height).
    static func wheelScale(on screen: NSScreen?) -> CGFloat {
        WheelSizing.scale(wheelSize, screenHeight: (screen ?? NSScreen.main)?.frame.height ?? 900)
    }

    static var style: WheelStyle {
        get { WheelStyle(rawValue: store.string(forKey: Key.style) ?? "") ?? .solid }
        set { store.set(newValue.rawValue, forKey: Key.style); changed() }
    }

    static var theme: ThemeChoice {
        get { ThemeChoice(rawValue: store.string(forKey: Key.theme) ?? "") ?? .system }
        set { store.set(newValue.rawValue, forKey: Key.theme); newValue.apply(); changed() }
    }

    /// The language Copy text reads, a Vision identifier ("en-US"), or "" for automatic.
    static var ocrLanguage: String {
        get { store.string(forKey: Key.ocrLanguage) ?? "" }
        set { store.set(newValue, forKey: Key.ocrLanguage); changed() }
    }

    static var features: Features {
        get {
            let f = Features(sectionsOff: Set(store.stringArray(forKey: Key.sectionsOff) ?? []),
                             slicesOff: Set(store.stringArray(forKey: Key.slicesOff) ?? []))
            return f.normalized(sections: WheelContents.sections.map { $0.key })
        }
        set {
            store.set(newValue.sectionsOff.sorted(), forKey: Key.sectionsOff)
            store.set(newValue.slicesOff.sorted(), forKey: Key.slicesOff)
            changed()
        }
    }

    static var naming: OutputNaming {
        get { OutputNaming(rawValue: store.string(forKey: Key.naming) ?? "") ?? .parentheses }
        set { store.set(newValue.rawValue, forKey: Key.naming); changed() }
    }

    static var sounds: Bool {
        get { Sounds.enabled }
        set { Sounds.enabled = newValue; changed() }
    }

    /// Show Float shelf: remembered, so the shelf comes back after a restart.
    static var shelfShown: Bool {
        get { store.bool(forKey: Key.shelfShown) }
        set { store.set(newValue, forKey: Key.shelfShown); changed() }
    }

    /// Control-Shift-Space opens the wheel on Finder's selection. On by default.
    static var finderShortcut: Bool {
        get { store.object(forKey: Key.finderShortcut) as? Bool ?? true }
        set { store.set(newValue, forKey: Key.finderShortcut); changed() }
    }
}

/// Start at login, through the system's login items (SMAppService). On by default: the first launch turns it on once,
/// and after that it is only what the user chose (here, in the menu, or in System Settings > General > Login Items).
enum LoginItem {
    static var isOn: Bool { SMAppService.mainApp.status == .enabled }

    @discardableResult
    static func set(_ on: Bool) -> Bool {
        do {
            if on { try SMAppService.mainApp.register() } else { try SMAppService.mainApp.unregister() }
        } catch {
            print("login item: \(error.localizedDescription)")
            return false
        }
        Prefs.changed()
        return true
    }

    static func turnOnOnce() {
        guard !Prefs.store.bool(forKey: Prefs.Key.loginOffered) else { return }
        Prefs.store.set(true, forKey: Prefs.Key.loginOffered)
        if !isOn { set(true) }
    }
}

extension OCR {
    /// The languages Vision reads on this Mac, as identifiers ("en-US", "fr-FR", "zh-Hans"...).
    static var languages: [String] {
        let request = VNRecognizeTextRequest()
        request.recognitionLevel = .accurate
        return (try? request.supportedRecognitionLanguages()) ?? []
    }

    /// "English (United States)", or "Automatic" for "".
    static func languageName(_ id: String) -> String {
        id.isEmpty ? "Automatic" : (Locale.current.localizedString(forIdentifier: id) ?? id)
    }
}
