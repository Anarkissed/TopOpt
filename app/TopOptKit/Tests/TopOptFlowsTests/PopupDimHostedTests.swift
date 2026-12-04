// ★ Track "Loads and lists" step 3 (his go 2026-11-30, plan §3): a pop-up's dim covers the whole screen, the bottom bar and
// its hint line included. The dim was framed to its reader's size, and the reader measured the safe area only, so the strips
// the workspace draws into (the iPad's home-bar inset at the bottom, the status bar at the top) stayed bright. Hosted on the
// Mac: a safe-area inset stands in for the iPad's. Red control (`AppPopupLayer.controlSafeAreaDim`): the old dim is the
// insets shorter than the window.
#if canImport(AppKit)
import XCTest
import SwiftUI
import AppKit
@testable import TopOptFlows

@MainActor
final class PopupDimHostedTests: XCTestCase {

    final class Seen { var chrome: [String: CGRect] = [:] }
    let size = CGSize(width: 1000, height: 700)
    let inset: CGFloat = 40

    private func dim() throws -> (dim: CGRect, card: CGRect) {
        let seen = Seen()
        let root = ZStack { Color.gray; AppPopupLayer() }
            .safeAreaInset(edge: .bottom, spacing: 0) { Color.clear.frame(height: inset) }   // the iPad's home-bar inset
            .safeAreaInset(edge: .top, spacing: 0) { Color.clear.frame(height: inset / 2) }  // its status bar
            .onPreferenceChange(ChromeKeepOutKey.self) { seen.chrome = $0 }
        let hv = NSHostingView(rootView: root)
        hv.sizingOptions = []
        hv.frame = CGRect(origin: .zero, size: size)
        _ = NSApplication.shared
        let w = NSWindow(contentRect: CGRect(x: -20000, y: -20000, width: size.width, height: size.height),
                         styleMask: [.borderless], backing: .buffered, defer: false)
        w.contentView = hv
        w.orderFrontRegardless()
        defer { w.orderOut(nil); w.contentView = nil }
        AppPopups.shared.show("That number won’t work", "Type a number from 1 to 10.")
        let end = Date().addingTimeInterval(1.5)
        while Date() < end { _ = RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.02)) }
        AppPopups.shared.current = nil
        return (try XCTUnwrap(seen.chrome["appPopupBackdrop"], "the dim is drawn"),
                try XCTUnwrap(seen.chrome["appPopup"], "the card is drawn"))
    }

    func testTheDimCoversTheWholeWindow() throws {
        addTeardownBlock { @MainActor in AppPopupLayer.controlSafeAreaDim = false; AppPopups.shared.current = nil }
        AppPopupLayer.controlSafeAreaDim = true
        let old = try dim()
        XCTAssertEqual(old.dim.height, size.height - inset * 1.5, accuracy: 1, "the control: the old dim stops at the insets")
        AppPopupLayer.controlSafeAreaDim = false
        let (d, card) = try dim()
        XCTAssertEqual(d.height, size.height, accuracy: 1, "★ top to bottom, the insets too: \(d)")
        XCTAssertEqual(d.width, size.width, accuracy: 1)
        XCTAssertEqual(d.minY, 0, accuracy: 1)
        XCTAssertTrue(d.contains(card), "the card sits on the dim")
    }
}
#endif
