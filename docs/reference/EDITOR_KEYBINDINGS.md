# Level Editor Key Bindings

The level editor's (RED's) keyboard shortcuts can be changed on the **Bindings** page of `Tools > Preferences`. Each action takes up to two keys, written as a key with optional `Ctrl`, `Shift` and `Alt` (for example `Ctrl+Shift+S`). Changes apply at once. `Cancel` restores the keys as they were when Preferences opened; otherwise they are saved to `alpine_editor.ini` with the other preferences. Menu items, the top bar's tips and the `UV Unwrap` dialog's buttons show the keys as bound.

On the page, select an action and use `Set Key...` or `Set Key 2...` (or double-click it), then press the key. `Esc` cancels. `Clear` unbinds the action, `Reset` gives it its default keys and `Reset All` resets every action. Search filters by action, key or category. A `*` after an action marks one whose keys differ from the defaults.

## Rules

- When the key is already bound to another action that would fire on it, the page asks before moving it; the other action loses that key. A key can serve actions that never fire together, for example actions limited to different edit modes (`V` moves the pivot in Brush, Object and Group mode and flips the texture in Texture mode), or a view key and a `UV Unwrap` key (`UV Unwrap` is modal, so no other key works while it is open). The nudge keys count as view keys: they can't share a key with another view action.
- Esc, Enter, the modifier keys on their own, `Alt+F4` and `Alt` with a letter or digit (the menus) can't be bound. Mouse buttons and the modifier roles (Ctrl and Alt clicks to add or remove from the selection, Shift for a fast camera, Ctrl to invert snapping during a gizmo drag) are fixed.
- The view hold actions (such as `Move (hold)`, and `Move pivot (hold)`), the camera keys and the Terrain Tools keys take a key without modifiers. The camera keys work whatever modifiers are held, except that `Camera back` does nothing while Ctrl is held; the Terrain Tools keys work whatever modifiers are held; the view's hold keys, as in stock RED, do nothing while Ctrl or Shift is held, and `Move pivot` needs no modifier held. The `UV Unwrap` hold actions take a key with modifiers too (`Decal UVs alternate scale` defaults to `Ctrl+S`) and last until that key comes up.
- View and `UV Unwrap` actions can't use `Alt`.
- Menu commands can't use the numpad keys that also act as arrows, `Num Enter`, or a `Ctrl+Alt` key that types a character (AltGr). `Move pivot` can't use the numpad keys that also act as arrows either. The gizmo keys, and a menu command bound to a key that types (a letter, digit, punctuation, Space, Backspace, Del or a navigation key, without Ctrl or Alt), are ignored while a text field or drop-down list has the keyboard, or while a menu or dialog is open.
- The fly keys take a key without modifiers (Shift held flies faster) and can't use the numpad keys that also act as arrows. They only work while flying, when no other key reaches the editor, so they share keys with every other action and only clash with each other.
- While Terrain Tools is open, its keys take precedence over the view actions that run once per key press. They don't take precedence over the hold, camera and `Move pivot` keys, or the Everywhere actions, so they can't share a key with any of those.

Where:

- **Everywhere**: the main window and its panels.
- **Views**: a 2D or 3D view has the keyboard, in the edit modes listed.
- **Views, while transforming**: a view has the keyboard and a hold key such as Move is down.
- **UV Unwrap**: the `UV Unwrap` dialog has the keyboard.
- **Terrain Tools**: while Terrain Tools is open.
- **Views (Modern)**: as Views, with the `Modern` camera scheme.
- **3D view, while flying (Modern)**: holding the right mouse button in the 3D view, with the `Modern` camera scheme.

## Modern camera

`Tools > Preferences > Alpine > Camera scheme` picks `Modern` (the default) or `Classic` (stock RED). Modern adds these mouse gestures to the views; they can't be rebound, and the stock keys and Shift, Ctrl and Ctrl+middle mouse actions keep working:

