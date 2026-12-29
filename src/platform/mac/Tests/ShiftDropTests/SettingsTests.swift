import XCTest
@testable import ShiftDrop

final class WheelSizingTests: XCTestCase {
    func testClampKeepsFiftyToThreeHundred() {
        XCTAssertEqual(WheelSizing.clamp(10), 50)
        XCTAssertEqual(WheelSizing.clamp(115), 115)
        XCTAssertEqual(WheelSizing.clamp(400), 300)
    }

    func testAutoFollowsScreenHeightWithinLimits() {
        XCTAssertEqual(WheelSizing.autoScale(screenHeight: 900), 1, accuracy: 0.0001)
        XCTAssertEqual(WheelSizing.autoScale(screenHeight: 500), 0.9, accuracy: 0.0001)
        XCTAssertEqual(WheelSizing.autoScale(screenHeight: 2000), 1.3, accuracy: 0.0001)
        XCTAssertEqual(WheelSizing.autoScale(screenHeight: 0), 1, accuracy: 0.0001)
    }

    func testScaleOfAPercentIsClamped() {
        XCTAssertEqual(WheelSizing.scale(.percent(250), screenHeight: 900), 2.5, accuracy: 0.0001)
        XCTAssertEqual(WheelSizing.scale(.percent(20), screenHeight: 900), 0.5, accuracy: 0.0001)
        XCTAssertEqual(WheelSizing.scale(.auto, screenHeight: 1080), 1.2, accuracy: 0.0001)
    }

    func testMenuIndexMatchesThePresets() {
        XCTAssertEqual(WheelSizing.menuIndex(.auto), 0)
        XCTAssertEqual(WheelSizing.menuIndex(.percent(85)), 1)
        XCTAssertEqual(WheelSizing.menuIndex(.percent(100)), 2)
        XCTAssertEqual(WheelSizing.menuIndex(.percent(120)), 3)
        XCTAssertNil(WheelSizing.menuIndex(.percent(115)))
    }
}

final class PrefsTests: XCTestCase {
    private var saved: UserDefaults!
    private var suite = ""

    override func setUp() {
        super.setUp()
        saved = Prefs.store
        suite = "shiftdrop-tests-\(UUID().uuidString)"
        Prefs.store = UserDefaults(suiteName: suite)!
    }

    override func tearDown() {
        Prefs.store.removePersistentDomain(forName: suite)
        Prefs.store = saved
        super.tearDown()
    }

    func testDefaults() {
        XCTAssertEqual(Prefs.wheelSize, .auto)
        XCTAssertEqual(Prefs.style, .solid)
        XCTAssertEqual(Prefs.theme, .system)
        XCTAssertEqual(Prefs.naming, .parentheses)
        XCTAssertEqual(Prefs.accent, "system")
        XCTAssertEqual(Prefs.ocrLanguage, "")
        XCTAssertTrue(Prefs.finderShortcut)
        XCTAssertFalse(Prefs.shelfShown)
        XCTAssertEqual(Prefs.features, Features())
    }

    func testOldWheelScaleKeyIsReadAsAPercent() {
        Prefs.store.set(1.15, forKey: "wheelScale")   // what builds before the Settings window saved
        XCTAssertEqual(Prefs.wheelSize, .percent(115))
    }

    func testWheelSizeRoundTripsAndClamps() {
        Prefs.wheelSize = .percent(400)
        XCTAssertEqual(Prefs.wheelSize, .percent(300))
        XCTAssertEqual(Prefs.store.double(forKey: "wheelScale"), 3, accuracy: 0.0001)
        Prefs.wheelSize = .auto
        XCTAssertEqual(Prefs.wheelSize, .auto)
        Prefs.wheelSize = .percent(150)
        XCTAssertEqual(Prefs.wheelSize, .percent(150))
    }

    func testUnknownValuesFallBackToDefaults() {
        Prefs.store.set("frosted", forKey: "style")
        Prefs.store.set("sepia", forKey: "theme")
        Prefs.store.set("dots", forKey: "outputNaming")
        XCTAssertEqual(Prefs.style, .solid)
        XCTAssertEqual(Prefs.theme, .system)
        XCTAssertEqual(Prefs.naming, .parentheses)
    }

    func testAccentKeyIsTheOneEarlierBuildsUsed() {
        Prefs.store.set("Tide", forKey: "accent")
        XCTAssertEqual(Prefs.accent, "tide")
    }

    func testFeaturesRoundTripAndKeepOneSection() {
        Prefs.features = Features(sectionsOff: ["tools"], slicesOff: ["to-png"])
        XCTAssertEqual(Prefs.features, Features(sectionsOff: ["tools"], slicesOff: ["to-png"]))
        Prefs.features = Features(sectionsOff: ["convert", "tools", "reduce", "files"], slicesOff: [])
        XCTAssertTrue(Prefs.features.sectionOn("convert"))   // a wheel with no section cannot open
        XCTAssertFalse(Prefs.features.sectionOn("files"))
    }
}

