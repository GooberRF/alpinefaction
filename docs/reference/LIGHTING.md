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
- Reflections show level geometry, movers, meshes, items, characters and the player. They don't show particles, weather, ropes, lightning bolts, glares, liquids or other reflections. They are drawn at half resolution.
- Each plane that reflects draws the scene once more, so it costs about as much as another view of the same area. Faces on one plane that face the same way share that cost: a floor of many faces costs as much as one of a single face, but a step up or down makes a second plane.
- The `Reflections` option or `r_reflections` limits how many planes reflect at once, 4 by default. The nearest and largest in view come first. The rest look like normal faces.
- Reflections fade out from 45 to 60 meters away. That is measured to the nearest point of the surface, not per pixel, so a long floor the viewer stands on reflects all the way to its end.
- Faces in moving groups, faces in the sky room and terrain don't reflect.
- Nothing reflects in monitor views, in the rail gun's scanner or while the viewer is in a liquid.
- The level editor's 3D view doesn't show reflections.

### Liquids

The surfaces of liquid rooms reflect too, in levels of any version. Water and acid do so by default, and lava doesn't. `Reflection` in the level editor's `Room Effect Properties` sets it per liquid room: `Default` goes by the liquid's type, `On` and `Off` override it.

- The reflection is faint when seen from straight above and strong at flat angles. It also covers clear liquid more than its alpha alone would. It fades with distance like others.
- The light and dark parts of the liquid's texture ripple the reflection. The liquid's waveform and scroll rate move the ripples.
- It follows a surface that a `Set_Liquid_Depth` event moves.
- At most two liquid planes reflect at once, on top of those `r_reflections` allows for faces. Pools at the same height share one if they are seen through the same openings, so level pools cost less than stepped ones. A liquid level with a mirrored floor can share the floor's.
- The `Liquid reflections` option or `r_liquidreflections 0` turns them off.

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