- **Right drag**: in the 3D view, fly: look with the mouse and move with the fly keys (`W` `A` `S` `D`, `Q` down, `E` up), Shift for 5 times the speed. Pressing a fly key while holding the right button also starts flying. In a 2D view, pan. A right click that doesn't drag opens the Edit menu when the button comes up; the view's name in its corner keeps the view type menu.
- **Mouse wheel while flying**: steps the top bar's Camera speed.
- **Middle drag**: pan.
- **Mouse wheel**: in the 3D view, move toward the point under the cursor by a fifth of its distance (10 m away when nothing is there); in a 2D view, zoom about the cursor.
- **Alt + left drag** or **Alt + middle drag**: in the 3D view, orbit the selection's pivot (as the top bar's Pivot sets it), or with nothing selected the point under the cursor (10 m away when nothing is there). An Alt click still selects, and the 2D views keep Alt's box deselect. On Linux, the window manager may take Alt + left drag; Alt + middle drag orbits too.
- **Frame selection** (`F`): fit the selection (brushes, objects, or faces and vertices in their modes) in the active view.

Flying and orbiting keep the camera level (no roll), and the first move of either levels a rolled camera. While a gesture is on, no key reaches the editor, and keys pressed during it do nothing until they come up. `Look sensitivity` (degrees per pixel) and `Invert Y` set the mouse look.

## Draw brush

The Brush panel's `Draw` button (or the `Toggle draw brush` key) switches to Brush mode and draws brushes with the left mouse button. The button stays pressed while the tool is on.

- **3D view**: click a base point on the built level geometry under the cursor (brushes added or moved since the last Build are not there yet: the click goes on to what is behind them), else on the ground (`Y = 0`), or with neither 10 m along the cursor's ray on a level plane; move and click to set the rectangle on that plane; move and click to set the height, out from the plane.
- **2D view**: click a corner on the view's plane through the brush cursor, then move and click the opposite corner. The box sits on that plane (on the grid while `Snap` is on) and is one grid step deep toward you.

A box belongs to the view it was begun in: the preview follows the cursor only there, and a click in another view drops it and begins a new one. Between clicks the mouse camera gestures keep working; the views' keys are ignored until the box is made or dropped.

The panel's `Shape` fills the box: `Box`, `Wedge`, `Cylinder`, `Cone`, `Sphere`, `Stairs`, `Arch` or `Pyramid`, with its settings but not its sizes (the button is grayed for `Face` and `Mesh`). A Box lines up with the world, its splits along the world axes as `Create Brush` makes them. The other shapes point their axis (a Cone or Pyramid its tip) out from the plane, or in a 2D view toward the viewer, with their sides, splits and rings. A Wedge is a ramp on the plane along the rectangle's longer side (its width when square), low at the first corner and high at the second; the preview shows its slope from the height stage in the 3D view, and throughout in a 2D view. Stairs climb the same way, their steps (in `Rise` mode as many as fill the drawn height) taken from the panel. An Arch is a doorway: its vault is always up, and it opens through the plane when drawn on a wall, or across the rectangle's shorter side when drawn on a floor or ceiling; in the Top view it is one grid step tall, so the Front and Side views suit it. Stairs and Pyramid drawn in a 2D view are likewise one grid step along the view's axis. Stairs, Arch and Pyramid are made at the drawn size, and the preview shows their outline. Points snap to the grid, and the height to grid steps from the plane, while `Snap` is on (Ctrl inverts it), and both snap to brush vertices while `Vertex snap` is on. A box needs at least 1 mm along each side. The brush is made as `Create Brush` makes one (Air or Solid from the panel's `Type`) and selected, as one undo step. A Ctrl click selects as usual until the box is begun; Shift and Alt clicks, and Shift, Ctrl and Alt right clicks, keep their stock roles.

With `Collision ramp` on, Stairs made by `Draw` or `Create Brush` also get an invisible detail wedge over the step edges, as part of the same undo step, so players walk up them smoothly. It is made only for Solid stairs of more than one step, and reaches one tread in front of the first step (outside the drawn box).

The box being drawn is dropped by Esc, a plain right click, Undo or Redo, another window coming to the front, its view changing type, or a click in another view. The tool turns off on Esc with no box, leaving Brush mode, opening Terrain Tools, picking `Face` or `Mesh`, or the gizmo's Select, Move, Rotate or Scale, and after a brush is made, unless `Keep draw brush active after drawing` is on, on the `Alpine` page of `Preferences`.

## Settings file

`alpine_editor.ini` lists the actions whose keys differ from the defaults in its `[Bindings]` section, as `Bind.<ini name>=<keys>`, with two keys separated by a comma and `none` for an unbound action. Keys are named by their place on a US keyboard (`A`, `LBracket`, `Grave`, `Num8`, `NumEnter`, `PgDn`, `Del`), so a binding stays on the same physical key whatever the keyboard layout; the editor shows the layout's own character. An action missing from the file keeps its default keys, and so does an action whose line the editor can't read, such as an empty one (the line is dropped). A line for an action the editor doesn't know is kept under `[OrphanedSettings]`. If the file gives one key to two actions, an action the file lists keeps it over one it doesn't (one left at its defaults), and of two listed actions the one the editor lists first keeps it.

## Default bindings

Keys are shown for a US keyboard. On another layout, these defaults follow the layout's letters (as stock RED's menu shortcuts did): those of the Everywhere actions except the gizmo keys, `Move pivot`, and the `UV Unwrap` dialog's `Select all`. The other defaults keep their place on the keyboard.

