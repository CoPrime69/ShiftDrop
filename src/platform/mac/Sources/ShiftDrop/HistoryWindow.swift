import AppKit

// The History window (port of src/HistoryWindow.cpp and HistoryView.cpp): every finished job, newest first, with
// search, an action filter and a time filter; Undo, Open and Show files for the selected run; Clear history.
// It reads the history the app already keeps (HistoryStore, history.json).

/// One run as the window shows it. HistoryStore keeps "Action: result" as the entry's title.
struct HistoryRow: Equatable {
    var id: String
    var date: Date
    var action: String
    var result: String
    var files: [String]   // paths of the outputs
    var undone: Bool

    init(id: String, date: Date, action: String, result: String, files: [String], undone: Bool) {
        self.id = id
        self.date = date
        self.action = action
        self.result = result
        self.files = files
        self.undone = undone
    }

    init(_ entry: HistoryEntry) {
        let parts = HistoryModel.split(entry.title)
        self.init(id: entry.id, date: entry.date, action: parts.action, result: parts.result,
                  files: entry.outputs.map(\.path), undone: entry.undone)
    }
}

enum HistoryPeriod: Int, CaseIterable {
    case any, today, week
    var title: String {
        switch self {
        case .any: return "Any time"
        case .today: return "Today"
        case .week: return "Last 7 days"
        }
    }
}

struct HistoryFilter: Equatable {
    var search = ""
    var action = ""   // "" for all actions
    var period = HistoryPeriod.any
}

/// The pure parts of the window: filtering and the texts of its columns.
enum HistoryModel {
    /// "Convert to PNG: Converted 3 files" -> ("Convert to PNG", "Converted 3 files"); a title without ": " is all action.
    static func split(_ title: String) -> (action: String, result: String) {
        guard let r = title.range(of: ": ") else { return (title, "") }
        return (String(title[..<r.lowerBound]), String(title[r.upperBound...]))
    }

    static func searchWords(_ text: String) -> [String] {
        text.lowercased().split(whereSeparator: { $0.isWhitespace }).map(String.init)
    }

    /// The first moment the period covers, or nil for any time.
    static func periodStart(_ period: HistoryPeriod, now: Date, calendar: Calendar) -> Date? {
        let today = calendar.startOfDay(for: now)
        switch period {
        case .any: return nil
        case .today: return today
        case .week: return calendar.date(byAdding: .day, value: -6, to: today)
        }
    }

    /// Every word somewhere in the action or a file's name: "png holiday" finds the holiday photos converted to PNG.
    static func matches(_ row: HistoryRow, _ filter: HistoryFilter, now: Date, calendar: Calendar = .current) -> Bool {
        if !filter.action.isEmpty && row.action != filter.action { return false }
        if let since = periodStart(filter.period, now: now, calendar: calendar), row.date < since { return false }
        let words = searchWords(filter.search)
        guard !words.isEmpty else { return true }
        let text = ([row.action] + row.files.map { ($0 as NSString).lastPathComponent }).joined(separator: "\n").lowercased()
        return words.allSatisfy { text.contains($0) }
    }

    /// The runs the filter keeps, newest first.
    static func apply(_ rows: [HistoryRow], _ filter: HistoryFilter, now: Date, calendar: Calendar = .current) -> [HistoryRow] {
        rows.filter { matches($0, filter, now: now, calendar: calendar) }.sorted { $0.date > $1.date }
    }

    /// The action filter's choices: each action once, A to Z.
    static func actions(_ rows: [HistoryRow]) -> [String] {
        var seen = Set<String>()
        return rows.map(\.action).filter { !$0.isEmpty && seen.insert($0).inserted }
            .sorted { $0.localizedCaseInsensitiveCompare($1) == .orderedAscending }
    }

    private static let months = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"]

    /// "Just now", "5 min ago", "3 h ago", "Yesterday 14:31", "21 Oct 14:31", "21 Oct 2025".
    static func whenText(_ date: Date, now: Date, calendar: Calendar = .current) -> String {
        let days = calendar.dateComponents([.day], from: calendar.startOfDay(for: date), to: calendar.startOfDay(for: now)).day ?? 0
        let c = calendar.dateComponents([.year, .month, .day, .hour, .minute], from: date)
        let hm = String(format: "%02d:%02d", c.hour ?? 0, c.minute ?? 0)
        let month = months[max(0, min(11, (c.month ?? 1) - 1))]
        if days <= 0 {
            let minutes = Int(now.timeIntervalSince(date) / 60)
            if minutes < 1 { return "Just now" }
            if minutes < 60 { return "\(minutes) min ago" }
            return "\(minutes / 60) h ago"
        }
        if days == 1 { return "Yesterday \(hm)" }
        if calendar.component(.year, from: now) == c.year { return "\(c.day ?? 1) \(month) \(hm)" }
        return "\(c.day ?? 1) \(month) \(c.year ?? 0)"
    }

