# ECS, entities and scripts

Component lifecycle and lists, systems, entity destroy and clone, events, tags, scripts, the property table and saved scenes.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Gotchas

Each entry has cost real time and is self-contained: the incident that produced it is in the
local `ENGINEERING-LOG.md` where that file is present, but no rule here depends on reading it.

- **A loop that gathers components for a frame must test `Component::active()`,
  not `enabled()`.** `enabled()` is the component's OWN flag and says nothing
  about an entity — or a parent entity — that was switched off; `active()` is both
  halves, and it is the same condition `onEnable` / `onDisable` fire on. Gathered on
  `enabled()` alone, a light on a disabled entity goes on lighting the scene and
  casting its shadow while the mesh instances on that same entity vanish.
  `LightComponent` also
  syncs `active()` into its backing `Light`, because `shadowRenderer`,
  `shadowRendererLocal` and the cookie pass gate on `Light::enabled()` rather than
  on the component. Two sweeps deliberately take EVERY instance and say so in a
  comment: the lightmapper's layer backup, which must restore a light it widened
  even if that light is switched off mid-bake, and the camera's render-data purge,
  where a disabled light is exactly the one holding a stale pointer.

  CAMERAS too: `LayerComposition` builds its render actions from the camera's active
  state and fingerprints it, since built and fingerprinted from `enabled()` a camera on
  a disabled entity keeps rendering and switching the entity does not even trigger a
  rebuild. The fingerprint also carries the camera's clear flags, because
  `setupClears` COPIES them into the actions and a runtime change would otherwise be
  ignored. `tests/componentActiveTests.cpp` holds both.

  SCRIPTS likewise: every phase — initialize,
  postInitialize, fixedUpdate, update, postUpdate — gates on `active()`, and
  `Script::enabled()` folds in its component's active state, so a script on a
  disabled entity stops running rather than merely stopping being drawn.
  `ScriptComponent::onEnable` is what initializes a script created while the
  component was inactive; in a `setEnabled` override, which sees only the
  component's own flag, a script created on an entity that is enabled LATER would
  never initialize at all.

  PARTICLE SYSTEMS too: testing the component's and its own entity's `enabled()`
  keeps an emitter under a disabled PARENT simulating.
- **A script fires upstream's lifecycle events on ITSELF: `enable` / `disable` and `state`
  (bool) when `enabled()` changes, and `destroy` once.** `enabled()` is the script's own flag
  (`setEnabled`) AND its component's active state, so a component or entity switched off fires
  them too. `ScriptComponent` reports the state it is told (`Script::syncState`) rather than
  re-reading it, because `Entity::destroy` disables a component while its entity still reads
  as enabled: a destroyed entity's scripts fire `disable`, then `destroy`. A script created
  while inactive fires `enable` when it becomes active, BEFORE it initializes (upstream's
  order). `destroy` fires from `~ScriptComponent`: the entity is alive, its script component
  is not, so a handler must not reach for `entity()->script()`. And the engine fires
  `prerender` at the top of `Engine::render`, before the UI elements sync: the last point to
  move what this frame draws, after every update. `AnnotationManager` is built on all of
  them; `tests/annotationTests.cpp` holds the events.
- **A script may create a sibling or destroy its own entity from inside its own
  method, and the component's loops are built for it.** `ScriptComponent::forEachScript`
  walks by INDEX, so a script created mid-pass (appended, possibly reallocating the
  vector) runs in the same pass; and a `RunState` outlives the component, so when
  a script's `entity()->destroy()` frees the component mid-loop, the destructor hands the
  scripts to `RunState::retired` instead of freeing the one still executing and lets go
  of the state WITHOUT freeing it, and the outermost loop, which checks `alive` before
  touching the component again, frees it on the way out. The state is owned by hand, not
  by a `shared_ptr` copied per loop: that is two atomic operations per component per
  phase for a case that almost never happens. A loop that range-iterates
  `_scripts` makes both cases undefined behaviour that usually still works.
  `tests/scriptLifetimeTests.cpp` holds both, and under the `sanitize` preset a
  range-iterating loop aborts with a heap use-after-free.
