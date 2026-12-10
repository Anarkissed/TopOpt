// CarveFrames.swift — stage 7 step 20 ("frames on disk and on screen"): a run's frames.bin, listed and meshed by the
// engine (the bridge's carve_frames_list / carve_frame_mesh, over core carve_frames_read.hpp). The app keeps the files
// per run in the project (TopOptFlows' CarveFrameStore); this is only the call into the engine.
import Foundation
import TopOptBridge

/// The frame flags, the engine's bits (core CarveFrameReadFlag).
public struct CarveFrameFlags: OptionSet, Hashable, Sendable {
    public let rawValue: UInt32
    public init(rawValue: UInt32) { self.rawValue = rawValue }
    /// The step's last frame.
    public static let stepEnd = CarveFrameFlags(rawValue: 1)
    /// The grams come from the full check (else they are the run's "about").
    public static let gramsChecked = CarveFrameFlags(rawValue: 2)
    /// The strength comes from the full check.
    public static let marginChecked = CarveFrameFlags(rawValue: 4)
    /// The strength is the run's own estimate ("about").
    public static let marginAbout = CarveFrameFlags(rawValue: 8)
    /// The first step whose last round is in 2 or more pieces (the split mark).
    public static let firstSplit = CarveFrameFlags(rawValue: 16)
    /// The path ends here.
    public static let pathEnd = CarveFrameFlags(rawValue: 32)
    /// This step's check is under the pass mark.
    public static let fails = CarveFrameFlags(rawValue: 64)
    /// After the rejoin, a kept part is loose or a kept cube unprinted.
    public static let breaks = CarveFrameFlags(rawValue: 128)
}

/// One frame of a run, as the engine wrote it.
public struct CarveFrameSummary: Equatable, Sendable {
    /// Index in the run's frames.bin (the index `carveFrameMesh` takes).
    public let index: Int
    public let step: Int
    public let round: Int
    public let flags: CarveFrameFlags
    /// Bodies holding kept cubes, before the rejoin.
    public let pieces: Int
    /// The frame's weight, a share of the start's.
    public let share: Double
    /// Printed grams; nil when the frame has none.
    public let grams: Double?
    /// Strength, times the load; nil when the frame has none yet.
    public let margin: Double?
    /// Seconds since the carve began.
    public let seconds: Double
}

/// Every frame written whole so far, and the run's grid.
public struct CarveFrameList: Equatable, Sendable {
    public let frames: [CarveFrameSummary]
    public let nx: Int, ny: Int, nz: Int
    /// The grid's cube, mm.
    public let spacing: Double
}

extension TopOptKit {
    /// The frames in a run's frames.bin. A run still going: call again for the frames written since.
    public static func carveFrames(at framesPath: String) throws -> CarveFrameList {
        var err = topoptbridge.BridgeError()
        let raw = topoptbridge.carve_frames_list(std.string(framesPath), &err)
        if !err.ok { throw TopOptError(message: String(err.message)) }
        var frames: [CarveFrameSummary] = []
        frames.reserveCapacity(raw.frames.count)
        for f in raw.frames {
            frames.append(CarveFrameSummary(index: frames.count, step: Int(f.step), round: Int(f.round),
                                            flags: CarveFrameFlags(rawValue: f.flags), pieces: Int(f.pieces),
                                            share: f.share, grams: f.grams < 0 ? nil : f.grams,
                                            margin: f.margin < 0 ? nil : f.margin, seconds: f.seconds))
        }
        return CarveFrameList(frames: frames, nx: Int(raw.nx), ny: Int(raw.ny), nz: Int(raw.nz), spacing: raw.spacing)
    }

    /// Frame `index` meshed by the engine at 0.5: the frame as shown (`shown`, trimmed under his drawn faces; show
    /// the run's drawn_parts.stl with it) or the design. The engine keeps the last few meshes. `watertight` is not
    /// measured for a frame (false).
    public static func carveFrameMesh(at framesPath: String, index: Int, shown: Bool = true) throws -> ImportedMesh {
        var err = topoptbridge.BridgeError()
        let raw = topoptbridge.carve_frame_mesh(std.string(framesPath), Int32(index), shown, &err)
        if !err.ok { throw TopOptError(message: String(err.message)) }
        return ImportedMesh(vertices: Array(raw.vertices), indices: Array(raw.indices), faceIDs: [],
                            vertexCount: Int(raw.vertex_count), triangleCount: Int(raw.triangle_count),
                            faceCount: 0, watertight: false)
    }
}