    /// "photo (converted).png", or "photo (converted).png and 2 more".
    static func filesText(_ row: HistoryRow) -> String {
        guard let first = row.files.first else { return row.action }
        let name = (first as NSString).lastPathComponent
        return row.files.count == 1 ? name : "\(name) and \(row.files.count - 1) more"
    }

    static func resultText(_ row: HistoryRow) -> String {
        row.undone ? "Undone" : (row.result.isEmpty ? "Done" : row.result)
    }

    static func canUndo(_ row: HistoryRow) -> Bool { !row.undone && !row.files.isEmpty }

    /// The line under the list.
    static func statusText(shown: Int, total: Int) -> String {
        if total == 0 { return "Nothing here yet: every file job shows up here." }
        if shown == 0 { return "No run matches the search and filters." }
        return "\(shown) of \(total) runs"
    }

    static func clearedText(_ n: Int) -> String {
        n == 1 ? "Cleared 1 run. No file was changed." : "Cleared \(n) runs. No file was changed."
    }
}

/// A selected row in the accent colour, softly, so the text stays as it is.
final class AccentRowView: NSTableRowView {
    override var isEmphasized: Bool {
        get { false }
        set {}
    }
    override func drawSelection(in dirtyRect: NSRect) {
        Palette.dynamic { $0.accent.withAlphaComponent(0.22) }.setFill()
        NSBezierPath(roundedRect: bounds.insetBy(dx: 2, dy: 1), xRadius: 6, yRadius: 6).fill()
    }
}

final class HistoryWindowController: NSObject, NSTableViewDataSource, NSTableViewDelegate {
    private let history: HistoryStore
    private var window: NSWindow?
    private var all: [HistoryRow] = []
    private var shown: [HistoryRow] = []
    private let search = NSSearchField()
    private let actionPopup = NSPopUpButton(frame: .zero, pullsDown: false)
    private let whenPopup = NSPopUpButton(frame: .zero, pullsDown: false)
    private let table = NSTableView()
    private let status = NSTextField(labelWithString: "")
    private let undoButton = NSButton(title: "Undo", target: nil, action: nil)
    private let openButton = NSButton(title: "Open", target: nil, action: nil)
    private let showButton = NSButton(title: "Show files", target: nil, action: nil)

    init(history: HistoryStore) {
        self.history = history
        super.init()
    }

    func show() {
        if window == nil { build() }
        reload()
        NSApp.activate(ignoringOtherApps: true)
        window?.makeKeyAndOrderFront(nil)
    }

    /// After a job finished or was undone from the menu.
    func reloadIfShown() {
        if window?.isVisible == true { reload() }
    }

    // MARK: Building

    private func build() {
        let w = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 880, height: 560),
                         styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
        w.title = "ShiftDrop history"
        w.isReleasedWhenClosed = false
        w.minSize = NSSize(width: 620, height: 380)
        w.backgroundColor = Palette.dynamic { $0.disc }
        w.center()

        let heading = NSTextField(labelWithString: "History")
        heading.font = .systemFont(ofSize: 22, weight: .semibold)
        heading.textColor = Palette.dynamic { $0.text }

