// CarveFinishedPanel.swift — ★ Stage 7 step 21: the pick's panel. The picked frame and its finished shape side by side,
// each with its numbers ("Holds 9.4x, 101 g"); while it works, what it is doing (making the exact shape, finishing).
// Export writes the finished shape as a 3MF (the app's own writer, as Results does), with "Export as STL" in its menu.
// Send to Lattice stays grey until a finished shape passes (his rule, 12-10); it hands the result to the parent, which
// calls Lattice's sendToLattice (step 22). Mirror (step 13) makes two more results on the suggested plane, one per half
// kept, each with its own numbers, or "Loses a part" when the file check finds a kept part missing or loose.
// Pictures swap in, never animate (his rule). Dark, one large solid panel.
import SwiftUI
import TopOptDesign
import TopOptKit

// MARK: - reading a finished file (the engine's STL, welded) and the version's Finish section

public enum CarveFinishedMesh {
    /// The engine's STL as one welded mesh (binary, or ASCII), for the picture and the 3MF; nil when it does not read.
    public static func read(_ url: URL) -> (vertices: [Float], indices: [Int32])? {
        guard let data = try? Data(contentsOf: url), data.count >= 84 else { return nil }
        var tris: [Float] = []
        let n = Int(data.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: 80, as: UInt32.self) })
        if 84 + n * 50 == data.count {
            tris.reserveCapacity(n * 9)
            data.withUnsafeBytes { b in
                for t in 0 ..< n {
                    for v in 0 ..< 9 { tris.append(b.loadUnaligned(fromByteOffset: 84 + t * 50 + 12 + v * 4, as: Float.self)) }
                }
            }
        } else if let text = String(data: data, encoding: .utf8), text.hasPrefix("solid") {
            for line in text.split(whereSeparator: \.isNewline) {
                let w = line.split(separator: " ", omittingEmptySubsequences: true)
                if w.count == 4, w[0] == "vertex" { tris += w[1...3].compactMap { Float($0) } }
            }
            guard tris.count % 9 == 0 else { return nil }
        } else {
            return nil
        }
        // weld on exact coordinates (the engine writes each shared corner with the same bits)
        var index: [SIMD3<Float>: Int32] = [:]
        var vertices: [Float] = []
        var indices: [Int32] = []
        indices.reserveCapacity(tris.count / 3)
        for c in stride(from: 0, to: tris.count, by: 3) {
            let p = SIMD3(tris[c], tris[c + 1], tris[c + 2])
            if let i = index[p] { indices.append(i); continue }
            let i = Int32(vertices.count / 3)
            index[p] = i
            vertices += [p.x, p.y, p.z]
            indices.append(i)
        }
        return indices.isEmpty ? nil : (vertices, indices)
    }
}

extension CarveFinishChoice {
    /// The version's Finish section (Round tube members, Rounded edges).
    public init(_ s: CarveSettings) {
        self.init(tubes: s.roundTubes, roundBox: s.roundedEdges.rawValue)
    }

    /// The Finish section of the version a store belongs to (his defaults when it has none).
    public static func forVersion(_ store: CarveFrameStore) -> CarveFinishChoice {
        CarveFinishChoice(store.projectStore.snapshot(id: store.projectID)?.carve ?? CarveSettings())
    }
}

// MARK: - the panel

public struct CarveFinishedPanel: View {
    @ObservedObject var flow: CarvePickFlow
    /// The picked frame (its start and index), drawn on the left.
    let picked: CarveRunStart
    let pickedIndex: Int
    let pickedNumbers: String?
    let projectName: String
    /// Send to Lattice (step 22); nil until Lattice's hand-over is wired, and then the button stays grey.
    let onSendToLattice: ((CarveFinishedResult) -> Void)?
    let onClose: () -> Void

    @State private var pickedImage: CGImage?
    @State private var finishedImage: CGImage?
    @State private var mirrorImages: [String: CGImage] = [:]
    @State private var shareURLs: [URL] = []

    public init(flow: CarvePickFlow, picked: CarveRunStart, pickedIndex: Int, pickedNumbers: String?, projectName: String,
                onSendToLattice: ((CarveFinishedResult) -> Void)?, onClose: @escaping () -> Void) {
        self.flow = flow; self.picked = picked; self.pickedIndex = pickedIndex; self.pickedNumbers = pickedNumbers
        self.projectName = projectName; self.onSendToLattice = onSendToLattice; self.onClose = onClose
    }

    private var passing: CarveFinishedResult? { flow.result.flatMap { $0.passes ? $0 : nil } }

