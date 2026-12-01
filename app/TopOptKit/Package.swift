// swift-tools-version:5.9
// TopOptKit — the Swift/C++ bridge over the topopt core library (ROADMAP M7.1).
//
// Layout: `TopOptBridge` is the C++ facade target (interop-clean header +
// bridge.cpp over the core). `TopOptKit` is the Swift wrapper the app and tests
// use. `TopOptKitTests` exercises the wrapper headlessly on macOS — the M7
// verification standard is `xcodebuild test` on this package (raw output in the
// handoff), since /app/ is not covered by Linux CI (ROADMAP M7 rules).
//
// The core is built into this package by CMake as a multi-platform static-library
// xcframework (`vendor/TopOptCore.xcframework`) by `../scripts/build_core.sh`.
//
// OpenCASCADE on iOS (M7.1b): STEP import needs OCCT. On macOS it is the Homebrew
// dylibs, linked via the -L flags below. On iOS it is delivered as cross-built
// dynamic-framework xcframeworks under `vendor/occt-ios/` (from
// `../scripts/build_occt_ios.sh`; LGPL 2.1 dynamic linking, ARCHITECTURE §4/§10),
// which the app links + embeds through the `TopOptOCCT` product.
//
// WHERE the iOS OCCT/lib3mf framework list comes from (M7.1c hardening):
// It is read at manifest-evaluation time from a SEPARATE, GIT-IGNORED file,
// `occt-frameworks.generated.json`, written by build_occt_ios.sh from what it
// actually produced under vendor/occt-ios/. The list is deliberately NOT stored
// in THIS committed file, so a stray `git add -A` cannot re-commit a populated
// list and break the macOS/CI build (run 039). When the JSON is absent (fresh
// checkout, CI, OCCT-free machine) the lists resolve to EMPTY: macOS build/tests
// stay green and no iOS binaryTargets are declared. That is the committed default.
//
// DISK-GATED (M7.1c hardening follow-up): even when the JSON IS present, a
// framework is declared only if its vendor/occt-ios/<name>.xcframework exists on
// disk (see loadGeneratedFrameworks). So a committed or stale JSON is harmless —
// on a fresh checkout the git-ignored vendor/ tree is absent, so the list gates
// to empty and the build stays OCCT-free/green regardless of what the JSON says.
//
// CACHE NOTE: SwiftPM caches the *compiled manifest* keyed on THIS FILE's
// contents, NOT on files the manifest reads. Because the list now lives outside
// this file, changing the JSON does NOT change that cache key — so
// build_occt_ios.sh explicitly invalidates the SwiftPM manifest cache (and bumps
// this file's mtime, which leaves `git status` clean) after writing the JSON, to
// force re-evaluation. See that script's write_manifest_list / cache-bust step.
import Foundation
import PackageDescription

