import AppKit

// Output naming ("photo (converted).png", then "(converted 2)"; an existing file is never replaced),
// the job runner, and History with Undo. Ports of OutputPath, JobQueue/PipelineRunner and HistoryStore.

enum OutputPath {
    /// Folder for outputs next to `source`; the Desktop when that folder can't be written to (plus "ShiftDrop" in that naming style).
    static func folder(for source: URL, create: Bool = true) -> URL {
        let dir = source.deletingLastPathComponent()
        let base = FileManager.default.isWritableFile(atPath: dir.path) ? dir : FileManager.default.urls(for: .desktopDirectory, in: .userDomainMask)[0]
        return Prefs.naming.folder(base, create: create)
    }

    static func candidate(dir: URL, stem: String, suffix: String, ext: String, n: Int) -> URL {
        dir.appendingPathComponent(Prefs.naming.name(stem: stem, suffix: suffix, ext: ext, n: n))   // Settings › Output naming
    }

    /// Writes `data` to the first free name. `.withoutOverwriting` makes the write itself refuse an existing file,
    /// so two jobs can never pick the same name.
    static func write(_ data: Data, source: URL, suffix: String, ext: String) throws -> URL {
        let dir = folder(for: source), stem = FileKinds.stem(source)
        for n in 1...999 {
            let url = candidate(dir: dir, stem: stem, suffix: suffix, ext: ext, n: n)
            do { try data.write(to: url, options: .withoutOverwriting); return url }
            catch let e as CocoaError where e.code == .fileWriteFileExists { continue }
        }
        throw PipelineError("No free file name for \(stem)")
    }

    /// Renames a finished staging file to the first free name. moveItem refuses an existing destination, so nothing is replaced.
    static func commit(staging: URL, source: URL, suffix: String, ext: String) throws -> URL {
        let dir = folder(for: source), stem = FileKinds.stem(source)
        for n in 1...999 {
            let url = candidate(dir: dir, stem: stem, suffix: suffix, ext: ext, n: n)
            do { try FileManager.default.moveItem(at: staging, to: url); return url }
            catch let e as CocoaError where e.code == .fileWriteFileExists { continue }
        }
        throw PipelineError("No free file name for \(stem)")
    }

    static func reserve(source: URL, suffix: String, ext: String) -> URL {
        let dir = folder(for: source, create: false), stem = FileKinds.stem(source)
        for n in 1...999 {
            let url = candidate(dir: dir, stem: stem, suffix: suffix, ext: ext, n: n)
            if !FileManager.default.fileExists(atPath: url.path) { return url }
        }
        return candidate(dir: dir, stem: stem, suffix: suffix, ext: ext, n: 1000)
    }
}

struct JobResult {
    enum Outcome { case success, partial, failure }
    var outcome: Outcome
    var title: String
    var subtitle: String
    var outputs: [URL]
    var movedFrom: [URL] = []   // Move to folder: where each output was before, so Undo can move it back
}

final class JobRunner {
    private let queue = DispatchQueue(label: "shiftdrop.jobs", qos: .userInitiated)
    private var cancelled = false

    func cancel() { cancelled = true }

    static func plural(_ n: Int, _ word: String) -> String { n == 1 ? "1 \(word)" : "\(n) \(word)s" }

