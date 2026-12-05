# Physics

The physics world, rigid bodies, joints and Jolt.

Part of the agent guidelines: `AGENTS.md` holds the rules that bind everywhere and links here.

## Physics

The engine owns NO simulation. `framework/physics/physicsWorld.h` declares
`PhysicsWorld` / `PhysicsBody` / `PhysicsBodyDesc`, and an application supplies an
implementation through `AppOptions::physicsWorld` — the same rule component
systems follow. `createJoltPhysicsWorld()` returns the Jolt-backed one.

    options.registerComponentSystem<CollisionComponentSystem>();
    options.registerComponentSystem<RigidBodyComponentSystem>();
    options.physicsWorld = createJoltPhysicsWorld();

- **With no world supplied nothing simulates and nothing breaks.** The rigid-body
  component holds its settings, and `raycastFirst`/`raycastAll` fall back to the
  CPU sweep over collision bounds that predates the seam. Every physics example
  (`falling-shapes`, `physics/joints`, `raycast`) supplies the Jolt world, as
  upstream's use a real physics engine, so only a test reaches the fallback.
- `RigidBodyComponentSystem` resolves the world on its first update, not in its
  constructor. Component systems are built from `AppOptions` before the engine has
  finished storing everything else that came with it, and a world read once at
  construction is null forever — a whole scene frozen with nothing to show why.
- The body is created lazily from the component's settings plus the sibling
  `CollisionComponent`'s shape, so authoring order does not matter. Mass, friction,
  restitution and damping then update the LIVE body (`PhysicsBody::setMass` / `setFriction`
  / `setRestitution` / `setDamping`) and an unchanged value does nothing; only the type, or a
  mass the backend refuses in place (0, "from the shape"), rebuilds it, and a rebuilt dynamic
  body keeps its velocities. Velocity, impulse, torque impulse, force and torque given before
  the body exists (or while a rebuild is pending) are STORED and applied at creation, before
  the step: a projectile launched in the frame it is spawned must not be dropped.
- **Static bodies do not get their transform written back** (nothing else should
  be fighting whatever placed them) and **kinematic bodies are pushed the other
  way**: the entity's transform goes INTO the simulation.
- **The world is stepped on `fixedUpdate`, not `update`.** `Engine::update` owns
  the accumulator and fires it zero or more times a frame at
  `Engine::fixedDeltaTime()`; `RigidBodyComponentSystem::step(dt)` is public for
  driving the simulation from another clock, and `setTimeScale(0)` pauses it
  (nothing steps, nothing is written back) while the rest of the engine runs on.
  `Engine::update` clamps the frame time to `maxDeltaTime()` (0.1 s) and multiplies it by
  `timeScale()` before anything sees it, the accumulator included; `VISUTWIN_FIXED_DT`
  raises the clamp to its own value, so a magnifying 2.0 step still gets through.
- **The CPU raycast fallback skips colliders that are not `active()`.** Testing the
  components' own `enabled()` alone would still hit a collider on a disabled entity,
  or under a disabled parent; `tests/raycastFallbackTests.cpp`.
- **`raycastAll` returns hits NEAREST FIRST on both paths**, so the order does not
  depend on whether a physics world has been supplied.
- **Only an ACTIVE body is in the world.** Disabling the rigid body, its entity, a parent or
  the sibling collision component destroys the body at once (joints let go first through
  `bodyWillBeDestroyed`), so nothing collides with it and world raycasts miss it; enabled
  again, it is recreated on the next step at the entity's CURRENT transform, at rest. A
  disabled joint destroys its constraint and is rebuilt when enabled again. Both systems
  visit INACTIVE components too, so the sync can remove them.
- **A joint lets go of its constraint BEFORE the world frees it.** The world destroys
  every joint touching a body it destroys, so `RigidBodyComponent` calls
  `JointComponent::bodyWillBeDestroyed(registry(), entity)` before each `destroyBody` (a setter
  that rebuilds the body, `releaseBody`, the destructor); each joint naming that entity
  drops its constraint and is rebuilt against the new body. A joint also watches its
  ends' `destroy` events: a destroyed end drops the joint and clears the reference, and
  the joint stays gone until an end is set again rather than re-pinning that end to the
  world. Without it the component would keep the freed pointer and call `isBroken()`
  on it every update. `tests/jointLifetimeTests.cpp` runs the components against a world
  that never frees its joints and counts every call on a dead one.
