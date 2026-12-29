import XCTest
@testable import ShiftDrop

// The pure parts of the PDF editors: the page plan, page geometry, redaction geometry, personal details,
// the editor shell's undo stack, the page grid's layout and the marks the page tools make.

final class PagePlanTests: XCTestCase {
    private func refs(_ plan: [PageRef]) -> [String] { plan.map { "\($0.file).\($0.page)" } }

    func testAllPagesFileByFile() {
        XCTAssertEqual(refs(PagePlan.all([2, 1])), ["0.0", "0.1", "1.0"])
        XCTAssertEqual(refs(PagePlan.all([2, 1, 2], order: [2, 0])), ["2.0", "2.1", "0.0", "0.1"])
        XCTAssertEqual(PagePlan.all([0, -1]).count, 0)
    }

    func testMoveKeepsTheSelectionTogetherInOrder() {
        var items = [0, 1, 2, 3, 4]
        XCTAssertEqual(PagePlan.move(&items, selection: [3, 1], before: 0), [0, 1])
        XCTAssertEqual(items, [1, 3, 0, 2, 4])

        items = [0, 1, 2, 3, 4]
        XCTAssertEqual(PagePlan.move(&items, selection: [1, 3], before: 5), [3, 4])
        XCTAssertEqual(items, [0, 2, 4, 1, 3])

        items = [0, 1, 2, 3, 4]
        XCTAssertEqual(PagePlan.move(&items, selection: [0], before: 2), [1])
        XCTAssertEqual(items, [1, 0, 2, 3, 4])

        items = [0, 1, 2]
        XCTAssertEqual(PagePlan.move(&items, selection: [7], before: 0), [])
        XCTAssertEqual(items, [0, 1, 2])
    }

    func testRotateWrapsBothWays() {
        var plan = PagePlan.all([3])
        PagePlan.rotate(&plan, selection: [0, 2], degrees: -90)
        XCTAssertEqual(plan.map(\.rotation), [270, 0, 270])
        PagePlan.rotate(&plan, selection: [0], degrees: 180)
        XCTAssertEqual(plan[0].rotation, 90)
    }

    func testDuplicatePutsEachCopyAfterItsPage() {
        var plan = PagePlan.all([3])
        plan[2].rotation = 90
        XCTAssertEqual(PagePlan.duplicate(&plan, selection: [2, 0]), [1, 4])
        XCTAssertEqual(refs(plan), ["0.0", "0.0", "0.1", "0.2", "0.2"])
        XCTAssertEqual(plan[4].rotation, 90)
    }

    func testRemoveReturnsTheNextFocus() {
        var items = [0, 1, 2, 3, 4]
        XCTAssertEqual(PagePlan.remove(&items, selection: [1, 2]), 1)
        XCTAssertEqual(items, [0, 3, 4])
        XCTAssertEqual(PagePlan.remove(&items, selection: [2]), 1)
        XCTAssertNil(PagePlan.remove(&items, selection: [0, 1]))
        XCTAssertTrue(items.isEmpty)
    }

    func testInsertRevertAndEditedCount() {
        var plan = PagePlan.all([2])
        plan[1].edits.covers = [CGRect(x: 0, y: 0, width: 10, height: 10)]
        XCTAssertEqual(PagePlan.editedCount(plan), 1)
        XCTAssertEqual(PagePlan.insert(&plan, PagePlan.all([0, 2]), at: 1), [1, 2])
        XCTAssertEqual(refs(plan), ["0.0", "1.0", "1.1", "0.1"])
        PagePlan.revert(&plan, selection: [3])
        XCTAssertEqual(PagePlan.editedCount(plan), 0)
        XCTAssertEqual(PagePlan.insert(&plan, [PageRef(file: 0, page: 0)], at: 99), [4])
    }

    func testInListOrderRenumbersFilesAndDropsTheOnesLeftOut() {
        let plan = PagePlan.all([1, 1, 1])
        XCTAssertEqual(PagePlan.inListOrder(plan, order: [2, 0]).map(\.file), [1, 0])
    }