    /// Recipes run on a background queue. Most take one file at a time; batch actions (merge, one ZIP, pictures to one
    /// PDF) take them all. `progress` gets "groups done" (fractional while one is being worked on) on the main queue.
    func run(recipe: Recipe, files: [URL], progress: @escaping (Double) -> Void, done: @escaping (JobResult) -> Void) {
        cancelled = false
        queue.async { [self] in
            var outputs: [URL] = [], failures: [String] = [], messages: [String] = [], titles: [String] = []
            let step = recipe.steps.first ?? Step(action: "", params: [:])
            let groups: [[URL]] = Actions.isBatch(step.action) || MediaTools.isBatch(step.action) ? [files] : files.map { [$0] }
            for (i, group) in groups.enumerated() {
                if cancelled { break }
                let report: (Double) -> Void = { f in DispatchQueue.main.async { progress(Double(i) + f) } }
                do {
                    let file = group[0]
                    if step.action.hasPrefix("media.") {
                        guard Media.kind(of: file) != .none else { throw PipelineError("\(file.lastPathComponent) isn\u{2019}t a video or audio file") }
                        outputs.append(try MediaJob.run(recipe, source: file, progress: report, isCancelled: { [self] in cancelled }))
                    } else if PhotoTools.handles(step.action) {   // the photo editor's tools, Remove metadata
                        guard ImagePipeline.isImage(file) else { throw PipelineError("\(file.lastPathComponent) isn\u{2019}t a picture") }
                        let (data, ext) = try PhotoTools.run(step, input: file)
                        outputs.append(try OutputPath.write(data, source: file, suffix: recipe.suffix, ext: ext))
                    } else if MediaTools.handles(step.action) {   // the video and audio tools
                        outputs += try MediaTools.run(recipe, step, group, progress: report, isCancelled: { [self] in cancelled })
                    } else if step.action.hasPrefix("image.") {
                        guard ImagePipeline.isImage(file) else { throw PipelineError("\(file.lastPathComponent) isn\u{2019}t a picture") }
                        let (data, ext) = try ImagePipeline.run(recipe, input: file)
                        outputs.append(try OutputPath.write(data, source: file, suffix: recipe.suffix, ext: ext))
                    } else {
                        let r = try Actions.run(recipe, step, group, progress: report, isCancelled: { [self] in cancelled })
                        outputs += r.outputs
                        if let m = r.message { messages.append(m) }
                        if let t = r.title { titles.append(t) }
                    }
                } catch is CancelledError {
                    cancelled = true
                } catch {
                    failures.append("\(group[0].lastPathComponent): \(error.localizedDescription)")
                }
                DispatchQueue.main.async { progress(Double(i + 1)) }
            }
            var result = Self.summarize(recipe: recipe, total: groups.count, outputs: outputs, failures: failures, cancelled: cancelled)
            if failures.isEmpty && !cancelled {
                if outputs.isEmpty, let m = messages.first { result = JobResult(outcome: .success, title: m, subtitle: "", outputs: []) }
                else if titles.count == 1 && groups.count == 1 { result.title = titles[0] }
            }
            DispatchQueue.main.async { done(result) }
        }
    }

    static func summarize(recipe: Recipe, total: Int, outputs: [URL], failures: [String], cancelled: Bool) -> JobResult {
        if cancelled { return JobResult(outcome: .partial, title: "Cancelled", subtitle: outputs.isEmpty ? "" : plural(outputs.count, "file") + " done first", outputs: outputs) }
        let verb: String
        switch recipe.suffix {
        case "converted": verb = "converted to \(recipe.label)"
        case "edited": verb = "edited"
        case "compressed": verb = "compressed"
        case "reduced": verb = "reduced"
        case "merged": verb = "merged"
        case "extracted": verb = "extracted"
        case "zipped": verb = "zipped"
        case "archived": verb = "packed"
        case "searchable": verb = "made searchable"
        case "trimmed", "cropped", "redacted", "annotated", "normalized", "bleeped", "joined": verb = recipe.suffix
        case "speed": verb = "sped up or slowed down"
        case "no metadata": verb = "cleaned of metadata"
        case "parts": verb = "split"
        case "frames": verb = "saved as frames"
        case "channels": verb = "remixed"
        case "video": verb = "made into a video"
        default: verb = "done"
        }
        if failures.isEmpty { return JobResult(outcome: .success, title: "\(plural(outputs.count, "file")) \(verb)", subtitle: outputs.count == 1 ? outputs[0].lastPathComponent : "", outputs: outputs) }
        if outputs.isEmpty { return JobResult(outcome: .failure, title: total == 1 ? "Couldn\u{2019}t do it" : "None of \(total) files worked", subtitle: failures[0], outputs: []) }
        return JobResult(outcome: .partial, title: "\(outputs.count) of \(total) \(verb)", subtitle: failures[0], outputs: outputs)
    }
}

// MARK: - File actions (file.*)

