## What Designs Am I Happy With?

1. `GraphicsBuffer` + `GraphicsBufferManager`.

	* Strong separation between Data and Function makes for clean logic
	* Singular purpose, `GraphicsBuffer` is just an abstraction over a contiguous block of memory, `GraphicsBufferManager` is just a manager for the memory
	* Nice interface, using inheritance here such that `GraphicsResourceManager` inlines the public interface of the `GraphicsBufferManager` makes usage of the manager extremely concise, no need to request the buffer manager and it makes sense as the buffer manager is part of the resource manager itself.
	* Easily extensible, adding additional buffers was a breeze as it follows the *Open-Closed-Principle*.
	* Lots of unit tests and clear TDD engineering was followed.
	* Realtime visualisable buffer fill/capacity means there's lots of feedback.

2. `Renderer`/`Pipeline` classes.

	* Each renderer/pipeline is only responsible and does 1 thing.
	* Easily extensible, many additional pipelines and renderers were added without much refactoring.
	* Small interface, not much needs to be exposed. So it's considered a "deep" interface as opposed to a "shallow" one which is universally good.

3. Strong separation between `GraphicsEngine` and rest of code.

	* There's no mention of vulkan outside of the `GraphicsEngine` so code complexity is reduced
	* Makes it easier to integrate multiple graphics APIs


## Resolved Design Problems

* Per-combination object classes (clickable, light-source, ...) were replaced by the ECS.
* 2D-shape composition and per-shape classes (`CircleShape`, `CubeObject`, ...) were replaced by 3D meshes.
* Templating `GraphicsEngine` (and therefore `GameEngine`) to allow GPU-free tests and multiple graphics APIs was removed: it cost compile time and code bloat without enabling graphics unit tests.


## What Designs Am I On the Fence About?

1. `GraphicsEngineBaseModule` design pattern.
   
	Advantages:
	* Very easy access to every possible Vulkan related abstraction/object i.e. logical device and buffers

	Disadvantages:
	* Code bloat.
	* Tight coupling between graphics engine and graphics engine modules.


## Principles I Followed/Plan on Following

* Dedicate time early on to designing interfaces before implementation, good interfaces/abstractions can be monumental
* Move fast and break things, as the engine grows more and more complexity will be introduced if on every feature we go through and make sure every niche component doesn't break then this will become an exponentially compounding time drain. Instead by fixing things when needed and only in between multiple features, we can potentially save time on potential redesigns