- **A dynamic body on a MIRRORED entity writes back the rotation it turned through,
  not a world rotation** (`RigidBodyComponent::setMirroredTransform`, upstream #9500).
  The rotation read from a mirrored world transform is not the entity's: 
  `Quaternion::fromMatrix4` negates the X axis of a mirrored basis, and two negative
  scale factors read as a 180-degree turn. Written back as the world rotation it would
  turn the entity on its first step (negative local Y, Y and Z, or a mirrored parent; a
  lone negative X is exactly what the extraction undoes and is right either way). The
  delta is
  applied to the LOCAL rotation, expressed in the parent's space and reflected through
  YZ under a mirrored parent. `tests/mirroredBodyTests.cpp` drives it with a world
  that holds bodies still or turns them by a known rotation.
- `teleport()` rather than `setPosition()` on a simulated entity: the step would
  overwrite a bare transform, and Jolt does not wake a body that was only moved.
- `CollisionComponent::height` is the FULL height for a capsule, caps included, and
  defaults to 2; the backend converts to Jolt's cylindrical half-height. A joint defaults
  to FIXED, and a ball joint's swing and twist limits of 0 mean UNLIMITED here.
- **A collision shape may sit OFF its body, and a compound is made of its descendants.**
  `CollisionComponent::setLinearOffset` / `setAngularOffset` place the shape in the entity's
  rotated, unscaled space (upstream's offsets; `shapePosition()` / `shapeRotation()` answer
  where it is); the BODY stays at the entity, which is what is written back, and the backend
  wraps the shape (`PhysicsShapeDesc::offsetPosition` / `offsetRotation`, Jolt's
  `RotatedTranslatedShape`). Type `compound` has no shape of its own: `describeShape` gathers
  the collision shapes of the entity's descendants, each placed where its entity sits
  relative to the compound (plus its own offsets), stopping at a descendant with a rigid body
  or a compound of its own (`PhysicsBodyDesc::children`, a `StaticCompoundShape`). The places
  are composed from LOCAL transforms down from the compound, not differenced from world
  ones: those carry rounding that differs between a Debug and a Release build, and a pile of
  compounds is chaotic enough to land differently on the two (`compound-collision`'s Metal
  Debug and Vulkan Release frames differed by 32k pixels; now 5). The body
  description is the collision component's to build (`describeShape`), not the rigid body's.
  A part enabled or disabled rebuilds the compound's body (`RigidBodyComponent::rebuildBody`,
  velocities kept); a part MOVED, or a shape setting changed, after the body exists is not
  seen until something rebuilds it. `tests/rigidBodyStateTests.cpp` holds the gathering and
  `tests/physicsWorldTests.cpp` the shapes in Jolt; `offset-collision` and
  `compound-collision` show both.
- **A joint lives on its OWN entity, and that entity's transform is the joint
  FRAME** — its local **X axis is the primary axis** (hinge rotation, slider
  travel, ball twist). Position and orient the entity, parent it, THEN add the
  component; the frame is captured from the final world transform. That is
  upstream's convention, and it is why `JointComponent` takes `entityA` /
  `entityB` rather than an anchor offset. A null `entityB` pins that end to the
  world.
- **Constraints are built as (B, A), not (A, B).** The backend measures a
  constraint's angle and travel from body 1 toward body 2, so the ANCHOR has to go
  first for a positive motor speed or limit to move end A the way the caller
  means. Built the other way round a slider told to run at +1.5 travels at -1.5.
- **Two body locks cannot be taken separately.** Jolt asserts on the deadlock
  risk; `BodyLockMultiWrite` takes both and orders them itself. Without a Jolt
  assert handler installed this arrives as a bare SIGTRAP with nothing on stderr,
  so `joltPhysicsWorld.cpp` installs one.
- Joint limits and motor speeds are authored in DEGREES for a hinge and metres for
  a slider, matching upstream; the component converts.
