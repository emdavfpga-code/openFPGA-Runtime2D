# Physics

`src/phys.c` is our own rigid body engine, written from general knowledge of how such engines work. No code was taken from Box2D or
GameMaker. `src/physgml.c` connects it to rooms, objects and scripts. The behaviour comes from the public manual and from facts read in the
public HTML5 runtime. Nothing here was compared with a running GameMaker game.

## How a frame goes

1. After movement and paths, before ordinary collision events, `phys_step` runs. Order in a frame: Step, movement, physics, collision
   events of the physics, ordinary collision events, End Step.
2. Kinematic and static bodies that follow a path move to the x and y of their instance.
3. The world makes `update speed / room speed` steps (the last one shorter), so a second of game time is always a second of physics.
4. Forces are cleared, x, y and image_angle are written back, then collision events run.

One step in the engine: speeds from forces; shapes that left their margin look for new neighbours (moving shapes are compared directly,
static ones sit in a tree); touching points by separating axes and clipping; groups that touch sleep and wake together. Bodies that touch
nothing move at once, exactly by `v += g*h; y += v*h`. Bodies with contacts or joints make 4 smaller steps (0.4 x the iterations setting),
each with one round that also pushes overlaps apart and one that does not. This keeps a pile of ten boxes still and makes it fall asleep.
Something fast looks ahead instead of jumping over a thin wall.

Only `+ - * /`, square root and our own sine are used, so the PC build with 32-bit reals and the Pocket give the same numbers.

## Facts used (manual or HTML5 runtime)

- Positions are scaled by metres per pixel. Forces, impulses, torque, gravity, motor speed and motor torque are not scaled.
- `phy_speed_*` is pixels per step, `phy_linear_velocity_*` pixels per second, `phy_angular_velocity` degrees per second, clockwise positive.
  `phy_rotation` is the negative of `image_angle`.
- Two instances collide when either has a collision event with the other (or with a parent of it). A shared group number that is not 0 decides
  instead: positive always, negative never.
- Collision events run every step while two fixtures touch, once per pair of fixtures. A sensor gives one event, when the contact begins.
- Density above 0 makes a body dynamic, else the kinematic setting decides, else it is static.
- hspeed, vspeed, gravity and friction of the instance do not move a body. Writing x or y does not either; the next step writes them back.

## Our choices: not confirmed

- File layout: circle objects have centre x, y and radius as their first three numbers. The centre is taken as an offset from the origin.
- Inherited objects: the physics settings of the parent are not used for a child, as the manual says.
- An object with physics but no sprite gets a body too.
- In a physics room, instances without a body move and collide in the ordinary way, also with bodies. Between two bodies only physics events run.
- Outside a world, or for an instance without a body, phy_ variables read as 0 and writing does nothing.
- `phy_collision_x` and its friends work both plain (first point) and with an index. The normal points from the first to the second instance
  and is the same in both events. When the first event destroys the other instance, the second event is skipped for the dead one only.
- `phy_speed` is the length of (`phy_speed_x`, `phy_speed_y`); the HTML5 runtime seems to divide twice.
- `phy_inertia` is around the origin of the instance. `physics_mass_properties` takes the inertia around the given centre.
- A sleeping body causes no collision events. A deactivated instance or `phy_active = false` takes the body out until it comes back; it keeps its speed.
- `instance_change` builds the body of the new object and keeps the speed. `instance_copy` copies fixtures and speed.
- A persistent instance takes its body along (fixtures, speed; rescaled to the new room), without joints. In a room without physics the
  body is dropped. A persistent room keeps its whole world, joints included.
- New fixtures: friction 0.2, restitution 0, density 0. Two frictions mix as the square root of their product, two restitutions as the larger.
- Bounces need more than 1 metre per second. A body moves at most 2 metres and turns a quarter in one step.
- Polygons: points may come in any order, their convex outline is used, at most 8 corners (the least important ones go).
- Fixture ids given by bind are places in the instance's list, starting at 0.
- `physics_world_create` in a room that has a world only changes the scale; bodies keep their pixels.
- Joints: the weld angle is negated degrees, revolute limits are degrees, `phy_joint_angle` reads in radians, speeds in radians or metres per
  second. Anchors, lengths and the prismatic translation are in pixels (as the manual says "in the room"). For prismatic joints the
  two angle limit values are the limits in pixels. Wheel joints with frequency 0 slide freely.
- The numbers of the phy_joint_ constants (0 anchor_1_x to 24 max_force) are the order in the HTML5 runtime. The phy_debug_render_ flags are
  taken as 1 shapes, 2 joints, 8 boxes, 32 pairs, 64 centres of mass. The compiler puts these numbers into the bytecode.
- The friction joint limits x and y separately instead of the length of both.
- `physics_raycast` returns an array of structs (instance, hitpointX, hitpointY, normalX, normalY, fraction) from near to far, or undefined.

## Missing

`physics_particle_*` (liquids and soft bodies) stops the game with "physics particles (liquids and soft bodies) are not supported".

## Speed

Kit simulator, one 60 Hz frame is 1.58 million cycles. Whole frame with drawing, 320x240, boxes and balls falling into a heap:

| bodies | all moving, average (worst) | later |
|---|---|---|
| 0 | 0.27 million | |
| 10 | 0.42 (0.52) | asleep: 0.39 |
| 30 | 1.20 (1.28) | asleep: 0.79 |
| 30, never allowed to sleep | 1.24 (1.32) | 1.32 (1.33) |
| 60 | 2.24 (2.45): about 40 frames per second | 1.50 on average |
| 60, never allowed to sleep | 2.33 (2.55) | 2.42 (2.60) |

The demo game, which has no physics, takes 0.2 % more cycles than 0.2.0.