    func testSavedText() {
        XCTAssertEqual(PagePlan.savedText(pages: 1, edited: 0, merged: 0), "Saved 1 page")
        XCTAssertEqual(PagePlan.savedText(pages: 12, edited: 2, merged: 0), "Saved 12 pages, 2 edited")
        XCTAssertEqual(PagePlan.savedText(pages: 20, edited: 0, merged: 3), "Merged 3 PDFs into 20 pages")
        XCTAssertEqual(PagePlan.savedText(pages: 4, edited: 1, merged: 2, noun: "files"), "Merged 2 files into 4 pages, 1 edited")
    }
}

final class PageGeometryTests: XCTestCase {
    private func assertPoint(_ p: CGPoint, _ x: CGFloat, _ y: CGFloat, file: StaticString = #filePath, line: UInt = #line) {
        XCTAssertEqual(p.x, x, accuracy: 0.001, file: file, line: line)
        XCTAssertEqual(p.y, y, accuracy: 0.001, file: file, line: line)
    }

    func testTurnMovesTheCornersClockwise() {
        let size = CGSize(width: 100, height: 200)
        let t90 = PageGeometry.turn(size: size, rotation: 90)
        assertPoint(CGPoint.zero.applying(t90), 200, 0)                          // top-left to top-right
        assertPoint(CGPoint(x: 100, y: 200).applying(t90), 0, 100)               // bottom-right to bottom-left
        assertPoint(CGPoint.zero.applying(PageGeometry.turn(size: size, rotation: 180)), 100, 200)
        assertPoint(CGPoint.zero.applying(PageGeometry.turn(size: size, rotation: 270)), 0, 100)
        assertPoint(CGPoint(x: 3, y: 4).applying(PageGeometry.turn(size: size, rotation: -360)), 3, 4)
        XCTAssertEqual(PageGeometry.turnedSize(size, rotation: 270), CGSize(width: 200, height: 100))
        XCTAssertEqual(PageGeometry.turnedSize(size, rotation: 180), size)
    }

    func testPdfSpaceToTheTopLeftSpace() {
        let crop = CGRect(x: 10, y: 20, width: 100, height: 200)
        let t = PageGeometry.pdfToTopLeft(crop: crop, rotate: 0)
        assertPoint(CGPoint(x: 10, y: 220).applying(t), 0, 0)
        assertPoint(CGPoint(x: 110, y: 20).applying(t), 100, 200)
        let r = CGRect(x: 20, y: 200, width: 30, height: 10).applying(t)   // a word near the top
        XCTAssertEqual(r, CGRect(x: 10, y: 10, width: 30, height: 10))
        // A page with /Rotate 90 shows its crop box's top-left corner at the top-right.
        assertPoint(CGPoint(x: 10, y: 220).applying(PageGeometry.pdfToTopLeft(crop: crop, rotate: 90)), 200, 0)
    }

    func testFit() {
        XCTAssertEqual(PageGeometry.fit(CGSize(width: 100, height: 200), in: CGSize(width: 100, height: 100)), 0.5)
        XCTAssertEqual(PageGeometry.fit(CGSize(width: 10, height: 10), in: CGSize(width: 100, height: 50), maxScale: 2), 2)
        XCTAssertEqual(PageGeometry.fit(.zero, in: CGSize(width: 10, height: 10)), 1)
    }
}

final class RedactionTests: XCTestCase {
    func testPixelRectRoundsOutwardsSoNoPartPixelSurvives() {
        let r = PageRedaction.pixelRect(CGRect(x: 10.2, y: 20.7, width: 5, height: 5), scale: 2, pixels: CGSize(width: 1000, height: 1000))
        XCTAssertEqual(r, CGRect(x: 20, y: 41, width: 11, height: 11))
        // Every pixel the cover touches is inside the rounded box.
        let exact = CGRect(x: 20.4, y: 41.4, width: 10, height: 10)
        XCTAssertTrue(r.contains(exact))
    }

