// OrbitCameraModel.swift — the ONE shared orbit-camera source of truth (the
// 3d-gizmo-orbit-camera task, STEP 1).
//
// Before this, every `MetalMeshView` buried its own `OrbitCamera` inside its private
// renderer, so nothing else — least of all a corner widget — could read or drive it.
// This lifts the camera into a `@MainActor ObservableObject` that a screen creates
// once and hands to BOTH its Metal viewer AND its orientation gizmo, so the drag, the
// cube, and the snap all move the same state in lockstep.
//
// The orbit itself already did the right thing (full azimuth + elevation, elevation
// clamped just under the poles — see `OrbitCamera.orbit`); the friction the maintainer
// hit was that free-drag alone can never land a *clean* canonical view and there was no
// home to return to. So this model adds the accelerators: `snap(to:)` eases to a named
// view and `home()` returns to the default the viewer opens at.
//
// Everything mutating the orientation funnels through here, and the pure end-states
// (snap targets, home) are headlessly tested; only the eased *animation* needs a clock.

import Foundation
import simd
import Combine
#if canImport(QuartzCore)
import QuartzCore
#endif

@MainActor
public final class OrbitCameraModel: ObservableObject {
    /// The live camera. Published so the viewer redraws and the gizmo re-renders on any
    /// change (drag, zoom, snap tick, reframe).
    @Published public private(set) var camera: OrbitCamera

    /// The default orientation a freshly-opened viewer uses — captured from the initial
    /// camera so `home()` returns to exactly that (not an invented angle). For the
    /// stock `OrbitCamera()` this is azimuth π/4, elevation π/6 (the M7.4 default view).
    public let defaultAzimuth: Float
    public let defaultElevation: Float
    /// Home levels the horizon: the default roll is always 0 (the level view). Captured for
    /// symmetry with az/el (design-overhaul, handoff 109 — roll DOF).
    public let defaultRoll: Float

    /// ~0.3s eased snap/home transition (the task's target; NOT an instant teleport).
    public static let transitionDuration: CFTimeInterval = 0.3

    public init(camera: OrbitCamera = OrbitCamera(), followsViewProjection: Bool = false) {
        self.camera = camera
        self.defaultAzimuth = camera.azimuth
        self.defaultElevation = camera.elevation
        self.defaultRoll = 0
        self.followsViewProjection = followsViewProjection
        // ★ B2 (note 1): a screen's camera follows the app's ONE [Orthographic │ Perspective] choice
        if followsViewProjection {
            self.camera.orthographic = ViewProjection.shared.orthographic
            projectionFollow = ViewProjection.shared.$orthographic.dropFirst().sink { [weak self] o in
                MainActor.assumeIsolated { self?.camera.orthographic = o }
            }
        }
    }

    private let followsViewProjection: Bool
    private var projectionFollow: AnyCancellable?

    // MARK: - Live drag / zoom (STEP 2: full orbit, elevation clamped)

    /// Free-drag orbit: horizontal turns azimuth, vertical changes elevation (clamped
    /// near the poles so the view can always be levelled to a clean front). Cancels any
    /// running snap so a grab always wins.
    public func orbit(dx: Float, dy: Float) {
        stopAnimation()
        camera.orbit(dx: dx, dy: dy)
    }

    /// Pinch / scroll zoom (clamped to the framed distance limits).
    public func zoom(_ factor: Float) {
        stopAnimation()
        camera.zoom(factor)
    }

    /// Two-finger CAD pan (round-4 item 2): slide the look-at target in the view plane. Cancels any
    /// running snap so a grab always wins. `viewportHeight` (points) scales the drag to world units.
    public func pan(dx: Float, dy: Float, viewportHeight: Float) {
        stopAnimation()
        camera.pan(dx: dx, dy: dy, viewportHeight: viewportHeight)
    }

    /// Live ROLL about the line of sight (the gizmo's swoosh arrows). Cancels any running
    /// snap so a roll always wins, then rolls the horizon by `delta` radians. The gizmo cube,
    /// the Metal viewer and any projection overlays all read `camera.viewRotation()` / the
    /// same view matrix, so they stay in lockstep — roll can never make them diverge.
    public func rollBy(_ delta: Float) {
        stopAnimation()
        camera.rollBy(delta)
    }

