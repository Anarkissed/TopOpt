// LoadsAndLists — small rules of track "Loads and lists" (his go 2026-11-30; docs/design/topology-loads/plan.md).

import Foundation

extension ForceModel {
    /// ★ §2 "Show it opens the right scenario": the scenario to open before a group is picked — the open one when it already
    /// holds the group, else the first scenario that does. nil with one scenario (nothing to open).
    public func scenarioToShow(_ group: UUID) -> UUID? {
        guard hasScenarios else { return nil }
        if self.group(group, isIn: activeScenarioID) { return nil }
        return scenarioList.first { self.group(group, isIn: $0.id) }?.id
    }
}