    func testPixelRectStaysInsideThePicture() {
        let r = PageRedaction.pixelRect(CGRect(x: -5, y: 90, width: 20, height: 50), scale: 1, pixels: CGSize(width: 100, height: 100))
        XCTAssertEqual(r, CGRect(x: 0, y: 90, width: 15, height: 10))
        XCTAssertTrue(PageRedaction.pixelRect(CGRect(x: 200, y: 200, width: 5, height: 5), scale: 1, pixels: CGSize(width: 100, height: 100)).isNull)
    }

    func testScaleIs200DpiUpTo4800Pixels() {
        XCTAssertEqual(PageRedaction.scale(for: CGSize(width: 612, height: 792)), 200.0 / 72, accuracy: 0.0001)
        let big = CGSize(width: 2000, height: 3000)
        XCTAssertEqual(3000 * PageRedaction.scale(for: big), 4800, accuracy: 0.01)
    }

    func testDragBoxesAndClicks() {
        let page = CGSize(width: 100, height: 100)
        XCTAssertEqual(PageRedaction.box(from: CGPoint(x: 60, y: 40), to: CGPoint(x: 10, y: 10), page: page), CGRect(x: 10, y: 10, width: 50, height: 30))
        XCTAssertEqual(PageRedaction.box(from: CGPoint(x: 90, y: 90), to: CGPoint(x: 150, y: 120), page: page), CGRect(x: 90, y: 90, width: 10, height: 10))
        XCTAssertFalse(PageRedaction.isCover(PageRedaction.box(from: CGPoint(x: 5, y: 5), to: CGPoint(x: 6, y: 5), page: page)))
        XCTAssertTrue(PageRedaction.isCover(CGRect(x: 0, y: 0, width: 2, height: 2)))
    }

    func testFoundTextBecomesPaddedMergedCovers() {
        let page = CGSize(width: 200, height: 200)
        let covers = PageRedaction.covers(for: [CGRect(x: 10, y: 10, width: 20, height: 10), CGRect(x: 31, y: 10, width: 20, height: 10),
                                            CGRect(x: 100, y: 100, width: 10, height: 10), .null],
                                      pad: 1, page: page)
        XCTAssertEqual(covers.count, 2)
        XCTAssertEqual(covers[0], CGRect(x: 9, y: 9, width: 43, height: 12))
        XCTAssertEqual(covers[1], CGRect(x: 99, y: 99, width: 12, height: 12))
    }
}

final class PersonalInfoTests: XCTestCase {
    private func kinds(_ text: String) -> [PersonalInfo.Kind] { PersonalInfo.find(in: text).map(\.kind) }

    func testFindsEachKind() {
        XCTAssertEqual(kinds("Mail jane.doe@example.com or call +44 20 7946 0958."), [.email, .phone])
        XCTAssertEqual(kinds("Card 4111 1111 1111 1111 expires soon"), [.card])
        XCTAssertEqual(kinds("IBAN GB82 WEST 1234 5698 7654 32."), [.iban])
    }

    func testRangesCoverTheMatch() {
        let text = "Write to a@b.co today"
        let m = PersonalInfo.find(in: text)
        XCTAssertEqual(m.count, 1)
        XCTAssertEqual((text as NSString).substring(with: m[0].range), "a@b.co")
    }

    func testDatesShortNumbersAndBadChecksumsAreLeftAlone() {
        XCTAssertEqual(kinds("Born 1990-01-01, room 1234"), [])
        XCTAssertFalse(PersonalInfo.luhnValid("4111 1111 1111 1112"))
        XCTAssertTrue(PersonalInfo.luhnValid("4111-1111-1111-1111"))
        XCTAssertFalse(PersonalInfo.ibanValid("GB82 WEST 1234 5698 7654 33"))
        XCTAssertTrue(PersonalInfo.ibanValid("gb82west12345698765432"))
    }
}

