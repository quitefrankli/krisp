# ui-thread-ownership Specification

## Purpose

Give engine and application UI one owning thread, so panels can read and change engine state without cross-thread locking. The renderer receives only completed, self-contained UI frames.

## Requirements

### Requirement: Single-thread UI ownership
The engine SHALL build all immediate-mode UI (engine panels, persistent overlays, application UI, the performance overlay and the loading screen) on the thread that processes native window events and runs simulation. UI widget state SHALL NOT be read or written by the graphics thread.

#### Scenario: Panel changes engine state
- **WHEN** a user edits a value in an engine or application panel
- **THEN** the change is applied to engine state on the same thread that built the panel, without waiting for a lock held by the graphics thread

#### Scenario: Input reaches the UI
- **WHEN** keyboard, mouse or scroll input arrives during native event processing
- **THEN** the UI observes it on the thread that delivered it, with no cross-thread forwarding

### Requirement: Graphics API confined to the graphics thread
The UI thread SHALL NOT create, hold, or call graphics-API objects, and SHALL NOT share UI-library state with the renderer. The renderer SHALL NOT read or write UI-thread UI-library state. Only immutable published data and atomic request values SHALL cross between them.

#### Scenario: UI shows a renderer-owned image
- **WHEN** a panel displays an image produced by the renderer
- **THEN** the panel holds only an opaque engine key for it, and the graphics-API object stays owned and resolved on the graphics thread

#### Scenario: UI and renderer run concurrently
- **WHEN** the UI thread builds a frame while the renderer records the previous one
- **THEN** neither thread accesses state owned by the other, and a thread-sanitised run reports no races between them

### Requirement: No shared UI lock
UI processing and UI rendering SHALL NOT serialise on a shared lock. A slow panel action on the UI thread SHALL NOT block graphics submission, and graphics work SHALL NOT block UI processing.

#### Scenario: Slow panel action
- **WHEN** a panel action takes longer than several render frames (for example, a scene save)
- **THEN** the graphics thread keeps presenting frames using the latest published UI frame until the action finishes

#### Scenario: Graphics thread stalls
- **WHEN** the graphics thread is blocked waiting on GPU work or presentation
- **THEN** UI processing and native event handling continue without waiting for it

### Requirement: Latest-wins UI frame publication
Each completed UI frame SHALL be published to the renderer as an immutable, self-contained copy that references no mutable UI-thread memory. The renderer SHALL draw the most recently published UI frame, skip older unconsumed frames, and redraw the last frame when no newer one exists.

#### Scenario: Renderer faster than simulation
- **WHEN** the graphics thread presents several frames between two UI publications
- **THEN** each presented frame shows the same latest UI frame

#### Scenario: Simulation faster than renderer
- **WHEN** several UI frames are published between two graphics submissions
- **THEN** the next submission draws only the newest UI frame, and publication never waits for the renderer

#### Scenario: UI thread rebuilds while rendering
- **WHEN** the UI thread starts building the next UI frame while the renderer is recording a published one
- **THEN** the recorded output is unaffected by the new build

### Requirement: UI available during loading
The engine SHALL keep publishing UI frames, including the loading screen and the opt-in performance overlay, while startup loading is in progress.

#### Scenario: Startup loading
- **WHEN** the engine is loading startup resources
- **THEN** the loading screen is presented and keeps updating until loading completes or is cancelled

### Requirement: UI-managed texture transfer
Textures created or updated by the UI library (such as font atlases) SHALL reach the renderer as copied update data in the same publication as the first UI frame that needs them. Draws using such a texture SHALL use its contents as of that frame.

#### Scenario: Font atlas grows
- **WHEN** a UI frame needs glyphs that require new or updated atlas texture data
- **THEN** the renderer applies that update before drawing the frame, and the text renders correctly

#### Scenario: Skipped frame carries a texture update
- **WHEN** a UI frame carrying a texture update is superseded before the renderer consumes it
- **THEN** the update is still applied before any later frame that depends on it is drawn

### Requirement: Renderer-owned UI image lifetime
Renderer-owned images shown in UI (such as texture previews and render-slice previews) SHALL stay valid for as long as any published, unconsumed or in-flight UI frame references them. Panels SHALL request these images from the renderer rather than creating renderer resources themselves.

#### Scenario: Preview replaced
- **WHEN** a panel requests a different preview image while the old one is still referenced by an in-flight UI frame
- **THEN** the old image is released only after no pending or in-flight frame references it, and later UI frames show the new image

#### Scenario: Preview load fails
- **WHEN** the renderer cannot create a requested preview image
- **THEN** the requesting panel reports the error on a later UI frame and keeps running

### Requirement: Renderer-sourced UI values
Values shown in UI that originate on the graphics thread (such as GPU buffer capacities and recording status) SHALL be published to the UI thread as complete, consistent values. Partially written values SHALL never be observable.

#### Scenario: Buffer capacities change
- **WHEN** graphics buffers grow
- **THEN** a later UI frame shows the new filled and total capacities for all buffers from one consistent update
