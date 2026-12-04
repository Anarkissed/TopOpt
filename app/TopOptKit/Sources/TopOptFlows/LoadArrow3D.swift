// LoadArrow3D — track "Loads and lists" §5 (his go 2026-11-30): "make it 3D and instead of making the base the place where we
// change the angle, it should be the tip/end of the arrow" (the free end).
//
// A shaded shaft and cone IN the 3D scene (not a 2D overlay), sized to the part. Its tip sits at the middle of the load's faces
// for a Push (its tail there for a Pull); the free end carries the handle (the primitives' own `DragHandle` look). One arrow per
// load; the loads of one group share its colour.
//
// Drawn through the volume pass (pos + rgba, depth-tested against the part, no depth write): so the arrow reads as a solid it
// is lit and culled here, for the camera it is drawn for — only the faces that look at the camera, lit from it, the farther
// part (shaft or cone) first.

import Foundation
import simd
import TopOptDesign

public struct LoadArrow3D: Equatable, Sendable {
    /// Where the load acts: the middle of its faces (model frame).
    public var anchor: SIMD3<Float>
    /// The force's unit direction (model frame).
    public var direction: SIMD3<Float>
    /// Its tip at the anchor (a Push, pressing in) or its tail there (a Pull).
    public var tipAtAnchor: Bool
    public var length: Float
    public var colour: RGBA

    public init(anchor: SIMD3<Float>, direction: SIMD3<Float>, tipAtAnchor: Bool, length: Float, colour: RGBA) {
        self.anchor = anchor; self.direction = direction; self.tipAtAnchor = tipAtAnchor; self.length = length; self.colour = colour
    }

    /// The arrow's length for a part: a third of its bounding radius, at least a millimetre.
    public static func length(forRadius r: Float) -> Float { max(1, r * 0.45) }

    public var tail: SIMD3<Float> { tipAtAnchor ? anchor - direction * length : anchor }
    public var tip: SIMD3<Float> { tipAtAnchor ? anchor : anchor + direction * length }
    /// The free end: the handle's place (the tail of a Push, the tip of a Pull).
    public var freeEnd: SIMD3<Float> { tipAtAnchor ? tail : tip }

    public var shaftRadius: Float { length * 0.045 }
    public var headLength: Float { length * 0.28 }
    public var headRadius: Float { shaftRadius * 2.4 }
    static let sides = 20

    /// The arrow's triangles, every face looking at the camera (`toCamera`, unit, model frame), lit from it: 7 floats a
    /// vertex (x y z r g b a), the farther piece first. Empty for a zero direction.
    public func faces(toCamera: SIMD3<Float>) -> [Float] {
        let l = simd_length(direction)
        guard l > 1e-6, length > 0 else { return [] }
        let d = direction / l
        let cam = simd_length(toCamera) > 1e-6 ? simd_normalize(toCamera) : -d
        let (u, v) = Self.basis(d)
        let base = SIMD3<Float>(Float(colour.r), Float(colour.g), Float(colour.b))
        let neck = tip - d * headLength
        var shaft: [Float] = [], head: [Float] = []
        func lit(_ n: SIMD3<Float>) -> SIMD4<Float> {
            let k = 0.38 + 0.62 * max(0, simd_dot(n, cam))
            return SIMD4<Float>(base * k, 1)
        }
        func tri(_ out: inout [Float], _ a: SIMD3<Float>, _ b: SIMD3<Float>, _ c: SIMD3<Float>, _ n: SIMD3<Float>) {
            guard simd_dot(n, cam) > 0 else { return }   // the faces that look away are not drawn (no depth write)
            let col = lit(n)
            for p in [a, b, c] { out += [p.x, p.y, p.z, col.x, col.y, col.z, col.w] }
        }
        func ring(_ k: Int) -> SIMD3<Float> {
            let a = Float(k) * 2 * .pi / Float(Self.sides)
            return u * cos(a) + v * sin(a)
        }
        for k in 0..<Self.sides {
            let r0 = ring(k), r1 = ring(k + 1), rm = simd_normalize(r0 + r1)
            // shaft side and its tail cap
            let a0 = tail + r0 * shaftRadius, a1 = tail + r1 * shaftRadius
            let b0 = neck + r0 * shaftRadius, b1 = neck + r1 * shaftRadius
            tri(&shaft, a0, a1, b1, rm); tri(&shaft, a0, b1, b0, rm)
            tri(&shaft, tail, a1, a0, -d)
            // cone side and its base
            let c0 = neck + r0 * headRadius, c1 = neck + r1 * headRadius
            let slope = simd_normalize(rm * headLength + d * headRadius)
            tri(&head, c0, c1, tip, slope)
            tri(&head, neck, c1, c0, -d)
        }
        // the farther piece first: the nearer one paints over it
        let shaftFar = simd_dot((tail + neck) / 2 - (neck + tip) / 2, cam) < 0
        return shaftFar ? shaft + head : head + shaft
    }

    /// Two unit vectors at right angles to `d` and to each other.
    static func basis(_ d: SIMD3<Float>) -> (SIMD3<Float>, SIMD3<Float>) {
        let ax: SIMD3<Float> = abs(d.x) < 0.9 ? SIMD3(1, 0, 0) : SIMD3(0, 1, 0)
        let u = simd_normalize(ax - simd_dot(ax, d) * d)
        return (u, simd_cross(d, u))
    }

    /// Every arrow's faces, in one buffer.
    public static func faces(_ arrows: [LoadArrow3D], toCamera: SIMD3<Float>) -> [Float] {
        arrows.flatMap { $0.faces(toCamera: toCamera) }
    }
}