final class UndoStackTests: XCTestCase {
    func testUndoRedoWalkTheSnapshots() {
        let s = UndoStack(1)
        XCTAssertFalse(s.canUndo)
        s.push(2)
        s.push(3)
        XCTAssertTrue(s.hasChanges)
        XCTAssertEqual(s.undo(), 2)
        XCTAssertEqual(s.undo(), 1)
        XCTAssertNil(s.undo())
        XCTAssertEqual(s.redo(), 2)
        XCTAssertTrue(s.canRedo)
        s.push(9)   // a new edit drops what Redo had
        XCTAssertFalse(s.canRedo)
        XCTAssertEqual(s.current, 9)
    }

    func testPushIfChangedAndLimit() {
        let s = UndoStack("a", limit: 2)
        XCTAssertFalse(s.pushIfChanged("a"))
        XCTAssertTrue(s.pushIfChanged("b"))
        s.push("c")
        s.push("d")
        XCTAssertEqual(s.undo(), "c")
        XCTAssertEqual(s.undo(), "b")
        XCTAssertNil(s.undo())   // "a" fell off the bottom
        s.reset("z")
        XCTAssertFalse(s.canUndo || s.canRedo)
        XCTAssertEqual(s.current, "z")
    }
}

final class PageGridLayoutTests: XCTestCase {
    private let grid = GridLayout()

    func testColumnsFramesAndHeight() {
        XCTAssertEqual(grid.columns(width: 700), 4)
        XCTAssertEqual(grid.columns(width: 10), 1)
        XCTAssertEqual(grid.frame(5, width: 700).origin, CGPoint(x: 178, y: 224))
        XCTAssertEqual(grid.height(count: 6, width: 700), 436)
        XCTAssertEqual(grid.height(count: 0, width: 700), 32)
    }

    func testHitTestingSkipsTheGaps() {
        XCTAssertEqual(grid.index(at: CGPoint(x: 180, y: 230), count: 6, width: 700), 5)
        XCTAssertNil(grid.index(at: CGPoint(x: 170, y: 230), count: 6, width: 700))
        XCTAssertNil(grid.index(at: CGPoint(x: 400, y: 230), count: 6, width: 700))   // past the last page
    }

    func testInsertionIsTheNearestGap() {
        XCTAssertEqual(grid.insertion(at: CGPoint(x: 175, y: 300), count: 6, width: 700), 5)
        XCTAssertEqual(grid.insertion(at: CGPoint(x: 0, y: 0), count: 6, width: 700), 0)
        XCTAssertEqual(grid.insertion(at: CGPoint(x: 690, y: 900), count: 6, width: 700), 6)
    }
}

final class MarkupTests: XCTestCase {
    private let page = CGSize(width: 600, height: 800)

    func testShapesNeedADragAndTicksDoNot() {
        let a = CGPoint(x: 50, y: 50)
        XCTAssertNil(Markup.make(.box, from: a, to: a, stroke: [], color: 0, signature: nil, page: page))
        XCTAssertEqual(Markup.make(.box, from: CGPoint(x: 10, y: 10), to: CGPoint(x: 60, y: 40), stroke: [], color: 0, signature: nil, page: page)?.rect,
                       CGRect(x: 10, y: 10, width: 50, height: 30))
        let tick = Markup.make(.tick, from: a, to: a, stroke: [], color: 0, signature: nil, page: page)
        XCTAssertEqual(tick?.kind, .tick)
        XCTAssertEqual(tick?.rect, CGRect(x: 42, y: 42, width: 16, height: 16))
        XCTAssertNil(Markup.make(.arrow, from: a, to: CGPoint(x: 52, y: 51), stroke: [], color: 0, signature: nil, page: page))
        XCTAssertEqual(Markup.make(.arrow, from: a, to: CGPoint(x: 90, y: 50), stroke: [], color: 0, signature: nil, page: page)?.points.count, 2)
    }