let packageDir = URL(fileURLWithPath: #filePath).deletingLastPathComponent().path

// Read the git-ignored generated list. Absent/malformed -> empty (OCCT-free).
struct GeneratedFrameworks: Decodable {
    let occt: [String]?
    let lib3mf: [String]?
}
func loadGeneratedFrameworks() -> (occt: [String], lib3mf: [String]) {
    let path = packageDir + "/occt-frameworks.generated.json"
    guard let data = FileManager.default.contents(atPath: path),
          let g = try? JSONDecoder().decode(GeneratedFrameworks.self, from: data)
    else { return ([], []) }
    // DISK PRESENCE IS THE REAL GATE. Only declare a framework whose .xcframework
    // actually exists under vendor/. The JSON is a per-machine hint; gating on the
    // file on disk means a committed or stale JSON is HARMLESS — on a fresh
    // checkout / CI the git-ignored vendor/ tree is absent, so the list filters to
    // empty -> OCCT-free -> macOS/CI build stays green. Without this, a committed
    // list points binaryTargets at absent artifacts and `swift build` fails with
    // "local binary target 'TKBO' … does not contain a binary artifact" (the
    // post-M7.1c breakage a maintainer hit by force-committing the JSON).
    let fm = FileManager.default
    func onDisk(_ names: [String]?, _ subdir: String) -> [String] {
        (names ?? []).filter {
            fm.fileExists(atPath: packageDir + "/vendor/\(subdir)/\($0).xcframework")
        }
    }
    return (onDisk(g.occt, "occt-ios"), onDisk(g.lib3mf, "lib3mf-ios"))
}
let (iosOCCTFrameworks, iosLib3mfFrameworks) = loadGeneratedFrameworks()

let iosBinaryNames = iosOCCTFrameworks + iosLib3mfFrameworks
let hasIOSOCCT = !iosOCCTFrameworks.isEmpty

// One binaryTarget per produced xcframework (paths exist because the generating
// script produced them; empty list -> none declared -> no missing-path errors).
let iosBinaryTargets: [Target] =
    iosOCCTFrameworks.map { .binaryTarget(name: $0, path: "vendor/occt-ios/\($0).xcframework") } +
    iosLib3mfFrameworks.map { .binaryTarget(name: $0, path: "vendor/lib3mf-ios/\($0).xcframework") }

// STEP import/tagging is compiled where OpenCASCADE is linked: always macOS, and
// iOS too once the iOS OCCT frameworks are present. Elsewhere the bridge returns
// a clear "not available on this platform" error.
let occtPlatforms: [Platform] = hasIOSOCCT ? [.macOS, .iOS] : [.macOS]

// lib3mf on the macOS core slice (3MF import/export). DISK PRESENCE IS THE GATE,
// exactly like the OCCT frameworks above: build_core.sh vendors vendor/lib3mf-lib
// (a symlink to the vcpkg lib dir) and builds the macOS slice WITH lib3mf ONLY when
// the dev has provisioned it via build_lib3mf_macos.sh. So a checkout WITHOUT lib3mf
// has no vendor/lib3mf-lib -> no macOS 3MF link flags -> the macOS slice is
// lib3mf-free and the build/CI stay green, unchanged. The dylib's install name is
// @rpath/lib3mf.N.dylib, so an -rpath to the vendored dir is required to load it.
// macOS only; iOS 3MF (when present) comes through the lib3mf-ios frameworks above.
let macOSLib3mfDir = packageDir + "/vendor/lib3mf-lib"
let macOSLib3mfLinkerFlags: [LinkerSetting] =
    FileManager.default.fileExists(atPath: macOSLib3mfDir)
    ? [.unsafeFlags(["-L\(macOSLib3mfDir)", "-l3mf",
                     "-Xlinker", "-rpath", "-Xlinker", macOSLib3mfDir],
                    .when(platforms: [.macOS]))]
    : []

var packageTargets: [Target] = [
    // The CMake-built core, per-platform, selected automatically by Xcode.
    .binaryTarget(name: "TopOptCore", path: "vendor/TopOptCore.xcframework"),
    .target(
        name: "TopOptBridge",
        // The OCCT frameworks are linked into the app through the TopOptOCCT
        // product (below); the bridge itself references OCCT only through the
        // core, so it needs no binary dependency — just the compile define.
        dependencies: ["TopOptCore"],
        // Clipper2 2.0.1, vendored (Boost licence) for the lattice outline's union (P4, 2026-10-10)
        exclude: ["clipper2/LICENSE", "clipper2/README.md"],
        cxxSettings: [
            .headerSearchPath("../../vendor/include"),
            .headerSearchPath("clipper2/include"),
            .define("TOPOPT_BRIDGE_HAS_OCCT", .when(platforms: occtPlatforms)),
            // -stdlib=libc++ so the C++ standard-library include path reaches
            // the module build under Xcode's explicit-modules scanner, where
            // the module is compiled as C++ (requires cplusplus) but the
            // libc++ search path can otherwise be absent -> "'cstdint' file
            // not found".
            .unsafeFlags(["-std=c++17", "-stdlib=libc++"]),
        ]
    ),
    .target(
        name: "TopOptKit",
        dependencies: ["TopOptBridge"],
        swiftSettings: [.interoperabilityMode(.Cxx)],
        linkerSettings: [
            // OpenCASCADE on macOS is the Homebrew dylibs (the macOS core slice
            // contains the STEP importer there). Absolute -L path derived from the
            // manifest location so it resolves when an app links TopOptKit. On iOS,
            // OCCT comes from the embedded xcframeworks via the TopOptOCCT product.
            .unsafeFlags([
                "-L\(packageDir)/vendor/occt-lib",
                "-lTKDESTEP", "-lTKXSBase", "-lTKDE", "-lTKMesh",
                "-lTKTopAlgo", "-lTKGeomAlgo", "-lTKPrim", "-lTKBRep",
                "-lTKGeomBase", "-lTKG3d", "-lTKG2d", "-lTKMath", "-lTKernel",
            ], .when(platforms: [.macOS])),
            // ★ ACCELERATE: the core's beam network factorises with Apple's sparse
            // solver (beam_network.cpp, since 8da3b62e). A static archive cannot
            // carry `-framework Accelerate`; whoever links libtopopt must name it.
            // It went unnoticed while nothing in the app pulled beam_network.o out
            // of the archive; the organic certificate in run_job.cpp now does, and
            // CI app-macos failed to link TopOptKitPackageTests on
            // `_SparseFactor` and friends.
            .linkedFramework("Accelerate"),
            // ★ ZLIB (Organic cut 2, OF5): the core's streaming 3MF writer deflates through the system zlib
            // (threemf_stream.cpp); a static archive cannot carry `-lz`, so whoever links libtopopt names it (libz is
            // in every Apple SDK, macOS and iOS).
            .linkedLibrary("z"),
        ] + macOSLib3mfLinkerFlags
    ),
    .testTarget(
        name: "TopOptKitTests",
        // On macOS the core slice links OCCT via TopOptKit's Homebrew -L/-l flags.
        // On iOS the OCCT symbols the core slice pulls in (STEP import) are only
        // satisfied by the cross-built OCCT frameworks, which the *app* gets via
        // the TopOptOCCT product. A package unit-test bundle does not link that
        // product, so to exercise STEP import on an iphonesimulator destination
        // the test bundle must itself link + embed the iOS OCCT frameworks.
        // iOS-gated and empty on macOS / OCCT-free checkouts (iosBinaryNames == [])
        // so macOS build/tests and CI are unaffected.
        dependencies: ["TopOptKit"]
            + iosBinaryNames.map { .target(name: $0, condition: .when(platforms: [.iOS])) },
        swiftSettings: [.interoperabilityMode(.Cxx)],
        // ★ AND THE lib3mf FLAGS, WHICH DO NOT ARRIVE ON THEIR OWN. `-l3mf` is a
        // `.unsafeFlags` linker setting on TopOptKit, and SwiftPM does NOT
        // propagate those transitively to a test bundle. The bundle links the
        // core statically, so `threemf.cpp.o` drags in `_lib3mf_*` and the link
        // fails with undefined symbols — on a checkout that HAS lib3mf, which is
        // the checkout where 3MF is supposed to work. Symptom before this line:
        // `swift test` could not link at all with lib3mf present, and 8 3MF tests
        // failed with "not available in this build" when it was absent. Gated on
        // the same disk presence, so an OCCT/3MF-free checkout is unchanged.
        linkerSettings: [.linkedFramework("Accelerate"), .linkedLibrary("z")] + macOSLib3mfLinkerFlags
    ),
    // M7.2 design system: SwiftUI-only, no C++ interop (so it needs none of
    // the bridge's Cxx build settings and stays cross-platform).
    .target(
        name: "TopOptDesign"
    ),
    .testTarget(
        name: "TopOptDesignTests",
        dependencies: ["TopOptDesign"]
    ),
    // M7.3 flow: depends on TopOptKit, so it must also enable C++ interop
    // (a Swift module built with Cxx interop forces its consumers to enable it).
    .target(
        name: "TopOptFlows",
        dependencies: ["TopOptKit", "TopOptDesign"],
        // ★ THE ORGANIC SAMPLE IS THE PR 353 TEST CUBE, AS PRINTED (maintainer,
        // 2026-09-03): its emitted spans and receipt ride as resources, so the wizard's
        // sample is real traced geometry through the run's own preview path.
        // (The folder is NOT named "Resources": a shallow iOS bundle with a top-level
        // directory of that name fails CodeSign — "bundle format unrecognized".)
        // ★ Install 3 (his 11-17): the strength check's explainer — the repo's docs/strength-check files as bundled copies
        // (StrengthCheckDocsTests holds them byte-equal), the page, KaTeX 0.16.11 and marked 12.0.2 (MIT; offline).
        // ★ TO Settings page (release 28): the sample bracket's pool — tools/to-settings-sample/make_pool.py's engine runs,
        // a manifest and a small mesh per setting value (the placeholder pool, the plain bracket, until it has run).
        resources: [.copy("OrganicSample"), .copy("StrengthCheckWeb"), .copy("TOSettingsSample")],
        swiftSettings: [.interoperabilityMode(.Cxx)]
    ),
    .testTarget(
        name: "TopOptFlowsTests",
        // Transitively links the core (TopOptFlows -> TopOptKit -> TopOptCore),
        // so on iOS it must link + embed the OCCT frameworks too (see the note on
        // TopOptKitTests). iOS-gated; empty on macOS / OCCT-free checkouts.
        dependencies: ["TopOptFlows"]
            + iosBinaryNames.map { .target(name: $0, condition: .when(platforms: [.iOS])) },
        swiftSettings: [.interoperabilityMode(.Cxx)],
        // ★ AND THE lib3mf FLAGS, WHICH DO NOT ARRIVE ON THEIR OWN. `-l3mf` is a
        // `.unsafeFlags` linker setting on TopOptKit, and SwiftPM does NOT
        // propagate those transitively to a test bundle. The bundle links the
        // core statically, so `threemf.cpp.o` drags in `_lib3mf_*` and the link
        // fails with undefined symbols — on a checkout that HAS lib3mf, which is
        // the checkout where 3MF is supposed to work. Symptom before this line:
        // `swift test` could not link at all with lib3mf present, and 8 3MF tests
        // failed with "not available in this build" when it was absent. Gated on
        // the same disk presence, so an OCCT/3MF-free checkout is unchanged.
        linkerSettings: [.linkedFramework("Accelerate"), .linkedLibrary("z")] + macOSLib3mfLinkerFlags
    ),
    // Carrier for the iOS OCCT/lib3mf frameworks. The app's xcodeproj links the
    // `TopOptOCCT` product; the shim keeps that product valid on an OCCT-free
    // checkout, and it DEPENDS ON the binary xcframeworks (when present) — gated
    // to iOS — so Xcode links + embeds them into the app on an iOS build while a
    // macOS build never references an iOS-only binary target. See below and
    // TopOptOCCTShim.swift.
    //
    // WHY the dependency lives HERE and not in the product's target list:
    // SwiftPM PRODUCTS cannot carry a platform condition, so listing the iOS
    // binary targets directly in the `TopOptOCCT` product (the old shape) forced
    // a macOS build of the whole package (the `TopOptKit-Package` scheme) to try
    // to build each iOS-only xcframework for macOS and fail with 47×
    // "While building for macOS, no library for this platform was found". Moving
    // them to an iOS-CONDITIONED target dependency keeps the product macOS-safe
    // (the closure for macOS is just this pure-Swift shim) while preserving iOS
    // embedding: on iOS the frameworks are in the product's dependency closure,
    // exactly as the test targets already pull them in (lines above). Proven by
    // the app's built .app/Frameworks listing on an iphonesimulator destination.
    .target(
        name: "TopOptOCCTShim",
        dependencies: iosBinaryNames.map {
            .target(name: $0, condition: .when(platforms: [.iOS]))
        }
    ),
]
// The detected iOS OCCT/lib3mf binary targets (empty until build_occt_ios.sh).
packageTargets += iosBinaryTargets

let package = Package(
    name: "TopOptKit",
    platforms: [.macOS(.v13), .iOS(.v16)],
    products: [
        .library(name: "TopOptKit", targets: ["TopOptKit"]),
        // The M7.2 SwiftUI design system (tokens + reusable glass views).
        .library(name: "TopOptDesign", targets: ["TopOptDesign"]),
        // The M7.3 home + import flow (AppModel + Home/Import/Workspace screens).
        .library(name: "TopOptFlows", targets: ["TopOptFlows"]),
        // The iOS OCCT/lib3mf frameworks, vended to the app. The product lists
        // ONLY the shim — products cannot carry a platform condition, so it must
        // stay macOS-safe. The iOS binary xcframeworks reach the app through the
        // shim's iOS-gated target dependencies (see TopOptOCCTShim above): on an
        // iOS build they are in this product's dependency closure and Xcode links
        // + embeds them; on a macOS build the closure is just the shim, so the
        // whole-package (`TopOptKit-Package`) scheme builds clean on macOS even
        // with vendor/occt-ios populated. Always present so the product exists on
        // an OCCT-free checkout too.
        .library(name: "TopOptOCCT", targets: ["TopOptOCCTShim"]),
    ],
    targets: packageTargets,
    cxxLanguageStandard: .cxx17
)
