// LatticeOptimizeRemovedHostedTests — release 30, stage 7 step 22 (his 12-10 ruling "Definitely A"): the Lattice page's
// Optimize-then-lattice (`requestRun(lattice: true)` from the Lattice stage: ⌃ "Optimize, then lattice", and the variant
// page's "Optimize from scratch" with its banner's "Optimize again") is gone. A shape comes to the Lattice stage by Send to
// Lattice (SendToLatticeHostedTests). Old projects and old lattices open unchanged. Real clicks, as every hosted test does.
//
// Kept (not named by him): Topology's own ⌃ "Optimize, then lattice" (TopologyOptimizeOnlyHostedTests), and the run path
// it uses.
#if canImport(AppKit) && canImport(MetalKit)
import XCTest
import SwiftUI
import AppKit
@testable import TopOptFlows
@testable import TopOptKit

@MainActor
final class LatticeOptimizeRemovedHostedTests: XCTestCase {
    final class Sent: @unchecked Sendable {
        private let lock = NSLock()
        private var all: [RunRequest] = []
        func add(_ r: RunRequest) { lock.lock(); all.append(r); lock.unlock() }
        var requests: [RunRequest] { lock.lock(); defer { lock.unlock() }; return all }
    }

    override func setUp() async throws {
        addTeardownBlock { @MainActor in RunModel.hostedTestRunner = nil }
    }

    /// His A1 lookalike as saved (an old project, his Top's face prism latticed), on the Lattice stage; `results`: with an
    /// old Topology result and its run's kept files.
    func latticeStage(results: Bool, _ sent: Sent) throws -> (AppBuildHost, ProjectModel, LatticeSettings) {
        let r = try FlexiblePressFixtures.a1Project(3, self, facePrism: true)
        let p = r.project
        p.lattice.flexible = nil
        p.lattice.chooseLatticeType(.structural)
        if let c = p.selection.groups.first(where: { $0.name == "Group C" }) { p.force.makeAnchor(c.id) }   // no group pending
        if results {
            p.run.restoreOutcome(SendToLatticeTests.remoteOutcome())
            p.relatticeArtifacts = RelatticeArtifacts(jobJSON: Data("{\"resolution\": 64}".utf8),
                                                      designBin: SendToLatticeTests.design(fractions: [0.5]))
        }
        let before = p.lattice
        RunModel.hostedTestRunner = { req, _, _ in sent.add(req); return AppBuildFixtures.outcome() }
        let h = AppBuildHost(WorkspacePlaceholder(model: r.app, project: p), size: AppBuildHost.landscape13, test: self)
        h.pump(3)
        try h.pickFromMenu("capsuleMenu", "Structural", what: "the stage menu")
        h.pump(1)
        return (h, p, before)
    }

    /// ★ The Lattice ⌃ no longer offers "Optimize, then lattice"; its other rows stay, in their order; nothing runs the ladder
    /// from here.
    func testTheLatticeArrowHasNoOptimizeThenLattice() throws {
        let sent = Sent()
        let (h, _, _) = try latticeStage(results: true, sent)
        let offered = try h.pickFromMenu("latticeSplitMore", "no such item", what: "the Lattice ⌃")
            .filter { !$0.replacingOccurrences(of: " [off]", with: "").isEmpty }
        XCTAssertFalse(offered.contains { $0.hasPrefix(TopologyRunCopy.optimizeThenLattice) }, "★ gone: \(offered)")
        for row in [LatticeSetupCopy.original, LatticeSetupCopy.optimizedResult, LatticeSetupCopy.previewOnly] {
            XCTAssertTrue(offered.contains { $0.hasPrefix(row) }, "★ \(row) stays: \(offered)")
        }
        XCTAssertFalse(offered.first { $0.hasPrefix(LatticeSetupCopy.optimizedResult) }?.hasSuffix("[off]") ?? true,
                       "★ an old result is still offered to lattice")
        XCTAssertTrue(sent.requests.isEmpty, "nothing ran")
    }

    /// ★ An old project and its old lattice open unchanged: the Lattice stage's corner is up, the lattice settings are the
    /// saved ones, and Topology's own ⌃ still holds its "Optimize, then lattice" (not named by him; kept).
    func testAnOldProjectAndItsLatticeOpenUnchanged() throws {
        let sent = Sent()
        let (h, p, before) = try latticeStage(results: true, sent)
        _ = try h.onScreen("latticeSplit", "★ the Lattice stage's corner")
        XCTAssertEqual(p.lattice, before, "★ the old lattice is the saved one, untouched by opening it")
        XCTAssertNotNil(p.relatticeArtifacts, "★ the old result's kept files are still there")
        XCTAssertEqual(p.run.outcome?.variants.count, 3, "★ the old result is still there")
        try h.pickFromMenu("capsuleMenu", "Topology", what: "back to Topology")
        h.pump(1)
        let topo = try h.pickFromMenu("topologySplitMore", "no such item", what: "Topology's ⌃")
        XCTAssertTrue(topo.contains { $0.hasPrefix(TopologyRunCopy.optimizeThenLattice) }, "kept on Topology: \(topo)")
    }

    /// The variant page and the code: no page Optimize, no banner tap to it, no ⌃ row — the run path stays for Topology's ⌃.
    func testThePageAndTheArrowLostTheirOptimizeAndTheRunPathStaysForTopology() throws {
        let page = try FlexibleSource.code("LatticePage.swift")
        XCTAssertFalse(page.contains("onOptimize"), "★ the variant page's Optimize from scratch")
        XCTAssertFalse(page.contains("baseCanOptimize"))
        XCTAssertTrue(page.contains("case .variantJobRefused: break"), "★ its banner's Optimize again")
        let ws = try FlexibleSource.code("WorkspacePlaceholder.swift")
        XCTAssertFalse(ws.contains("lattice-split-optimize"), "★ the Lattice ⌃ row")
        XCTAssertFalse(ws.contains("onOptimize: { requestRun(lattice: true) }"), "★ the page's wiring")
        XCTAssertEqual(ws.components(separatedBy: "requestRun(lattice: true)").count - 1, 1, "only Topology's ⌃ asks for it")
        XCTAssertTrue(ws.contains("id: \"topology-split-optimize-lattice\")"), "Topology's ⌃ keeps it")
        XCTAssertNil(LatticePageBanner.derive(simPhase: .idle, simStale: false, optimizing: false, runFailure: nil,
                                              variantJobRefusal: "This result was optimized with a 5 mm protected skin.")?
                        .actionLabel, "★ no Optimize again")
    }
}
#endif