### File and play

| Action | Default | Where | Ini name |
| --- | --- | --- | --- |
| New | `Ctrl+N` | Everywhere | `file.new` |
| Open | `Ctrl+O` | Everywhere | `file.open` |
| Save | `Ctrl+S` | Everywhere | `file.save` |
| Create level packfile | `Ctrl+Shift+S` | Everywhere | `file.create_packfile` |
| Play level | `F7` | Views | `file.play_level` |
| Play level from camera | `F8` | Views | `file.play_from_camera` |
| Play in multi | `F9` | Everywhere | `file.play_multi` |
| Play in multi from camera | `F10` | Everywhere | `file.play_multi_camera` |
| Open dialogue text | (none) | Views | `file.dialogue_text` |

### Edit

| Action | Default | Where | Ini name |
| --- | --- | --- | --- |
| Undo | `Ctrl+Z`, `Alt+Backspace` | Everywhere | `edit.undo` |
| Redo | `Ctrl+Y` | Everywhere | `edit.redo` |
| Cut | `Ctrl+X`, `Shift+Del` | Everywhere | `edit.cut` |
| Copy | `Ctrl+C`, `Ctrl+Ins` | Everywhere | `edit.copy` |
| Paste | `Ctrl+V`, `Shift+Ins` | Everywhere | `edit.paste` |
| Delete selection | `Del` | Views | `edit.delete` |
| Morph | `Ctrl+M` | Everywhere | `edit.morph` |
| Properties | `Ctrl+P` | Everywhere | `edit.properties` |
| Link | `K` | Views | `edit.link` |
| Unlink selected objects | `Shift+K` | Views | `edit.unlink` |
| Back link | `Ctrl+K` | Everywhere | `edit.back_link` |
| Links dialog | `Ctrl+L` | Views | `edit.links_dialog` |
| Cycle nav point link | `J` | Views: Object | `edit.cycle_nav_link` |
| Select waypoint list | `Ctrl+W` | Views: Object | `edit.waypoint_list` |

### Selection and hiding

