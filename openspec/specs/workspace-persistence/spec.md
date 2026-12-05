# workspace-persistence Specification

## Purpose

Lets an interactive application reopen with the native window geometry and UI workspace layout the user left it in, without making explicitly sized or automated runs depend on per-user saved state.

## Requirements

### Requirement: Restore native window geometry
When an application does not specify a window size, the engine SHALL restore the window's last saved restored position, restored size and maximised state from per-application user configuration before the window first becomes visible. With no saved geometry, the window SHALL open at the engine default size, centred on the primary monitor's work area.

#### Scenario: Relaunch after moving and resizing
- **GIVEN** an application without an explicit window size that last shut down with its window moved and resized
- **WHEN** the application is launched again
- **THEN** the window first appears at the saved position and size

#### Scenario: Relaunch after closing maximised
- **GIVEN** an application whose window was maximised at shutdown
- **WHEN** the application is launched again
- **THEN** the window opens maximised
- **AND** un-maximising it returns it to the restored position and size it had before it was maximised

#### Scenario: First launch
- **WHEN** an application without an explicit window size launches with no saved geometry
- **THEN** the window opens at the engine default size, centred on the primary monitor's work area

### Requirement: Save native window geometry on shutdown
On orderly shutdown of an application whose geometry is persisted, the engine SHALL save the window's restored position and size and its maximised state to per-application user configuration. Minimised or maximised state at shutdown SHALL NOT replace the saved restored rectangle.

#### Scenario: Close while maximised
- **GIVEN** a window that was moved and resized, then maximised
- **WHEN** the application shuts down
- **THEN** the saved geometry holds the pre-maximise position and size with the maximised flag set

#### Scenario: Close while minimised
- **GIVEN** a window that was minimised
- **WHEN** the application shuts down
- **THEN** the saved geometry holds the last position and size the window had while not minimised

### Requirement: Explicitly sized runs ignore saved geometry
When an application specifies the window width or height, the engine SHALL use the specified dimensions and default placement, and SHALL neither read nor write saved window geometry.

#### Scenario: Benchmark with explicit size
- **GIVEN** saved geometry exists for an application
- **WHEN** the application launches with an explicit window size
- **THEN** the window uses the explicit size and default placement
- **AND** the saved geometry is unchanged after shutdown

### Requirement: Recover from unusable saved geometry
The engine SHALL NOT fail startup because of saved geometry. A missing, unreadable or malformed geometry file SHALL fall back to the default geometry. A saved window that doesn't sufficiently overlap any monitor's work area SHALL be centred on the primary monitor, and a size larger than the target work area SHALL be reduced to fit.

#### Scenario: Monitor no longer connected
- **GIVEN** saved geometry that places the window on a monitor that is no longer connected
- **WHEN** the application launches
- **THEN** the window opens centred on the primary monitor's work area and fully within it

#### Scenario: Saved size exceeds the display
- **GIVEN** saved geometry larger than the work area of the monitor it lands on
- **WHEN** the application launches
- **THEN** the window size is reduced to fit within that work area

#### Scenario: Corrupt geometry file
- **GIVEN** a geometry file that cannot be parsed or contains invalid values
- **WHEN** the application launches
- **THEN** startup succeeds with the default geometry and a diagnostic is logged

### Requirement: Restore UI workspace layout
The engine SHALL persist the docked UI layout, panel sizes and panel visibility in per-application user configuration, restore them on the next launch, and build the default layout only when no saved layout exists or when the user requests a layout reset.

#### Scenario: Relaunch after rearranging panels
- **GIVEN** a user who rearranged docked panels and hid a panel
- **WHEN** the application shuts down and launches again
- **THEN** the panels appear in the same dock arrangement with the same visibility

#### Scenario: Reset layout
- **WHEN** the user requests a layout reset
- **THEN** the default layout is rebuilt and saved over the previous layout