        search.placeholderString = "Search files and actions"
        search.sendsSearchStringImmediately = true
        search.target = self
        search.action = #selector(filterChanged)
        search.setAccessibilityLabel("Search files and actions")
        search.setContentHuggingPriority(.defaultLow, for: .horizontal)
        actionPopup.target = self
        actionPopup.action = #selector(filterChanged)
        actionPopup.toolTip = "Show the runs of one action"
        whenPopup.addItems(withTitles: HistoryPeriod.allCases.map(\.title))
        whenPopup.target = self
        whenPopup.action = #selector(filterChanged)
        whenPopup.toolTip = "Show the runs of today or the last 7 days"
        let clear = NSButton(title: "Clear history", target: self, action: #selector(clearHistory))
        clear.image = NSImage(systemSymbolName: "trash", accessibilityDescription: nil)
        clear.imagePosition = .imageLeading
        let top = NSStackView(views: [search, actionPopup, whenPopup, clear])
        top.orientation = .horizontal
        top.spacing = 8

        for (id, title, width) in [("when", "When", 130.0), ("action", "Action", 170.0), ("files", "Files", 330.0), ("result", "Result", 190.0)] {
            let column = NSTableColumn(identifier: NSUserInterfaceItemIdentifier(id))
            column.title = title
            column.width = CGFloat(width)
            table.addTableColumn(column)
        }
        table.dataSource = self
        table.delegate = self
        table.target = self
        table.doubleAction = #selector(showFiles)   // as Enter shows the files on Windows
        table.allowsMultipleSelection = false
        table.rowHeight = 30
        table.backgroundColor = .clear
        table.columnAutoresizingStyle = .lastColumnOnlyAutoresizingStyle
        table.setAccessibilityLabel("Runs")
        let scroll = NSScrollView()
        scroll.documentView = table
        scroll.hasVerticalScroller = true
        scroll.drawsBackground = false
        scroll.borderType = .noBorder

        status.textColor = Palette.dynamic { $0.subtleText }
        status.lineBreakMode = .byTruncatingTail
        status.setContentHuggingPriority(.defaultLow, for: .horizontal)
        status.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        for (button, symbol, action) in [(undoButton, "arrow.uturn.backward", #selector(undoRun)), (openButton, "arrow.up.forward.app", #selector(openFiles)),
                                         (showButton, "folder", #selector(showFiles))] {
            button.target = self
            button.action = action
            button.image = NSImage(systemSymbolName: symbol, accessibilityDescription: nil)
            button.imagePosition = .imageLeading
        }
        let close = NSButton(title: "Close", target: w, action: #selector(NSWindow.performClose(_:)))
        close.keyEquivalent = "\u{1b}"
        for b in [undoButton, openButton, showButton, close] { b.setContentHuggingPriority(.defaultHigh, for: .horizontal) }
        let bottom = NSStackView(views: [status, undoButton, openButton, showButton, close])
        bottom.orientation = .horizontal
        bottom.distribution = .fill   // the status line takes the room, the buttons sit at the right
        bottom.spacing = 8

        guard let content = w.contentView else { return }
        for v in [heading, top, scroll, bottom] as [NSView] {
            v.translatesAutoresizingMaskIntoConstraints = false
            content.addSubview(v)
        }
        NSLayoutConstraint.activate([
            heading.topAnchor.constraint(equalTo: content.topAnchor, constant: 18),
            heading.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 20),
            top.topAnchor.constraint(equalTo: heading.bottomAnchor, constant: 12),
            top.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 20),
            top.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -20),
            search.widthAnchor.constraint(greaterThanOrEqualToConstant: 200),
            scroll.topAnchor.constraint(equalTo: top.bottomAnchor, constant: 12),
            scroll.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 20),
            scroll.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -20),
            bottom.topAnchor.constraint(equalTo: scroll.bottomAnchor, constant: 12),
            bottom.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 20),
            bottom.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -20),
            bottom.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -16),
        ])
        window = w
    }

    // MARK: Filling

    private func reload() {
        all = history.entries.map { HistoryRow($0) }
        let keep = actionPopup.indexOfSelectedItem > 0 ? actionPopup.titleOfSelectedItem : nil
        actionPopup.removeAllItems()
        actionPopup.addItem(withTitle: "All actions")
        actionPopup.addItems(withTitles: HistoryModel.actions(all))
        if let keep, actionPopup.indexOfItem(withTitle: keep) > 0 { actionPopup.selectItem(withTitle: keep) } else { actionPopup.selectItem(at: 0) }
        applyFilter(message: nil)
    }

    private var filter: HistoryFilter {
        HistoryFilter(search: search.stringValue,
                      action: actionPopup.indexOfSelectedItem > 0 ? (actionPopup.titleOfSelectedItem ?? "") : "",
                      period: HistoryPeriod(rawValue: whenPopup.indexOfSelectedItem) ?? .any)
    }

    /// `message` replaces the count line until the next change ("Undone: ...", "Cleared 3 runs...").
    private func applyFilter(message: String?) {
        let selected = selectedRow?.id
        shown = HistoryModel.apply(all, filter, now: Date())
        table.reloadData()
        if let selected, let i = shown.firstIndex(where: { $0.id == selected }) {
            table.selectRowIndexes(IndexSet(integer: i), byExtendingSelection: false)
        }
        status.stringValue = message ?? HistoryModel.statusText(shown: shown.count, total: all.count)
        updateButtons()
    }

    private var selectedRow: HistoryRow? {
        let i = table.selectedRow
        return i >= 0 && i < shown.count ? shown[i] : nil
    }

    private func updateButtons() {
        let row = selectedRow
        undoButton.isEnabled = row.map(HistoryModel.canUndo) ?? false
        openButton.isEnabled = row != nil && row?.undone == false
        showButton.isEnabled = row != nil && row?.undone == false
    }

    /// The selected run's outputs that are still there.
    private func existingFiles() -> [URL] {
        (selectedRow?.files ?? []).map { URL(fileURLWithPath: $0) }.filter { FileManager.default.fileExists(atPath: $0.path) }
    }

    // MARK: Table

    func numberOfRows(in tableView: NSTableView) -> Int { shown.count }

    func tableView(_ tableView: NSTableView, rowViewForRow row: Int) -> NSTableRowView? { AccentRowView() }

    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        guard let column = tableColumn, row < shown.count else { return nil }
        let r = shown[row]
        let cell = makeCell(tableView, column.identifier)
        let text: String
        switch column.identifier.rawValue {
        case "when": text = HistoryModel.whenText(r.date, now: Date())
        case "action": text = r.action
        case "files": text = HistoryModel.filesText(r)
        default: text = HistoryModel.resultText(r)
        }
        cell.textField?.stringValue = text
        cell.textField?.textColor = r.undone ? Palette.dynamic { $0.subtleText } : Palette.dynamic { $0.text }
        cell.toolTip = column.identifier.rawValue == "files" ? r.files.joined(separator: "\n") : nil
        return cell
    }

    private func makeCell(_ tableView: NSTableView, _ id: NSUserInterfaceItemIdentifier) -> NSTableCellView {
        if let reused = tableView.makeView(withIdentifier: id, owner: self) as? NSTableCellView { return reused }
        let cell = NSTableCellView()
        cell.identifier = id
        let field = NSTextField(labelWithString: "")
        field.translatesAutoresizingMaskIntoConstraints = false
        field.lineBreakMode = id.rawValue == "files" ? .byTruncatingMiddle : .byTruncatingTail
        cell.addSubview(field)
        cell.textField = field
        NSLayoutConstraint.activate([
            field.leadingAnchor.constraint(equalTo: cell.leadingAnchor, constant: 4),
            field.trailingAnchor.constraint(equalTo: cell.trailingAnchor, constant: -4),
            field.centerYAnchor.constraint(equalTo: cell.centerYAnchor),
        ])
        return cell
    }

    func tableViewSelectionDidChange(_ notification: Notification) { updateButtons() }

    // MARK: Commands

    @objc private func filterChanged() { applyFilter(message: nil) }

    @objc private func undoRun() {
        guard let row = selectedRow, HistoryModel.canUndo(row) else { return }
        let message = history.undo(row.id)
        all = history.entries.map { HistoryRow($0) }
        applyFilter(message: message)
    }

    @objc private func openFiles() {
        let files = existingFiles()
        guard !files.isEmpty else { status.stringValue = "Those files are no longer there."; return }
        files.forEach { NSWorkspace.shared.open($0) }
    }

    @objc private func showFiles() {
        guard selectedRow != nil else { return }
        let files = existingFiles()
        guard !files.isEmpty else { status.stringValue = "Those files are no longer there."; return }
        NSWorkspace.shared.activateFileViewerSelecting(files)
    }

    @objc private func clearHistory() {
        guard let window, !all.isEmpty else { return }
        let alert = NSAlert()
        alert.messageText = "Clear history?"
        alert.informativeText = "Only the list is cleared: files ShiftDrop made stay where they are and nothing is deleted. "
            + "Cleared runs can no longer be undone from History."
        alert.addButton(withTitle: "Clear history")
        alert.addButton(withTitle: "Cancel")
        alert.beginSheetModal(for: window) { [weak self] response in
            guard let self, response == .alertFirstButtonReturn else { return }
            let n = self.all.count
            self.history.clear()
            self.all = []
            self.reload()
            self.status.stringValue = HistoryModel.clearedText(n)
        }
    }
}