    func testPenAndHighlighter() {
        let stroke = [CGPoint(x: 1, y: 2), CGPoint(x: 5, y: 9)]
        let pen = Markup.make(.pen, from: stroke[0], to: stroke[1], stroke: stroke, color: 0x123456, signature: nil, page: page)
        XCTAssertEqual(pen?.color, 0x123456)
        XCTAssertEqual(pen?.rect, CGRect(x: 1, y: 2, width: 4, height: 7))
        let marker = Markup.make(.highlighter, from: stroke[0], to: stroke[1], stroke: stroke, color: 0x123456, signature: nil, page: page)
        XCTAssertEqual(marker?.color, MarkupTool.highlighterColor)
        XCTAssertEqual(marker?.width, 14)
    }

    func testSignaturePlacementKeepsItsShape() {
        let sig = Signature.strokes([[CGPoint(x: 0, y: 0), CGPoint(x: 1, y: 1)]], aspect: 4)
        let clicked = Markup.make(.signature, from: CGPoint(x: 100, y: 100), to: CGPoint(x: 100, y: 100), stroke: [], color: 0, signature: sig, page: page)
        XCTAssertEqual(clicked?.rect, CGRect(x: 20, y: 80, width: 160, height: 40))
        XCTAssertNil(Markup.make(.signature, from: .zero, to: .zero, stroke: [], color: 0, signature: nil, page: page))
        XCTAssertEqual(SignatureInk.placedSize(.typed("Ann"), width: 70), CGSize(width: 70, height: 20))
    }

    func testHitFindsTheTopmostMark() {
        let marks = [PageMark(kind: .box, rect: CGRect(x: 0, y: 0, width: 100, height: 100)),
                     PageMark(kind: .text, rect: CGRect(x: 40, y: 40, width: 20, height: 20), text: "x")]
        XCTAssertEqual(Markup.hit(marks, at: CGPoint(x: 50, y: 50)), 1)
        XCTAssertEqual(Markup.hit(marks, at: CGPoint(x: 10, y: 10)), 0)
        XCTAssertNil(Markup.hit(marks, at: CGPoint(x: 300, y: 300)))
        let moved = Markup.moved(PageMark(kind: .arrow, rect: .zero, points: [.zero, CGPoint(x: 1, y: 1)]), by: CGVector(dx: 2, dy: 3))
        XCTAssertEqual(moved.points, [CGPoint(x: 2, y: 3), CGPoint(x: 3, y: 4)])
    }

    func testTextBoxesStartAt32Points() {
        XCTAssertEqual(PageMark(kind: .text, rect: .zero).size, 32)
        let r = Markup.textRect("Hi", at: CGPoint(x: 10, y: 100), size: 32, measured: CGSize(width: 30.2, height: 38.4))
        XCTAssertEqual(r, CGRect(x: 10, y: 100 - 32 * 0.6, width: 35, height: 39))
    }

    func testSignatureInkIsTrimmedToAUnitBox() {
        guard case .strokes(let s, let aspect)? = SignatureInk.normalize([[CGPoint(x: 10, y: 10), CGPoint(x: 50, y: 30)], []], margin: 0) else {
            return XCTFail("no signature")
        }
        XCTAssertEqual(s, [[CGPoint(x: 0, y: 0), CGPoint(x: 1, y: 1)]])
        XCTAssertEqual(aspect, 2)
        XCTAssertNil(SignatureInk.normalize([]))
        XCTAssertNil(SignatureInk.normalize([[]]))
    }
}

final class PdfSlicesTests: XCTestCase {
    func testPagesAndEditAreOnTheMac() {
        XCTAssertEqual(RecipeStore.find("pdf-organize")?.icon, "square.grid.2x2")
        XCTAssertEqual(RecipeStore.find("pdf-organize")?.suffix, "organized")
        XCTAssertEqual(RecipeStore.find("pdf-edit")?.steps.first?.action, "pdf.edit")
        XCTAssertEqual(RecipeStore.find("pdf-edit")?.suffix, "edited")
        XCTAssertTrue(PdfEditors.actions.isSuperset(of: ["pdf.organize", "pdf.edit", "pdf.merge"]))
        XCTAssertNotNil(Actions.editor(for: "pdf.merge"))
        XCTAssertNil(Actions.editor(for: "pdf.compress"))
    }
}