final class FeaturesTests: XCTestCase {
    func testEverythingIsOnByDefault() {
        let f = Features()
        XCTAssertTrue(f.sectionOn("convert"))
        XCTAssertTrue(f.sectionOn("files"))
    }

    func testNormalizedTurnsTheFirstSectionBackOn() {
        let all = ["convert", "tools", "reduce", "files"]
        let f = Features(sectionsOff: Set(all), slicesOff: []).normalized(sections: all)
        XCTAssertEqual(f.sectionsOff, ["tools", "reduce", "files"])
        let some = Features(sectionsOff: ["tools"], slicesOff: [])
        XCTAssertEqual(some.normalized(sections: all), some)
    }
}

final class OutputNamingTests: XCTestCase {
    func testEachStyle() {
        XCTAssertEqual(OutputNaming.parentheses.name(stem: "photo", suffix: "converted", ext: "jpg", n: 1), "photo (converted).jpg")
        XCTAssertEqual(OutputNaming.parentheses.name(stem: "photo", suffix: "converted", ext: "jpg", n: 2), "photo (converted 2).jpg")
        XCTAssertEqual(OutputNaming.dash.name(stem: "photo", suffix: "no metadata", ext: "jpg", n: 1), "photo-no-metadata.jpg")
        XCTAssertEqual(OutputNaming.dash.name(stem: "photo", suffix: "converted", ext: "jpg", n: 3), "photo-converted-3.jpg")
        XCTAssertEqual(OutputNaming.underscore.name(stem: "photo", suffix: "no metadata", ext: "jpg", n: 2), "photo_no_metadata_2.jpg")
        XCTAssertEqual(OutputNaming.subfolder.name(stem: "photo", suffix: "converted", ext: "jpg", n: 1), "photo.jpg")
        XCTAssertEqual(OutputNaming.subfolder.name(stem: "photo", suffix: "converted", ext: "jpg", n: 2), "photo (2).jpg")
    }

    func testEmptySuffixAndNoExtension() {
        XCTAssertEqual(OutputNaming.parentheses.name(stem: "Archive", suffix: "", ext: "zip", n: 1), "Archive.zip")
        XCTAssertEqual(OutputNaming.parentheses.name(stem: "Archive", suffix: "", ext: "zip", n: 2), "Archive (2).zip")
        XCTAssertEqual(OutputNaming.dash.name(stem: "Archive", suffix: "", ext: "zip", n: 2), "Archive-2.zip")
        XCTAssertEqual(OutputNaming.parentheses.name(stem: "folder", suffix: "zipped", ext: "", n: 1), "folder (zipped)")
    }

    func testSubfolderIsAddedOnce() {
        let base = URL(fileURLWithPath: "/tmp/pictures")
        XCTAssertEqual(OutputNaming.subfolder.folder(base, create: false).path, "/tmp/pictures/ShiftDrop")
        XCTAssertEqual(OutputNaming.subfolder.folder(base.appendingPathComponent("ShiftDrop"), create: false).path, "/tmp/pictures/ShiftDrop")
        XCTAssertEqual(OutputNaming.dash.folder(base, create: false).path, "/tmp/pictures")
    }

    func testSettingsLabels() {
        XCTAssertEqual(OutputNaming.allCases.map { $0.title }, ["photo (converted).jpg", "photo-converted.jpg", "photo_converted.jpg", "ShiftDrop folder"])
        XCTAssertEqual(OutputNaming.subfolder.example, "photo.jpg  \u{2192}  ShiftDrop/photo.jpg")
    }
}

final class HistoryModelTests: XCTestCase {
    private var calendar: Calendar = {
        var c = Calendar(identifier: .gregorian)
        c.timeZone = TimeZone(identifier: "UTC")!
        return c
    }()

    private func date(_ y: Int, _ mo: Int, _ d: Int, _ h: Int, _ mi: Int) -> Date {
        calendar.date(from: DateComponents(year: y, month: mo, day: d, hour: h, minute: mi))!
    }

    private var now: Date { date(2026, 10, 21, 14, 31) }

    private func row(_ id: String, _ when: Date, _ action: String, _ files: [String], undone: Bool = false) -> HistoryRow {
        HistoryRow(id: id, date: when, action: action, result: "Converted \(files.count) files", files: files, undone: undone)
    }

    func testSplitTitle() {
        XCTAssertEqual(HistoryModel.split("To PNG: Converted 3 files").action, "To PNG")
        XCTAssertEqual(HistoryModel.split("To PNG: Converted 3 files").result, "Converted 3 files")
        XCTAssertEqual(HistoryModel.split("Undone").action, "Undone")
        XCTAssertEqual(HistoryModel.split("Undone").result, "")
    }