- **A script is visited only in the phases its TYPE overrides.** `Script::phasesOf<T>()`
  decides at compile time which of `update`, `postUpdate` and `fixedUpdate` T (or a base
  between it and `Script`) overrides — `&T::update` names `Script`'s own member exactly
  when nothing did; a member that cannot be named (overloaded, inaccessible) counts as
  overridden, which is always safe. `Script::make<T>()` stamps the result on the instance,
  and `REGISTER_SCRIPT` and `ScriptRegistry::registerType<T>()` build through it. A
  HAND-WRITTEN factory (`registerType(name, [] { return std::make_unique<T>(); })`) gets
  `PHASE_ALL` and is visited in every phase: correct, only slower, so write
  `Script::make<T>()` there too. The script system keeps one execution-ordered component
  list PER PHASE; a component joins a list when it gains its first script implementing
  that phase (`componentGainedPhases`, safe mid-loop) and leaves them all when destroyed,
  so a component none of whose scripts implements a phase is not even read in it. With
  every script visited in all three phases, 50,000 scripts that override nothing cost
  4 ms of update a frame; now nothing. `SortedLoopArray::remove` finds its item by
  bisection on the key. `tests/scriptPhaseTests.cpp` holds the trait, the lists, order,
  disabled scripts and a phase gained mid-loop.
- **Component lifecycle runs in `Component::order()`, not container order.**
  Lowest first on enable, reverse on disable, creation order as the tiebreak;
  `RigidBodyComponent` returns -1 so its body exists before anything can move or
  query it. `onPostStateChange()` then runs over every component, which is where
  one wires itself to a sibling that had to exist first. Never iterate an
  `unordered_map` here: the order would vary per run.
