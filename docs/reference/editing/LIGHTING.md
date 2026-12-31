# Lighting and Reflections

## Dynamic lights in levels

Tick `Dynamic` in the level editor's `Light Properties` to light the level at runtime instead of baking the light into lightmaps. This works in levels saved with Alpine Faction (RFL v300+). Older levels keep such lights static.

| Option | Description |
| --- | --- |
| `Dynamic` | The light is left out of `Calculate Lighting` and shines at runtime. |
| `Runtime Shadows` | A dynamic point light or `Circular Spotlight` casts shadows of level geometry, movers and objects (RFL v307+). Tube lights ignore it, and so do spotlights whose `FOV` and `FOV Dropoff` add up to more than 160 degrees. Unticking `Dynamic` unticks it and grays it out. Direct3D 11 renderer only. |

Limits of `Runtime Shadows`:

- A view has room for the shadows of 24 spotlights or 4 point lights, or a mix where a point light counts as 6 spotlights. The player's headlamp and the headlights of the vehicle they ride in come first, then the lights that look largest in the view. The rest shine without shadows.
- A point light costs more than a spotlight, mostly when something moves near it. Use a spotlight where one will do.
- Dynamic lights in levels saved before RFL v307 cast no shadows. Save the level again to turn them on.
- In a monitor view, sides of a point light that the player isn't looking toward may be unshadowed or show objects where they last were.
- The level editor's 3D view doesn't show these shadows.
- A scrolling texture with holes casts a shadow that stands still.
- A static light in an older level can still have the option on. `Calculate Lighting` then bakes shadows for the light even when `Shadow Casting` is off. To clear the option, tick `Dynamic` and untick it again.

Link an `Anchor_Marker` or `Anchor_Marker_Orient` event to a dynamic light and put the event in a moving group to move the light. `Anchor_Marker_Orient` also turns spotlights and tube lights (RFL v307+).

## What casts shadows

- Grates, faces with `alpha_test` and mesh parts with alpha textures cast shadows with holes.
- On detail brushes, a see-through face casts none if its texture name starts with `gls_`, even with `alpha_test`. With any other name it counts as a grate, so tinted glass casts a shadow wherever it is more than half opaque.
- Liquids, terrain decorations, particles and additive materials cast none.
- The player's own body casts none, and neither does that of a player spectated in first person.
- The first-person weapon receives no shadows of lights, and the player's own headlamp doesn't light it.

## Shadows from other lights

With the `Light shadows` option or `r_lightshadows` at level 2 or higher, muzzle flashes, projectiles, explosions, burning characters and corpses (single player only), vehicle fires and the sparks of vehicle collisions also cast shadows, without any setup in the level. They have room of their own for 2 lights at once, so they never take shadows from level lights. The player's own muzzle flash gets that room first, and fires last. A character casts no shadow of its own muzzle flash or fire, and neither does a vehicle of its own fire or sparks.

Level 3 (`All`) adds the lasting glows, also without any setup:

- players holding a powerup, and flag carriers
- the Bagman bag, the Salvage flag and the Scavenger cartridge, carried or not
- the Scavenger drop zone
- lights on rope emitter decorations

Glows share the room of level lights but rank last, so they only take what level lights, the headlamp and vehicle headlights leave. An object casts no shadow of its own glow, and neither does a flag or cartridge on its carrier or the vehicle a carrier rides in.

## Normal maps

