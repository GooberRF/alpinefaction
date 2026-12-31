# Alpine Texture (ATX) Files

An `.atx` file is a text file (TOML) that builds one texture out of existing image files and sets how it animates and draws. Put it with the level's or mod's other textures and pick it like any texture. An ATX also replaces a texture of the same name with another extension: `wall.atx` is used wherever `wall.tga` is asked for.

The game only finds ATX files inside packfiles (`.vpp`). One in a `user_maps` packfile can't replace a texture of the base game, a mod or `client_mods` unless the player turned on `Allow clientside mods in legacy directories` in the launcher.

Give the image files a different base name from the ATX (`wall.atx` with `wall_1.tga`, not `wall.tga`).

Image file names can have up to 31 characters, including the extension. If the name of a frame or the `alpha_mask` is longer, the whole file fails to load. A section whose `texture` name is longer is ignored.

```toml
[header]
frame_time = 100
animation_mode = 2
material = "glass"

[render]
wrap_u = "clamp"
wrap_v = "clamp"

[[frame]]
file = "wall_1.tga"

[[frame]]
file = "wall_2.tga"
```

Only one `[[frame]]` is required. Everything else is optional.

## `[header]`

| Key | Values | Description |
| --- | --- | --- |
| `frame_time` | milliseconds | How long each frame shows. Default: 100. |
| `animation_mode` | `0` to `4` | `0` static, `1` ping-pong, `2` loop, `3` play once, `4` random (a different frame each time). Default: 0. |
| `initially_on` | `true`, `false` | Whether the animation starts playing. Default: `true`. |
| `random_start` | `true`, `false` | Start on a random frame. Also works with a static texture. Ignored by play once. Default: `false`. |
| `format` | `"565"`, `"4444"`, `"1555"`, `"888"`, `"8888"` | Convert the frames to this pixel format. The frames can't be compressed (`dds` DXT) or 8-bit. With those, or with any other value in quotes, the whole file fails to load. Without quotes, the key is ignored. |
| `alpha_mask` | file name | 8-bit grayscale `tga` with the same size and mipmap count as the frames, to use as their alpha channel. The frames can't be compressed (`dds` DXT) or 8-bit. Frames without an alpha channel get one: `565` becomes `4444`, and `888` becomes `8888`, also when set by `format`. It can't be combined with `png` or `jpg` frames whose size is a power of two. |
| `material` | see below | Surface material, for impact sounds and effects. Without it, the material comes from the texture's name as usual. |

Materials: `default`, `rock`, `metal`, `flesh`, `water`, `lava`, `solid`, `sand`, `ice`, `glass`. A material that isn't in this list makes the whole file fail to load.

The `ATX_Play`, `ATX_Pause`, `ATX_Set_Frame` and `ATX_Set_Frame_Time` events control a texture during play, by its file name without the extension.

ATX textures always use their images at full size, whatever the `Texture resolution` setting.

Random frames are picked separately on each player's computer, so players don't see the same frame at the same time.

## `[[frame]]`

One section per frame, in order. Frames must all have the same size, format and mipmap count.

| Key | Values | Description |
| --- | --- | --- |
| `file` | file name | The image. Not another ATX. Required. |
| `frame_time` | milliseconds | Overrides the header's `frame_time` for this frame. |
| `material` | as above | Overrides the header's `material` while this frame shows. |

## `[render]`

Direct3D 11 renderer only. Other renderers ignore this section.

| Key | Values | Description |
| --- | --- | --- |
| `wrap_u`, `wrap_v` | `"repeat"`, `"clamp"`, `"mirror"` | What shows past the texture's edges, horizontally and vertically: the texture again, its edge pixels stretched, or the texture flipped. Default: `"repeat"`. |
| `filter` | `"default"`, `"nearest"` | `"nearest"` keeps pixels sharp up close. `"default"` follows the player's settings. Default: `"default"`. |
| `scroll_u`, `scroll_v` | `-100` to `100` | Scroll speed in tiles per second, added to any scrolling set on the face. Default: 0. |
| `self_illumination` | `0` to `1` | The least light the texture is drawn with. `1` is always full brightness. It casts no light on anything else. Default: 0. |
| `alpha_test` | `0` to `1` | Parts of the texture with alpha below this aren't drawn, for hard-edged cutouts. Needs a texture with alpha. Default: 0. |
| `color` | `"RRGGBB"` | Tints the texture: its colors, but not its alpha, are multiplied by this hex color. It also tints a live camera feed shown on the texture. Default: `"FFFFFF"`. |

Notes:

- Colors must be in quotes, here and in `[glow]`: `color = "FF8000"`. Without quotes, the color is ignored, or the whole file fails to load.
- To hide the seams of a skybox, set `wrap_u` and `wrap_v` to `"clamp"` and use the level editor's `Fit` on each face with 1 tile each way.
- A clamped texture shows only once, where the level editor's `UV Unwrap` window shows it. The rest of the face, or all of it if the mapping misses the texture, gets stretched edge pixels. Scrolling moves it off the face.
- Terrain decorations with hard or soft edges use their own cutoff instead of `alpha_test`.
- Terrain layers and craters ignore `[render]`, and HUD images use only `filter`.
- Wrapping and scrolling are ignored on old levels that need the power-of-two texture fix, for textures whose size is not a power of two.
- Bullets may not follow the holes of a see-through texture that scrolls, clamps or mirrors this way.
- On levels that use vertex lighting, `self_illumination` on a mesh is also dimmed by the mesh's ambient color.

