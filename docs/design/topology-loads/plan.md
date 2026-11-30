# Loads, arrows and lists: plan (track "Loads and lists")

Status: his go 2026-11-30 (iPad notes 17:23 / 17:39 EST, answers ~18:00). Ships in release 28, built alongside the
"TO Settings page" track. Release 27 is not touched.

## In plain words

1. **Screw holes take loads.** A Push on bores and their chamfers works. Today the app refuses it because the hole's
   walls face every way. The solver already handles it; the app just has to send it.
2. **"Show it" opens the right scenario** before it picks the group.
3. **Pop-ups dim the whole screen**, the bottom bar too.
4. **Lists work the same everywhere (Flexible too):** press an eye and drag to flip many; tap a name to rename it;
   hold a row and drag to reorder it.
5. **A real 3D arrow** shows each load, so you can see which way it points. Its round handle sits at the free end.
6. **Aiming happens in a big pop-up**: a flat side view with a ghost outline of the part, the arrow starting at the
   middle of the load's faces, pointing straight in. Drag the handle; it clicks into place every 45°. A second side
   view is one tap away. Done takes you back to where you were, and the 3D arrow can then be fine-tuned with the gizmo.
7. **Several loads on one selection.** A "+" by the arrow adds another load (Push, Pull or Gravity, its own weight
   and angle) to the same faces. All loads on a selection act at the same moment, so they add up or cancel out.
   Example: a push through the screw holes plus the part's own weight that he types in as a Gravity load.

The arrow's start point is the app's estimate (the middle of the load's faces). He does not move it (his answer 2).

## Technical notes (for the builder)

### 1. Bores as loads (`ProjectModel.loadDirection`, ProjectModel.swift ~4019)
- Today: the face-normal agreement check (`loadNormalAgreementFloor` 0.5) runs BEFORE the aim is read, so an aimed
  bore group is refused ("faces face opposite ways" and the "A load has no direction" fix line).
- New: an aim of `.axis` or `.vector` skips the agreement check (the vector does not need the mean normal; for
  `.axis` with a cancelled mean, use -axis as the push sense).
- An un-aimed Push/Pull whose faces disagree (bore, bore + chamfer): direction = the bore axis (the least-variance
  direction of the area-weighted normals: the smallest eigenvector of sum(a n n^T)). Sense: from the chamfer or
  counterbore normals when they decide (push = into the hole mouth); else toward the part's bounding-box centre;
  tie -> -Z. When the arrow is first shown for such a group, store the result as its aim so it never flips.
- Two plain opposite flat faces (not a bore: the least-variance axis is not well defined) keep today's refusal unless aimed.
- Job, pre-flight and picture keep ONE verdict (the existing rule).

### 2. "Show it" (`fixTopologyBlock`, WorkspacePlaceholder.swift ~15262)
`.noDirection / .emptyPiece / .lostFaces`: open the scenario the group belongs to (the first scenario that holds it,
`force.openScenario`) before `selection.setActive(g)`.

### 3. Pop-up dim (AppPopup.swift ~150)
The scrim must cover the whole window, the bottom bar and hint line included. Find what draws over it or clips it.

### 4. Lists, app wide (every stage's list, Flexible included: his reply 2)
- Eye sweep (`EyeSweep.swift`): today only Lattice Setup's list (`SelectionsList` gates it on `usesLatticeList`).
  On for every list with eyes: Topology's Selections, Lattice, Flexible's lists, Design parts.
- Tap the name = rename (today: hold the name, his 11-22, now replaced). Hold a row, then drag = reorder. The order is
  saved in the project and is the order shown everywhere that list appears. Flexible's existing reorder is made to
  behave the same way.

### 5. The 3D arrow
- A shaded shaft and cone in the 3D scene (not a 2D overlay), sized to the part, its tip at the middle of the load
  faces for a Push (its tail there for a Pull). The handle (the same look as the primitives' handle) at the free end.
- One arrow per load; several loads on a group show several arrows.

### 6. The aim pop-up
- Fills most of the screen, centred (pop-up rules), a ghost outline of the part from one side, flat (orthographic),
  the load faces highlighted.
- Opens: when a load is made Push or Pull, and from the Direction row ("Aim" or the current direction label).
- Side chosen: of the six model views, the one looking most across the load's direction that sees its faces. A
  "Other side" switch shows the view turned 90 degrees around the load direction (his answer 3).
- The anchor is fixed at the middle of the load faces. The arrow starts straight in. Drag the handle to aim; detents
  every 45 degrees (snaps when near, free between). The two side views set the full 3D direction between them.
- Done: back to the view he came from (camera restored), the 3D arrow now aimed. In the main view the arrow is
  fine-tuned with the existing positioning gizmo (the one used by design boxes / keep-outs), rotate only.
- Captions 5 words or fewer, (i) for the rest. Details (From the face / Around) stays.

### 7. Several loads per selection
- Data: the group's first load stays where it is (`ForceModel.kinds[id] = .load(direction, kg)`, its aim and flip).
  Extra loads go in a new optional map (nil when none, so every existing project and job is byte-identical).
  Each extra load: kind (gravity / push / pull), kg, aim, flipped.
- Job: one load entry per group, force = the vector sum of all its loads (same faces). They act together (his answer 1).
  Safety margin scales the sum as today. A group's extra loads follow the group's scenario membership.
- UI: a "+" next to the 3D arrow and an "Add a load" line in the group's card; each load has its own Kind, Weight,
  Direction rows and a delete. The arrows of one group share its colour.
- The sum can be zero (loads cancel): today's `.zeroForce` diagnosis covers it.

## Tests (lean: one test per behaviour, each with a red control)
Bore + chamfer group aimed -> a force vector; un-aimed bore -> along its axis, into the part; two flat opposite faces
un-aimed -> still refused. Show it opens the scenario. Two loads on one group -> the job's force is their sum; one
load -> job bytes unchanged. Eye sweep and reorder on each list. The pop-up's detents and the two side views.