    /// Refit distance/target/limits to a new mesh WITHOUT disturbing the user's
    /// orientation (azimuth/elevation are preserved by `frame`). Called when a viewer
    /// loads or swaps its mesh.
    public func reframe(_ bounds: MeshBounds) {
        camera.frame(bounds)
    }

    /// Replace the whole camera (used to adopt the framing a renderer computed for a
    /// fresh mesh while keeping this model the single source of truth).
    /// ★ Results: lift the picture above a drawer (OrbitCamera.frameLift); 0 puts it back.
    public func setFrameLift(_ f: Float) {
        if camera.frameLift != f { camera.frameLift = f }
    }
    /// ★ his iPad notes 11-23: draw the picture in this part of the view (OrbitCamera.frameRegion); nil: the whole view.
    public func setFrameRegion(_ r: SIMD4<Float>?) {
        if camera.frameRegion != r { camera.frameRegion = r }
    }

    public func adopt(_ newCamera: OrbitCamera) {
        camera = newCamera
        if followsViewProjection { camera.orthographic = ViewProjection.shared.orthographic }   // ★ B2: the app's choice holds
    }

    // MARK: ★ notes28 — a version's camera as he left it (VersionViewState.swift)

    /// The pose waiting for the viewer to frame the part (`adoptFramed`): its zoom and pan are put back then — framing a
    /// newly shown part re-fits both.
    public private(set) var pendingPose: VersionCameraPose?

    /// Turn the camera as he left it now (framing keeps the turn) and put its zoom and pan back when the part is framed.
    public func restore(_ pose: VersionCameraPose) {
        pendingPose = pose
        adopt(pose.applied(to: camera))
        // the part may have been framed already (then the line above put it back): a pose never waits for a later part
        DispatchQueue.main.asyncAfter(deadline: .now() + Self.poseWaitS) { [weak self] in
            if self?.pendingPose == pose { self?.pendingPose = nil }
        }
    }
    static let poseWaitS: TimeInterval = 3

    /// ★ Release 30 (the live TO sample, his "smooth, between the engine's real steps"): a view whose shape changes many times
    /// a second keeps his turn, zoom and pan through every swap — the page frames it itself (`reframe`), never the viewer.
    public var keepsViewOnSwap = false

    /// The viewer framed a newly shown part: adopt its framing — with a waiting pose's turn, zoom and pan, once.
    public func adoptFramed(_ framed: OrbitCamera) {
        if keepsViewOnSwap { pendingPose = nil; adopt(VersionCameraPose(camera).applied(to: framed)); return }
        guard let p = pendingPose else { adopt(framed); return }
        pendingPose = nil
        adopt(p.applied(to: framed))
    }

    // MARK: - Snap / home (STEP 3 accelerators)

    /// Ease the camera to a named region's canonical view (Front, Top, a corner, …).
    /// `animated == false` snaps immediately (reduced-motion / tests).
    public func snap(to region: GizmoRegion, animated: Bool = true) {
        let target = region.orientation(currentAzimuth: camera.azimuth)
        // Snapping to a canonical view LEVELS the horizon (roll → 0): a named view is upright.
        setOrientation(azimuth: target.azimuth, elevation: target.elevation, roll: 0, animated: animated)
    }

    /// Convenience: snap to a region id ("Front", "Top", "Front-Top-Right").
    public func snap(toID id: String, animated: Bool = true) {
        guard let region = OrientationGizmo.region(id) else { return }
        snap(to: region, animated: animated)
    }

    /// Return to the viewer's default view angle (the Home button) — az/el AND a level
    /// horizon (roll → 0), so Home un-rolls whatever the arrows spun.
    public func home(animated: Bool = true) {
        camera.resetPan()          // Home also clears any two-finger pan (item 2)
        setOrientation(azimuth: defaultAzimuth, elevation: defaultElevation,
                       roll: defaultRoll, animated: animated)
    }

    /// The world→view rotation the gizmo renders the cube with — taken verbatim from the
    /// live camera so the widget can never diverge from what the viewer shows.
    public var viewRotation: simd_float3x3 { camera.viewRotation() }

    // MARK: - Orientation transition

    private func setOrientation(azimuth: Float, elevation: Float, roll: Float, animated: Bool) {
        let targetEl = OrbitCamera.clampElevation(elevation)
        guard animated, !AppSettings.skipAllAnimations else {   // ★ notes29: Skip all animations — the view jumps, never turns
            stopAnimation()
            camera.setOrientation(azimuth: azimuth, elevation: targetEl)
            camera.setRoll(roll)
            return
        }
        startAnimation(toAzimuth: azimuth, toElevation: targetEl, toRoll: roll)
    }