- **Component systems emit `add` / `beforeremove` / `remove`, and
  `removeComponent(Entity*)` is the way to take a component away.** `Entity::removeComponent<T>()`
  goes through the owning system too (the property table's and the C API's removal did not,
  and the C API's per-component state outlived it). A system that
  needs its own bookkeeping on destruction must not declare an overload named
  `removeComponent` — that hides the virtual (`ScriptComponentSystem` calls its
  one `unregisterComponent` for exactly this reason).
- **`ComponentSystemRegistry::add` REJECTS a duplicate id, or a second system for
  the same component type, and keeps the first.** Overwriting the lookup maps would
  leave the original alive, owned and still subscribed behind an id that no longer
  resolves to it. `remove` erases from the owning vector and both
  maps together — partial erasure is the bug this pairing exists to prevent.
- **Component lists are PER ENGINE** (`Engine::components()`, a `ComponentRegistry`:
  `components().instances<RenderComponent>()`; `instancesOf<T>(registry)` when the registry
  may be null). Two engines in one process never see each other's components. Code reaches
  the registry through what it already holds: a system through `componentRegistry()`, a
  component through `registry()`, the renderer and the composition through the scene
  (`Scene::componentRegistry()`, set by the engine), the shadow passes through
  `ShadowRenderer::componentRegistry()`, which `collectShadowCasters` and
  `JointComponent::bodyWillBeDestroyed` take explicitly. A component joins its engine's
  registry from its constructor (`listInstance(this)`, resolved from its system's engine or
  its entity's hierarchy); one built in no engine's hierarchy — every glTF container entity
  — joins when its entity is inserted under an engine's root
  (`Entity::onInsertedIntoParent`), and moves with it to another engine. A component that
  outlives its engine is let go by the registry's destructor. A new component type calls
  `listInstance(this)` / `unlistInstance()` and includes `componentRegistry.h` in its .cpp;
  a test with no engine gives its components and composition a `ComponentRegistry` of its
  own (`joinRegistry`, `LayerComposition::setComponentRegistry`), or they are in no list
  at all. The batch mesh instances live there too
  (`ComponentRegistry::batchMeshInstances`), filled by the engine's `BatchManager`.
- **A component type's list keeps CREATION order, and a destroyed
  component leaves a NULL in it until the list is next read**
  (`framework/components/componentInstanceList.h`). The order is a process-wide creation
  serial, so a component listed LATE (a container inserted after newer components were
  made) is inserted at its creation position rather than appended;
  removal finds the slot by binary search on that serial and nulls it, and
  `items()` closes the holes in one ordered pass. A `std::erase` on a vector — a scan
  and a shift per removal — would make destroying K of N components cost K x N. Two
  rules follow. Every loop over a component list checks each entry for null — the list
  never hands out a hole, but a component destroyed during the loop becomes one under
  it (where an erase would shift the survivors and the loop skip one). And a destructor
  or teardown hook that
  walks its own type's list uses `forEachLive`, which does not compact, because it may
  run inside someone else's loop over `items()`. A new component type registers the
  same way; `tests/componentInstanceListTests.cpp` holds order, holes, a destroy
  mid-walk, late listing, two engines and a component outliving its engine. `ElementComponent`'s destructor sweeps the elements for `_maskedBy` only
  if it was ever handed out as a mask.
- **A node's `children()` follows the same contract.** Each child knows its slot
  (`_slotInParent`); `removeChild` (and deleting an attached node) leaves a NULL in the
  parent's `_children`, popping it outright when it is the last, and `children()` closes
  the holes in order before returning, so a caller never sees one — except a loop that
  removes a sibling from inside its own body, which then sees a null under it (never a
  shift). Such a loop checks for null and does not call `children()` on that node again
  inside the loop; every loop INSIDE `GraphNode` that can run callbacks (`fireOnHierarchy`,
  `notifyHierarchyStateChanged`) walks by index and skips holes. A `removeChild` that
  finds and erases is quadratic over many siblings. `tests/graphNodeTests.cpp` holds
  order, re-removal, deletion
  while attached and a removal mid-walk. `removeChild` DISABLES the detached subtree
  (DEVIATION: this engine renders from global component lists filtered by `active()`, so
  a detached entity left active would go on rendering), but `addChild` MOVING a node from
  one parent to another notifies only a real change of its enabled-in-hierarchy state:
  reparenting between two enabled parents fires no disable / enable.
- **`EventHandler::off(name, callback)` matches by function IDENTITY**: a function pointer,
  or the same captureless lambda object. A capturing lambda or a `std::function` cannot be
  compared and is a compile error there — keep the handle `on()` returned, or use a scope.
  A `once` handler is removed BEFORE it is called, so one that fires its own event, or
  throws, runs once; a throwing handler unwinds the dispatch (`DispatchScope`). A handler
  removed during a fire is SKIPPED by every fire still iterating (DEVIATION: upstream still
  calls it; here its owner may already be destroyed). `tests/eventHandlerDispatchTests.cpp`.
- **`Entity::destroy()` is the teardown path, and it does NOT free the node.**
  Descendants first, disable in order, `destroy` event, then each component
  released THROUGH the system that owns it (so `beforeremove` / `remove` fire for
  a destroyed entity exactly as for an explicit removal), in reverse creation
  order. It is idempotent and the destructor calls it. Ownership stays with the
  parent's `unique_ptr`: freeing inside `destroy()` would leave `this` dangling
  for the rest of the call. Note the `_destroying` guard in
  `removeComponentInstance` — teardown has already disabled everything in order,
  and without it each component would get a second `onDisable`.
- **Every render component of one primitive type shares ONE mesh per device**
  (`sharedPrimitiveMesh` in `renderComponent.cpp`, upstream's `getShapePrimitive`), and
  `setMaterial` swaps the instance's material IN PLACE, as upstream, instead of
  rebuilding the primitive. So nothing may modify a mesh reached through a primitive
  component — it is every such component's mesh; per-instance state (material,
  lightmap, mask, stencil, shadow flags) lives on the MeshInstance and survives a
  material change. A batched source's material change tears its group down
  (`sourcesLeaving`). DEVIATION: the cache holds meshes WEAKLY —
  the components co-own them (`_ownedMeshes`) and the last one to go frees the mesh —
  because the device fires no "destroy" a strong cache could clear on, and a mesh freed
  at static destruction would release its buffers into a device already gone. Boxes
  of one material tie in the sort key's mesh field and keep collection order.
  `tests/primitiveMeshSharingTests.cpp` counts the buffers.
- **`Entity::clone` is TWO passes, and a new component owes both.** The first builds
  the copy — node state and tags, then each component in CREATION order through
  `Component::cloneFrom` — and the second, once the whole subtree exists, calls
  `Component::resolveClonedReferences(source, map)`, which points any reference into
  the source subtree at its copy (`Component::remapCloned`) and leaves one outside it
  alone: joint ends, a button's image, skin bones and root, the legacy animation's
  model, and a script's own references through `Script::resolveClonedReferences`
  (upstream `resolveDuplicatedEntityReferenceProperties`). A component with settings
  overrides `cloneFrom`; one holding an Entity or node pointer overrides the second
  too. Scripts are recreated by NAME and copy nothing unless `Script::cloneFrom` does
  — the stand-in for upstream's attribute copy. A render clone takes
  `MeshInstance::cloneFor` (shared mesh and material ownership, its own morph and skin
  instance, no lightmap or instancing) and CO-OWNS a primitive mesh, and skips
  instances a splat, emitter or wide line attached; those owners rebuild their own.
  A component without its own `cloneFrom` comes back default-constructed.
  `tests/entityCloneTests.cpp` fails when a component comes back default-constructed,
  a reference is not remapped, or a cloned box borrows its mesh from the source.
- **`Tags::add` / `remove` forward through a const reference.** With a string literal
  the variadic template would otherwise re-deduce itself for the vector it builds and
  recurse until the stack runs out.
- **`Engine::start()` must be called AFTER the scene exists.** It fires the
  initialize phase (`start`, then systems `initialize` / `postInitialize`, then
  the app's `initialize` / `postinitialize`) and then ticks. `ExampleApp` starts
  the engine in `run()` once `create()` has returned, for exactly this reason —
  starting it in `initEngine()` initializes an empty world and renders an empty
  first frame. Every script initializes before any script post-initializes.
  The tick `start()` ends with renders a frame, so `ExampleApp` runs the example's own
  `update(0)` on `postinitialize`, as it does before every frame of its loop: without it
  that first frame shows the example's defaults (a dynamic sky at noon). Its `preRender()`
  runs for that frame too, from the engine's `prerender` event: without it `car-showcase`'s
  first frame had no planar reflection target (created there) and drew the reflection camera
  into the back buffer, so a precompile of that frame built the wrong pipelines.
- **A raw `Entity*` an object keeps must follow the entity's `destroy` event**: subscribe
  when set, clear the pointer in the handler, and `off()` the handle in the owner's
  destructor (a handler that outlives its owner is a use-after-free the sanitizer build
  catches). `DestroyWatch` (`framework/destroyWatch.h`) is that handle: `watch()` on set,
  and it unsubscribes on the next `watch()`, `reset()` and in its destructor. Joint ends, the transform gizmo's target, a button's image entity and the
  outline renderer's records do; `tests/triageContractsTests.cpp` holds the button.
- **Code that edits engine state GENERICALLY goes through the property table**
  (`framework/properties/propertyTable.h`, ARCHITECTURE.md design direction 4): the dump, the
  harness's assignments and the coming C API read the same `PropertyRegistry`, so a property is
  one `.property(name, getter, setter)` line in `builtinProperties.cpp` (named after its getter,
  the value type deduced from it, an enum given its `options`), never glue at each consumer. A new
  setter on a registered type that should be editable owes its line. A setter must accept the
  value its getter returns and leave the getter reading it back: `tests/propertyTableTests.cpp`
  sweeps every property of every type for exactly that, so a getter that reports something the
  setter does not take (a derived or fitted value) is registered READ-ONLY instead. Code across
  that boundary names an entity by `EntityId` (process-wide, never reused; `Engine::entityById`
  answers null for a freed or `destroying()` entity) or by `Entity::path()`, never by pointer.
  The C API reaches every registered type and property with no code of its own; a component type
  is added and removed by name only when its registration says how (`TypeBuilder::component`,
  `registerComponent<C>` in `builtinProperties.cpp`). A new feature that is opt-in owes its
  lines too, or it reaches C++ and the harness but not the C API and VisuTwin.jl. A camera FRAME
  EFFECT is an object, not a field: its properties sit on the camera (`motionBlur*`), a setting
  given before the effect exists adds it switched OFF (an inactive effect costs the frame
  nothing), and `...Enabled` false keeps it with its settings, so set(get()) holds either way.
  An effect is copied with a cloned camera only through `CameraFrameEffect::cloneSettings()`
  (motion blur overrides it); one that does not is left off the clone. A property's `range` is
  metadata, never enforced by `PropertyRegistry::set`: a setter that cannot take any value
  clamps itself, and the range states the clamp it applies. A
  texture is not a property value: a component holding one by raw pointer gets a C API call
  that co-owns the resource's owner (`vt_decal_set_texture`, as `vt_material_set_texture`),
  and drops it when the texture is cleared.
- **A saved scene is the property table plus four tables, so what the table does not hold is
  not saved** (`framework/serialization/sceneFile.h`; ARCHITECTURE.md, saved scenes). Three
  things follow for new code. (1) A component's state that should survive a save is a
  registered property, and its getter must report what its setter keeps: a member default the
  setter would turn into something else (the camera controls' farthest zoom read 0 and came
  back infinite) changes a scene on every save. (2) The saver reads defaults from a scratch entity
  given every component type, so adding a component to an entity outside the hierarchy must
  have no lasting effect. (3) A texture loaded from a file outside `Asset` sets
  `Texture::sourceFile` itself, a new material map gets a line in `kMaterialMaps`, and anything
  else that instantiates a model marks the instance (`ContainerResource::markInstance`), or a
  saved scene leaves it out or writes the model's whole tree.