| Action | Default | Where | Ini name |
| --- | --- | --- | --- |
| Invert selection | `I` | Views | `select.invert` |
| Select by UID | `U` | Views: Brush, Object, Group | `select.by_uid` |
| Restore previous face selection | `Backspace` | Views | `select.restore_faces` |
| Select all faces of their brushes | `Shift+S` | Views: Face, Texture | `select.brush_faces` |
| Select all vertices of their brushes | `Shift+S` | Views: Vertex | `select.all_vertices` |
| Select faces with the same texture | `Shift+D` | Views: Texture | `select.same_texture` |
| Hide all objects | `W` | Views | `hide.all_objects` |
| Show all objects | `Shift+W` | Views | `hide.show_all_objects` |
| Hide selected | `H` | Views: Brush, Object, Group | `hide.selected` |
| Show hidden brushes | `Shift+H` | Views | `hide.show_brushes` |
| Lock selected brushes | `Q` | Views: Brush, Group | `brush.lock_selected` |
| Unlock all brushes | `Shift+Q` | Views | `brush.unlock_all` |
| Swap hidden and shown | `Ctrl+H` | Views | `hide.swap` |
| Hide objects except clutter and entities | `X` | Views: Face, Vertex, Texture, Object, Group | `hide.objects_except` |
| Show objects except clutter and entities | `Shift+X` | Views | `hide.show_objects_except` |

### Edit modes

| Action | Default | Where | Ini name |
| --- | --- | --- | --- |
| Brush mode | `Shift+B` | Views | `mode.brush` |
| Face mode | `Shift+F` | Views | `mode.face` |
| Vertex mode | `Shift+V` | Views | `mode.vertex` |
| Texture mode | `Shift+T` | Views | `mode.texture` |
| Object mode | `Shift+O` | Views | `mode.object` |
| Group mode | `Shift+G` | Views | `mode.group` |

### Transform

| Action | Default | Where | Ini name |
| --- | --- | --- | --- |
| Move (hold) | `M` | Views | `hold.move` |
| Move along first axis (hold) | `N` | Views | `hold.move_axis` |
| Rotate (hold) | `R` | Views | `hold.rotate` |
| Rotate about first axis (hold) | `E` | Views | `hold.rotate_axis` |
| Scale, or drop objects (hold) | `S` | Views: Face, Vertex, Texture, Object | `hold.scale` |
| Place at clicked point (hold) | `P` | Views | `hold.place` |
| Nudge right (while holding) | `Right` | Views, while transforming | `nudge.right` |
| Nudge left (while holding) | `Left` | Views, while transforming | `nudge.left` |
| Nudge up (while holding) | `Up` | Views, while transforming | `nudge.up` |
| Nudge down (while holding) | `Down` | Views, while transforming | `nudge.down` |
| Nudge along view axis + (while holding) | `PgDn` | Views, while transforming | `nudge.view_axis_plus` |
| Nudge along view axis - (while holding) | `PgUp` | Views, while transforming | `nudge.view_axis_minus` |
| Set position | `Shift+P` | Views | `transform.set_position` |
| Reset rotation | `O` | Views | `transform.reset_rotation` |
| Stretch selection | `D` | Views: Brush, Face, Vertex | `transform.stretch` |
| Snap selection to grid | `Ctrl+G` | Views | `transform.snap_to_grid` |
| Center brush pivot | (none) | Views: Brush | `transform.center_pivot` |
| Move object to camera | `Shift+S` | Views: Object | `transform.object_to_camera` |
| Move brush cursor to camera | `B` | Views: Brush | `transform.cursor_to_camera` |
| Clip brush | `X` | Views: Brush | `transform.clip_brush` |
| Bevel faces | `B` | Views: Face | `transform.bevel` |
| Extrude faces | `Ctrl+E` | Views: Face | `transform.extrude` |
| Smaller grid size | `[` | Views | `transform.grid_smaller` |
| Larger grid size | `]` | Views | `transform.grid_larger` |
| Smaller rotate step | `Shift+[` | Views | `transform.rotate_step_smaller` |
| Larger rotate step | `Shift+]` | Views | `transform.rotate_step_larger` |
| Toggle global/local coords | `G` | Views | `transform.coords` |

