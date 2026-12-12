// TouchTargetSheetsTests — his ruling 12-11, the independent review's B1: a presented sheet or popover is its own window, so
// the root's touch space never reaches it, and a target with no space takes no growth. Every `.sheet(`, `.popover(` and
// `.fullScreenCover(` in the app's sources must give what it presents its own `.dsTouchSpace()`, or the 44 pt touch areas
// inside it never grow (TouchTarget44HostedTests hosts Library › Settings as its sheet presents it).
import XCTest
@testable import TopOptFlows

final class TouchTargetSheetsTests: XCTestCase {

    /// The text of the closure a presentation call at `start` presents: past the call's (…) to its trailing { … }.
    private func presented(_ code: String, from start: String.Index) -> String? {
        var i = start
        guard let open = code[i...].firstIndex(of: "(") else { return nil }
        i = open
        var depth = 0
        while i < code.endIndex {   // the arguments
            let c = code[i]
            if c == "(" { depth += 1 } else if c == ")" { depth -= 1; if depth == 0 { break } }
            i = code.index(after: i)
        }
        guard i < code.endIndex, let brace = code[i...].firstIndex(of: "{"),
              code[code.index(after: i)..<brace].allSatisfy(\.isWhitespace) else { return nil }   // a trailing closure only
        var j = brace
        depth = 0
        while j < code.endIndex {   // the content closure
            let c = code[j]
            if c == "{" { depth += 1 } else if c == "}" { depth -= 1; if depth == 0 { return String(code[brace...j]) } }
            j = code.index(after: j)
        }
        return nil
    }

    func testEveryPresentedSheetAndPopoverHasItsOwnTouchSpace() throws {
        var checked = 0
        var missing: [String] = []
        for module in ["TopOptFlows", "TopOptDesign"] {
            let dir = FlexibleSource.url("", module: module)
            for name in try FileManager.default.contentsOfDirectory(atPath: dir.path).sorted() where name.hasSuffix(".swift") {
                let code = try FlexibleSource.code(name, module: module)
                for call in [".sheet(", ".popover(", ".fullScreenCover("] {
                    var from = code.startIndex
                    while let r = code.range(of: call, range: from..<code.endIndex) {
                        from = r.upperBound
                        checked += 1
                        let line = code[..<r.lowerBound].filter { $0 == "\n" }.count + 1
                        guard let body = presented(code, from: r.lowerBound) else { missing.append("\(name):\(line) (unread)"); continue }
                        if !body.contains(".dsTouchSpace()") { missing.append("\(name):\(line)") }
                    }
                }
            }
        }
        XCTAssertGreaterThanOrEqual(checked, 11, "premise: the app's presented sheets and popovers are read")
        XCTAssertEqual(missing, [], "★ a sheet or popover with no touch space of its own: its targets never grow")
    }
}