    // MARK: - Eased animation (needs a clock; excluded from the headless end-state tests)

    private var displayLink: AnyObject?
    private var animFromAz: Float = 0
    private var animFromEl: Float = 0
    private var animFromRoll: Float = 0
    private var animToAz: Float = 0
    private var animToEl: Float = 0
    private var animToRoll: Float = 0
    private var animStart: CFTimeInterval = 0

    /// True while a snap/home transition is running (drivable by a host that prefers to
    /// tick the animation itself).
    public private(set) var isAnimating = false

    private func startAnimation(toAzimuth: Float, toElevation: Float, toRoll: Float) {
        animFromAz = camera.azimuth
        animFromEl = camera.elevation
        animFromRoll = camera.roll
        // Shortest angular path for azimuth AND roll (both wrap); elevation is bounded so it
        // lerps linearly. Unwrapping each target relative to the start avoids a 350°-the-long-
        // way spin when the numeric values straddle ±π.
        animToAz = animFromAz + shortestDelta(from: animFromAz, to: toAzimuth)
        animToEl = toElevation
        animToRoll = animFromRoll + shortestDelta(from: animFromRoll, to: toRoll)
        animStart = now()
        isAnimating = true
        startClock()
    }

    private func tick() {
        guard isAnimating else { return }
        let elapsed = now() - animStart
        let raw = Self.transitionDuration > 0 ? Float(elapsed / Self.transitionDuration) : 1
        let t = Swift.min(1, Swift.max(0, raw))
        let e = easeInOut(t)
        let az = animFromAz + (animToAz - animFromAz) * e
        let el = animFromEl + (animToEl - animFromEl) * e
        let rl = animFromRoll + (animToRoll - animFromRoll) * e
        camera.setOrientation(azimuth: az, elevation: el)
        camera.setRoll(rl)
        if t >= 1 {
            camera.setOrientation(azimuth: animToAz, elevation: animToEl)
            camera.setRoll(animToRoll)
            stopAnimation()
        }
    }

    /// Stop any running transition (a fresh drag or a new snap pre-empts it).
    public func stopAnimation() {
        isAnimating = false
        stopClock()
    }

    private func shortestDelta(from: Float, to: Float) -> Float {
        var d = (to - from).truncatingRemainder(dividingBy: 2 * .pi)
        if d > .pi { d -= 2 * .pi }
        if d < -.pi { d += 2 * .pi }
        return d
    }

    private func easeInOut(_ t: Float) -> Float {
        // Smoothstep — matches the app's gentle sheet easing closely enough for a cube.
        t * t * (3 - 2 * t)
    }

    private func now() -> CFTimeInterval {
        #if canImport(QuartzCore)
        return CACurrentMediaTime()
        #else
        return 0
        #endif
    }

    // A lightweight repeating clock. CADisplayLink on iOS/tvOS, a main-runloop Timer on
    // macOS/elsewhere; both just call `tick()` until the transition lands.
    private func startClock() {
        stopClock()
        #if canImport(QuartzCore) && (os(iOS) || os(tvOS) || os(visionOS))
        let link = CADisplayLink(target: DisplayLinkProxy { [weak self] in self?.tick() },
                                 selector: #selector(DisplayLinkProxy.fire))
        link.add(to: .main, forMode: .common)
        displayLink = link
        #else
        let timer = Timer(timeInterval: 1.0 / 60.0, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.tick() }
        }
        RunLoop.main.add(timer, forMode: .common)
        displayLink = timer
        #endif
    }

    private func stopClock() {
        #if canImport(QuartzCore) && (os(iOS) || os(tvOS) || os(visionOS))
        (displayLink as? CADisplayLink)?.invalidate()
        #else
        (displayLink as? Timer)?.invalidate()
        #endif
        displayLink = nil
    }
}

#if canImport(QuartzCore) && (os(iOS) || os(tvOS) || os(visionOS))
/// Bridges a CADisplayLink's selector target to a closure (CADisplayLink retains its
/// target, so this proxy — not the model — is what it holds).
private final class DisplayLinkProxy: NSObject {
    private let handler: () -> Void
    init(_ handler: @escaping () -> Void) { self.handler = handler }
    @objc func fire() { handler() }
}
#endif
