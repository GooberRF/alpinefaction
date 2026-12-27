# Alpine Texture (ATX) Files

An `.atx` file is a text file (TOML) that builds one texture out of existing image files and sets how it animates and draws. Put it with the level's or mod's other textures and pick it like any texture. An ATX also replaces a texture of the same name with another extension: `wall.atx` is used wherever `wall.tga` is asked for.

Give the image files a different base name from the ATX (`wall.atx` with `wall_1.tga`, not `wall.tga`).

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
| `format` | `"565"`, `"4444"`, `"1555"`, `"888"`, `"8888"` | Convert the frames to this pixel format. |
| `alpha_mask` | file name | 8-bit grayscale `tga` with the same size and mipmap count as the frames, to use as their alpha channel. It can't be combined with `png` or `jpg` frames whose size is a power of two. |
| `material` | see below | Surface material, for impact sounds and effects. Without it, the material comes from the texture's name as usual. |

Materials: `default`, `rock`, `metal`, `flesh`, `water`, `lava`, `solid`, `sand`, `ice`, `glass`.

The `ATX_Play`, `ATX_Pause`, `ATX_Set_Frame` and `ATX_Set_Frame_Time` events control a texture during play, by its file name without the extension.

ATX textures always use their images at full size, whatever the `Texture resolution` setting.

Random frames are picked separately on each player's computer, so players don't see the same frame at the same time.

## `[[frame]]`

One section per frame, in order. Frames must all have the same size, format and mipmap count.

| Key | Values | Description |
| --- | --- | --- |
| `file` | file name | The image. Up to 31 characters, and not another ATX. Required. |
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

Notes:

- To hide the seams of a skybox, set `wrap_u` and `wrap_v` to `"clamp"` and use the level editor's `Fit` on each face with 1 tile each way.
- A clamped texture shows only once, where the level editor's `UV Unwrap` window shows it. The rest of the face, or all of it if the mapping misses the texture, gets stretched edge pixels. Scrolling moves it off the face.
- Terrain decorations with hard or soft edges use their own cutoff instead of `alpha_test`.
- Terrain layers ignore `[render]`, and HUD images use only `filter`.
- Wrapping and scrolling are ignored on old levels that need the power-of-two texture fix, for textures whose size is not a power of two.
- Bullets may not follow the holes of a see-through texture that scrolls, clamps or mirrors this way.
- On levels that use vertex lighting, `self_illumination` on a mesh is also dimmed by the mesh's ambient color.

## `[detail]`

Direct3D 11 renderer only. Tiles a grayscale texture finely over this one when it is seen up close.

| Key | Values | Description |
| --- | --- | --- |
| `texture` | file name | The detail texture. Not another ATX. |
| `scale` | `0.01` to `1024` | How many times the detail texture repeats across this texture's width. On a scrolling texture, use a whole number or the detail jumps now and then. Default: 8. |
| `strength` | `0` to `8` | How strongly it shows. Default: 1. |
| `enabled` | `true`, `false` | `false` turns detail off for this texture, including automatic detail. Default: `true`. |

## In the level editor

`Animate Textures` on the `View` menu plays and scrolls ATX textures in the 3D view (Direct3D 11 renderer only). Play once textures repeat there. `format` and `alpha_mask` aren't shown.