    func testSearchNeedsEveryWordInTheActionOrAFileName() {
        let r = row("1", now, "To PNG", ["/Users/a/Holiday/beach.heic"])
        XCTAssertTrue(HistoryModel.matches(r, HistoryFilter(search: "png beach"), now: now, calendar: calendar))
        XCTAssertFalse(HistoryModel.matches(r, HistoryFilter(search: "png holiday"), now: now, calendar: calendar))   // folders don't count
        XCTAssertFalse(HistoryModel.matches(r, HistoryFilter(search: "jpg"), now: now, calendar: calendar))
        XCTAssertTrue(HistoryModel.matches(r, HistoryFilter(search: "  "), now: now, calendar: calendar))
    }

    func testActionAndPeriodFilters() {
        let today = row("1", date(2026, 10, 21, 0, 5), "To PNG", ["/a.png"])
        let sixDays = row("2", date(2026, 10, 15, 9, 0), "To JPG", ["/b.jpg"])
        let sevenDays = row("3", date(2026, 10, 14, 23, 59), "To PNG", ["/c.png"])
        let rows = [sevenDays, today, sixDays]
        XCTAssertEqual(HistoryModel.apply(rows, HistoryFilter(), now: now, calendar: calendar).map { $0.id }, ["1", "2", "3"])
        XCTAssertEqual(HistoryModel.apply(rows, HistoryFilter(period: .today), now: now, calendar: calendar).map { $0.id }, ["1"])
        XCTAssertEqual(HistoryModel.apply(rows, HistoryFilter(period: .week), now: now, calendar: calendar).map { $0.id }, ["1", "2"])
        XCTAssertEqual(HistoryModel.apply(rows, HistoryFilter(action: "To PNG"), now: now, calendar: calendar).map { $0.id }, ["1", "3"])
    }

    func testActionsAreUniqueAndSorted() {
        let rows = [row("1", now, "to webp", []), row("2", now, "To PNG", []), row("3", now, "to webp", []), row("4", now, "", [])]
        XCTAssertEqual(HistoryModel.actions(rows), ["To PNG", "to webp"])
    }

    func testWhenText() {
        XCTAssertEqual(HistoryModel.whenText(date(2026, 10, 21, 14, 31), now: now, calendar: calendar), "Just now")
        XCTAssertEqual(HistoryModel.whenText(date(2026, 10, 21, 14, 26), now: now, calendar: calendar), "5 min ago")
        XCTAssertEqual(HistoryModel.whenText(date(2026, 10, 21, 11, 20), now: now, calendar: calendar), "3 h ago")
        XCTAssertEqual(HistoryModel.whenText(date(2026, 10, 20, 9, 5), now: now, calendar: calendar), "Yesterday 09:05")
        XCTAssertEqual(HistoryModel.whenText(date(2026, 3, 2, 8, 0), now: now, calendar: calendar), "2 Mar 08:00")
        XCTAssertEqual(HistoryModel.whenText(date(2025, 12, 31, 22, 0), now: now, calendar: calendar), "31 Dec 2025")
    }

    func testRowTexts() {
        let one = row("1", now, "To PNG", ["/x/photo (converted).png"])
        let three = row("2", now, "To PNG", ["/x/a.png", "/x/b.png", "/x/c.png"], undone: true)
        XCTAssertEqual(HistoryModel.filesText(one), "photo (converted).png")
        XCTAssertEqual(HistoryModel.filesText(three), "a.png and 2 more")
        XCTAssertEqual(HistoryModel.resultText(one), "Converted 1 files")
        XCTAssertEqual(HistoryModel.resultText(three), "Undone")
        XCTAssertTrue(HistoryModel.canUndo(one))
        XCTAssertFalse(HistoryModel.canUndo(three))
        XCTAssertEqual(HistoryModel.statusText(shown: 0, total: 0), "Nothing here yet: every file job shows up here.")
        XCTAssertEqual(HistoryModel.statusText(shown: 0, total: 4), "No run matches the search and filters.")
        XCTAssertEqual(HistoryModel.statusText(shown: 2, total: 4), "2 of 4 runs")
        XCTAssertEqual(HistoryModel.clearedText(1), "Cleared 1 run. No file was changed.")
    }
}

final class FinderSelectionTests: XCTestCase {
    func testParseOnePathPerLine() {
        let urls = FinderSelection.parse("/Users/a/one.png\n/Users/a/two words.jpg\n\n/Users/a/Folder/\n")
        XCTAssertEqual(urls.map { $0.path }, ["/Users/a/one.png", "/Users/a/two words.jpg", "/Users/a/Folder"])
        XCTAssertTrue(FinderSelection.parse("").isEmpty)
    }
}

final class WheelPageTests: XCTestCase {
    /// Settings › Wheel never shows two boxes with the same name in a section.
    func testEverySliceHasItsOwnName() {
        for section in WheelContents.sections {
            let recipes = RecipeStore.all.filter { $0.ring == section.key }
            let names = SettingsWindowController.names(of: recipes)
            XCTAssertEqual(names.count, recipes.count)
            let twice = Dictionary(grouping: names, by: { $0 }).filter { $0.value.count > 1 }.keys.sorted()
            XCTAssertEqual(twice, [], section.title)
        }
    }
}
