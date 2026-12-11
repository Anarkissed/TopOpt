// TOSettingsPoolTests — release 28 (his pool rulings, via 362 2026-11-30): the TO Settings page's pictures.
//   * Safety margin: the menu's three presets only, 150 / 200 / 300 % (SafetyMargin.presets; 150 % is the default run). No 400.
//   * Calm surface: no pictures ("No need"); its row shows the default bracket.
// Every value the page offers has its picture in the pool make_pool.py writes (its runs and its aliases), and the pool holds
// nothing else. Red control: the pool as the track first wrote it (a 400 % run, two Calm surface runs) is caught.
import XCTest
@testable import TopOptFlows

final class TOSettingsPoolTests: XCTestCase {

    private func repo() -> URL {
        var u = URL(fileURLWithPath: #filePath); for _ in 0..<5 { u.deleteLastPathComponent() }   // the repo
        return u
    }

    /// make_pool.py's runs: (name, setting, value, number).
    private func runs(_ src: String) throws -> [(String, String, String, Double?)] {
        let re = try NSRegularExpression(pattern: #"^\s+\("([a-z0-9-]+)", "([a-z_]+)", "([a-z_]*)", ([0-9.]+|None),"#,
                                         options: [.anchorsMatchLines])
        let ns = src as NSString
        return re.matches(in: src, range: NSRange(location: 0, length: ns.length)).map { m in
            let s = { (i: Int) in ns.substring(with: m.range(at: i)) }
            return (s(1), s(2), s(3), Double(s(4)))
        }
    }

    /// The manifest make_pool.py writes from those runs (its pictures and its aliases).
    private func manifest(_ runs: [(String, String, String, Double?)]) -> TOSettingsSample.Manifest {
        var pictures = runs.map { TOSettingsSample.Picture(setting: $0.1, value: $0.2, number: $0.3, mesh: $0.0 + ".tosm") }
        if runs.contains(where: { $0.0 == "plastic-strengthen" }) {
            pictures.append(.init(setting: "generative", value: "off", mesh: "plastic-strengthen.tosm"))
        }
        for v in ["as_placed", "chosen_face"] { pictures.append(.init(setting: "plate", value: v, mesh: "default.tosm", bed: "z-")) }
        return .init(format: 1, placeholder: false, engine: "test",
                     defaults: ["quality": "fast", "plastic": "minimize", "generative": "off", "safety_margin": "1.5",
                                "plate": "as_placed", "calm_surface": "off"], pictures: pictures)
    }

    private func offeredWithoutAPicture(_ pool: TOSettingsSample) -> [String] {
        TOSettingsSample.offered.compactMap { a in
            guard let p = pool.picture(for: a), p.setting == a.setting,
                  a.number.map({ n in p.number.map { abs($0 - n) < 1e-9 } ?? false }) ?? (p.value == a.value) else {
                return "\(a.setting) \(a.value) \(a.number.map { String($0) } ?? "")"
            }
            return nil
        }
    }

    private func pooledButNotOffered(_ m: TOSettingsSample.Manifest) -> [String] {
        m.pictures.filter { p in
            p.setting != "default" && !TOSettingsSample.offered.contains { a in
                a.setting == p.setting && (a.number != nil ? a.number == p.number : a.value == p.value)
            }
        }.map { "\($0.setting) \($0.value) \($0.number.map { String($0) } ?? "")" }
    }

    func testEveryOfferedValueHasItsPictureAndNothingElseIsPooled() throws {
        let src = try String(contentsOf: repo().appendingPathComponent("tools/to-settings-sample/make_pool.py"), encoding: .utf8)
        let r = try runs(src)
        XCTAssertTrue(r.contains { $0.0 == "default" }, "premise: the runs were read")
        // RED CONTROL: the pool as the track first wrote it
        let old = r + [("margin-400", "safety_margin", "", 4.0), ("calm-100", "calm_surface", "manual", 100),
                       ("calm-200", "calm_surface", "manual", 200)]
        XCTAssertEqual(Set(pooledButNotOffered(manifest(old))),
                       ["safety_margin  4.0", "calm_surface manual 100.0", "calm_surface manual 200.0"],
                       "the control: a 400 % picture and Calm surface's pictures are caught")
        let m = manifest(r)
        XCTAssertEqual(offeredWithoutAPicture(TOSettingsSample(manifest: m)), [], "★ every offered value has its picture")
        XCTAssertEqual(pooledButNotOffered(m), [], "★ and the pool holds nothing else")
        // Safety margin: the menu's presets only
        let margins = m.pictures.filter { $0.setting == "safety_margin" }.compactMap(\.number).sorted()
        XCTAssertEqual(margins, [2.0, 3.0], "★ 200 and 300 % (150 % is the default run); no 400")
        XCTAssertEqual(SafetyMargin.presets.map(\.value), [1.5, 2.0, 3.0], "the menu's three presets")
        // Calm surface: no pictures, the default bracket shown
        XCTAssertFalse(m.pictures.contains { $0.setting == "calm_surface" }, "★ Calm surface: no pictures")
        let calm = TOSettingsSample(manifest: m).picture(for: .init(setting: "calm_surface", value: "manual", number: 100))
        XCTAssertEqual(calm?.setting, "default", "★ its row shows the default bracket")
        let ws = try String(contentsOf: repo().appendingPathComponent("app/TopOptKit/Sources/TopOptFlows/WorkspacePlaceholder.swift"),
                            encoding: .utf8)
        XCTAssertTrue(ws.contains("case .calmSurface: return (.defaults, \"\", \"\")"), "★ the page asks the default for it")
        // the shipped pool still reads (the placeholder until the pool has run)
        XCTAssertNotNil(TOSettingsSample.shipped, "the shipped manifest decodes")
    }
}