enum FileActions {
    static func run(_ step: Step, recipe: Recipe, files: [URL]) -> JobResult {
        switch step.action {
        case "file.float":
            FloatShelf.shared.add(files)
            FloatShelf.shared.show()
            return JobResult(outcome: .success, title: "Added to Float shelf", subtitle: JobRunner.plural(files.count, "item"), outputs: files)
        case "file.copy":
            NSPasteboard.general.clearContents()
            NSPasteboard.general.writeObjects(files as [NSURL])
            return JobResult(outcome: .success, title: "Copied \(JobRunner.plural(files.count, "file"))", subtitle: "Paste in Finder", outputs: [])
        case "file.copy_path":
            NSPasteboard.general.clearContents()
            NSPasteboard.general.setString(files.map(\.path).joined(separator: "\n"), forType: .string)
            return JobResult(outcome: .success, title: files.count == 1 ? "Path copied" : "\(files.count) paths copied", subtitle: "", outputs: [])
        case "file.terminal":
            let dir = files[0].hasDirectoryPath ? files[0] : files[0].deletingLastPathComponent()
            let p = Process(); p.executableURL = URL(fileURLWithPath: "/usr/bin/open"); p.arguments = ["-a", "Terminal", dir.path]
            try? p.run()
            return JobResult(outcome: .success, title: "Terminal opened", subtitle: dir.lastPathComponent, outputs: [])
        case "file.reveal":
            NSWorkspace.shared.activateFileViewerSelecting(files)
            return JobResult(outcome: .success, title: "Shown in Finder", subtitle: "", outputs: [])
        case "file.duplicate":
            var outputs: [URL] = [], failed: [String] = []
            for f in files {
                let dest = OutputPath.reserve(source: f, suffix: recipe.suffix, ext: f.pathExtension)
                do { try FileManager.default.copyItem(at: f, to: dest); outputs.append(dest) } catch { failed.append(error.localizedDescription) }
            }
            return JobRunner.summarize(recipe: Recipe(id: recipe.id, label: recipe.label, detail: "", ring: "", suffix: "duplicated", icon: nil, steps: []),
                                       total: files.count, outputs: outputs, failures: failed, cancelled: false)
        case "file.move":
            let panel = NSOpenPanel()
            panel.canChooseDirectories = true; panel.canChooseFiles = false; panel.canCreateDirectories = true; panel.prompt = "Move here"
            NSApp.activate(ignoringOtherApps: true)
            guard panel.runModal() == .OK, let dir = panel.url else { return JobResult(outcome: .partial, title: "Cancelled", subtitle: "", outputs: []) }
            var moved: [URL] = [], from: [URL] = [], failed: [String] = []
            for f in files {
                let dest = dir.appendingPathComponent(f.lastPathComponent)
                if FileManager.default.fileExists(atPath: dest.path) { failed.append("\(f.lastPathComponent) already exists there"); continue }
                do { try FileManager.default.moveItem(at: f, to: dest); moved.append(dest); from.append(f) } catch { failed.append(error.localizedDescription) }
            }
            var result = JobRunner.summarize(recipe: Recipe(id: recipe.id, label: recipe.label, detail: "", ring: "", suffix: "moved", icon: nil, steps: []),
                                             total: files.count, outputs: moved, failures: failed, cancelled: false)
            result.movedFrom = from
            return result
        default:
            return JobResult(outcome: .failure, title: "Not available yet", subtitle: step.action, outputs: [])
        }
    }
}

// MARK: - History and Undo

struct HistoryEntry: Codable {
    struct Output: Codable {
        var path: String; var size: Int; var modified: Double
        var movedFrom: String? = nil   // Move to folder: the original path; Undo moves the file back there
    }
    var id: String
    var date: Date
    var title: String
    var outputs: [Output]
    var undone: Bool
}