### Camera

| Action | Default | Where | Ini name |
| --- | --- | --- | --- |
| Camera forward (2D: zoom in) | `A` | Views | `camera.forward` |
| Camera back (2D: zoom out) | `Z` | Views | `camera.back` |
| Camera right | `Num 3` | Views | `camera.right` |
| Camera left | `Num 1` | Views | `camera.left` |
| Camera up | `Num +` | Views | `camera.up` |
| Camera down | `Num Enter` | Views | `camera.down` |
| Camera pitch up | `Num 8` | Views | `camera.pitch_up` |
| Camera pitch down | `Num 2` | Views | `camera.pitch_down` |
| Camera yaw right | `Num 6` | Views | `camera.yaw_right` |
| Camera yaw left | `Num 4` | Views | `camera.yaw_left` |
| Camera roll left | `Num 7` | Views | `camera.roll_left` |
| Camera roll right | `Num 9` | Views | `camera.roll_right` |
| Move camera to player start | `Home` | Views | `camera.player_start` |
| Move camera to selection | `Ctrl+T` | Views | `camera.to_selection` |
| Set camera position | `T` | Views | `camera.set_position` |
| Center views on 3D camera | `C` | Views | `camera.center_views` |
| Level camera (3D views) | `Shift+C` | Views | `camera.level` |
| Zoom out (2D views) | `-` | Views | `camera.zoom_out` |
| Zoom in (2D views) | `=` | Views | `camera.zoom_in` |
| Frame selection | `F` | Views (Modern) | `camera.frame_selection` |
| Fly forward | `W` | 3D view, while flying (Modern) | `fly.forward` |
| Fly back | `S` | 3D view, while flying (Modern) | `fly.back` |
| Fly left | `A` | 3D view, while flying (Modern) | `fly.left` |
| Fly right | `D` | 3D view, while flying (Modern) | `fly.right` |
| Fly down | `Q` | 3D view, while flying (Modern) | `fly.down` |
| Fly up | `E` | 3D view, while flying (Modern) | `fly.up` |

### Texture

| Action | Default | Where | Ini name |
| --- | --- | --- | --- |
| Flip texture horizontally | `H` | Views: Texture | `texture.flip_h` |
| Flip texture vertically | `V` | Views: Texture | `texture.flip_v` |
| Box map | `Ctrl+Q` | Views: Texture | `texture.box_map` |
| Cylinder map | `Ctrl+W` | Views: Texture | `texture.cylinder_map` |
| Planar map | `Ctrl+E` | Views: Texture | `texture.planar_map` |

### Build and lighting

| Action | Default | Where | Ini name |
| --- | --- | --- | --- |
| Build geometry | `Space` | Views | `build.geometry` |
| Calculate lightmaps | `L` | Views | `build.lightmaps` |
| Calculate lighting | `Shift+L` | Views | `build.lighting` |
| Calculate maps and light | `Ctrl+Shift+L` | Everywhere | `build.maps_and_light` |

### View