## `[detail]`

Direct3D 11 renderer only. Tiles a grayscale texture finely over this one when it is seen up close.

| Key | Values | Description |
| --- | --- | --- |
| `texture` | file name | The detail texture. Not another ATX. One that is almost black (average brightness under about 1.6%) isn't shown. |
| `scale` | `0.01` to `1024` | How many times the detail texture repeats across this texture's width. On a scrolling texture, use a whole number or the detail jumps now and then. Default: 8. |
| `strength` | `0` to `8` | How strongly it shows. Default: 1. |
| `enabled` | `true`, `false` | `false` turns detail off for this texture, including automatic detail. Default: `true`. |

Without a valid `texture` name, the section is ignored, and the automatic version can still show. Use `enabled = false` to turn that off.

## `[normal]`

Direct3D 11 renderer only. A normal map gives the surface bumps that lights shade.

| Key | Values | Description |
| --- | --- | --- |
| `texture` | file name | The normal map. Not another ATX. |
| `strength` | `0` to `8` | How strong the bumps are. Default: 1. |
| `enabled` | `true`, `false` | `false` turns normal mapping off for this texture, including automatic normal maps. Default: `true`. |

Notes:

- Use a tangent space normal map with green pointing up (OpenGL style). For a DirectX style map, invert the green channel first, or bumps look lit from the wrong side. All three channels are used, so two-channel normal maps that leave out blue don't work.
- Without a valid `texture` name, the section is ignored, and the automatic version can still show. Use `enabled = false` to turn that off.
- The normal map is laid over the texture exactly, and wraps and scrolls with it. It can usually have a different size (see [Map sizes](#map-sizes)). Give it mipmaps, or it shimmers at a distance.
- It works on level geometry, movers, meshes, and terrain layers and craters, but not on see-through detail brushes, terrain overlays, terrain decorations, liquids or decals.
- On see-through level faces that are mirrored, a normal map only distorts the [reflection](#reflect).
- On lightmapped surfaces, bumps follow the level's static lights where the lightmap shows their light. Directional Lights and the sun don't bring out baked bumps.
- Tube lights, dynamic or static, never bring out bumps.
- Meshes in levels that use vertex lighting don't show normal maps.
- Players can turn it off with the `Normal maps` option or `r_normalmaps`. Automatic normal maps are off by default.

## `[glow]`

Direct3D 11 renderer only. A glow map marks parts of the texture that shine by themselves, such as screens, lamps and lava cracks.

| Key | Values | Description |
| --- | --- | --- |
| `texture` | file name | The glow map. Not another ATX. Black parts don't glow. |
| `strength` | `0` to `8` | How bright the glow is. Default: 1. |
| `color` | `"RRGGBB"` | Hex color that the glow map is multiplied by, in quotes as in [`[render]`](#render). Default: `"FFFFFF"`. |
| `pulse_speed` | `0` to `20` | How many times per second the glow fades from `color` to `pulse_color` and back. `0` is steady. Default: 0. |
| `pulse_color` | `"RRGGBB"` | The other color of the pulse, in quotes too. Default: `"000000"`, which fades the glow out. |
| `enabled` | `true`, `false` | `false` turns the glow off. Default: `true`. |

Notes:

- The glow is added on top of the lit texture, so it stays as bright in the dark and in shadow. Fog covers it. It casts no light on anything else; place a light for that.
- The glow map is laid over the texture exactly, and wraps, scrolls and mirrors with it. It can usually have a different size (see [Map sizes](#map-sizes)). Give it mipmaps, or it shimmers at a distance.
- See-through parts of a blended texture glow only as much as they show.
- It works on level geometry, movers, liquids, meshes, terrain craters and terrain decorations, but not on terrain layers, terrain overlays, decals or HUD images.
- Players can't turn it off.

## `[specular]`

Direct3D 11 renderer only. Makes the surface shiny: lights leave highlights on it that move with the viewer.

| Key | Values | Description |
| --- | --- | --- |
| `texture` | file name | The specular map, a grayscale image: white parts shine fully and black parts not at all. Only its red channel is used. Not another ATX. Leave the key out to make the whole texture shine evenly. An empty name turns the section off. |
| `strength` | `0` to `8` | How bright the highlights are. Default: 1. |
| `gloss` | `1` to `128` | How small and sharp the highlights are, and how sharp the [reflection of the room](#reflect) is. Low values suit dull surfaces, high values polished ones. Default: 20. |
| `enabled` | `true`, `false` | `false` turns the highlights off, and the reflection of the room too unless there is a `[reflect]` section. Default: `true`. |

Notes:

- Highlights have the color of the light, not of the texture. Shadows of dynamic lights cover them, except on the first-person weapon, which gets no such shadows.
- With a normal map, highlights follow its bumps. Bumps too small for the screen make highlights wider and dimmer instead of letting them sparkle.
- On lightmapped surfaces, dynamic lights always leave highlights. Static lights leave them only where a normal map shows, and only where the lightmap shows their light.
- Directional Lights, the sun and tube lights leave no highlights.
- The specular map is laid over the texture exactly, and wraps, scrolls and mirrors with it. It can usually have a different size (see [Map sizes](#map-sizes)).
- See-through parts of a blended texture shine only as much as they show.
- It works on level geometry, movers, meshes, terrain craters and terrain decorations, but not on terrain layers, terrain overlays, see-through detail brushes, liquids or decals. Mesh parts drawn at full brightness don't shine.
- Meshes in levels that use vertex lighting don't show highlights.
- Players can't turn it off.
- A shiny texture also reflects the room around it, faintly. The [`[reflect]` section](#reflect) makes that stronger or turns it off.

## `[height]`

Direct3D 11 renderer only. A height map gives the texture depth (parallax): bricks stand out from their joints as the viewer moves past.

| Key | Values | Description |
| --- | --- | --- |
| `texture` | file name | The height map, a grayscale image: white is the surface itself, and black is the deepest. Only its red channel is used. Not another ATX. |
| `scale` | `0` to `0.25` | How deep black is, as a fraction of the size of one repeat of the texture (its shorter side, if they differ). Values above about 0.1 can show layers at an angle. Default: 0.04. |
| `enabled` | `true`, `false` | `false` turns the depth off. Default: `true`. |

Notes:

- Depth only goes inward, and only the texture changes: the edges of the surface stay straight, and players and shots still meet the flat surface. Keep most of the height map white or near it.
- The `[normal]`, `[glow]`, `[specular]` and `[detail]` textures and the texture's alpha move along with the depth. Lightmaps don't.
- Depth casts no shadows. Add a normal map made from the same height map to shade it.
- The effect fades out in the distance and at very flat angles.
- The height map is laid over the texture exactly, and wraps, scrolls and mirrors with it. It can usually have a different size (see [Map sizes](#map-sizes)). Give it mipmaps, or it shimmers at a distance.
- On meshes whose texture holds several parts side by side, keep `scale` low or leave space between the parts, or one part shows on another at an angle.
- It works on level geometry, movers, meshes and terrain craters, but not on terrain layers, terrain overlays, terrain decorations, liquids or decals.
- Meshes in levels that use vertex lighting don't show depth.
- Players can turn it off with the `Parallax` option or `r_parallax`.

## `[reflect]`

Direct3D 11 renderer only. Sets how strongly surfaces with this texture reflect. There are two kinds of reflection, and this section applies to both:

- A mirror image, on level faces with `Mirrored` ticked in the level editor's `Face Properties`. See [Reflections](LIGHTING.md#reflections).
- The room around it, on every other surface. See [Rooms in shiny surfaces](LIGHTING.md#rooms-in-shiny-surfaces).

| Key | Values | Description |
| --- | --- | --- |
| `strength` | `0` to `1` | How much of the reflection covers the texture when seen straight on. `1` makes a mirror image a perfect mirror. Default: 0.35. For the room around a texture with a `[specular]` section, the default is 0.2 times the `strength` in there, but at most 0.2. |
| `metallic` | `0` to `1` | How much the texture's color tints the reflection of the room. `0` suits glass, plastic and polished stone, `1` bare metal such as gold or copper. No effect on mirror images. Default: 0. |
| `enabled` | `true`, `false` | `false` keeps surfaces with this texture from reflecting. Default: `true`. |

Notes:

- Without this section, mirrored faces with the texture reflect at the default strength. The room only reflects in textures with this section or a `[specular]` section.
- The `gloss` in `[specular]` sets how sharp the reflection of the room is, and its `texture` where it shows. It is always somewhat blurred, and without `[specular]` as sharp as with `gloss = 20`. Mirror images are always sharp and cover the whole face.
- Reflections get up to twice as strong at flat angles.
- With a normal map, its bumps distort the reflection.
- See-through parts of a blended texture reflect too, so glass can.
- Meshes in levels that use vertex lighting don't reflect.
- It has no effect on terrain, terrain decorations, liquids or decals.

## Map sizes

A `[normal]`, `[glow]`, `[specular]` or `[height]` map can have a different size from the texture. The exception is old levels that need the power-of-two texture fix, where sizes that are not a power of two get padded. There, the map isn't shown unless it and the texture are padded by the same proportion in each direction, and a `[height]` map isn't shown if either is padded at all. To be safe, give both the same size, and make either both or neither a compressed `dds`, which is never padded.

A `[detail]` texture can have any size, and so can the `[normal]` map of a terrain layer. On those old levels, neither is shown if it is padded.

## In the level editor

`Animate Textures` on the `View` menu plays and scrolls ATX textures in the 3D view (Direct3D 11 renderer only). Play once textures repeat there. `format`, `alpha_mask`, the `color` in `[render]`, `[detail]`, `[normal]`, `[glow]`, `[specular]`, `[height]` and `[reflect]` aren't shown.