final class HistoryStore {
    private(set) var entries: [HistoryEntry] = []
    private let url: URL = {
        let dir = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0].appendingPathComponent("ShiftDrop")
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir.appendingPathComponent("history.json")
    }()

    init() {
        if let data = try? Data(contentsOf: url) {
            let d = JSONDecoder(); d.dateDecodingStrategy = .iso8601
            entries = (try? d.decode([HistoryEntry].self, from: data)) ?? []
        }
    }

    private func save() {
        let e = JSONEncoder(); e.dateEncodingStrategy = .iso8601
        if let data = try? e.encode(Array(entries.suffix(200))) { try? data.write(to: url, options: .atomic) }
    }

    /// A finished run, when it left something Undo can take back: the files it made (Duplicate's copies too), or the
    /// files Move to folder moved. The other file actions (Copy, Float, Show in Finder...) hand back the dropped files
    /// themselves, which Undo must never send to the Trash, so they are not recorded.
    func record(_ recipe: Recipe, _ result: JobResult) {
        let action = recipe.steps.first?.action ?? ""
        guard !action.hasPrefix("file.") || action == "file.duplicate" || action == "file.move" else { return }
        record(title: "\(recipe.label): \(result.title)", outputs: result.outputs, movedFrom: action == "file.move" ? result.movedFrom : [])
    }

    func record(title: String, outputs: [URL], movedFrom: [URL] = []) {
        guard !outputs.isEmpty else { return }
        let outs = outputs.enumerated().map { (i, u) -> HistoryEntry.Output in
            let v = try? u.resourceValues(forKeys: [.fileSizeKey, .contentModificationDateKey])
            return .init(path: u.path, size: v?.fileSize ?? 0, modified: v?.contentModificationDate?.timeIntervalSince1970 ?? 0,
                         movedFrom: i < movedFrom.count ? movedFrom[i].path : nil)
        }
        entries.append(HistoryEntry(id: UUID().uuidString, date: Date(), title: title, outputs: outs, undone: false))
        save()
    }

    var lastUndoable: HistoryEntry? { entries.last { !$0.undone } }

    /// History › Clear history: only the list goes; no file is touched.
    func clear() { entries.removeAll(); save() }

    /// Sends the outputs to the Trash. Refuses when one was edited since, so Undo never throws away your work.
    /// A moved file goes back where it was instead, never over something that is there now (as Undo.cpp on Windows).
    func undo(_ id: String) -> String {
        guard let i = entries.firstIndex(where: { $0.id == id }) else { return "Nothing to undo" }
        let fm = FileManager.default
        let plan = UndoPlan.make(entries[i].outputs, exists: { fm.fileExists(atPath: $0.path) }, info: { u in
            guard let v = try? u.resourceValues(forKeys: [.fileSizeKey, .contentModificationDateKey]) else { return nil }
            return (size: v.fileSize ?? 0, modified: v.contentModificationDate?.timeIntervalSince1970 ?? 0)
        })
        if let refusal = plan.refusal { return refusal }
        var failures: [String] = []
        for m in plan.moveBack {   // moveItem refuses an existing destination, so nothing is replaced
            do { try fm.moveItem(at: m.from, to: m.to) } catch { failures.append("\(m.from.lastPathComponent): \(error.localizedDescription)") }
        }
        for u in plan.trash {
            do { try fm.trashItem(at: u, resultingItemURL: nil) } catch { failures.append("\(u.lastPathComponent): \(error.localizedDescription)") }
        }
        if let first = failures.first { return "Not undone: \(first)" }   // what did go back is skipped as gone next time
        entries[i].undone = true
        save()
        return "Undone: \(entries[i].title)"
    }
}

/// What Undo does with a run's files, decided before any is touched: the files it made go to the Trash (unless one was
/// changed since: then nothing happens), the files it moved go back where they were (unless something new is there now:
/// then nothing happens either). Files no longer where the run left them are skipped. Pure: the file system is asked
/// through `exists` and `info` (size and modification time, nil when the file is gone).
struct UndoPlan: Equatable {
    struct Move: Equatable { var from: URL; var to: URL }
    var trash: [URL] = []
    var moveBack: [Move] = []
    var refusal: String?

    static func make(_ outputs: [HistoryEntry.Output], exists: (URL) -> Bool, info: (URL) -> (size: Int, modified: Double)?) -> UndoPlan {
        var plan = UndoPlan()
        for o in outputs {
            let u = URL(fileURLWithPath: o.path)
            guard let now = info(u) else { continue }   // already gone
            if let from = o.movedFrom {
                let back = URL(fileURLWithPath: from)
                if exists(back) { return UndoPlan(refusal: "Not undone: there is a new \(back.lastPathComponent) where the original was") }
                plan.moveBack.append(Move(from: u, to: back))
            } else {
                if now.size != o.size || abs(now.modified - o.modified) > 1 { return UndoPlan(refusal: "Not undone: \(u.lastPathComponent) was changed since") }
                plan.trash.append(u)
            }
        }
        return plan
    }
}