| Action | Default | Where | Ini name |
| --- | --- | --- | --- |
| Maximize active viewport | `F4` | Views | `view.maximize` |
| Restore viewports | `F5` | Views | `view.restore` |
| Toggle maximized viewport | `Tab` | Everywhere | `view.toggle_maximize` |
| Cycle grid brightness | `\` | Views | `view.grid_brightness` |
| Next pane | `F6` | Everywhere | `view.next_pane` |
| Previous pane | `Shift+F6` | Everywhere | `view.prev_pane` |
| Wiki: editing main page | `F1` | Everywhere | `view.wiki` |

### Gizmo

| Action | Default | Where | Ini name |
| --- | --- | --- | --- |
| Gizmo: Select | `1` | Everywhere | `gizmo.select` |
| Gizmo: Move | `2` | Everywhere | `gizmo.move` |
| Gizmo: Rotate | `3` | Everywhere | `gizmo.rotate` |
| Gizmo: Scale | `4` | Everywhere | `gizmo.scale` |
| Toggle snap | `5` | Everywhere | `gizmo.snap` |
| Toggle texture lock | `6` | Everywhere | `gizmo.texture_lock` |
| Toggle textured brush preview | `7` | Everywhere | `gizmo.textured_preview` |
| Toggle vertex snap | `8` | Everywhere | `gizmo.vertex_snap` |
| Toggle draw brush | (none) | Everywhere | `gizmo.draw_brush` |
| Move pivot (hold) | `V` | Views: Brush, Object, Group | `gizmo.pivot_hold` |

### UV Unwrap

| Action | Default | Where | Ini name |
| --- | --- | --- | --- |
| Move (hold) | `M` | UV Unwrap | `uv.move` |
| Rotate (hold) | `R` | UV Unwrap | `uv.rotate` |
| Scale (hold) | `S` | UV Unwrap | `uv.scale` |
| Decal UVs alternate scale (hold) | `Ctrl+S` | UV Unwrap | `uv.decal_scale` |
| Grid snap | `G` | UV Unwrap | `uv.grid_snap` |
| Flip vertical | `V` | UV Unwrap | `uv.flip_v` |
| Flip horizontal | `H` | UV Unwrap | `uv.flip_h` |
| Align vertical | `Shift+V` | UV Unwrap | `uv.align_v` |
| Align horizontal | `Shift+H` | UV Unwrap | `uv.align_h` |
| Non-uniform scaling | `Shift+S` | UV Unwrap | `uv.non_uniform_scaling` |
| Decal UVs mode | `D` | UV Unwrap | `uv.decal_uvs` |
| Texture UVs mode | `T` | UV Unwrap | `uv.texture_uvs` |
| Smaller movement increment | `[` | UV Unwrap | `uv.move_step_smaller` |
| Larger movement increment | `]` | UV Unwrap | `uv.move_step_larger` |
| Smaller rotation increment | `Shift+[` | UV Unwrap | `uv.rotate_step_smaller` |
| Larger rotation increment | `Shift+]` | UV Unwrap | `uv.rotate_step_larger` |
| Undo | `Ctrl+Z` | UV Unwrap | `uv.undo` |
| Redo | `Ctrl+Y` | UV Unwrap | `uv.redo` |
| Print | `Ctrl+P` | UV Unwrap | `uv.print` |
| Select all | `Ctrl+A` | UV Unwrap | `uv.select_all` |
| Nudge +X | `Right` | UV Unwrap | `uv.nudge_x_plus` |
| Nudge -X | `Left` | UV Unwrap | `uv.nudge_x_minus` |
| Nudge +Y | `Down` | UV Unwrap | `uv.nudge_y_plus` |
| Nudge -Y | `Up` | UV Unwrap | `uv.nudge_y_minus` |
| Nudge +Z | `PgUp` | UV Unwrap | `uv.nudge_z_plus` |
| Nudge -Z | `PgDn` | UV Unwrap | `uv.nudge_z_minus` |

### Terrain Tools

| Action | Default | Where | Ini name |
| --- | --- | --- | --- |
| Smaller brush radius | `[` | Terrain Tools | `terrain.radius_smaller` |
| Larger brush radius | `]` | Terrain Tools | `terrain.radius_larger` |

## Keys not on the Bindings page

Stock RED has two more view keys, which the Bindings page leaves out because they do nothing that `Play level` and `Play level from camera` don't:

| Key | Stock action |
| --- | --- |
| `Shift+F7` | Play level without hardware T&L |
| `Shift+F8` | Play level from camera without hardware T&L |

They start the game with a `-notnl` switch, left over from Volition's development builds. Neither the retail game nor Alpine Faction reads it, so they play the level exactly as `F7` and `F8` do. The keys keep working, have no ini name and can't be rebound; binding `Shift+F7` or `Shift+F8` to an action gives the key to that action instead.
