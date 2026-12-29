import AppKit

/// The menu bar menu, in the Windows tray menu's order (src/TrayMenu.cpp): what ShiftDrop is doing, Undo, then
/// Size, Style and Text recognition language; Show Float shelf, History, Settings and the recipes folder;
/// then the switches, Start at login and Quit. Checks are read again each time it opens.
final class StatusMenu: NSObject, NSMenuDelegate {
    let menu = NSMenu()
    private unowned let app: AppDelegate
    private let hintItem = NSMenuItem(title: "Starting\u{2026}", action: nil, keyEquivalent: "")
    private let permissionItem = NSMenuItem(title: "Input Monitoring settings\u{2026}", action: #selector(StatusMenu.openInputMonitoring), keyEquivalent: "")
    private let undoItem = NSMenuItem(title: "Nothing to undo", action: #selector(StatusMenu.undo), keyEquivalent: "z")
    private let sizeMenu = NSMenu(), styleMenu = NSMenu(), ocrMenu = NSMenu()
    private let shelfItem = NSMenuItem(title: "Show Float shelf", action: #selector(StatusMenu.toggleShelf), keyEquivalent: "")
    private let finderItem = NSMenuItem(title: "Wheel on Finder\u{2019}s selection (\(GlobalShortcut.finderSelectionLabel))",
                                        action: #selector(StatusMenu.toggleFinderShortcut), keyEquivalent: "")
    private let soundsItem = NSMenuItem(title: "Sounds", action: #selector(StatusMenu.toggleSounds), keyEquivalent: "")
    private let loginItem = NSMenuItem(title: "Start at login", action: #selector(StatusMenu.toggleLogin), keyEquivalent: "")
    #if DEBUG
    private let diagItem = NSMenuItem(title: "events 0", action: nil, keyEquivalent: "")
    #endif

    init(app: AppDelegate) {
        self.app = app
        super.init()
        menu.delegate = self
        menu.autoenablesItems = false
        hintItem.isEnabled = false
        menu.addItem(hintItem)
        add(permissionItem)
        permissionItem.isHidden = true
        #if DEBUG
        diagItem.isEnabled = false
        menu.addItem(diagItem)
        Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { [weak self] _ in
            guard let self else { return }
            let g = self.app.gesture
            self.diagItem.title = "events \(g.eventCount), drags \(g.dragCount), file drag: \(g.fileDragActive)"
        }
        #endif
        menu.addItem(.separator())
        add(undoItem)
        menu.addItem(.separator())

        let sizes = ["Auto (fits the screen)"] + WheelSizing.presets.map { $0.title }
        for (i, title) in sizes.enumerated() { sizeMenu.addItem(choice(title, #selector(pickSize(_:)), tag: i)) }
        submenu("Size", sizeMenu)
        for (i, style) in WheelStyle.allCases.enumerated() { styleMenu.addItem(choice(style.title, #selector(pickStyle(_:)), tag: i)) }
        submenu("Style", styleMenu)
        submenu("Text recognition language", ocrMenu)   // filled when it first opens (Vision lists the languages)

        menu.addItem(.separator())
        add(shelfItem)
        add(NSMenuItem(title: "History\u{2026}", action: #selector(history), keyEquivalent: ""))
        add(NSMenuItem(title: "Settings\u{2026}", action: #selector(settings), keyEquivalent: ","))
        add(NSMenuItem(title: "Open recipes folder", action: #selector(recipes), keyEquivalent: ""))
        menu.addItem(.separator())
        add(finderItem)
        add(soundsItem)
        add(loginItem)
        menu.addItem(withTitle: "Quit", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
    }

    /// Whether the drag watcher runs (Input Monitoring granted).
    func setWatching(_ watching: Bool) {
        hintItem.title = watching ? "ShiftDrop: drag a file, press Shift, scroll for sections" : "Needs Input Monitoring permission"
        permissionItem.isHidden = watching
    }

    private func add(_ item: NSMenuItem) {
        item.target = self
        menu.addItem(item)
    }

    private func submenu(_ title: String, _ sub: NSMenu) {
        let item = NSMenuItem(title: title, action: nil, keyEquivalent: "")
        item.submenu = sub
        menu.addItem(item)
    }

    private func choice(_ title: String, _ action: Selector, tag: Int) -> NSMenuItem {
        let item = NSMenuItem(title: title, action: action, keyEquivalent: "")
        item.target = self
        item.tag = tag
        return item
    }

    private func check(_ sub: NSMenu, _ index: Int?) {
        for item in sub.items { item.state = item.tag == index ? .on : .off }
    }

    // MARK: NSMenuDelegate

    func menuNeedsUpdate(_ menu: NSMenu) {
        guard menu === self.menu else { return }
        if let e = app.history.lastUndoable { undoItem.title = "Undo: \(e.title)"; undoItem.isEnabled = true }
        else { undoItem.title = "Nothing to undo"; undoItem.isEnabled = false }
        check(sizeMenu, WheelSizing.menuIndex(Prefs.wheelSize))
        check(styleMenu, WheelStyle.allCases.firstIndex(of: Prefs.style))
        if ocrMenu.items.isEmpty {
            for (i, id) in ([""] + OCR.languages).enumerated() {
                let item = choice(OCR.languageName(id), #selector(pickLanguage(_:)), tag: i)
                item.representedObject = id
                ocrMenu.addItem(item)
            }
        }
        for item in ocrMenu.items { item.state = (item.representedObject as? String) == Prefs.ocrLanguage ? .on : .off }
        shelfItem.state = FloatShelf.shared.isVisible ? .on : .off
        finderItem.state = Prefs.finderShortcut ? .on : .off
        soundsItem.state = Prefs.sounds ? .on : .off
        loginItem.state = LoginItem.isOn ? .on : .off
    }

    // MARK: Commands

    @objc private func undo() { app.undoLast() }
    @objc private func history() { app.openHistory() }
    @objc private func settings() { app.openSettings() }
    @objc private func recipes() { app.openRecipes() }
    @objc private func toggleShelf() { FloatShelf.shared.toggle() }
    @objc private func toggleFinderShortcut() { Prefs.finderShortcut.toggle() }
    @objc private func toggleLogin() { LoginItem.set(!LoginItem.isOn) }

    @objc private func toggleSounds() {
        Prefs.sounds.toggle()
        if Prefs.sounds { Sounds.section() }   // a sample of what it sounds like
    }

    @objc private func pickSize(_ sender: NSMenuItem) {
        Prefs.wheelSize = sender.tag == 0 ? .auto : .percent(WheelSizing.presets[sender.tag - 1].percent)
    }

    @objc private func pickStyle(_ sender: NSMenuItem) {
        Prefs.style = WheelStyle.allCases[sender.tag]
    }

    @objc private func pickLanguage(_ sender: NSMenuItem) {
        Prefs.ocrLanguage = sender.representedObject as? String ?? ""
    }

    @objc private func openInputMonitoring() {
        SystemSettings.open(.inputMonitoring)
    }
}

/// The panes of System Settings › Privacy & Security that ShiftDrop asks for.
enum SystemSettings {
    enum Pane: String {
        case inputMonitoring = "Privacy_ListenEvent", accessibility = "Privacy_Accessibility", automation = "Privacy_Automation"
    }

    static func open(_ pane: Pane) {
        if let url = URL(string: "x-apple.systempreferences:com.apple.preference.security?\(pane.rawValue)") { NSWorkspace.shared.open(url) }
    }
}