    public var body: some View {
        VStack(alignment: .leading, spacing: DS.Space.m) {
            HStack(alignment: .top, spacing: DS.Space.m) {
                card(CarvePickWords.picked, image: pickedImage, numbers: pickedNumbers, working: nil)
                card(CarvePickWords.finished, image: finishedImage, numbers: finishedLine, working: workingWords)
            }
            if !flow.mirrors.isEmpty || flow.mirroring {
                HStack(alignment: .top, spacing: DS.Space.m) {
                    ForEach(flow.mirrors, id: \.start.run) { m in
                        card("\(CarvePickWords.mirror) \(m.mirror?.keep ?? "")", image: mirrorImages[m.start.run],
                             numbers: line(m), working: nil)
                    }
                    if flow.mirroring { card(CarvePickWords.mirror, image: nil, numbers: nil, working: CarvePickWords.finishing) }
                }
            }
            HStack(spacing: DS.Space.m) {
                Spacer(minLength: 0)
                Menu {
                    Button(ResultsExportCopy.stlItem) { exportSTL() }
                } label: {
                    Text(CarvePickWords.export).font(DS.TypeScale.bodyStrong.font).frame(minWidth: 88, minHeight: 44)
                } primaryAction: { export3MF() }
                .disabled(passing == nil)
                .accessibilityIdentifier("carve-pick-export")
                PillButton(CarvePickWords.sendToLattice, style: .secondary) {
                    if let r = passing { onSendToLattice?(r) }
                }
                .disabled(passing == nil || onSendToLattice == nil)
                .opacity(passing == nil || onSendToLattice == nil ? 0.45 : 1)
                .accessibilityIdentifier("carve-pick-lattice")
                if CarvePickFlow.mirrorInThisBuild {
                    PillButton(CarvePickWords.mirror, style: .secondary) { Task { await flow.mirror() } }
                        .disabled(passing == nil || flow.mirroring)
                        .opacity(passing == nil || flow.mirroring ? 0.45 : 1)
                        .accessibilityIdentifier("carve-pick-mirror")
                }
                PillButton(CarveRunWords.close) { flow.cancel(); onClose() }
                    .accessibilityIdentifier("carve-pick-close")
            }
        }
        .padding(DS.Space.l)
        .frame(width: 620)
        .background(RoundedRectangle(cornerRadius: DSParts.panelRadius, style: .continuous).fill(DS.Surface.panel.color))
        .overlay(RoundedRectangle(cornerRadius: DSParts.panelRadius, style: .continuous)
            .strokeBorder(DS.Color.strokePanel.color, lineWidth: 1))
        .dsShadow(DS.Shadow.panel)
        .transaction { $0.animation = nil }   // ★ his "live preview: just swap"
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("carve-pick-panel")
        .task { pickedImage = Self.frameImage(flow.store, picked, pickedIndex) }
        .onChange(of: flow.result) { r in finishedImage = r.flatMap { Self.fileImage($0.fileURL) } }
        .onChange(of: flow.mirrors) { ms in
            for m in ms where mirrorImages[m.start.run] == nil { mirrorImages[m.start.run] = Self.fileImage(m.fileURL) }
        }
        .sheet(isPresented: Binding(get: { !shareURLs.isEmpty }, set: { if !$0 { shareURLs = [] } })) {
            if !shareURLs.isEmpty { ShareSheet(items: shareURLs) }
        }
    }

    private var workingWords: String? {
        switch flow.phase {
        case .redoing: return CarvePickWords.redoing
        case .finishing: return CarvePickWords.finishing
        default: return nil
        }
    }

    private var finishedLine: String? { flow.result.flatMap(line) }

    private func line(_ r: CarveFinishedResult) -> String? {
        r.lostParts > 0 ? CarvePickWords.losesAPart : r.numbers
    }

    private func card(_ title: String, image: CGImage?, numbers: String?, working: String?) -> some View {
        VStack(alignment: .leading, spacing: 8) {
            Text(title).font(.system(size: 13.5, weight: .semibold)).foregroundStyle(DS.Color.textSecondary.color)
            ZStack {
                RoundedRectangle(cornerRadius: 14, style: .continuous).fill(DS.Surface.bar.color)
                if let img = image {
                    Image(decorative: img, scale: 1).resizable().interpolation(.high).aspectRatio(contentMode: .fit)
                        .padding(DS.Space.s)
                } else if let w = working {
                    VStack(spacing: 8) {
                        ProgressView().controlSize(.large)
                        Text(w).font(.system(size: 13, weight: .semibold)).foregroundStyle(DS.Color.textSecondary.color)
                    }
                }
            }
            .frame(height: 240)
            Text(numbers ?? " ").font(DS.TypeScale.bodyStrong.font).foregroundStyle(DS.Color.textPrimary.color)
        }
        .frame(maxWidth: .infinity)
    }

    // MARK: pictures and files

    static func frameImage(_ store: CarveFrameStore, _ s: CarveRunStart, _ index: Int) -> CGImage? {
        guard let mesh = try? store.mesh(s, frame: index) else { return nil }
        let vm = ViewerMesh(vertices: mesh.vertices, indices: mesh.indices, faceIDs: [], smoothShaded: true)
        return MeshThumbnail.cgImage(for: vm, size: 560, transparent: true)
    }

    static func fileImage(_ url: URL) -> CGImage? {
        guard let m = CarveFinishedMesh.read(url) else { return nil }
        let vm = ViewerMesh(vertices: m.vertices, indices: m.indices, faceIDs: [], smoothShaded: true)
        return MeshThumbnail.cgImage(for: vm, size: 560, transparent: true)
    }

    private var stem: String { (projectName.isEmpty ? "TopOpt" : projectName) + "-finished" }

    private func export3MF() {
        guard let r = passing, let m = CarveFinishedMesh.read(r.fileURL) else { return }
        let data = PartsThreeMF.write([PartsThreeMF.Object(name: stem, vertices: m.vertices, indices: m.indices)],
                                      title: projectName.isEmpty ? stem : projectName)
        let url = FileManager.default.temporaryDirectory.appendingPathComponent(stem + ".3mf")
        if (try? data.write(to: url, options: .atomic)) != nil { shareURLs = [url] }
    }

    private func exportSTL() {
        guard let r = passing else { return }
        let url = FileManager.default.temporaryDirectory.appendingPathComponent(stem + ".stl")
        try? FileManager.default.removeItem(at: url)
        if (try? FileManager.default.copyItem(at: r.fileURL, to: url)) != nil { shareURLs = [url] }
    }
}