An ATX texture can name a normal map that gives its surface bumps in the light of dynamic and static lights. See the [`[normal]` section](ATX.md#normal) of the ATX reference. Direct3D 11 renderer only.

## Glow maps

An ATX texture can name a glow map for parts of it that shine by themselves, whatever the light. It casts no light on anything else. See the [`[glow]` section](ATX.md#glow) of the ATX reference. Direct3D 11 renderer only.

## Specular maps

An ATX texture can be shiny, so that dynamic lights leave highlights on it, and static lights too where it has a normal map. A specular map sets which parts shine. See the [`[specular]` section](ATX.md#specular) of the ATX reference. Direct3D 11 renderer only.

## Height maps

An ATX texture can name a height map that gives it visible depth. It changes neither lightmaps nor shadows. See the [`[height]` section](ATX.md#height) of the ATX reference. Direct3D 11 renderer only.

## Reflections

Tick `Mirrored` in the level editor's `Face Properties` to make a flat face reflect its surroundings, such as a polished floor, a mirror or a window. This needs a level saved as RFL v307 or later. Older levels ignore the option. Direct3D 11 renderer only.

- The texture's [`[reflect]` section](ATX.md#reflect) sets how strong the reflection is.
- Mirror images show level geometry, movers, meshes, items, characters and the player. They don't show particles, weather, ropes, lightning bolts, glares, liquids or other mirror images. They are drawn at half resolution.
- Each plane that reflects draws the scene once more, so it costs about as much as another view of the same area. Faces on one plane that face the same way share that cost: a floor of many faces costs as much as one of a single face, but a step up or down makes a second plane.
- The `Reflections` option or `r_reflections` limits how many planes reflect at once, 4 by default. The nearest and largest in view come first. The rest show no mirror image, but can [reflect their room](#rooms-in-shiny-surfaces) instead.
- Mirror images fade out from 45 to 60 meters away. That is measured to the nearest point of the surface, not per pixel, so a long floor the viewer stands on mirrors all the way to its end.
- Faces in moving groups, faces in the sky room and terrain show no mirror images.
- There are no mirror images in monitor views, in the rail gun's scanner or while the viewer is in a liquid.
- The level editor's 3D view doesn't show mirror images.

### Rooms in shiny surfaces

Every surface whose texture has a [`[specular]`](ATX.md#specular) or [`[reflect]`](ATX.md#reflect) section reflects the room it is in, in levels of any version. That includes level faces, detail brushes, movers, meshes, clutter, items, characters and the first-person weapon. It works through *reflection probes*: the game captures what a room looks like from one point and shows that on the shiny surfaces in it, blurred for textures with a low `gloss`. Direct3D 11 renderer only.

- Each room without a [placed probe](#placed-reflection-probes) gets one automatically, once something shiny in it is in view. It is captured over six frames or more, then fades in.
- The point is the center of the room. If something is in the way there or it is in liquid, the nearest item, multiplayer spawn point, bot waypoint or path node to the center that is in open space is used. Rooms without such a point have no automatic probe, nor do rooms smaller than 125 cubic meters.
- Reflections show level geometry, clutter and other meshes, liquids and the sky, in the light of the lightmaps and static lights. Movers show at the position they have in the level file, whether they have moved since or not. Only `.vfx` clutter that a mover carries shows where it currently is. Characters, items, weapons, particles, flying rocks and glass shards, dynamic lights, shadows of moving things, decals from shots and other reflections don't show.
- The surroundings are taken to be on the sides of a box around the whole room. The reflection fits the walls of a box-shaped room, and is off for things that stand in the room and for rooms of other shapes. Split such rooms with portals, or place probes in them, for a better fit.
- A room is captured again after a crater or a breaking brush in it or in a room next to it. This waits half a second for more of them, or three seconds if they don't stop. A placed probe also follows changes in every room its box reaches into. Changes in rooms farther away don't show, even if the probe sees them.
- At most 32 probes are in use at once. Placed ones come before automatic ones, then the nearest first.
- A surface with a mirror image of its own shows that instead. A `Mirrored` face that shows no mirror image, for whatever reason, shows the room if its texture has one of the two sections.
- Terrain, terrain decorations, liquids, the sky room, mesh parts whose own material is drawn at full brightness and meshes in levels that use vertex lighting don't reflect rooms.
- The `Reflection probes` option or `r_reflectionprobes` sets which probes are used: none, only the placed ones, or the placed ones and automatic ones for the rooms without. The level editor's 3D view shows no reflections.

#### Placed reflection probes

Place a `Reflection Probe` object in the level editor where the automatic probe fits badly: in L-shaped or large rooms, rooms with something in the middle, or parts of a room that look different from the rest. The object's position is the point the surroundings are captured from. `Width`, `Height` and `Depth` set the box around it that the surroundings are taken to be on, which turns with the object. Each can be 0.1 to 10000 meters, and a new probe has 10 x 5 x 10. Fit the box to the walls, floor and ceiling around the probe.

- The faces, detail brushes and movers of a room all show one probe: the one placed in the room, or the one nearest to the room's center if there are several. A room without one in it uses the smallest box its center is in, and otherwise the room's automatic probe. To give parts of a large room probes of their own, split it with portals.
- Meshes, clutter, items and characters show the probe with the smallest box they are in, and otherwise what their room shows. The first-person weapon goes by where the camera is. Until a box's probe is ready, what is in it shows the next larger box it is in, or otherwise what the room shows, if that is ready. The change is then sudden.
- Surfaces outside the box still show the probe, as if the box were larger. The farther away they are, the less accurate this is.
- A probe can be in a room of any size. One that is inside a brush, less than 5 centimeters from a surface, in a liquid, in the sky room or outside the level isn't used, and the game's log names its UID.
- A level can have 1024 probes. Only those of rooms and objects in view take up one of the 32 places.

### Liquids

These apply with the Direct3D 11 renderer, in levels of any version unless noted.

**Reflections.** The surfaces of water and acid reflect, those of lava don't. In levels of RFL v307 or newer, `Reflection` in the level editor's `Room Effect Properties` sets it per liquid room: `Default` goes by the liquid's type, `On` and `Off` override it.

- The reflection is faint from straight above and strong at flat angles. There is none from below the surface.
- At most two liquid planes reflect at once, on top of those `r_reflections` allows for faces. Pools at the same height can share one, so level pools cost less than stepped ones.
- The light and dark parts of the liquid's texture ripple the reflection, and the ripples move as the texture does. The `Liquid reflection ripples` option or `r_liquidripples` makes them weaker or stronger: `0` is a still mirror, `1` normal, `2` the roughest.
- The `Liquid reflections` option or `r_liquidreflections 0` turns reflections off. The `Liquid reflections in older levels` option or `r_liquidreflectionslegacy 0` does so only in levels older than RFL v307.

**Shorelines.** A liquid gets clearer toward its edge and has patchy foam around it, wherever it meets the level, movers or objects. Both follow the liquid as it rises or drains. At a wall that drops straight down there is only the foam. It is whitish on water and a fainter, lighter tone of the liquid on acid and lava.

- Foam can be missing where the surface leaves the screen, or at the near edge of a ledge you stand on. Shorelines don't show in monitor views or from below the surface.
- The `Liquid shorelines` option or `r_liquidshoreline 0` turns shorelines off.

**Waveforms.** `Waveform` in `Room Effect Properties` sets how a liquid moves: not at all with `None` or `Undefined`, and in smooth waves with `Calm` and `Choppy`.

- In levels of RFL v307 or newer, `Choppy` is rougher than `Calm`: its waves are larger and faster, and a swell shows in its shade, reflections and edges. The surface itself stays flat, for players as well.
- In older levels the two look the same, unless the `Choppy liquids in older levels` option or `r_liquidchoppylegacy 1` is on.
- Liquids in the sky room keep the game's own motion, where `Choppy` also looks like `Calm`. So do liquids whose texture can't be loaded or, in old levels that need the power-of-two texture fix, isn't a power of two in size.
- With `Calm` or `Choppy`, a texture of 256x256 or smaller must be in the 4444 pixel format, or the liquid shows `Rck_Default.tga` instead. `tga`, `png` and `jpg` files never are: use an [ATX](ATX.md) with `format = "4444"`.

## Player headlamp

Set these in `af_game.tbl` for a mod, or in `mapname_info.tbl` for one level. The level's value wins.

With Direct3D 11, the headlamp shines from about where the first-person weapon is and points at the middle of the view 10 meters ahead. In a vehicle seat it shines from the eye.

| Option | Default | Description |
| --- | --- | --- |
| `$Player Headlamp Color` | `FFDEBF` | Color as hex `RRGGBB`. |
| `$Player Headlamp Intensity` | `0.6` | Brightness, from 0 to 0.99. |
| `$Player Headlamp Range` | `30`, or `20` without Direct3D 11 | How far the headlamp reaches, in meters. |
| `$Player Headlamp Radius` | `3.25` | Size of the lit spot. Not used by the Direct3D 11 renderer. |
| `$Player Headlamp Cone Angle` | `60` | Width of the cone in degrees, from 1 to 160. Direct3D 11 renderer only. |
| `$Player Headlamp Cone Softness` | `0.7` | How much of the cone fades out toward its edge, from 0 (hard edge) to 1. Direct3D 11 renderer only. |

```
#Start
$Player Headlamp Color: 50A0FF
$Player Headlamp Cone Angle: 45
#End
```
