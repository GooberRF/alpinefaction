⚙️⛏ Alpine Faction Changelog ⛏⚙️
===================================

Version 1.6.0 (TBD): Not yet released
--------------------------------
### Major features

### Minor features, changes, and enhancements
[@GooberRF](https://github.com/GooberRF)
- Turn the scope lens effect off by default (`r_scopeglass 0`)
- Add a `Pivot` button to the level editor top bar to choose the point selections rotate and scale about, including a custom point that also places the Move handles
- Make the level editor `Mirror` tool mirror about the pivot, in place by default
- Show placeholder icons in the level editor for clutter, entities, and items whose class is missing or whose mesh could not be loaded
- Add a `Vertex snap` toggle to the level editor top bar to snap Move and pivot drags to brush vertices
- Add a `Bindings` page to the level editor `Preferences` window to change its keyboard shortcuts
- Combine the level editor top bar's play buttons into one `Play` button with a dropdown that remembers the selected mode, and show `Lighting`, `Save` and `Pack` as icons
- Add a `Modern` camera scheme to the level editor and use it by default (`Camera scheme` on the `Alpine` page of the level editor `Preferences` window)
- Add 1/64 m and 1/128 m grid sizes to the level editor, and allow typing a grid size in the top bar's `Grid` list
- Add a `Metric` option for `Grid units` on the `Alpine` page of the level editor `Preferences` window, with decimal grid sizes
- Draw the level editor's 2D and 3D grids at the grid size, thinning them out instead of hiding them when zoomed out (`Draw grid at grid size` on the `Alpine` page of the level editor `Preferences` window)
- Keep a level editor view's `Show Grid` on when it switches to `Free Look`
- Add a `Draw` button to the level editor's Brush panel to draw new brushes in the views (`Keep draw brush active after drawing` on the `Alpine` page of the level editor `Preferences` window keeps it on)
- Add a `Text buttons on the top bar` option to the `Alpine` page of the level editor `Preferences` window to show `Lighting`, `Save`, `Pack` and the play buttons as text
- Add `Stairs`, `Arch` and `Pyramid` brush shapes to the level editor
- Make `Anchor_Marker_Orient` rotate linked spotlights, and make both anchor events move linked tube lights as a whole (RFL v307+)
- Restore level editor `Light Properties` controls such as initial light state and light on/off times
- Make static lights with an alternating initial state bake at their on intensity in the level editor
- Add `Select All` and `Select None` to the level editor `Tools` menu
- Add `[render]` section to ATX textures to set their edge wrapping, filtering, scrolling, self-illumination, alpha testing and color tint (Direct3D 11 renderer only)
- Add a random `animation_mode` and a `random_start` option to ATX textures
- Play animated textures continuously in the level editor's 3D view, including ATX ones (`Animate Textures` on the `View` menu, on by default, Direct3D 11 renderer only)
- Generate mipmaps for `png` and `jpg` textures so they no longer shimmer in the distance (Direct3D 11 renderer only)
- Raise the level editor's particle emitter limit from 128 to 8192
- Remove the limit of 32 dynamic lights on level geometry and 32 lights on each mesh (Direct3D 11 renderer only)
- Bump RFL version to 307
- Restore the `Runtime Shadows` option in level editor `Light Properties`, which makes a dynamic point light or spotlight cast shadows (RFL v307+, Direct3D 11 renderer only)
- Add `Light shadows` option and `r_lightshadows` console command to set which dynamic lights cast shadows (Direct3D 11 renderer only)
- Make the player headlamp a spotlight that casts shadows, shines from beside the view and no longer uses `$Player Headlamp Radius` (Direct3D 11 renderer only)
- Add `$Player Headlamp Cone Angle` and `$Player Headlamp Cone Softness` options to `af_game.tbl` and `mapname_info.tbl` (Direct3D 11 renderer only)
- Add headlights to driven vehicles in multiplayer, with a `Vehicle headlights` option and `cl_vehicleheadlights` console command to turn them off (Direct3D 11 renderer only)
- Add `[normal]` section to ATX textures to give level geometry, meshes and terrain a normal map (Direct3D 11 renderer only)
- Add `Normal maps` option and `r_normalmaps` console command to turn normal maps off or make automatic ones for other textures (Direct3D 11 renderer only)
- Add `[glow]` section to ATX textures to give them a glow map that can pulse (Direct3D 11 renderer only)
- Add `[specular]` section to ATX textures to make them shiny (Direct3D 11 renderer only)
- Add `[height]` section to ATX textures to give them depth, with a `Parallax` option and `r_parallax` console command to turn it off (Direct3D 11 renderer only)
- Make level faces with the `Mirrored` option in level editor `Face Properties` reflect their surroundings, with a `Reflections` option and `r_reflections` console command to set how many surfaces do at once (RFL v307+, Direct3D 11 renderer only)
- Add `[reflect]` section to ATX textures to set how strongly they reflect (Direct3D 11 renderer only)
- Make textures with a `[specular]` or `[reflect]` section reflect the room around them, with a `Reflection probes` option and `r_reflectionprobes` console command to limit it to placed probes or turn it off (Direct3D 11 renderer only)
- Add `Reflection Probe` object to the level editor that sets the point and box a room's reflections are made from (Direct3D 11 renderer only)
- Make water and acid surfaces reflect their surroundings, with a `Liquid reflections` option and `r_liquidreflections` console command to turn it off (Direct3D 11 renderer only)
- Add `Reflection` setting to `Liquid Room` room effects in level editor to set whether the liquid's surface reflects (Direct3D 11 renderer only)
- Fade liquid surfaces out where they meet the level or objects and add foam around them, with a `Liquid shorelines` option and `r_liquidshoreline` console command to turn it off (Direct3D 11 renderer only)
- Make the waveform motion of liquid surfaces smooth (Direct3D 11 renderer only)
- Make the `Choppy` waveform of `Liquid Room` room effects look rougher than `Calm` (RFL v307+, Direct3D 11 renderer only)
- Add `Choppy liquids in older levels` option and `r_liquidchoppylegacy` console command to also use the rougher `Choppy` waveform in levels older than RFL v307 (Direct3D 11 renderer only)
- Add `Liquid reflections in older levels` option and `r_liquidreflectionslegacy` console command to turn liquid reflections off in levels older than RFL v307 (Direct3D 11 renderer only)
- Add `Liquid reflection ripples` option and `r_liquidripples` console command to set how strongly waves ripple liquid reflections (Direct3D 11 renderer only)

[@is-this-c](https://github.com/is-this-c)
- Speed up drawing levels with many solid detail brushes in the game and the level editor (Direct3D 11 renderer only)

### Bug fixes
[@GooberRF](https://github.com/GooberRF)
- Fix a crash when rendering the Bagman bag with vertex mesh lighting (Direct3D 11 renderer only)
- Fix a mesh leak in Bagman and Team Bagman that could crash clients and servers after long sessions
- Fix numpad Enter not running commands in the new console
- Fix the new console falsely echoing a command when Enter is pressed with a modifier
- Fix level editor crashes on entities and clutter whose class is missing from the loaded tables
- Fix level editor crashes on clutter, entities, and items whose mesh file is missing
- Fix a level editor crash when placing an Alpine object type with Ctrl + middle click or by holding P and clicking
- Fix face and brush outlines disappearing at some view angles in the level editor (Direct3D 11 renderer only)
- Fix the level editor's `Snap selection to grid` snapping negative coordinates one grid line toward zero
- Fix picking a size from the level editor's `Grid` list in Texture mode changing the world grid instead of the texture grid
- Fix `[` and `]` also changing the level editor's grid size while Terrain Tools is open
- Fix the level editor leaking a hidden window each time Texture mode was entered
- Fix a crash when downloading a level with `True color textures` disabled (Direct3D 9 renderer only)
- Fix Esc in a level editor Brush panel field disabling the panel
- Fix vehicles being too dark, and jeep wheels and guns being full bright, with vertex mesh lighting (Direct3D 11 renderer only)
- Fix `Corona` and `Rope Emitter` glare colors not tinting their corona and volumetric bitmaps in game
- Fix the `material` of ATX textures being ignored by impact sounds and effects
- Fix ATX textures turning black with an `alpha_mask` on 24-bit frames, and with most `format` conversions
- Fix the `alpha_mask` of ATX textures having no effect at a distance
- Fix ATX textures being garbled when `Texture resolution` is below High
- Fix a crash or corrupted textures when an ATX texture lists an image twice, or uses one that another texture also uses
- Fix `Reload Textures` in the level editor not showing a different first frame set in an ATX texture
- Fix a level editor crash or freeze when a `tga` texture is resized or deleted while it is loaded
- Fix `Reload Textures` in the level editor never picking up an added texture after an earlier reload without it
- Fix `Rope Emitter` decorations twitching as a hanging rope comes to rest
- Fix a memory leak on every HTTP request under Wine that could run dedicated servers out of memory
- Fix solid detail brushes appearing too bright in the level editor's see-through view (Direct3D 11 renderer only)
- Fix level editor sometimes crashing when moving vertices after using `Collapse` in vertex mode
- Fix level editor crashing when moving or deleting particle emitters in levels with more than 128 of them
- Fix liquid surfaces standing still while a security monitor or `Projection Camera` shows them

Version 1.5.1 (Trillium): Released Dec-01-2026
--------------------------------
### Minor features, changes, and enhancements
[@GooberRF](https://github.com/GooberRF)
- Show terrain textures at full resolution in the level editor, as the game draws them (Direct3D 11 renderer only)
- Add a `nameplate` HUD element (`cl_hudelement nameplate` and the spectate HUD elements menu) to hide the spectate nameplate and the compact demo playback bar
- Reduce the CPU time spent on collisions with moving liquids
- Reduce bot CPU cost and stuttering on large levels, especially after geomod craters
- Stop server bots from stalling the game when the first one plans a route on a large level
- Add browse buttons and previews for the corona and volumetric bitmaps in the level editor's `Corona Properties` dialog
- Add `MP level` menu background, which runs a chosen multiplayer level behind the main menu and cycles through its cutscene cameras (Direct3D 11 renderer only)
- Make the scrollbar of long dropdown lists in the menus draggable
- Add `Item bobbing` option (`mp_itembob` console command) to make spinning items in multiplayer also bob up and down
- Add `Scoreboard when dead` option (`ui_scoreboard_on_death` console command) to stop the scoreboard opening automatically while dead
- Add spinners to more numeric fields in the level editor, including those in `Level Properties` and on the `Mesh`, `Weather Region` and `Ambience Region` object dialogs
- Add a vclip dropdown to the `Explode` event properties in the level editor, like the one in `Play_Vclip`
- Add `Master volume` option (`cl_mastervolume` console command) to scale all game audio without changing the balance between sound types
- Replace the menus' On/Off cyclers with sliding switches
- Allow rotating the 3D model previews in `Multiplayer > Player` and `Extras > Reference` by dragging them
- Open the Options character picker in a popup with the 3D preview, view and team toggles from `Multiplayer > Player`
- Show color options as a single color box that opens the color picker
- Show up to two lines of option descriptions in menu help strips, shrinking long ones rather than cutting them
- Rewrite unclear option and menu descriptions
- Add descriptions to more menu controls
- Show spray names instead of file names in the spray picker and the `spray` console command
- Wrap long names onto two lines in character and spray picker tiles
- Remove index numbers from character and spray picker tiles
- Add a reset button to each key bindings group
- Ask before binding a key or mouse button that another action already uses
- Show the key bindings column captions on each group
- Remove the duplicate reset button at the end of the key bindings list
- Mark vehicle, spectator and demo bindings inherited from Global with a globe icon instead of a `Global:` prefix
- Name the category on the Options reset button
- Rename the Options `Revert` button to `Revert all changes`
- Make server browser auto refresh re-ping the current tab every 30 seconds, with a countdown
- Show descriptions of every server browser control on hover, shrinking long ones rather than cutting them
- Remove the selected server's client count from the server browser status line
- Show `Unfavorite` on the server browser's Favorite button for favorite servers
- Rename the server browser's `Refresh all` button to `Refresh`
- Enlarge the server browser's sort arrow
- Highlight only TC mod servers in the server browser list, not every modded server
- Highlight menu text fields on hover
- Make menu filter toggles look clickable
- Make menu lists scroll three rows per mouse wheel notch
- Keep the `Host Game` map preview card a constant size while it loads
- Redraw the `Host Game` edit icon as a pencil
- Use sentence case for the `Host Game` option labels
- Redesign the `Extras > Credits` screen with separate Alpine Faction and Red Faction credits panels
- Capitalize weapon names consistently in option descriptions and console commands
- Hide Options and `Host Game` options that depend on a switched-off option, and nest them under it
- Show the `Burning glow` option in multiplayer, where it controls the light from burning vehicles (Direct3D 11 renderer only)
- Add `Objective countdown size` option (`ui_scale_objective_countdown` console command) to size objective countdowns separately from damage numbers
- Show `Host Game` options and mutators for the selected game type even when no map of that type is in the rotation yet
- Add 40, 80, and 160 m/s options to the level editor camera speed dropdown
- Mark cut-off player names on the scoreboard with `...` instead of `-`
- Name the seat in vehicle enter prompts
- Move the `Hide no-damage falls` and `Verbose timer` options behind the `Show advanced settings` option
- Show winter seasonal effect for all of December instead of from December 11

[@nickalreadyinuse](https://github.com/nickalreadyinuse)
- Make the mouse wheel adjust menu sliders
- Add custom vector crosshairs with a `Custom crosshairs` editor and `ui_reticle_*` console commands

### Bug fixes
[@GooberRF](https://github.com/GooberRF)
- Fix Scavenger objective failing to spawn on levels with many items
- Fix Scavenger capture zone and Salvage flag spawn sometimes being placed on the floor below a grating, mesh or clutter
- Fix the level editor's minimap preview not showing a new `Bake from level` until `Level Properties` is reopened (Direct3D 11 renderer only)
- Fix animated ATX textures on first-person weapons freezing after a level change
- Fix the level editor's `Select Objects` and `Show/Hide Objects` lists naming respawn points, triggers and non-geo regions differently depending on whether they were placed in the current session
- Fix bots misjudging routes next to RF2-style geomod craters and broken glass or other breakable brushes
- Fix a fatal error when returning to the game in fullscreen on systems that refuse exclusive fullscreen, such as some laptops with switchable graphics (Direct3D 11 renderer only)
- Fix terrain without calculated lighting getting half the sunlight that `Calculate Lighting` bakes into it, and getting twice the sunlight when drawing lightmaps without textures
- Fix `Box` `Apply Map` in level editor texture mode taking an excessive amount of time on levels with a lot of geometry
- Fix particle emitters moved by an `Anchor_Marker` event vanishing or drawing in the wrong room after crossing into another room
- Fix deleting a mover's brush in the level editor leaving its keyframes behind, invisible but still selectable
- Fix the level editor's `Select Objects` and `Show/Hide Objects` lists showing and counting each keyframe twice
- Fix possible level editor crash after importing a group over an existing group of the same name
- Fix level editor group `Duplicate` failing with a file not found error the first time it is used
- Fix possible level editor crash when closing the editor
- Fix number fields in level editor object dialogs lagging behind while dragging their spinners
- Fix player name fields accepting more than 20 characters, and show why typing stops
- Fix menu text fields hiding the end of the text while typing
- Fix clicks at the edge of a menu dropdown list selecting the wrong entry
- Fix menu help text sitting too high in its strip
- Fix the server browser sometimes failing to get the server list from the master server, and report when the master server does not answer
- Fix `Host Game` options showing as changed, with a reset button, when set back to their default value
- Fix vehicle engine, horn and downwash sounds being panned to one side for the player riding the vehicle
- Fix the arms of female, merc, and civilian characters folding into the body while swimming
- Fix some animations showing collapsed limbs when previewed on a mesh in the level editor
- Fix outlines seen through walls drawing over the first-person weapon and the HUD (Direct3D 11 renderer only)

Version 1.5.0 (Trillium): Released Nov-20-2026
--------------------------------
### Major features
[@GooberRF](https://github.com/GooberRF)
- Add ray cast lightmap baking to level editor
  - Add `Invisible faces block light` and `Alpha-textured faces block light` level properties to control whether those faces occlude baked light
  - Add `No shadow cast` brush property for solid detail brushes and movers
  - Add `Meshes block light` level property to make Alpine Mesh objects cast baked shadows
  - Add `Alpha-tested light occlusion` level property so see-through faces, meshes and terrain decorations block baked light only where their textures are opaque
  - Add `No shadow cast` checkbox to Alpine Mesh object properties to exclude individual objects
  - Add `Emits light` to `Liquid Room` room effects to bake light from liquid surfaces such as lava
- Add global per-level directional sunlight and individual `Directional Light` objects with bounded ranges
  - `Casts shadows (lightmaps)` bakes the sun into the level's lightmaps with ray traced shadows
  - `Affects mesh lighting` lights meshes and entities per pixel from the sun direction, with `Scale mesh sunlight by lightmaps` to keep sunlight out of unlit interiors
  - `Aligns dynamic shadows` points entity shadows along the sun instead of the fixed default direction
  - `Water blocks sunlight` stops sun rays at liquid surfaces during the bake
- Add Alpine Lightmaps, providing higher-resolution, BC7-compressed lightmaps for brushwork, movers, and terrain
  - On levels with `D3D11-only lightmaps`, faces past the level editor's 32767 lightmap surfaces are lit by Alpine overflow lightmaps
- Add heightmap-based `Terrain` object to level editor
  - Support blended texture layers, holes, optional skirts, per-terrain lightmap density, and optional fullbright
  - Import 8/16-bit greyscale PNG and RAW16 heightmaps, export 16-bit PNG and RAW16 heightmaps, and import splat maps
  - Generate heightmaps using fractal noise with optional splat map from height, slope and ridges
  - Sculpt heights, paint texture layers and holes, and pick geoable chunks in the viewport with `Terrain Tools`
  - Mirror `Terrain Tools` brush strokes across the terrain's X and/or Z axis, with movable mirror lines
  - Up to 4 detail overlays (leaves, debris) and 8 mesh decoration layers per terrain (grass, rocks, bushes)
  - `Geoable` terrains are carved by RF2-style geomod craters, with their own underside and crater textures
- Add server-side bots, which run inside the dedicated or listen server process in addition to (or instead of) bot clients
  - `server_bots` ADS option (0-31) sets how many server bots join; they use the `bot_profiles` profiles and follow `ideal_player_count` like bot clients
  - Add `bot_teams` ADS option to put the server bots using each bot profile on a chosen team
  - Add `sv_bot_add [profile_index] [red|blue]`, `sv_bot_remove <name|all>` and `sv_bot_list` server console commands, which also work through rcon
- Add new powerups `Haste`, `Vampire`, `Jetpack`, `Health Shard`, and `Armor Shard`
- Add new multiplayer game types:
  - Scavenger (`SCAV`)
  - Payload (`PAY`)

[@GooberRF](https://github.com/GooberRF) & [@nickalreadyinuse](https://github.com/nickalreadyinuse)
- Replace the stock menus with new ones drawn from resolution-independent vector artwork
  - Add a fully new options menu, with context-specific bindings for vehicles, spectator, and demo playback
  - Add `af_set` and `af_get` console commands to read and write any setting by name
  - Redraw the main menu, the single player pause, new game, save and load menus, the message log, and the game's popups
  - Allow deleting saved games from the save and load menus
  - Redraw the extras menu, with the demo browser as one of its panels
  - Redraw the in-game multiplayer menu, with a `Player` panel for picking your name and character and `Join` to switch servers
  - Add a new server browser with a details card showing each server's players
  - Add a new `Host Game` screen that sets server rules, per-level rules, bots and mutators
  - Run games hosted from `Host Game` with the same server rules as a dedicated server
  - Save `Host Game` setups in the dedicated server config format
  - Move the vote panel onto the new menus as the `Call Vote` menu
  - Show the path to the current menu along the top of the screen, with clickable steps and your character's portrait to open the `Player` panel
  - Show a level running live behind the main menu, toggleable with `ui_menu_background` (Direct3D 11 renderer only)
  - Add `Menu music` option to choose the music that plays in the menus
  - Show the game behind the in-game menus instead of the Mars background (Direct3D 11 renderer only)
  - Add `Use deprecated legacy menus` launcher option to use the stock menus instead
- Add multiplayer vehicles and turrets
  - Jeeps, APCs, drillers, fighters, submarines, and stationary turrets, spawned by the new `Vehicle Factory` object
  - Simulate vehicle physics with the Bullet physics engine
  - Multi-seat vehicles with driver, gunner, and passenger seats; `Use` boards the lowest free seat and number keys `1`-`6` switch seats
- Overhaul multiplayer netcode
  - Delta-compress server object updates, sharply reducing server bandwidth (`delta_obj_update` dedicated server config option)
  - Smooth remote player movement under network jitter
  - Let spectate and demo POV compensation reach further back
  - Send client object updates at a steady rate, 100 per second to Alpine Faction 1.5 servers (once per frame below 100 FPS) and 40 per second to older servers
  - Add projectile lag compensation, so projectiles and their splash damage hit players where the shooter saw them (`projectile_lag_comp` and `projectile_lag_comp_max_ms` dedicated server config options)
  - Extend hitscan lag compensation to shooters with higher ping, up to the new `hitscan_lag_comp_max_ms` dedicated server config option (default 1000)
  - Add `sv_bandwidth` console command and `bandwidth` dedicated server config option to choose between low, medium and high server bandwidth
  - Remove `sv_netfps` console command, replaced by `sv_bandwidth`
  - Replace the `ServerNetFPS` and `ServerMaxFPS` settings in `alpine_settings.ini` with a single `Server bandwidth` setting, which starts at medium
  - Make the `rate` console command apply only on servers older than Alpine Faction 1.5
  - Move the client rate option from the launcher to the settings menu (`alpine_settings.ini`) as `Client rate for legacy servers`
  - Make dedicated server `maxfps` follow `sv_bandwidth`

### Minor features, changes, and enhancements
[@GooberRF](https://github.com/GooberRF)
- Notify players in a server that is recording demos
- Add `level_message` dedicated server config section to broadcast a message to all players when a level loads, set globally or per level (`$LEVEL` is replaced with the level name)
- Add `wave_respawns` option to the `spawn_delay` dedicated server config section to respawn each team together in waves
- Restore cut first person weapon aim sway, toggleable with `cl_weaponsway`
- Add `cl_freelookslide` to scale the acceleration and deceleration slide of the freelook camera
- Add terms of use and notices document to installer
- Add compatibility table (lightmap clamp floor) for `dm-halloween.rfl`
- Bump RFL version to 306
- Add `Display_Projection` event and `Projection Camera` object for rendering live camera views onto ATX textures (Direct3D 11 renderer only)
- Add `Rope_State` event to switch `Rope Emitter` objects on and off at runtime
- Add `Rope Emitter` object for ropes, cables, power lines, and zip lines that players and bots can ride, with optional decorations
- Add `Ambience Region` object that plays a looping, non-directional sound while the player is inside it
- Add `Ambience_Region_State` event to switch `Ambience Region` objects on and off at runtime
- Add flames to gib chunks thrown by exploding entities, toggleable with `cl_gibflames`
- Add `Jetpacks explode` option to the Jetpacks mutator
- Add `Players start with jetpacks` setting to level properties in level editor
- Add `Texture PPM` setting to the GeoMod section of level properties in level editor, as an alternative to `$Crater Texture PPM` in `mapname_info.tbl`
- Ignore `item_replacements` entries whose `replacement` names an unknown item
- Add `Scrapyard mode` option to the Gibbing mutator
- Add underwater rendering effects — animated caustics, depth-based water fog with a waterline, screen tint/vignette and distortion — with quality levels 0-3 via `r_underwater` (Direct3D 11 renderer only)
- Extend view distance while submerged at `r_underwater` 2 or higher, up to 4x the liquid visibility, with the extension capped at the normal far clip
- Add `$Disable Caustics` and `$Disable Underwater Fog` `mapname_info.tbl` options to turn underwater effects off on a level, and `cl_ignore_tbl_caustics` and `cl_ignore_tbl_underwater_fog` console commands to ignore them
- Add edge-vignette damage feedback as `cl_damageflash 2` (Direct3D 11 renderer only); `cl_damageflash` is now a level: 0 off, 1 screen flash, 2 vignette
- Add `Brush` collision mode for Alpine Mesh objects
- Add `Brush Geo` source selection for Alpine Mesh objects using `Brush` collision, allowing custom collision hulls
- Add `Draw Scale` property to Alpine Mesh objects
- Add `Mesh_Set_Scale` event to change an Alpine Mesh object's scale at runtime
- Raise level editor per-room and per-mesh render vertex limit from 8000 to 32768
- Add `Limit vehicle flight ceiling` and `Ceiling height (Y)` options to level editor `Level Properties` to cap how high flying vehicles can climb
- Add `-bake in.rfl -bakeout out.rfl` launcher command line switches to build a level's geometry and calculate its lighting without user interaction, writing the result to a new level file and progress to a log beside it (add `-buildonly` to skip the lighting)
- Add `High-resolution lightmaps` level property, used in lightmap bake in level editor
- Deprecate and remove `-smoothlights` level editor switch
- Add `dbg_collision_pairs` console command to print object collision pair pool statistics
- Add `sv_afstats_events_reset` console command to clear a stuck stats event send, a 401 pause, or a stretched retry pulse and resume the stream without discarding queued events
- Add rcon profile access to `sv_afstats` and `sv_fflink` commands and make status commands return their output to the rcon holder
- Expand FactionFiles stats reporting with vehicle, objective, powerup and award events
- Use the modern Windows file dialogs for every open and save in the level editor
- Always render meshes at their highest LOD in the level editor
- Make a mesh exported from a brush in the level editor immediately usable as a `Mesh` object
- Add `To Brush` to the `Select Objects` window in the level editor, converting `Mesh` objects into detail brushes
- Add a mesh browser to the level editor for picking meshes and animations for `Mesh` objects
- Add a sound browser to the level editor for picking sounds
- Add a new and modern color picker to the level editor
- Add click and drag spinner arrows to the numeric fields on the `Corona` and `Weather Region` object dialogs in the level editor
- Show a live viewport preview while editing `Corona` and `Rope Emitter` properties in the level editor, so the fields being typed are what the viewport draws
- Draw `Weather Region` sprites in the level editor at the same size as `Room Effect` sprites, and highlight selected regions in aqua
- Consolidate duplicated Alpine object internals into shared machinery in the game and level editor, and harden level file parsing for `Corona`, `Bag` and `Weather Region` objects against corrupted data
- Turning off `Mesh_Animate` now pauses the animation playing on the meshes it links to, and turning it back on with the same animation and type resumes it from the frozen pose
- Add `Climbing_Region_State` event to toggle climbing regions
- Support moving climbing regions with `Anchor_Marker` and `Anchor_Marker_Orient`
- Add `When_Destroyed` catalyst event, which activates its links when the destructible detail brushes it links to are destroyed
- Support linking events and triggers to detail brushes in the level editor
- Linking a `Bolt Emitter` or `Rope Emitter` to a `Target` in the level editor sets the emitter's target to it
- `Owner_Gate` can now take its capture points from linked `Capture_Point_Handler` events
- Retain RED+-specific chunks when RFLs are loaded and re-saved in the level editor
- Make third person spectate an over-the-shoulder camera, and stop third person and orbit spectate cameras from clipping through walls
- Switching from a spectated player to free look starts the free look camera at the current view instead of where free look was last left
- Show the spectated player's jetpack fuel gauge in third person spectate and when `spectate_minui` is enabled
- Add `cl_dominationmsgs` console command to toggle display of dominating and revenge server messages in chat
- Add Special Delivery, Roadkill, Scrap Metal, Wrecking Crew, Grand Theft Auto, Air Superiority, Power Trip, Stacked and Mechanic multiplayer awards
- Add `dbg_terrain_batches` console command to tint terrain faces by render batch (Direct3D 11 renderer only)
- Add `dbg_terrain_decorations` console command to toggle terrain mesh decorations and print their draw statistics
- Add `Require Direct3D 11` level property
- Speed up `Calculate Lighting` in the level editor, especially on large levels and levels with very many lightmap surfaces
- Show `Calculate Lighting` and `Build Geometry` progress in the level editor
- Improve level loading and `Build Geometry` times in the level editor on levels with many faces
- Draw large rooms in fewer draw calls, and skip rooms without dynamic decals when drawing them (Direct3D 11 renderer only)
- Make level editor refuse to open levels saved by a newer version of Alpine Faction instead of misreading them
- Allow undoing deletion of Alpine objects in the level editor
- Show assists on suicide and environmental death lines in chat and the kill feed, as on other kill messages
- Add multiplayer minimap, configured in `Level Properties`
- Dedicated server base rules now apply to every level under every game type unless a level overrides them
- A level loaded by a vote, the `level` or `sv_gametype` commands now use that level's own rotation rules if available
- Reorganize the level editor `Level Properties` window into tabs
- Make the level fog near clip plane take effect on the Direct3D 11 renderer (RFL v306+)
- Add `Camera far clip` level property to set how far the level is drawn independently of the fog far clip
- Add an object placement panel to object mode in the level editor
- Allow dragging objects from the level editor's object tree into a viewport
- Add a move, rotate and scale gizmo with toggleable snapping and Shift-drag duplicate to the level editor
- Allow undoing paste of Alpine objects in the level editor
- Load sounds from `user_maps\sounds` and its subdirectories in the level editor
- Add launcher option to let the level editor use up to 4 GB of memory instead of 2 GB (large address aware copy of `RED.exe` as `RED_laa.exe`)
- Accept `RED.exe` patched to be large address aware in the launcher
- Move advanced launcher options into an `Advanced` section behind a `Show advanced options` toggle
- Award a point per frag in Bagman and Team Bagman, and a team point in Team Bagman
- Show `Your team has the bag` in Team Bagman
- Add team-relative bag carrier icons and outline colors
- Raise the limit on items per level from 200 to 2000 for v306+ levels
- Give a bot a default name when its profile's `player_name` is already used by a connected player, and cut profile names to the 31-character player name limit
- Add `Fit`, `Fit Aspect`, `Justify`, and `Wrap` buttons to texture mode in the level editor
- Show the texture, size and texel density of the face under the cursor (or the selected face) in the level editor status bar in texture mode, and outline it in the viewports
- Add a `Texture lock` toggle (hotkey 6, off by default) to the level editor top bar
- Add a `Textured brush preview` toggle (hotkey 7, also in the `View` menu, off by default) to the level editor top bar
- Add `Sphere` mapping and X/Y/Z axis buttons to texture mode in the level editor, and make `Snap Map` also fit a cylinder or sphere map to the selected faces
- Make texture paste in the level editor also apply the copied face's texture (toggleable with `Paste texture`), and align the copied texture onto faces with a different number of corners instead of skipping them
- Add undo for texture paste and `Face Properties` in the level editor
- Add `Select All`, `Fit UVs` and `Auto Unwrap`, and a `Color each face` option to the level editor `UV Unwrap` window
- Add 256 x 256 and 512 x 512 thumbnail sizes and a `Format` filter to the level editor texture browser, make it resizable and scroll it with the mouse wheel, and remember its size, position and thumbnail size
- Draw the sky in the level editor's `Render Everything` mode when `Draw Sky` is on, as the portal render modes do
- Improve particle handling and performance:
  - Stop simulating level-placed decorative particle emitters while they are out of view (`cl_particlecull`)
  - Step particles at a fixed rate (`cl_particlefixedstep`, `cl_particlerate`)
  - Test distant particles for world collision less often (`cl_particlecollidelod`)
  - Raise the particle pool size to 8192 (`cl_particlepoolsize`)
  - Raise the particle emitter limit from 128 to 8192
  - Render particles, plankton, rain and snow on the GPU with instancing, and simulate rain and snow motion on the GPU (Direct3D 11 renderer only), toggleable with `dbg_particlegpu`
  - Add `dbg_particles` overlay and `dbg_particles_log` to measure particle performance, and `dbg_particlewarmup` to toggle replaying a hidden particle emitter when it comes back into view
- Improve performance while a `Set_Liquid_Depth` event is moving a liquid surface
- Raise the pitch of hit sounds as consecutive hits land, toggleable with `cl_hitsounds_streakpitch`
- Raise the limit of simultaneously playing sounds from 64 to 127
- Ejected shell casings now bounce off the level and play their impact sounds instead of falling through it, toggleable with `cl_shellcollide`, and last 2 seconds by default, adjustable with `cl_shelllifetime`
- Add `cl_shellcasings` and `cl_magazines` to toggle ejected shell casings and magazines
- Add `$Looping Sound` `mapname_info.tbl` option to make custom sound files loop
- Make the `Looping` checkbox on `Play_Sound` and `Music_Start` events work (RFL v306+)
- Allow `sv_gametype` (`gt`) to start a local game on a level in a chosen game type
- Add console tab completion of game types and level names for `sv_gametype` (`gt`)
- Add Salvage flag placement for community level `CTF_TERROR.rfl`
- Store level editor preferences in `alpine_editor.ini` instead of `red\red.cfg`, importing `red.cfg` on first launch
- Add an `Alpine` page to the level editor `Preferences` window with options for the texture mode face outline and its color, the background frame rate limit, and always drawing meshes at full detail
- Repair holes left by portals and by brushes placed flush against each other during `Build Geometry` in the level editor
- Add `Level > Find out-of-level areas` to the level editor
- Turn on `Level > Rebuild with hole lines` by default in the level editor and remember the setting
- Speed up selecting and deselecting large numbers of brushes, faces, vertices and objects in the level editor, and drawing the viewports while many objects or vertices are selected
- Speed up loading and duplicating groups with complex brushes in the level editor
- Add `gg_end_with_fusion` option to end the Gun Game progression with a one-kill Fusion level after the one-kill final weapon
- Add `-nogsk` command line argument to make dedicated servers ignore `fflink_gsk` and skip FactionFiles registration
- Implement shared Direct3D 11 renderer for game and level editor
- Reduce the CPU time bots spend choosing goals and planning routes, and stop bots from repeatedly searching for routes to destinations they cannot reach
- Allow the `opportunism_bias`, `seek_weapon_bias`, `replenish_bias`, `weapon_switch_bias`, `path_smoothing_bias`, `dodge_combat_bias`, `crouch_combat_bias`, `jump_combat_bias` and `ctf_hold_enemy_flag_safety_bias` bot personality fields, which were raised to at least 0.25, to be set to 0 to switch off what they scale, and `decision_aggression_bias` and `decision_risk_tolerance` to go below 0.25 for bots that retreat and restock earlier and avoid hazardous routes
- Make bots choose weapons by their expected damage at the current distance (from the weapons' `weapons.tbl` stats, with personality preferences as a weight), switch on pickups and new targets, fire only within a weapon's effective range, and keep one remote charge out at a time, setting it off when an enemy is in the blast
- Make bots use explosives safely, top up their clip once the enemy is out of sight, and stop leaving fights for pickups that are not on the way
- Make bots break off to top up armor at a lower armor level, and switch goals less often
- Make bots fight an enemy they can see instead of a closer one behind cover
- Make bots strafe in fights straight after respawning, and for longer at a time, turning back from walls and ledges
- Make bots walk straight to objectives, items and enemies only when nothing  is in the way and there is no ledge to drop off, and look ahead round corners or toward where a threat was last noticed
- Ignore connected human players who have not spawned yet this level when picking a joining bot's team
- Speed up waypoint autogeneration on large levels
- Seed waypoint autogeneration from the floor under every control point and from every spawn point
- Add a coarse waypoint autogeneration mode that spaces waypoints wider on open ground
- Add `[detail]` section to ATX textures to tile a greyscale detail texture finely over the texture when seen up close, on level geometry, meshes and terrain (Direct3D 11 renderer only)
- Add `r_detailtextures` to turn detail textures off (0), show only ATX ones (1, default), or also give other textures a stock one by their material (2), replacing the stock toggle (Direct3D 11 renderer only)
- Speed up per-pixel mesh lighting and entity shadows (Direct3D 11 renderer only)
- Fade outlines, teammate and spectator player labels, and demo player health/armor bars out over the last quarter of the distance to the fog far clip
- Add `Surrender` vote, which a team can call during a match to concede it if all of its players agree
- During a match, only `Surrender`, `Cancel Match` and `Extend` votes can be called, only players in the match can call or vote in them, and players who don't vote count as no
- Never treat players as idle during a match, or during the ready-up phase once they have readied up
- Add `Join Bots` mutator with configurable skill and personality to level votes, and to fill empty slots in matches
- Add `Waypoint Helper` object type
- Add `$Fpgun Override` to `af_client.tbl` to replace the first person weapon model and arm textures per multiplayer character and weapon
- Add `$Custom Weapon Props` to `af_client.tbl` to set a weapon's first person FOV, offset, muzzle flash bitmap and muzzle flash radius
- Don't load Alpine Faction `af_*.tbl` option files from packfiles in `user_maps`
- Add client-side ragdoll deaths, toggleable with `cl_ragdolls`, with the number kept in the world adjustable with `cl_ragdolls_max`
- Add an event type dropdown to Alpine event properties in the level editor
- Add curved mover paths, shaped per keyframe in `Keyframe Properties` and with handles dragged in the level editor viewport
  - `Easing` on each keyframe shapes the speed of the segment leaving it, for translating and rotating movers
  - `Mover Facing` turns a mover along its path (`Follow Path`) or between keyframe orientations (`Keyframe Rotation`)
  - `Segment Facing` gives the segment leaving a keyframe a facing of its own, and `Align & OK` turns keyframes to face along the path so the two kinds of segment meet smoothly
  - Keyframes whose orientation turns a mover show which way they face
  - `Turn Riders with Mover` carries players standing on a turning mover round with it and turns their view to match
  - `Detach Riders on Leave` lets players who jump or fall off a mover keep its velocity instead of following it until they land
- Make level editor draw ticks at equal steps of time along mover paths
- Make level editor draw the closing link of a looping mover with three or more keyframes
- Add `Mover Preview` on the level editor `View` menu plays and scrubs a mover in the viewports without changing the level
- Save `ShowHUD`, `ShowCrosshair`, `PlayGlobalRadioMsgs`, and `PlayTeamRadioMsgs` in `alpine_settings.ini`
- Move anisotropic filtering and reduced speed in background from the launcher to the settings menu (`alpine_settings.ini`); both now apply without a restart
- Add `exposure_damage` dedicated server rule and make `sp_exposuredamage` apply only in single player
- Raise minimum `maxfps` from 1 to 10, for both the client and the dedicated server
- Limit `r_gamma` to 0.7-2.2
- Allow pasting text with `Ctrl+V` into vote panel text boxes
- Add `Reference` screen to the extras and in-game multiplayer menus, describing weapons, vehicles, gametypes and powerups
  - Allow mods to replace its descriptions with their own `af_reference.toml`
  - Allow `af_reference.toml` to rename multiplayer characters with `[[mp_character]]` records
- Show control points as spinning team medallions with a notched capture progress ring
- Add `cl_wh_tethers`, `cl_wh_pushzone`, `cl_wh_cartstatus`, and `cl_wh_trackpulse` commands to toggle the world HUD beams from the players pushing the cart in Payload, the ring around it that shows where to push, the status text over it, and the pulses along its track
- Add world HUD arrows that lead from your spawn toward the objective in objective game types, with `cl_wh_routearrows` to toggle them and `cl_wh_routearrows_time` to set how long they stay
- Add a scoreboard cursor to scroll long player lists and view player details
- Add mute and rcon admin buttons to the scoreboard player popout
- Add `sv_swap_team`, `sv_force_spectate`, `sv_force_unspectate` and `sv_toggle_ready` commands, usable over rcon
- Add `sv_mute_chat` command to mute a player's chat for the whole server, usable over rcon
- Add `ui_scoreboard_cursor` and `ui_scoreboard_cursor_hint` console commands to toggle the scoreboard cursor and its hint text
- Balance scoreboard columns for large player counts
- Allow match votes on servers whose base game type is not a team type
- Add `announce_next_level` dedicated server config option to announce the next level and its game type at the end of each level
- Include the next level's filename in the end-of-level game type switch announcement
- Add full_admin profile rcon access to `sv_loadpackfiles` command
- Make the riot stick alt fire zap four times as often in multiplayer
- Remove the 240 FPS cap in multiplayer, and the `allow_unlimited_fps` dedicated server config option (clients older than 1.5 always keep the cap on 1.5 servers)
- Replace the launcher `Adapter` option with a `Display` option to choose the monitor the game opens on
- Prefer the high-performance GPU on systems with more than one, unless `D3D11_PreferHighPerformanceGPU` is off in `alpine_system.ini` (Direct3D 11 renderer only)
- Add `Use deprecated legacy console` launcher option to use the stock console instead of the new one
- Redraw the Damage Amplifier and Invulnerability HUD icons and add Big HUD versions
- Disable EAX sound by default
- Add `Item Replacement` mutator, with sets that swap super pickups for other powerups or remove them
- Add `bag_multiple_spawns` dedicated server config option to spawn the Bagman bag at a random `Bag` object or super item spot each time it returns
- Add `connect` console command to join a server by address
- Add `dbg_camera_pos` console command to print the camera's position and angles
- Make an unreadable entry in `bot_profiles` use a default bot profile instead of being skipped
- Improve validation of the `server_name` dedicated server config option
- Make a dedicated server quit with an error when its UDP port is already in use, instead of hanging
- Make the `disconnect` console command return to the multiplayer server list
- Make lower skill bots leave a newly spawned player alone for a few seconds unless they shoot at or near the bot or carry an objective, adjustable with the `spawn_grace_ms` skill override
- Redesign the launcher's first launch, What's New, and recommended renderer popups

[@nickalreadyinuse](https://github.com/nickalreadyinuse)
- Revamp the in-game console with a new font, search, mouse text selection and inline command suggestions
- Show kill feed messages in the console
- Add `ui_console_fontsize`, `ui_console_height`, `ui_console_statusline`, `ui_console_sounds` and `ui_console_mousewheel` console commands to configure the console
- Add `ui_color_console` console command to set the console background color
- Render animated (`.vfx`) meshes on the GPU with per-pixel lighting, and apply their materials' reflection maps (Direct3D 11 renderer only)
- Load levels with very large face counts or many level sounds much faster
- Add Discord rich presence (`cl_discord_presence`) showing the server, gametype, map, team scores, match status, player count and time left in multiplayer, and the level, difficulty and mod in single player, with a `Join server` button for public, password-free servers (`cl_discord_join_button`)
- Add HUD, player outline, and outline x-ray toggles to the spectate options menu
- Add `cl_hudelement` console command and a spectate options submenu to show or hide individual HUD elements
- Keep chat visible while the HUD is hidden
- Add `r_outlines_spectator_xray` console command to show player outlines through walls while spectating
- Mark kills, awards, objective captures and powerup pickups on the demo playback scrubber
- Speed up seeking in demos
- Merge the demo playback controls and the spectate nameplate into one panel
- Add `spectate_minimalbar` console command to show only the player's name on the compact demo playback panel
- Add a custom demo playback marker, set with the Quick Save key and jumped to with the Quick Load key
- Pause demo playback while the Esc menu is open
- Add playback speed control (0.25x-8x) to the demo playback panel
- Show the recording server's config during demo playback with the Remote Server Config key
- Apply demo playback speed to the whole world, including particles, animations and sounds
- Add `ui_show_netmeter` console command to show network statistics

[@is-this-c](https://github.com/is-this-c)
- Fix delay when switching back to the game window with DirectInput or Reduced Speed In Background enabled, and release held keys when the window loses focus
- Add `bighud_health` and `bighud_ammo` console variables to disable `bighud` for health and ammo, which is useful for mods incompatible with `bighud`
- Render `LOADING...` upon level changes in multi
- Support TrueType fonts in 3D text rendering
- Render world HUD text (player labels, damage numbers, ping labels, countdowns) in 3D for smooth sub-pixel motion
- Allow TrueType fonts to be rendered into bitmaps with mipmaps (D3D11 only)
- Do not kick a player, if they join right before limbo

[@GooberRF](https://github.com/GooberRF) & [@is-this-c](https://github.com/is-this-c)
- Add lens distortion, chromatic aberration and vignetting to the sniper and precision rifle scope views, with levels 0-2 via `r_scopeglass`: 0 off, 1 light, 2 heavy (Direct3D 11 renderer only)

[@AL2009man](https://github.com/AL2009man)
- Use a 0-10 range for the `Mouse sensitivity` slider when `ms_scale` is Modern

### Bug fixes
[@GooberRF](https://github.com/GooberRF)
- Fix phantom visual flag mesh being visible after Salvage flag is picked up on rare occasions
- Fix custom reticles in `png`, `jpg`, `dds`, or `atx` format being tinted green like stock reticles
- Fix a fatal error in fullscreen when Windows takes the game out of exclusive fullscreen while it keeps focus (Direct3D 11 renderer only)
- Fix a fatal error or broken rendering when switching away from or back to the game in fullscreen if the anti-aliasing level in the settings file isn't supported (Direct3D 11 renderer only)
- Fix liquid surfaces in a sky room not rendering (Direct3D 11 renderer only)
- Fix scrolling textures jumping forward when the Direct3D 11 renderer rebuilds a room's render cache, most visibly after a brush-based geomod crater
- Fix deleting an Alpine object in the level editor leaving a stale reference to it in any moving group it belonged to
- Fix filter box in the level editor texture browser not filtering the texture list by partial filename
- Fix a level editor crash when texture mode opens on a texture category with no textures
- Fix level editor crashing without an error message when drawing a room or mesh containing more than 8000 vertices
- Fix level editor crashing while calculating lighting for a level containing a smoothed face with more than 32 vertices
- Lightmap baking fixes in the level editor, based on the `Glacier` level editor
  - Fix grey speckling on smoothed faces and the dark edges around lightmap fragments
  - Fix several accuracy issues on face edges that resulted in dark bands and splotches along polygon boundaries
  - Blend coplanar surfaces across room boundaries
  - Smooth faces only with faces sharing a smoothing group, stop darkening smoothed faces between their vertices, and fix over-bright streaks on smoothed faces
- Fix object collision pairs silently running out on levels with many collidable clutter objects, triggers, and items when many players are connected
- Fix FactionFiles stats event reporting stalling permanently when a send attempt hangs inside WinINet
- Fix world damage and kills being attributed to a dead or spectating player in multiplayer
- Fix deaths from the `kill` command, switching teams, or entering spectate mode not crediting assists, resetting award streaks, or being reported to FactionFiles stats
- Fix level editor crashing when a mesh is played with an animation that does not fit its skeleton
- Fix level editor crashing when a Direct3D buffer lock fails
- Fix level editor crashing when a Weather Region's snow `Bitmap` names a loose file instead of one inside a packfile
- Fix level editor crashing while saving a level containing a clutter class that is missing from the loaded `clutter.tbl`
- Report each clutter object whose class is missing from the loaded `clutter.tbl` in the level editor log
- Fix a one frame flash to the default pose each time an animation loops on a mesh being simulated in the level editor
- Update Weather Region bounds in viewport live when values are changed
- Fix the fusion not being in-scope for the `Delayed Supers` mutator
- Fix `Set_Light_Color` discarding the intensity of the lights it links to
- Fix level editor packfile creation to include the frames and alpha mask of ATX textures used on faces and decals, and to include `.atx` files referenced by a legacy texture name
- Fix level editor packfile creation to include custom sounds used by `Ambient Sound`, moving groups, and `Play_Sound`, `Switch` and `Music_Start` events, and to report referenced sounds that cannot be found
- Fix level editor packfile creation to include `Mesh` object texture overrides, `Mesh_Set_Texture` and `World_HUD_Sprite` event textures, snow `Weather Region` bitmaps, and `Set_Debris` event meshes and their textures
- Fix level editor packfile creation reporting textures that ship with the game as missing files
- Fix crash when a bone, tag, or prop point is queried on a character whose mesh file contains no submeshes, or when such a character's weapon or textures are preloaded for rendering
- Fix crash after switching spectate targets
- Fix items not rotating correctly when out of view or when viewed through a Projection Camera
- Fix Alpine Mesh objects using skeletal meshes receiving no light from the level in the `Ambient` and `Vertex` mesh lighting modes
- Fix meshes keeping stale vertex lighting after the mesh lighting mode is changed until the level is reloaded
- Fix objects and effects behind see-through faces of mover brushes being hidden by those faces
- Fix alpha textures on detail brushes in moving groups rendering opaque in game
- Fix player outlines seen through see-through geometry disappearing depending on view direction
- Fix the sustained weapon fire sound of fighter-class vehicles playing at full volume with no direction regardless of how far away it is
- Fix every entity with a flying sound permanently consuming one of the 25 ambient sound slots each time it is destroyed
- Fix engine sounds keeping the direction they had when they started instead of following the vehicle when DirectSound 3D is enabled
- Fix the driller's drilling sound looping forever when the driller is destroyed while drilling
- Fix headless bot crash when a level references a texture by a file extension the stock bitmap loader does not support (e.g. `.dds`) and it cannot be loaded
- Fix `Fuse` and `Carve` in the level editor dumping the textures and texture coordinates of faces taken from the later brush
- Fix undoing `Fuse` in the level editor taking two steps
- Fix level editor crashing or corrupting undo history when undoing, redoing, or autosaving while moving, rotating, or scaling in a viewport
- Fix bolt emitters imported as part of a group in the level editor keeping their old target when the target object is renumbered to avoid a UID conflict
- Fix bolt emitters pasted in the level editor together with their target still targeting the original object
- Fix geoable brush supports not being properly recognized if buried in level geometry
- Fix level editor not prompting to save changes made in `Level Properties`
- Fix level editor crashing when moving decals in a level with more than 128 decals
- Fix copying and pasting face textures in level editor texture mode removing Alpine objects from the clipboard or unintentionally pasting them into the level
- Remove the level editor warning about levels with too many decals
- Fix `Owner_Gate`, `Add_Link`, `Clone_Entity`, `Valid_Gate`, the trigger of `Inside_Gate`, and the eye anchor of `Set_Skybox` keeping the old UID when the object they reference is renumbered by a group import or pasted along with them in the level editor
- Fix `Score Limit Override` mutator not working in Wipeout
- Fix faces created by `Split` and `Bridge` in the level editor sharing an ID, which made them share scrolling texture settings and could map geoable or breakable brushes to the wrong room when saving before rebuilding
- Fix dedicated servers and headless bots using the Win32 console hanging when printing certain text
- Fix dedicated server crashing when a `Clone_Entity` or `Set_Player_World_Collide` event is activated, and `Clone_Entity` crashing when the entity cannot be created
- Fix `HUD_Message` crashing the game with certain message text
- Improve validation of ATX texture files
- Improve validation of `mapname_info.tbl`
- Fix dedicated server crashes in certain level rotation configurations
- Improve rcon failed login attempt handling
- Fix a player joining mid-match occasionally being treated as a match participant after a participant leaves
- Fix weapon select HUD reading and writing out of bounds for weapons past the 32nd entry in `weapons.tbl`
- Fix Alpine event variable handler data leaking across level loads
- Harden team change and server info packet handling against malformed data
- Harden `vfx` mesh loading in the game and level editor against malformed data
- Stop writing FactionFiles link tokens to the launcher log
- Fix RF2-style geomod craters near the edge of a geoable brush not carving a neighboring geoable brush that the crater reaches
- Fix RF2-style geomod giving up on geoable rooms with more than 5000 faces
- Fix RF2-style geomod craters sometimes leaving stray faces and holes where geoable geometry meets neighboring geometry
- Fix crash when a decal is created in a room containing a very large number of detail brushes
- Fix Direct3D 8/9 renderer geometry cache overflowing with more than 256 rooms or detail rooms in view
- Fix Direct3D 8/9 renderer rebuilding every room's render cache each frame while a room with more than 8000 vertices is in view
- Fix level editor memory use growing with every `Build Geometry` and `Calculate Lighting` because the Direct3D textures of discarded lightmaps were never released
- Fix level editor crashing when Direct3D fails to create a texture
- Stop `Build Geometry` and `Calculate Lighting` in the level editor with a message when too little memory is left to finish them (instead of crashing)
- Reduce the memory `Build Geometry` and `Calculate Lighting` need in the level editor and free more of it once they finish
- Fix level editor crashing or freezing when it runs out of memory; it now cancels `Build Geometry` or `Calculate Lighting` and explains why, or closes with an explanation when it cannot recover
- Fix level editor crashing in `Calculate Lighting` when a level needs more than 32767 lightmap surfaces; without `D3D11-only lightmaps`, faces past the limit are left without a lightmap and the editor warns
- Fix geomod craters creating new lightmap surfaces on every crater once a level holds more than 32767 of them
- Fix memory corruption when more than 1024 rooms are visible at once
- Fix geomod crater relighting converting lightmap texels beyond the relit surface, which could write past the end of the lightmap for a surface at the bottom of a lightmap page
- Fix a possible out-of-bounds read when drawing dynamic decals (Direct3D 11 renderer only)
- Fix some multiplayer characters' upper bodies staying bent toward where they were last aiming instead of straightening out
- Fix level editor crashing when more than 128 semi-transparent detail brushes in one room are in view
- Fix lightmaps picking up neighbouring lightmap texels along face edges when anti-aliasing is enabled (Direct3D 11 renderer only)
- Fix level editor crashing when drawing a room with more than 32768 vertices including its detail brushes; such a room is drawn only in `Render Everything` mode
- Fix possible level editor crash after deleting Alpine objects
- Fix level editor leaking memory for Alpine mesh objects each time a level is created or opened
- Fix shadows randomly appearing or disappearing in some level editor lightmap bakes
- Fix level editor lightmap bakes sometimes drawing a light or dark streak across a light's glow on smoothed surfaces
- Fix level editor `Calculate Lighting` leaving the level unlit when run after `Build Geometry`
- Fix dedicated server base rules being dropped on levels configured for a different game type
- Fix a level's `spawn_weapon` removing a weapon the base `spawn_loadout` lists
- Fix the `level` command keeping the game type and rules of a previous level vote
- Fix `map_rest` reverting a game type set with `sv_gametype`
- Fix `sv_loadconfig` applying stale vote rules, or another rotation entry's rules after the rotation changed
- Fix a level listed more than once in the rotation using its first entry's rules when restarted, voted, or reloaded
- Fix confirming the vote panel's pre-selected mutators layering them differently from the configured rules
- Fix the configured restart vote using the base game type for a level outside the rotation
- Fix RF2-style geomod craters occasionally deleting a piece of the crater wall, leaving a hole, or keeping a stray piece inside the crater
- Fix seeking in a demo skipping geomod craters, leaving players appearing inside solid geometry
- Fix the launcher failing with a `timeout` error when the game process is slow to start, and leaving that process running
- Improve validation of TGA textures in game and level editor
- Fix level editor crash when a texture is too large to load
- Fix 8-bit greyscale TGA textures with mipmap files sometimes loading with garbage pixels
- Show control characters in texture filenames as escape sequences in log warnings
- Fix new levels in the level editor defaulting to legacy `Cyclic_Timer` and mover behaviour
- Fix Salvage flag and Bagman bag failing to spawn when a level's item count is at the engine limit
- Fix crash reports leaving out memory regions and backtrace frames above 2 GB when the game or level editor runs with 4 GB of address space
- Fix the Rail Driver beam veering away from the shot's path after piercing a surface, toggleable with `cl_railbeamfix`
- Fix players keeping a phantom copy of an item created while they were loading the level
- Fix level editor viewports only showing texture coordinate changes immediately in `Render Everything` mode
- Fix undo and redo of texture changes in the level editor not updating the level geometry until it is rebuilt
- Fix level editor viewports not using all of a monitor larger than the primary one
- Fix rotating texture coordinates in the level editor `UV Unwrap` window skewing non-square textures, toggleable with `Preserve aspect ratio when rotating`
- Fix particle emitters in the level editor moving, expiring and spawning faster than in game
- Fix the `Material` filter in the level editor texture browser not working properly
- Fix a very long `Name` filter in the level editor texture browser corrupting the editor's memory
- Fix the level editor `UV Unwrap` window selecting vertices when a mouse button pressed outside its view is released over it
- Fix spectate control hints overlapping the team scores in Wipeout
- Fix long key names in spectate control hints running off the left edge of the screen
- Fix listen server hosts only seeing automated server messages in the console instead of in chat
- Fix music not starting while the music volume is muted or very low
- Fix box deselecting vertices in the level editor testing the vertices of moved or rotated brushes at the wrong positions
- Fix first person firing animation getting stuck for automatic weapons when fired on on a ladder
- Fix a listen server host's respawn countdown restarting, and their queued spawn being dropped, whenever another player died while spawn delays were enabled
- Fix a listen server host being respawned while still alive after another player died with spawn delays and forced respawns enabled
- Fix a listen server host getting no damage numbers or hit sounds when damaging other players
- Fix a listen server host's "spectating you" list never filling
- Fix chat commands from a listen server host being sent as chat instead of running
- Fix "You are on team" showing on every spawn of a listen server host in team modes
- Fix a spectating listen server host not seeing the spectated player's ammo, weapon fire animations, damage numbers, awards or critical hit flashes
- Fix bot clients losing the `personality_overrides` and `skill_overrides` of their bot profile (such as `taunt_on_kill_chance`) when the server sent their skill preset
- Fix bots in objective game types sometimes walking an unrelated route to its end before heading for the flag, bag or control point
- Fix waypoint autogeneration placing waypoints on mover brushes set to `No Player Collide`, which players pass through
- Fix level editor sometimes crashing when moving vertices after using `Weld` in vertex mode
- Fix some level editor buttons in Face and Vertex modes not working when the mode was entered with a keyboard shortcut
- Fix players freezing in place in multiplayer for a moment after bumping into another player or mesh
- Fix possible dedicated server crash when auto-downloading missing vote-allowed levels with `add_installed_to_allowed_levels` enabled
- Improve handling of repeated join requests from connected players
- Fix items swapped to or from stock powerups by `item_replacements`, or renamed in the level editor, giving the wrong powerup or refusing pickup
- Fix items swapped in by `item_replacements` keeping the original item's respawn time, per-item server settings and bot handling
- Fix `Corona` objects in a moving group staying behind instead of moving with the mover
- Fix exploding grenades setting off their thrower's remote charges on clients in multiplayer
- Fix game and level editor crashing when a decal lies on a face with many vertices
- Fix decals on faces with many vertices showing only partly (Direct3D 11 renderer only)
- Fix a listen server host's first spawn on each level ignoring the server's spawn rules
- Fix random crashes when AI follows a waypoint list that refers to a missing node, such as on `L5S2`
- Fix the game freezing in multiplayer when its UDP port is already in use
- Fix dedicated server configs accepting out-of-range or non-finite time values
- Fix clients of a King of the Hill listen server missing the final hill states when a round ends
- Fix an open crash report dialog keeping the crashed game's network ports and files in use
- Fix the game sometimes hanging on exit with anti-aliasing enabled (Direct3D 9 renderer only)
- Fix screenshots taken in the menus being named after the last level played
- Fix `disconnect` console command not fully leaving the game
- Fix `info` console command showing the last server's game type outside multiplayer
- Fix the scoreboard showing the last joined server's name during demo playback
- Fix the Mars menu background being stretched on widescreen displays, and support custom `mars_background.tga` images of any size
- Fix listen server host sometimes starting a team game with the other team's arm and player model colors
- Fix fall damage feedback playing on servers with fall damage disabled, toggleable with `cl_hidenofalldamage`

[@is-this-c](https://github.com/is-this-c)
- Let `Caps Lock` capitalize
  - Ignored while `Caps Lock` is bound to a control, unless `Bound Caps Lock capitalizes` is enabled
- Fix floating damage numbers not swaying in the wind

[@nickalreadyinuse](https://github.com/nickalreadyinuse)
- Cap FPS-dependent launch velocity when head jumping
- Fix riot stick alt fire zap rate depending on the server frame rate and client send rate in multiplayer
- Fix landing sound spam on ramps and jump pads at high FPS
- Fix reload animation playing in third person for other players when client tries to reload with a full clip/magazine
- Fix lighting for pistol silencer and remote charge detonator
- Fix third-person crouch animations on remote players flickering and snapping
- Fix the multiplayer camera sitting above the eyes other players see on Parker and Ultor guard characters, which made other players look shorter than you
- Fix level editor viewports flashing white or leaving black areas when resized under Wine/Proton
- Fix occasional crash on startup with the Direct3D 11 renderer in MinGW builds

[@GooberRF](https://github.com/GooberRF) & [@nickalreadyinuse](https://github.com/nickalreadyinuse)
- Fix severe frame rate drops when looking over heavily geomodded areas

### Imported libraries
- [Bullet Physics 3.25](https://github.com/bulletphysics/bullet3) by Erwin Coumans
- [bc7enc_rdo](https://github.com/richgel999/bc7enc_rdo) by Richard Geldreich, Jr.
- [LunaSVG 3.5.0](https://github.com/sammycage/lunasvg) by Samuel Ugochukwu
- [PlutoVG 1.3.3](https://github.com/sammycage/plutovg) by Samuel Ugochukwu

Version 1.4.0 (Lupin): Released Aug-25-2026
--------------------------------
### Major features
[@GooberRF](https://github.com/GooberRF)
- Support Alpine Texture (ATX) declarative texture format in game and level editor
  - Fine tuned texture animation without being subject to VBM format limitations
  - Accessible to event system via handle for level-driven behaviour scripting
- Support PNG and JPG texture formats in game and level editor
- Add new multiplayer game types:
  - Bagman (`BAG`)
  - Team Bagman (`TBAG`)
  - Pit (`PIT`)
  - Wipeout (`WO`)
  - Gun Game (`GG`)
  - Salvage (`SAL`)
- Add sprays with bindable `Spray` control
  - `cl_sprays` console command to toggle local display and dedicated server `[sprays]` config section
  - `spray` console command to select spray, and in-game spray picker in advanced options
- Add server-configured mutators:
  - Instagib
  - One Weapon
  - Arena
  - Vampire
  - Critical Hits
  - Super Drain
  - Armored
  - Super Rail
  - Big Craters
  - Flaming Enemies
  - Gibbing
  - Jetpacks
  - Humans vs. Bots
  - Delayed Supers
  - Weird Gun Game
  - Low Gravity
  - Skiing
  - Dodging
  - Pogo
  - Score Limit Override
  - Ideal Player Count Override
- Rework multiplayer voting to use a GUI-based system instead of chat commands
  - Servers describe their votable levels, game types, and mutator options to clients
  - `Level` and `Match` can now select a game type and any number of mutators (with their options) for the voted level
  - Add a vote panel for calling any vote the server allows, opened during gameplay with the bindable `Call Vote Menu` control (`F4` by default)
  - The `Restart`, `Next`, `Random`, and `Previous` rotation votes share a single `Rotation` tab, with a `Preserve current gametype and mutators` option to carry the voted rules onto the next level
  - Add a `Saved` tab to name and store votes for later recall, persisted in `alpine_settings.ini`
  - The vote panel pre-selects the chosen level's game type and the server's currently active mutator set, with buttons to reset the game type and restore the `Base` or `Current` mutator set
  - Vote HUD notification now shows live tally, time remaining, and whether you have already voted
- Add FactionFiles-integrated multiplayer statistics tracking
  - Dedicated servers with a configured `fflink_gsk` report a gameplay event stream to FactionFiles
  - Clients joining a stats-enabled server obtain a stats session key from FactionFiles and deliver it to the server, attributing their stats to their linked FactionFiles account (or anonymously to their game installation when unlinked)
  - Players on legacy clients can join and play normally, and are tracked per-connection without cross-session identity
  - Auto-recorded demos upload to FactionFiles (`fflink_demo_upload`) and associate with the game record
  - `afstats_status` console command shows the local stats session state
  - `sv_afstats_trace` console command logs outgoing report batches (with session keys redacted) on dedicated servers
- Add multiplayer awards
  - Reported to FactionFiles as part of multiplayer statistics
  - `cl_awards` console command to toggle local display and audio

[@nickalreadyinuse](https://github.com/nickalreadyinuse)
- Add server-side demo recording and client-side playback
  - Dedicated servers record gameplay to `.afd` files in the `demos` folder, automatically per level via the `demo_auto_record` config option or manually with the `sv_record` toggle command
  - Chat is included in recordings by default; servers can exclude it with the `demo_chat_record` config option
  - Auto-recorded demos are discarded if no player was connected during the recording
  - On servers running match mode, demos are only auto-recorded for live matches
  - Play back demos with `demo_play`, and control playback with `demo_pause`, `demo_seek` (absolute, relative, or `mm:ss`), `demo_timescale` (0.05x-10x), and `demo_stop`; `demo_info` prints a demo file's metadata
  - During playback, all spectate controls are available: follow any player in first or third person, or use a free camera
  - Add in-game playback controls popup (opened with the `Use` key during playback) with pause and skip buttons and a clickable timeline scrubber
  - Add `demo_povcomp` command for ping compensation while following a player - delays other players to approximate what the followed player saw when they aimed
  - Add optional playback overlays: powerup respawn timers (`spectate_powerups`), player health/armor bars (`spectate_playerinfo`), and respawn point indicators (`spectate_spawns`)
  - Add in-game Demos menu (Extras -> Demos) for browsing demos and launching playback, with per-demo details including level, date, duration, server name, players, and final scoreboard
  - Demos can be organized into subfolders of the `demos` folder, browsable in the Demos menu and usable with `demo_play`/`demo_info` (e.g. `demo_play tourney\match1`)
  - Register `.afd` file association in Windows registry to allow double clicking on demos to play them

### Minor features, changes, and enhancements
[@GooberRF](https://github.com/GooberRF)
- Support DDS texture format in level editor
- Bump RFL version to 305
- Add `ATX_Set_Frame`, `ATX_Play`, `ATX_Pause`, `ATX_Set_Frame_Time` events
- Add vote-allowed levels to level autodownload list for dedicated servers
- Add `fflink_gsk` dedicated server config field and `sv_fflink_status` and `sv_fflink_resync` console commands for FactionFiles session key exchange
- Make clock clutter objects correctly display the current local real world time
- Add support for round-based game types
- Add dedicated server config fields `max_rounds`, `round_time`, `post_round_time`, and `intermission_time`
- Add dedicated server config fields `sal_cap_limit`, `sal_flag_spawn_delay`, `sal_flag_capture_respawn_delay`, and `sal_flag_return_time` for the Salvage game type
- Add support for server-sent HUD notification messages
- Add support for server-initiated HUD countdowns
- Add support for server-initiated custom sound playback
- Show a help notification for the game type when spawning into a new one, toggleable via the `Gametype Help` option
- Add per-type object count next to each entry in the `Show In List` filter in the editor's Select Objects and Show/Hide Objects windows
- Add `Sort` options (by name or by UID, with an optional `Group by type` toggle) to the editor's Select Objects and Show/Hide Objects windows
- Add `camera4` console command for static camera in single player
- Add `camera5` console command for tripod (follow player) camera in single player
- Add `jetpack` console command to toggle a jetpack in single player
- Add `skifree` console command to toggle skiing and dodging in single player
- Add `pogo` console command to toggle pogo in single player
- Remove the redundant per-packet `select()` before each `net_send` and in the packet receive pump, reducing dedicated server network syscall overhead (and wineserver round trips on Linux)
- Raise the UDP socket `SO_RCVBUF` from 32 KB to 256 KB to reduce reliable-packet retransmit cascades on busy dedicated servers
- Batch win32 console writes and throttle console input line reprints to reduce dedicated server console API overhead
- Use `Sleep` instead of a waitable timer in `wait_for` when running under Wine to reduce dedicated server CPU load
- Automatically enable the win32 console for dedicated servers running under Wine
- Gather `af_obj_update` packet data once per frame instead of once per recipient and reuse packet buffers
- Add full_admin profile rcon access to `maxfps` and `sv_netfps` commands
- Require a fresh `Alt` press to kill an unresponsive process
- Add mini scoreboard HUD element to FFA game types
- Add `ui_minisb_dm` console command to toggle whether mini scoreboard is displayed in DM mode
- Retain Glacier-specific chunks when RFLs are loaded and re-saved in the level editor
- Add `Attach Spectate Camera` control to toggle spectate between following a player and a detached free camera
- Add `Change Spectate View` control to switch first/third person while following a player, or free look/static camera while detached
- Add a middle mouse toggled orbit camera to third person spectate
- Add stepped zoom to free look spectate
- Add the ability to drop reusable static cameras in free look spectate, then cycle level-placed and player-dropped cameras in static camera view
- Add numpad quick-binds to jump directly to bound players or cameras while spectating, with dropped cameras and binds persisted per level
- Add `spectate_cameras` console command to toggle showing camera meshes at static camera locations while free look spectating
- Deprecated and removed legacy GunGame dedicated server config items now that `GG` is an actual gametype
- Deprecated and removed legacy critical hits dedicated server config items now that it is a mutator
- Deprecated and removed the `rules_presets` dedicated server config item and its `rules_preset_aliases` table
- Default inactivity tracking for players in dedicated servers to `true`, but kicking inactive players to `false`
- Add `-debug` command line switch to enable additional debug logging
- Add automatic team balance option which handles unbalanced teams mid-game and stops players from switching teams if it would unbalance them
- Rate limit spawn-denied notifications (Alpine restriction, anti-cheat, match in progress, respawn delay) to one message per 5 seconds per player so repeated spawn attempts no longer flood chat
- Truncate over-long names from dedicated server config files when they are quoted in console warnings
- Remove `vote gametype`, game type selection is now part of `vote level`
- No longer allow a player to call a vote to kick themselves
- Change default inactive time before a player is set as idle to 60 seconds (from 30 seconds)
- Stop labeling players as inactive if they are unable to spawn due to a server or gameplay rule
- `vote extend` can now select how long to extend the round by, from 1 to 60 minutes (defaults to 5)
- Kill messages, the game feed, and dedicated server console kill lines now name the weapon that actually dealt the killing blow
- Kill messages, the game feed, and dedicated server console kill lines now credit assists
- Add an `Asst` column to the scoreboard showing each player's assist count
- Add `ui_assist_names` console command to toggle listing the players who assisted in kill messages
- Add `ui_assist_highlight` console command to toggle highlighting of kill messages for kills you assisted
- Add a `Session overrides` section to the dedicated server config display, listing the game type and mutators currently in force when a vote has changed them
- Show a label on the HUD indicating the name of the selected weapon if it has no first person mesh
- Tweak weapon values for some SP-intended weapon classes that are used in Weird Gun Game
- Add dedicated server config field `add_installed_to_allowed_levels` to allow voting for every installed level whose filename matches a game type prefix, including levels installed while the server is running
- Support a reduced set of `vote` chat commands for pre-1.4 clients, which cannot use the vote panel
- Add a dedicated third person weapon mesh for the jeep gun in Gun Game
- Do not allow `vote kick` targeting bots
- Add dedicated server config field `spawn_loadout_blue` to give the blue team its own spawn loadout, with `spawn_loadout` applying to every player when it is not specified
- Indicate in the dedicated server config printout whether the spawn loadout is granted by the loadout or by the stock spawn weapons, and list the red and blue team loadouts separately when both are configured
- Add Alpine Faction 1.4.0 clients to the `sv_restrict_status` common test cases
- Respect DNS TTL for the multiplayer tracker hostname
- Load mesh files from subdirectories of `user_maps\meshes` and `red\meshes` in the level editor
- Add Weather Regions for rain and snow environmental particle effects
- Add `Weather_Region_State` event
- Add `r_weather` console command to toggle rendering of weather effects
- Rework multiplayer accuracy statistics with one shared definition feeding the scoreboard and FactionFiles stats reporting
- Support af://demo/ID on the af protocol to play demos from FactionFiles
- Add an `Autoplay AF Demos` launcher option to skip the confirmation prompt and play `af://demo` links immediately
- Set client netfps to 40, server default netfps to 40 (configurable)
- Make color pickers in the level editor open at the current color instead of black
- A voted level now derives its rules from the server's base rules plus the voted mutator set, rather than inheriting the rules of whichever rotation slot happens to name that level
- `sv_gametype` against a level in the rotation now rebuilds the rules from the base rules for the new game type instead of retargeting the old game type's rules in place

[@is-this-c](https://github.com/is-this-c)
- Rewrite `VArray` to fix crashes due to MinGW
- Add `Anti-aliasing` option to `ADVANCED` options panel
- Add `r_antialiasing_mode` console command to set anti-aliasing mode at run-time
- Rename `antialiasing` console command to `r_antialiasing`
- Allow players to join between levels
- Add `mp_join_flash` console command to flash your window upon player joins, if your window is out of focus
- Rename `mp_notifyonjoin` console command to `mp_join_beep`
- Server browser
  - Disable `Refresh Selected`, only if `Refresh Selected` was pressed
  - Never disable `Add Server`
- Add `NOT IN ROUND`, `IDLE`, and `SPECTATOR` to the spectate UI
- Remote server config UI
  - Add `Net FPS` and `Target FPS`
  - Add detection of manually loaded levels
  - Highlight an active level in a server's rotation via background color instead of text color

[@AL2009man](https://github.com/AL2009man)
- Add support for binding controls to additional mouse buttons and `Alt` keys

[@nickalreadyinuse](https://github.com/nickalreadyinuse)
- Improve netfps consistency by making the effective object update send rate match the target netfps on both servers and clients, instead of falling short by a frame rate dependent amount
- Skip server object update records that carry no new movement keyframe, so `sv_netfps` values above the client send rate no longer degrade interpolation smoothness with duplicate keyframes
- Reduce latency on continuous fire weapons by sending an object update immediately when one starts or stops firing instead of waiting for the next scheduled send
- Add `spectate_povcomp` command for ping compensation while following a player in spectate mode - delays other players to approximate what the followed player saw when they aimed

### Bug fixes
[@GooberRF](https://github.com/GooberRF)
- Fix team balance not properly randomizing the distribution order of equal-scoring human players
- Fix incorrect clickable area size for launcher FFLink button
- Fix "allow clientside mods from legacy directories" option not applying correctly for DDS files
- Fix `AF_Teleport_Player` event clientside smoothly interpolating the teleported entity position
- Fix ability to configure invalid values for `individual_kill_limit` in ADS configs
- Fix dedicated server crash when a non-player entity dies while `spawn_delay` is enabled
- Fix future game types not being correctly handled by joining clients
- Fix `Join Server` crash if `favlist.adr` entries have newer game types
- Fix client crash when a bot targets a player whose name contains `$`
- Fix crash when a collision query targets an object whose mesh failed to load
- Fix skybox rendering issues with Direct3D 11 renderer on community level `ctf-stronghold.rfl`
- Fix animated (`atx`) textures sometimes failing to display after a level change
- Fix out-of-bounds read when playing a 2D or 3D sound with an id past the last loaded sound
- Fix dedicated server crash caused by player names or vote text containing printf-style format specifiers
- Fix the player name loaded from `alpine_settings.ini` not being sanitized
- Fix out-of-bounds texture and vertex reads when the Direct3D 11 renderer draws malformed meshes
- Fix crash in the Direct3D 11 renderer when drawing a character whose animation morph data is not yet loaded
- Fix heap overflows when loading malformed `v3m`/`v3c`/`v3d` meshes in the game and level editor
- Fix out-of-bounds writes when loading or opening a level whose weather regions, coronas, or meshes reference an over-long bitmap, mesh, or (in the level editor) animation name
- Fix the game and level editor hanging or exhausting memory when a level file declares an oversized Alpine object chunk
- Fix out-of-bounds write when loading an `emitters.tbl` that defines more than 64 particle emitter types
- Fix path traversal and out-of-bounds reads when extracting archives
- Fix crash when loading a packfile that declares an invalid number of files
- Fix uninitialized texture data being uploaded to the GPU when loading a truncated `dds` file
- Fix unbounded client memory growth from streamed remote server config messages
- Fix unbounded server memory growth from repeated `/save` commands using unique names
- Fix missing size limit when autodownloading maps from FactionFiles
- Fix `sv_loadconfig` being available to rcon profiles without full admin privileges
- Fix rcon password authentication allowing unlimited rapid guess (brute force) attempts
- Fix clients being able to join dedicated servers in bot mode without a matching `bot_shared_secret`, and reject bot joins entirely when the server has no secret configured
- Fix unvalidated URL scheme handling when parsing FactionFiles download URLs
- Fix demo upload tickets from FactionFiles not being validated before they are used in a request header
- Fix arbitrary file overwrite via path traversal in the waypoint (`awp`) autodownloader
- Fix a server-supplied level name containing path components escaping the waypoint, saved server info, and demo directories
- Fix out-of-bounds reads/writes and crashes when a server sends object update, reload, entity create, or weapon fire packets with out-of-range weapon or ammo indices, a malformed record count, or an entity not owned by a player
- Fix server crash when a player disconnects while being spectated by another player
- Fix out-of-bounds reads in multiplayer packet handlers when a packet declares a size larger than the data actually received
- Fix client crash when loading a malformed `dds` texture that declares oversized dimensions
- Fix crash when loading an excessively large `png`, `jpg`, or `atx` texture
- Fix out-of-bounds read when a packfile contains a malformed entry name
- Fix crash from an oversized allocation when a packfile entry declares an implausibly large size
- Fix out-of-bounds stack write in the level editor when a mesh or texture subdirectory path is too long
- Fix the level editor packing textures from outside the textures directory when a level or mesh file references a texture by path
- Fix camera angle snapping when switching between free look and third person camera modes
- Fix crash on exit from a null pointer dereference when a bitmap is released after the bitmap system has been shut down
- Fix the game failing to start when a value in `alpine_settings.ini` is malformed
- Fix dedicated server crash when the path to a server config file cannot be resolved
- Fix a server crash that could be triggered by a zero-length UDP packet in the packet receive pump
- Fix overlapping decals rendering with the oldest on top instead of the newest
- Fix crash on MinGW builds when launching a dedicated server
- Fix server version checks comparing each version field independently, which would have rejected a future major version
- Fix out-of-bounds read when applying level rules if the rotation shrank while a level was running
- Fix the remote server config display sometimes being treated as complete before all of its content had arrived
- Fix disjointed reload deny sounds when the server refreshes the displayed ammo count for a weapon without a clip
- Fix autodownloaded packfiles failing to load when the archive stores them under a directory path
- Fix rcon feedback for the `info` command being cut off when the output exceeded a single packet
- Fix damage to riot shields not being replicated to clients in multiplayer
- Fix riot shield third person models being left behind when their holder disconnects
- Fix the riot shield third person model floating in front of the camera when first person spectating its holder
- Fix riot shields not being able to be picked up again after breaking while weapon stay was enabled
- Fix servers relaying weapon shots twice, which made shots spawn duplicate projectiles, muzzle flashes, fire sounds, and shell casings in third person
- Fix first person spectate sometimes showing a silencer on the pistol
- Fix `$Fall Damage Slam Multiplier` `af_game.tbl` option not working in single player
- Fix `r_picmip` reducing the resolution of glass and grating textures
- Fix flags and other backpack attachments facing the wrong way on the `Eos` multiplayer character
- Fix granting a weapon with no ammo type, such as the riot shield, corrupting the holder's secondary weapon slot, which showed an unselectable empty Remote Charge in the weapon select menu
- Fix game type default rules, including the spawn loadout and spawn weapon, not being applied to dedicated servers configured for the `DM`, `CTF`, or `TDM` game types
- Fix `spawn_weapon` not replacing the game type's default weapon in the spawn loadout, which granted both
- Fix `ammo` in a `spawn_loadout` entry being ignored when the weapon was already in the loadout from game type defaults or a broader rules scope
- Fix `include = false` in a `spawn_loadout` entry still granting the weapon on the server while never sending it to clients
- Fix an unrecognized `weapon_name` in a `spawn_loadout` entry being silently ignored, which could leave players spawning with no weapons
- Fix clients keeping weapons the server did not grant when a spawn loadout replaces the stock spawn weapons, which left unusable weapons in the weapon select menu
- Fix `infinite_reloads` not filling reserve ammo on weapon pickup
- Fix `MultiplayerTracker` values longer than 63 characters overflowing an internal game buffer
- Fix team kills awarding a point to the killer in team game types
- Fix level editor crash on startup when many custom texture subdirectories exist under `user_maps\textures`
- Fix level editor saving a collision mode on animated (`.vfx`) meshes, which do not support collision
- Fix the game feed rendering on top of the scoreboard
- Fix textures referenced by custom `.vfx` mesh files not being included when the level editor packs a VPP
- Fix chat and console showing only a bare player name when a player leaves after timing out waiting for game state
- Fix an over-long console line overflowing the fixed-size console output buffer
- Fix level editor crash when a custom mesh or texture subdirectory cannot be registered because the editor's internal path table is full
- Fix plankton bunching into a small drifting cluster instead of distributing around the camera in some liquids
- Fix links targeting Alpine objects breaking when a group containing them is imported in the level editor
- Fix several multiplayer accuracy calculation issues
- Fix `Active Distance` on level-placed particle emitters being ignored when hosting a listen server
- Fix particle emitters created from `emitters.tbl` templates inheriting uninitialized UID and `Active Distance` values that could make their particles silently fail to spawn in rare cases
- Fix spacebar (when bound to `Jump`) moving freelook camera upward when typing in chat
- Fix crash risk when leaving a match or changing levels by keeping animation skeletons loaded while animation instances are still playing them, instead of unloading as soon as no character references them
- Fix dedicated servers not loading `alpinefaction.vpp`, which prevented `af_level_quirks.tbl` from loading and left known run maps unrecognized
- Fix potential crash when an Alpine options `.tbl` file contains an unrecognized option name
- Fix crash when a non-player entity spawns while any weapon in `weapons.tbl` has a clip size of exactly 2
- Fix a buffer overflow when opening a file whose name has an over-long extension
- Fix the game failing to launch from an `rf://` link that specifies an out-of-range port
- Fix location ping requests that carry invalid coordinates, or that are sent at an extremely high rate, being relayed to other players

[@is-this-c](https://github.com/is-this-c)
- Clear cached server config output after a shuffle of a server's rotation
- For `Refresh Selected`, re-enable `Get Servers` etc. immediately upon response instead of waiting for timeout
- Disable weapon cycle selection, if `Mouse 3` is pressed
- For `Run` games, rename `Score` column to `Deaths`, and compare `Loads` in `std::ranges::sort`
- Report file sizes in the launcher as MB and KB (base 1000) to match their labels

[@AL2009man](https://github.com/AL2009man)
- Fix brief game freeze whenever an `Alt` key is pressed

[@jyh9521](https://github.com/jyh9521)
- Fix crash on join for builds compiled on Windows systems using a Japanese, Chinese, or Korean locale
- Fix crash when an out-of-range TrueType font id is requested
- Fix TrueType fonts rendering the wrong glyphs when a character fails to load

Version 1.3.0 (Bakeapple): Released Apr-22-2026
--------------------------------
### Major features
[@GooberRF](https://github.com/GooberRF)
- Advanced multiplayer bots system
  - Headless bot clients with server control
  - Bot profile customization
  - Integrated waypoint grid editor with autogeneration support for custom maps
  - AWPs (waypoint grid files) for all default maps included
  - FactionFiles autodownloader API support for AWPs
- Promote Direct3D 11 renderer to recommended and add several notable improvements
  - Add GPU accelerated realtime per-pixel lighting for meshes
  - Add full mesh shadows for entities, corpses, and items
  - Support `Alpha` field in `Decal` objects placed in version >= 304 levels
  - Support movers, meshes, and mesh pixel lighting in skyboxes
  - Support gas regions
- Expand destruction capabilities available to developers
  - `Brush-based geomod` switch added to level properties; if true, use level hardness for geoable brushes (RF2-style)
  - Geo regions allow traditional world-based geomod to be used even when brush-based switch is true
  - `Is Geoable` flag added to brush properties
  - Support for rock, wood, cement, metal, and ice breakable detail brushes
  - Add dynamic debris generation from breakable detail brushes
  - `No Debris` flag added to brush properties for breakable detail brushes
- Add new object types
  - `Mesh` for configuring custom static, skeletal, or animated meshes in levels
  - `Corona` for configuring custom glare effects in levels
  - `Note` for leaving important information in levels (editor only)

### Minor features, changes, and enhancements
[@GooberRF](https://github.com/GooberRF)
- Standardize user agent string format across all use cases
- Bump RFL version to 304
- Improve output of object create failure log message
- Add `Players in linked triggers` application setting for `AF_Heal` events
- Add speedometer to HUD, bind to `ui_show_speed` console command
- Make dedicated servers attempt to autodownload missing maps in their rotation from FactionFiles before launching
- Add `-nodl` command line argument to make dedicated servers not attempt to autodownload missing maps
- Add `sv_loadpackfiles` console command to load packfiles newly added to `user_maps` after server was launched
- Allow `GibEnemy` achievement to be awarded regardless of whether gore level allows the entity to actually gib
- Support rcon profiles for dedicated servers
- Support `info` command execution via rcon to display server information
- Add `sv_checkmaps` console command to check all maps in server rotation against autodownloader database
- Use unique user agents for clients vs. dedicated servers when communicating with FactionFiles autodownloader API
- Add `dbg_togglerendering` and `dbg_togglesound` commands, persist in `alpine_settings.ini`
- Add `BackgroundMouse` to `alpine_settings.ini` to control whether mouse is hooked when process is in the background
- Add `mp_character` console command to set multiplayer character by index
- Add `-script` command line argument to execute a startup script after the game launches
- Add support for `script` console command to execute a script on-demand
- Add `/coinflip` chat command
- Allow level hardness to be set to 0 in version >= 304 levels
- Add `sp_geochunkphysics` console command to toggle isolated geo chunks falling down in single player
- Add `geo_chunk_physics` rule to ADS config to toggle isolated geo chunks falling down in multiplayer
- Raise limit on lights per level from 1100 to 8192
- Raise level editor limit on lights projecting on a single face from 64 to 1024
- Raise level editor geo_cache limits: face list 16384 to 65536, batch count 512 to 1024, memory pool 8 MB to 32 MB
- Raise level editor detail rooms limit from 256 to 8192
- Add `-smoothlights` level editor command line argument to use experimental lightmap baking method
- Add level editor support for custom texture subdirectories under `user_maps\textures`
- Add level editor `Mirror` tool for brushes in brush mode and for brushes and objects in group mode
- Add level editor `Delete`, `Delete Ext.`, `Split`, and `Flip Normal` tools for faces in face mode
- Add level editor `Delete` and `Bridge` tools for vertices in vertex mode
- Add `Mesh_Animate`, `Mesh_Set_Texture`, and `Mesh_Set_Collision` events
- Add `Reload Meshes` and `Reload Textures` options to level editor `Tools` menu, to scan for new assets in `\user_maps\`
- Add `To Mesh` tool for converting brushes to `.v3m` static meshes directly in the level editor
- Improve level editor packfile creation process to include meshes and animations from `Mesh` objects and `Switch_Model`, `Play_Animation`, and `Mesh_Animate` events
- Add new and revised `Select Objects` and `Hide Objects` windows in level editor
- Add `r_shadowquality [0-5]`, `r_shadowdistance [0-5]`, `r_shadowitems`, `r_shadowcorpses`, `r_shadowupdateinterval [1-30]`, and `dbg_shadows` console commands
- Add `$Use Vertex Lighting` `mapname_info.tbl` option to restore legacy vertex lighting for meshes
- Alias `TAB` in level editor to toggle maximized viewport (stock hotkeys `F4`/`F5`)
- In TDM match mode, made self kills reduce team score by 1 (floor of 0)
- Add `-bot` command line argument to run a client in bot mode
- Add `disconnect` console command
- Suppress pointless warnings for file `tech_gren_attack.rfa` which is missing from but referenced by stock game files
- Add `force_rail_reload` dedicated server config option, to force reloading the rail before being able to switch weapons
- Add help strings to spectate UI in freelook spectate mode
- Add dedicated control for entering/exiting spectate mode
- Add `To Mesh Object` button when selecting clutter in level editor `Select Objects` window
- Add `r_dynamiclightndotl` console command to configure N-L blending for dynamic lights (Direct3D 11 renderer only)
- Update MP autodownloader to use new FactionFiles API, and revamp UI
- Add `autodl_blur_background` console command to toggle the behaviour of the autodownload background
- Add `cl_chat` and `spectate_cinematic_mode` console commands
- Add `D3D11 Renderer` and `D3D8/9 Renderer` scope options to `Scope_Gate` event
- Add `Hold Open` property to movers
- Update `af_game_info_ext` packet extension to include bot, human, browser, and client counts
- Display client types and counts when an AF v1.3 server is selected in the server list
- Add `r_pixellightoverbright` console command and `$Pixel Lighting Overbright` `mapname_info.tbl` option for setting pixel light overbright allowance range
- Make team balancing distribute bots evenly across teams and exclude spectators and browsers
- Exclude spectators and browsers from bot decommission player count calculations
- Exclude spectators and browsers when counting players for team selection for a newly joining player
- Consolidate mesh static lighting settings to `r_meshlighting [0-2]` console command
- Add `cl_ignore_tbl_vertex_lighting`, `cl_ignore_tbl_pixel_light_overbright`, and `cl_ignore_tbl_lightmap_clamping` console commands to override per-map settings from `mapname_info.tbl`
- Add `-awpgen` command line argument to generate an awp for a provided level filename
- Color kill notifications white if they involve a first person spectatee
- Add `clear_stale_movement_input` dedicated server config option
- Display bot counts in `Players` column in server list
- Make sorting on `Players` column in server list incorporate bot count
- Add server browser filters for `Alpine`, `Unmodded`, `Modded`, `Match Mode`
- Add `AF_Fullscreen_Image`, `AF_Fullscreen_Color`, `Unhide_Glare` events
- Exclude `Shotgun` from gaussian spread
- Exclude `Precision Rifle` and `Sniper Rifle` from first shot accuracy
- Add `Gas_Region_State`, `Modify_Gas_Region`, `Resize_Gas_Region` events
- Add `require_d3d11` to dedicated server config
- Add `$Stock Alpha Test` to `af_level_quirks.tbl` and use to restore stock alpha test only on known affected levels
- Serve detailed player and server info in `players_request` packet response (for online FF RFSB)
- Support 8-bit greyscale TGA textures (types 3 and 11) in editor and game
- Add experimental D3D11 performance settings `D3D11_LowFrameLatency`, `D3D11_AllowTearing`, and `D3D11_SkipGammaPass`

[@is-this-c](https://github.com/is-this-c)
- Use 64-bit integers for time deltas
- Replace `os_sleep` in `frametime_calculate` with `wait_for`
- Add version and uptime to a server's printed config
- Default gore level to 1
- Default gibbing, outlines, fullbright skins, and lightmap mode to disabled for servers

[@nickalreadyinuse](https://github.com/nickalreadyinuse)
- Sync animation state for crouched players in first person spectate view
- Sync rail scanner in first person spectate
- Implement damage screen flash in first person spectate mode
- Add `cl_damageflash_spectator` console command to toggle damage screen flash in first person spectate
- Add `ui_color_thermal` console command to set thermal scanner entity color (Direct3D 11 renderer only)
- Add hitsounds, kill sounds, and damage numbers to first person spectate
- Add missing weapon animations and muzzle flashes in first person spectate
- Add CTF flag icons to first person spectate
- Make jump control move freelook camera up
- Add `cl_legacy_bob` to restore legacy first person weapon running animation behavior
- Show powerup icons in spectator mode
- Improve presented damage calculations for stats and damage numbers
- Add `ui_gamefeed` toggle to separate game events (kills, flag steals, hill captures, etc) from the chat to a separate HUD element
- Add freelook/first person toggle bind in spectator mode
- Implement enemy and teammate footstep audio for weapons other than pistol
- Add delayed items server config option, enabling global and per-map delaying of specific item spawns at map start
- Implement player outlines (D3D11 only)
- Add `r_outlines`, `r_outlines_spectator`, `r_outlines_team_xray`, `r_outlines_color`, `r_outlines_color_enemy`, `r_outlines_color_team`, `r_outlines_color_team_b`, `r_outlines_color_team_r` for customizing outline behavior and colors
- Add `allow_outlines` and `allow_outlines_xray` dedicated server configuration options to permit or deny outline usage by clients.
- Implement shader-based gamma control for D3D11 renderer

[@AL2009man](https://github.com/AL2009man)
- Add `ms_scale` toggle to use various mouse sensitivity scaling options between Classic (original scaling), Raw and Modern (id Tech/Source).

[@natarii](https://github.com/natarii)
- Implement FFLink client functionality in launcher

### Bug fixes
[@GooberRF](https://github.com/GooberRF)
- Fix pings of zero after 24 days of uptime
- Fix `AF_Heal` event forwarding received messages
- Fix rare crash when shooting at alpha-masked surfaces in Direct3D 11 renderer
- Fix overflow fix for `emitters.tbl` entries not being correctly applied
- Fix some string errors when compiled using mingw
- Fix rare crash when loading skeletons
- Fix level editor geometry rebuild sometimes reusing stale data from previous builds
- Fix level editor lightmap seam at portal boundaries where split faces meet (subject to `-smoothlights` switch)
- Fix level editor per-room ambient lights creating hard color transitions (subject to `-smoothlights` switch)
- Fix level editor packfile creation to skip missing files gracefully instead of erroring and creating 0KB packfiles
- Fix level editor packfile creation process to include textures from bolt emitters, liquid surfaces, `Display_Fullscreen_Image` events, `Swap_Textures` events, `Corona` objects, and geomod crater textures
- Fix rare level editor crash when transforming decal objects in a level with a large number of decals
- Fix level editor clip tool silently failing on certain brush orientations
- Fix P2T Fix not working properly on Direct3D 11 renderer
- Fix level editor crash when maximizing the bottom right viewport
- Fix bots not always spawning correctly when `ideal_player_count` is 32
- Fix possible crash in substring handling
- Fix rare crash when maintaining freelook spectate through a level change
- Fix `Set_Variable` event not correctly handling `bool2` for `Clone_Entity`, or `bool2` and `str2` for `AF_Teleport_Player`
- Fix triangulated and ngon faces on breakable detail brushes not breaking properly in version >= 304 levels
- Fix vertex lighting data not being properly built for debris static meshes
- Fix `Max FPS` menu button not immediately applying the new value when set
- Fix non-legacy translation movers maintaining velocity after stopping
- Fix crash in CTF when loading a level that has one flag but not both
- Fix crash in CTF when attempting to capture a flag in a level that has no other flags
- Fix mirror and security monitor screens not being fully self-illuminated (Direct3D 11 renderer only)
- Fix `levelm` not being able to be used unless in main menu
- Fix `disconnect` not disconnecting a listen server host
- Fix second use of `levelm` during a game session incorrectly loading the level in single player
- Fix `levelm` attempting to load invalid level files
- Fix `levelm` crashing the game when run from a dedicated server
- Fix rare crash when morphing custom skeletal meshes
- Fix coronas and sprites flickering as you approach (Direct3D 11 renderer only)
- Fix mesh backface and UV Unwrap dialog rendering breaking if a fullscreen D3D application is launched while level editor is running
- Fix MP players being able to poke their head through overhead geometry when uncrouching
- Fix backfaces not being culled for impact decals (Direct3D 11 renderer only)
- Fix impact decals behaving weirdly and disappearing when viewed from a distance (Direct3D 11 renderer only)
- Fix dedicated servers crashing when `Shake_Player` event is activated (e.g. community level `CTF-RFU3_SanFrancisco.rfl`)
- Fix collision not updating properly when objects are hidden and unhidden
- Fix clients disconnecting when a piercing weapon (e.g. rail gun) gibs multiple players in a single shot
- Fix players getting stuck climbing if unable to uncrouch when leaving a climbing region (subject to `sp_climbfix` console command in SP)
- Fix debris not being created when clutter is destroyed, if the clutter also played an explosion vclip
- Fix hard cutoff lines on fullbright gradient alpha textures (Direct3D 11 renderer only)
- Fix level editor autosave causing teleportation during edit operations
- Fix skybox rendering issues with Direct3D 11 renderer on community level `DM-Blunderscannon~~.rfl`
- Fix clutter death achievement progress and `AF_When_Dead` not working on all clutter death paths
- Fix level editor crash when manipulating decals in levels with > 127 decals
- Fix `r_picmip` not properly applying to all mesh textures

[@is-this-c](https://github.com/is-this-c)
- Fix parse of `flag_return_time` to be as a float instead of an integer
- Fix faulty cull in fpgun infrared scanners
- Fix stale weapon selection time stamps

[@nickalreadyinuse](https://github.com/nickalreadyinuse)
- Optimize network performance for `af_obj_update` packets and bot decommission logic
- Sync animation state for crouched players in first person spectate view
- Fix Alt+Enter crash in Direct3D 11 renderer
- Fix premature idle transition in first person weapon running animations

### Imported libraries
- [json](https://github.com/nlohmann/json) by Niels Lohmann
- [stb_image](https://github.com/nothings/stb) by Sean Barrett

Version 1.2.2 (Willow): Released Jan-04-2026
--------------------------------
### Minor features, changes, and enhancements
[@GooberRF](https://github.com/GooberRF)
- Add values to scope param for `Scope_Gate` event to test for team regardless of whether local player is spawned
- Add `When_Round_Ends` event
- Bump RFL version to 303
- Add dynamic light flashes for explosions from weapons and clutter/entity deaths (Direct3D 11 renderer only)
- Add `cl_explosionflashweapons` and `cl_explosionflashenv` commands
- Add `r_precache_rooms` command to toggle front-loaded precaching (Direct3D 11 renderer only)
- Add dynamic light glows from entities that are on fire (Direct3D 11 renderer only)
- Add `cl_burningentityglow` command
- Suppress main launcher window if user clicks `OK` to be redirected to download a new Alpine update
- Add `What's New` window on first launch of launcher after an update has been installed

### Bug fixes
[@GooberRF](https://github.com/GooberRF)
- Fix `Blue team` and `Red team` labels being swapped in `Scope_Gate` int1 field in level editor
- Fix crash when gibbing some corpses in single player
- Fix crash due to overflowing room cache buffer in Direct3D 11 renderer when loading very complex levels
- Fix label offset for FPS/Ping display when `bighud` is disabled
- Fix servers with game type ESC being incorrectly displayed on the server list as game type RUN

Version 1.2.1 (Willow): Released Dec-30-2025
--------------------------------
### Minor features, changes, and enhancements
[@GooberRF](https://github.com/GooberRF)
- Change default spawn delay for KOTH, DC, and ESC from 5, 2.5, 3 seconds respectively to 2 seconds
- Deprecate support for Direct3D 11 renderer on GPUs without D3D level 10_0 (or higher) support
- Improve FPS/ping HUD display
- Change prefix for `showfps` and `showping` console commands to `ui`
- Add `ui_fpsavg` command set FPS counter averaging window
- Add `ui_scale_damage_notify`, `ui_scale_player_label`, and `ui_scale_ping_label` commands
- Deprecate `cl_wh_bigtext` command
- Increase workspace area on UV Unwrap dialog in level editor
- Deprecate `cl_wh_objoverdraw` command, split functionality into `cl_wh_flagoverdraw` and `cl_wh_cpoverdraw`
- Deprecate legacy `-dedicated` dedicated server functionality, add informational error message when used
- Add `ui_scoreboard_split_spectators`, `ui_scoreboard_split_bots`, `ui_scoreboard_split_browsers`, `ui_scoreboard_split_idle` to control scoreboard division categories
- Add `ui_scoreboard_simplesplit` to control behaviour of scoreboard divisions for desired categories
- Add `ui_color_reticle` and `ui_color_reticle_locked` commands to set reticle color overrides
- Add `ui_colorize_custom_reticles` command to toggle colorization of custom reticles
- Add `ui_scale_reticle` command and apply standardized UI element scaling method
- Add compatibility table (lightmap clamp floor) for `Dm-NukeTown2050.rfl`
- Add `cl_hitsounds_min_interval` command to configure minimum delay between hit sounds
- Add `af_server_req` packet type
- Support gibbing from explosive damage in multiplayer
- Add `gibbing` dedicated server config section to allow server host to configure gibbing behaviour
- Add `Ctrl + K` hotkey in level editor to create links in the opposite direction from the standard `K` hotkey
- Add `cl_gibchunks`, `cl_gibvelocityscale`, and `cl_giblifetimems` commands to customize gibbing behaviour

[@is-this-c](https://github.com/is-this-c)
- Add tied-score sorting to the scoreboard, so browsers are below bots, and bots below human players
- Improve text layout in remote server config UI
- Support `PgUp`, `PgDown`, `End`, and `Home` in remote server config UI
- Improve bot decommissioning
- Re-enter freelook spectate mode after level transition
- Fix freelook spectate mode's yaw after level load

### Bug fixes
[@GooberRF](https://github.com/GooberRF)
- Fix `af_send_packet` errors in dedicated server console when players enter or exit freecam spectate
- Fix each instance of a mesh in a level sharing the same static lighting data in Direct3D 11 renderer
- Fix Direct3D 11 renderer enforcing a minimum of 8 dynamic lights per scene, new limit is 32
- Fix some character meshes derendering when 2 or more rotating movers are active and `Legacy movers` is false
- Fix dynamic lights not illuminating meshes in Direct3D 11 renderer when 2 or more rotating movers are active and `Legacy movers` is false
- Fix ESC mode capture progress not being reset when a control point becomes locked
- Fix Direct3D 11 renderer not always properly applying dynamic lights to static meshes
- Fix players spawning at the wrong control point in ESC when the center point is neutral
- Fix rare crash when shooting at alpha-masked surfaces (fixes crash in community level `dm-oranmentsb2.rfl`)
- Fix skybox rotation not being rendered by Direct3D 11 renderer
- Fix third person weapon models being rendered fullbright by Direct3D 11 renderer
- Fix `r_fullbright` not extending in Direct3D 11 renderer to third person weapon models held by players
- Fix Rocket Launcher infrared scanner being drawn semi-transparent in Direct3D 11 renderer
- Fix vehicles not rendering in Rocket Launcher infrared scanner in Direct3D 11 renderer
- Fix faces with "Full Bright" flag having randomly generated lightmaps applied after the first geo
- Fix dynamic lights being far dimmer than expected in Direct3D 11 renderer
- Fix players having to wait 1 second before being able to queue a spawn in a server with spawn delay enabled
- Fix hit sounds sometimes being very loud due to multiple playing simultaneously
- Fix `Spawning...` text appearing on screen in freelook spectate mode after queuing a spawn in a server with spawn delay enabled
- Fix RFSB 5.1.6 clients being falsely detected as legacy clients
- Fix gibbing being triggered from explosive damage far more rarely than intended

[@is-this-c](https://github.com/is-this-c)
- Fix Alpine Faction Launcher's querying of MSAA levels in Direct3D 11
- Use packet queues for remote server config transfers, in order to prevent network timeouts
- Fix key up events for Num Pad `PgUp`, `PgDown`, `End`, and `Home`

Version 1.2.0 (Willow): Released Dec-06-2025
--------------------------------
### Major features
[@GooberRF](https://github.com/GooberRF)
- Implement TOML-based `ADS` configuration for dedicated servers
    - Per-level rules configuration for server hosts
    - On-demand loading of changed settings without server needing restart
    - Support changing server game type on-demand or per-level
- Add `King of the Hill` (KOTH) multiplayer game type
- Add `Damage Control` (DC) multiplayer game type
- Add `Revolt` (REV) multiplayer game type
- Add `Run` (RUN) multiplayer game type
- Add `Escalation` (ESC) multiplayer game type

### Minor features, changes, and enhancements
[@GooberRF](https://github.com/GooberRF)
- Raise maximum confgurable pixels/m apply map texture setting in level editor to 8192
- Default level fog color to flat black (0, 0, 0) instead of stock game default (40, 40, 40)
- Update Level Properties window strings to be more descriptive
- Add `cl_wh_altdmgindicators` command to toggle cumulative world HUD damage indicators
- Add `ui_realarmor` command to toggle real armor display on HUD (1:1 with health instead of the 2:1 default)
- Add `-afs FILENAME` command line argument to specify a settings file when launching
- Add `Suppress autoswitch` control bind (if held while picking up a weapon, autoswitch is suppressed)
- Add `Flag Captures While Stolen` dedicated server config option
- Add damage reduction handicap feature
- Add `mp_handicap` command to configure your damage reduction handicap (0 - 99%)
- Add `cl_autoswitchfirewait` command to suppress autoswitch during and immediately after weapon fire
- Maintain third person camera view between level loads after `camera3` command entered
- Add `cl_autoswitchempty` command to always autoswitch empty weapons even if autoswitch is turned off
- Bump RFL version to 302
- Add support for custom AlpineLevelProperties chunk in rfl files
- Add `legacy_cyclic_timers` setting to level properties window in level editor
- Add "ignore nonvoters" option to dedicated server vote configs
- Reformatted output of `info` command to contain more useful info
- Deprecate `sv_connectedclients` command as all info is now in the output of `info`
- Updated new player joining message printed to ADS server console to include socket, client info, and max RFL version
- Support weapon stay exemption functionality for any weapons, including stock fusion behaviour and weapons from TC mods
- Deprecate `$Max FOV` dedicated server setting
- Support GunGame configuration using weapon names (from `weapons.tbl`) rather than weapon indices
- Add support for custom weapon loadouts in dedicated servers
- Add support for spawn delays in dedicated servers
- Identify Alpine Faction and Dash Faction players in server console on join and when `info` command is run
- Log player join request rejection reason to server console on attempted join
- Log accepted and rejected `rcon` commands to server console
- Log accepted and rejected `rcon_request` commands to server console
- Log all chat messages to server console
- Add support for control points as game type objectives
- Report custom gamemodes to legacy clients as TDM for compatibility
- Add `Control_Point_Handler` event
- Add `cl_outlineheightscale` command to scale height of control point outlines
- Add `cl_outlinesegments` command to set segment count for control point outline rings
- Add game type selection for `Gametype_Gate` event for KOTH, DC, REV, RUN, ESC
- Print vote initiation alerts to dedicated server console
- Add `reject_incompatible_clients` ADS setting
- Add `r_colorblind` command for configuring colorblind mode rendering filter (Direct3D 11 renderer only)
- Add `r_picmip` command to configure texture resolution divisor (Direct3D 11 renderer only)
- Identify known server browser clients in server console on join and when `info` command is run
- Log a warning to console when trying to load a mesh file that doesn't exist
- Add `-min` command line argument to launch ADS servers with minimal console logging
- Add `-log` command line argument to log full console output from ADS servers
- Add `cl_columnsegments` command to set segment count for control point light columns
- Add `cl_columnheightscale` command to scale height of control point light columns
- Support `levelm` and `Play (Multi)` in RED launching KOTH maps with KOTH gamemode
- Set default gamemode settings when starting a listen server
- Add `sp_exposuredamage` command to control exposure damage when outside without armor
- Add `sv_gametype` command to override server configured game type
- Update `info` command output to include current game type
- Add game type to `Level initializing` console message on level load
- Communicate changed server settings to supported clients
- Support game type switching on client without having to rejoin
- Kick legacy clients on game type switch and notify them they can rejoin
- Add `vote gametype` chat command
- Support mappers associating MP respawn points with control points
- Add `Respawn_Point_State` event
- Add `Modify_Respawn_Point` event
- Add new team scores HUD widget and capture point progress bars for KOTH and DC game types
- Simplify and optimize level info (`mapname_info.tbl`) handling
- Support locked capture points
- Support stage param on `Capture_Point_State` event
- Add `Set_Capture_Point_Owner` event
- Add `When_Captured` event
- Add `Owner_Gate` event
- Allow using `Edit Links` window in level editor to link objects to MP respawn points
- Support rule presets and aliases in ADS dedicated servers
- Add preset support to `vote level` and `vote match` chat commands
- Expand `sv_gametype` to allow setting a new level
- Add `gt` alias to `sv_gametype` command
- Allow `sv_gametype` execution via rcon
- Add `dbg_numgeos` debug command to count number of geo craters in current level
- Add legacy mover setting to level properties window in level editor
- Add `Inspect weapon` control bind
- Add `cl_locationpings` command to toggle location pinging functionality
- Fit scoreboard on screen by splitting into columns when server has > 16 players
- Deprecate `enforce_min_server_version` Alpine restrict setting
- Add `sv_restrict_status` command to check status of client restrictions on the current map and ruleset
- Add tracking of `Loads` to scoreboard in RUN game type
- Add `ui_runtimer` command to toggle display of timer in RUN game type
- Allow `K` link hotkey in level editor to create multiple links at once
- Dynamically scale `Spectating:` name plate based on player name length
- Color player name on name plate based on their team in team game types
- Exclude clients from votes if they don't meet the server's minimum requirements
- Add winter seasonal effect to main menu background
- Suppress missing asset warnings for files known to be referenced by but missing from the stock game
- Add `Play in multi (camera)` button to level editor
- Add `Player starts with headlamp` setting to level properties window in level editor
- Add `Set_Gameplay_Rule` event and first supported rule `Player has headlamp`
- Rearrange quick access buttons on level editor toolbar
- Add level editor hotkey `F9` to play in multi, and `F10` to play in multi (camera))
- Deprecate `level_info_ext` and `map_info_ext`, use `level_info` and `map_info` instead
- Add `Override static mesh ambient light scale` setting to level properties window in level editor
- Update output of `level_info` command to include advanced level properties
- Add browser, spectator, and idle icon assets
- Support setting freelook spectator camera accel with scroll wheel
- Alias `Ping Location` control to reset to freelook spectator camera accel to base value
- Add scroll wheel support to message log panel and scrollable item lists in menus
- Add `kick after warning` option to dedicated server client inactivity tracking
- Add `ui_color_sniper_scope`, `ui_color_precision_scope`, and `ui_color_rail_scope` commands
- Add `ui_color_ar_ammo` and `ui_color_damage_notify` commands
- Add `RFL version` to level editor `Level Properties` window
- Add `ui_color_location_ping` and `ui_color_multi_timer` commands
- Use team colors for player name labels when spectating in team gametypes
- Add `ui_color_team_label` command
- Add `allowed_levels`, `add_rotation_to_allowed_levels`, and `only_allow_gametype_prefix` options for `vote level` configs
- Automatically add `.rfl` extension if not present in level filenames for ADS dedicated server config

[@is-this-c](https://github.com/is-this-c)
- Add `Tlv{Writer, Reader}` and `HighResTimer`
- Prevent idle players from voting
- Add colored `bot` text to a bot's name
- Add `bot`, `browser`, `spectator`, and `idle` text to `info` command's output
- Add `bot_shared_secret` command to signal your client as a bot
- Add a `bot_shared_secret` ADS option for dedicated servers
- Send `pf_player_stats_packet` with score
- Add browser, spectator, and idle icon logic
- Ignore browsers in spectate mode
- Add `bighud` support for chat menus
- Support `•` in TrueType fonts
- Add the year and the number of spawned players to the scoreboard
- Add `ui_simple_server_chat_messages` command to display automated server chat messages without `Server: `
- Color automated server chat messages with a gold name instead of a red name
- Add `key_quick_exit` command to restore keyboard shortcut `Shift+Esc` to quit out of Red Faction
- Support Alt+F4 or window close button (X) to quit out of Red Faction
- Add a configurable control to display a remote server's config
- Add `ui_always_show_spectators` command to always display spectators in multiplayer
- Add network code for spectators
- Improve code that fixed broken events, if their delay parameter was set

[@nickalreadyinuse](https://github.com/nickalreadyinuse)
- Improve dedicated server framerate consistency

### Bug fixes
[@GooberRF](https://github.com/GooberRF)
- Fix very niche case where armor values were displayed differently when Big HUD was enabled
- Fix Direct3D 11 renderer not properly rendering detail brushes in skyboxes
- Fix super powerups applying in SP in non-Alpine levels
- Fix `Cyclic_Timer` event activating twice on initial activation (subject to legacy switch)
- Fix broken rendering of particle emitter 23616 on community level `dm-birthday.rfl`
- Fix broken rendering of particle emitter 14313 on community level `DM-RFU2-Halloween.rfl`
- Fix `NAME has been kicked` not being printed to server console when players kicked due to inactivity
- Fix `Advertise AF` sometimes sending the wrong advert to players running old Alpine versions
- Fix inactivity incorrectly being tracked when endgame scoreboard is displayed
- Fix very niche case where server could crash if gungame is on and a weapon type is invalid
- Fix overtime initiating in match mode even if no match is active
- Fix scanner and scope sensitivity set in options menu not applying until new level is loaded
- Fix Direct3D 11 renderer crashing when generating realtime bitmaps
- Fix dynamic lights not rendering on meshes (fixed in Direct3D 11 only)
- Fix dynamic lights not rendering on mover brushes (fixed in Direct3D 11 only)
- Fix Direct3D 11 renderer not properly rendering vertex lighting for meshes
- Fix `r_fullbright`, `r_lightmaps`, and `r_nearest` not working properly on Direct3D 11 renderer
- Fix `Winner` and `Game Over` sounds played at the end of a match usually being wrong
- Fix `Try Avoid Players` behaviour for spawn point selection not working properly
- Fix rare crash when rapidly switching between players in first person spectate mode
- Fix server processing `af_ping_location_req` packets when feature was turned off
- Fix `Solo ignore resets` trigger option not working properly
- Fix `No match is queued` message mistakenly being sent to all players instead of just the requester
- Fix match mode logic error if map is changed during pre-match phase
- Fix skybox rendering issues with Direct3D 11 renderer on community level `dm-rfu-friday.rfl`
- Fix MP timer alert sounds not playing if already played once this level (e.g. if level is extended)
- Fix rare crash on game shutdown when certain mods are loaded
- Fix low velocity translating movers not working as expected (subject to legacy switch)
- Fix accelerating/decelerating rotating movers not working as expected (subject to legacy switch)
- Fix `Ping Pong Infinite`, `Loop Once`, and `Loop Infinite` modes for rotating movers (subject to legacy switch)
- Fix `Lift` mode not working for translating movers (subject to legacy switch)
- Fix strange behaviour of translating movers when accel + decel > total travel time (subject to legacy switch)
- Fix crash when `Force Orient` flag is used with translating movers
- Fix `Force Orient` mover flag not working (subject to legacy switch)
- Fix rare crash when starting to spectate a player immediately when they land on a surface

[@is-this-c](https://github.com/is-this-c)
- For console arguments, parse hexadecimal values as unsigned integers
- Set `rf::gr::text_2d_mode` to ignore fog
- Fix `gr_d3d_bitmap`, so `gr_d3d_set_state` is called earlier
- Support `PgUp`, `PgDown`, `End`, and `Home` on numeric keypads
- Fix a potential crash, after a client quits a game, if Directd3D 11 is enabled

### From [Dash Faction](https://github.com/rafalh/dashfaction)
[@rafalh](https://github.com/rafalh)
- Fix compatibility with misbehaving GPU drivers which report support for texture formats which they don't actually support (e.g. VirtualBox)
- Add `DashLevelProps::lightmaps_full_depth`

### Imported libraries
- [toml++](https://github.com/marzer/tomlplusplus) by Mark Gillard

Version 1.1.0 (Tamarack): Released Apr-19-2025
--------------------------------
### Major features
[@GooberRF](https://github.com/GooberRF)
- Add fully integrated achievements system via FFLink
- Add gaussian bullet spread method (bell-curve distribution weighted to center of reticle)
- Add command menu, spectate menu, and chat menus for radio messages and taunts
- Add location pinging in team modes
- Add visual hit notifications, enhanced hit sounds, and death sounds
- Add `Advanced` panel to in-game options menu for configuring AF settings
- Add health, armour, and ammo display to first person spectate
- Add "World HUD" sprite rendering for objective and player labels
- Implement saving/loading of settings using readable `alpine_settings.ini`, remove reliance on legacy encoded `players.cfg`
- Make servers report basic config information to tracker (visible on https://rfsb.factionfiles.com/)
- Resolve texture alignment problems affecting many older community levels

### Minor features, changes, and enhancements
[@GooberRF](https://github.com/GooberRF)
- Add `Anchor_Marker_Orient` event
- Add `Light_State` event
- Bump RFL version to 301
- Make endgame voting text prompt more appropriate
- Make `vote rand` the same as `vote next` if `$Dynamic Rotation` is on (avoids repeats)
- Add `cl_wh_overdraw` command for toggling objective world HUD sprites drawing through the world
- Add world HUD icons for CTF flags
- Add `cl_wh_ctf` command for toggling world HUD icons for CTF flags
- Add support for loading packfiles from `user_maps\projects` (intended for WIP projects)
- Make `Ready for match` action bind toggle ready status
- Deprecate `/unready` chat command
- Allow .bik video files to be loaded from `client_mods`
- Add handling for `Active Distance` setting in Particle Emitter properties (level designers can use to optimize performance)
- Add `sp_spreadmode` command to toggle gaussian bullet spread in single player
- Add `$Use Gaussian Bullet Spread` dedicated server config option to use gaussian bullet spread for damage calculation
- Make clientside visual representation of bullet impacts use gaussian spread in servers with it enabled
- Add AF flags, level filename, patch version, and build type to `game_info` packets
- Optimize spawn point selection methods and resolve niche logic issues
- Add world HUD icons for multiplayer respawn points
- Draw multiplayer respawn point world HUD icons in pre-match
- Add `dbg_wh_mpspawns` command to draw multiplayer respawn point world HUD icons (supported in SP and as listen server)
- Add compatibility table (lightmap clamp floor) for `dm-SpecialForces.rfl`
- Add action binds for `Radio message menu`, `Taunt menu`, and `Command menu`
- Add support for `$Chat Menu 1` (1 - 9) to `mapname_info.tbl` (populates map chat menu on that map)
- Import settings from `players.cfg` on launch if `alpine_settings.ini` is not found
- Support TC mods with new settings file approach - `alpine_settings_MODNAME.ini`
- Prevent MP character from being permanently changed after spawning in a server with `$Force Player Character` configured
- Make multiplayer games started via `levelm` console command or editor `Play (multi)` button 60 minutes long
- Add `World_HUD_Sprite` event
- Add notification to old Alpine clients when `$Advertise Alpine Faction` is on to advise them of the update
- Add `dbg_mapver` command to check RFL versions
- Add `sv_connectedclients` command to help servers understand which clients can load which maps
- Add notification to players when the server is about to switch to a map with a version they can't load
- Add `mapm` command as an alias for `levelm`
- Add `+Require Official Build` and `+Enforce Server Version Minimum` settings to `$Clients Require Alpine Faction`
- Add framework for custom packets
- Add new action bind for location pinging
- Add `+Location Pinging` setting to `$Clients Require Alpine Faction`
- Add `cl_showping` command to display current ping when connected to a server
- Make cutscene skip prompt text more clear
- Deprecate `(AF)` prefix on Alpine-specific action names
- Change behaviour of `cl_screenshake` to only disable screenshake from weapon fire
- Add hit indicator numbers
- Add `cl_wh_bigtext` command to control the size of location ping and damage indicator text
- Add `cl_hitsounds` command to toggle local playing of Alpine Faction hit sounds
- Add `cl_wh_hitnumbers` command to toggle drawing of Alpine Faction hit number indicators
- Deprecate legacy hitsounds method in favour of new damage notification method using new packet
- Add compatibility for legacy clients (send normal sound packet for hitsounds)
- Add `$Damage Notifications` dedicated server config option and `+Legacy Client Compatibility` setting
- Deprecate `$Hitsounds` dedicated server config option
- Add custom sounds framework
- Add custom sounds for location ping and achievement unlock
- Add kill sounds
- Support built-in RF taunts in Alpine Faction taunt menu (always included in game files but unused)
- Add `mp_taunts` command to disable audio taunts
- Default gore level to 2 unless otherwise set in `alpine_settings.ini`
- Add `cl_wh_teamplayerlabels` command to toggle display of teammate player labels
- Add `spectate_playerlabels` command to toggle display of player labels in spectate mode
- Add `-skiplegacywarning` command line argument to skip warning prompt when opening a legacy level file
- Add `$Rail Driver Scanner Color` to `af_client.tbl`
- Add spectate mode options menu
- Add `dbg_berserk` command for testing berserk entity state
- Display control binds in spectate mode help test
- Remove unrar library (no longer needed)
- Add `cl_swapsgcontrols` command to swap shotgun controls
- Move settings to `alpine_settings.ini`:
  - Big HUD, linear pitch, FPGun FOV scale, swap controls for AR, SG, GN
  - Weapon shake, fullbright characters, lightmaps only
  - Scanner sensitivity modifier, scope sensitivity modifier, static scope sensitivity
  - World HUD objective icons, overdraw, big text, damage numbers, spectate labels, team labels
  - Hit sounds and audio taunts
  - Muzzle flash lights, unlimited semi auto, gaussian spread, ricochet
  - Damage screen flash, death bars, mesh static lighting, show glares, show enemy bullets
  - Show FPS, show ping, spectate mode minimal UI, nearest texture filtering
  - DirectInput, autosave, scoreboard animations, level sound modifier
  - High monitor resolution, Alpine branding, multiplayer tracker, fast animations
  - Max FPS, max server FPS, server netfps
  - Simulation distance, lod distance scale, disable MP character LOD
  - Join beep, lighting color range
- Add `SkipCutsceneBindAlias` setting to `alpine_settings.ini`
- Deprecate `IgnoreSwapAssaultRifleControls` and `IgnoreSwapGrenadeControls` in `af_game.tbl` (no longer needed)
- Add `dbg_consolehistory` command to toggle whether console history persists between game launches
- Add `sp_camerashake` command to turn off all instances of camera shake
- Add `mp_playernames` command to toggle drawing of names of targeted players in multiplayer
- Add `mp_verbosetimer` command to toggle drawing of the "Time Left" label on the multiplayer timer
- Add `Multi Timer X Offset`, `Multi Timer Y Offset`, and `Multi Timer Color` to `af_client.tbl`
- Add `Default Third Person` to `af_game.tbl` to set default player camera to third person
- Made lava and acid damage result in a self kill in multiplayer rather than a mysterious kill
- Add radio message audio
- Allow `Anchor_Marker_Orient` event as skybox eye anchor
- Add support for `$Crater Texture PPM` to `mapname_info.tbl`
- Add options to `af_ui.tbl` to set the Summoner Trailer button to load a specific level in TC mods
- Add `r_fastanims` console command to toggle fast animations
- Shift High Monitor Resolution config to MonitorResolutionScale, allowing for greater control
- Add `r_monitorscale` console command to set monitor resolution scale
- Add environmental sounds slider to audio options panel
- Add in-game panel to recommend FF account linking
- Add launcher notifications for fflink status - link success, link failure, validation failure
- Add `r_fullrangelighting` and `r_clampofficiallightmaps` commands
- Allow goal value output in hud messages via `$goal_GOALNAME$` magic word
- Add control magic word resolution in hud messages:
    - `Toggle headlamp` (`$HEADLAMP$`)
    - `Skip cutscene` (`$SKIP_CUTSCENE$`)
    - `Quick save` (`$QUICK_SAVE$`)
    - `Quick load` (`$QUICK_LOAD$`)
- Add static bomb code option (combination provided by `eckozero`)
- Add `sp_staticbombcode` console command to toggle static bomb code option
- Add `Set_Light_Color` event
- Add entity pain sounds option to in-game options panel and settings ini file
- Add `cl_painsounds` console command to toggle pain sounds
- Add `dbg_pow2tex` command for power of 2 texture enforcement debugging

[@natarii](https://github.com/natarii)
- Add new damage notification hit sound file
- Master radio message audio

### Bug fixes
[@GooberRF](https://github.com/GooberRF)
- Fix server log output for status of `$Enforce Semi Auto Fire Rate Limit` being incorrect
- Fix `AF_Teleport_Player` events sometimes not correctly translating player velocity
- Fix `r_fullbright` sometimes applying to the host in listen servers even when not turned on
- Fix character meshes not respecting level ambient light when `r_fullbright` is off
- Fix pre-match ready up prompt sometimes displaying even when ready
- Fix several niche issues where multiplayer spawn point selection would not work as intended
- Fix match ready up prompt not being properly reset for players who leave the server during pre-match
- Fix incorrect information in "You are no longer ready" message
- Fix players leaving server during pre-match not always being removed from list of ready players
- Fix players picking up items and activating triggers while teleporting
- Fix listen server launching whenever menu opens if game was launched with `-levelm` command line argument
- Fix clients not knowing correct ammo counts for other clients
- Fix `When_Picked_Up` events not activating for some item classes
- Fix bug where players would be disconnected from high framerate servers if they were standing in a solo trigger
- Fix listen server create panel not properly loading `Level Name` field for Alpine levels
- Fix geomod autotexture ppm not being correctly calculated for all crater textures
- Fix "Time Left" text label not being localized
- Fix `Player Entity Type`, `Player Undercover Suit Entity Type`, `Player Undercover Scientist Entity Type` not always applying
- Fix lava and acid damage sometimes being attributed to a random player in the game
- Fix level editor not handling new events with orient values from loaded groups (bump version field for rfg files)
- Fix `Play (multi)` button in level editor not launching levels with spaces in filename
- Fix crash when a `Music_Start` event is called with a sound file that has already been played (upstream issue)
- Fix magic word resolution in hud message output being wrong for unbound controls

Version 1.0.0 (Maple): Released Jan-25-2025
--------------------------------
[@GooberRF](https://github.com/GooberRF)
- Introduce Alpine levels, using new rfl file version (300 current):
	- Add many new events (full documentation at wiki link below)
	- Fix triggers not being able to activate events in MP
	- Fix delay param on some events breaking them
	- Add additional functionality to some existing stock game events
	- Remove lightmap clamping
	- Allow use of dynamic lights placed in levels
	- Limit on Multiplayer Respawn Point objects raised from 32 to 2048
	- Full documentation of Alpine level features is available here: https://www.redfactionwiki.com/wiki/Alpine_Level_Design

- Enhance level editor functionality:
	- Add button to playtest levels in multiplayer
	- Stop editor output window from turning red when map exceeds legacy RF geometry limits
	- Remove references to legacy geometry limits from build report in editor output window
	- Stop faces being added to "fix PS2 tiling" at build time in editor
	- Stop mover brushes being split to "fix PS2 tiling" in editor
	- Add stock event `Set_Liquid_Depth` to editor objects list
	- Disable legacy level editor lightmap clamping when loading level files
	- Add 3D arrows to level editor for stock events that save orientation
	- Remove `You must rebuild geometry before X` warnings in editor
	
- Expanded capabilities for mod developers:
	- Add new `client_mods` folder for loading clientside mods
	- Expose many previously hardcoded features for customization via new table files in mods
	- Add map-specific tables to configure settings for that map
	- Enable clientside mods to edit "safe" stock game tables (those that cannot be used to cheat)
	- Scale geomod crater textures based on texture dimensions
	- Full documentation of Alpine mod development features is available here: https://www.redfactionwiki.com/wiki/Alpine_Faction_Mod_Development

- New competitive play features (all configurable by server):
	- Full match mode ready up system for participants
	- Overtime mode when tied
	- Modern semi auto fire rate limiting system
	- Allow players to turn off camera shake, muzzle flash blinking, and level textures
	- Allow players to render all character meshes fullbright for visibility
	- Lock servers to Alpine clients only
		
- New configurable control binds:
	- Toggle player headlamp
	- Skip cutscenes
	- Vote yes/no on server votes in multiplayer
	- Ready for queued match
	- On-demand	self kill and respawn
	- Drop held flag

- New revamped Alpine Faction launcher featuring:
	- Overhauled layout, designed to optimize UX
	- Integration with `af://` protocol handler for directly installing files from FF
	- Integration with `af://` protocol handler for linking AF clients to FF accounts
	- Community News feed
	- Update notification system
	- On-UI links to custom content folders and community resources
	- Many additional configurable settings in options panel

- Many new console commands, and some renamed existing commands from upstream
	- Full list of console commands available in AF is here: https://www.redfactionwiki.com/wiki/Red_Faction_Console_Commands#Alpine_Faction
    - New commands:
        - `cl_gorelevel`
        - `cl_scannersens`
        - `cl_scopesens`
        - `cl_screenshake`
        - `cl_staticscopesens`
        - `cl_togglecrouch`
        - `dbg_goal`
        - `drop_clutter`
        - `drop_entity`
        - `drop_item`
        - `fflink_status`
        - `level_info_ext`
        - `levelm`
        - `mp_deathbars`
        - `mp_notifyonjoin`
        - `mp_ricochet`
        - `pcollide`
        - `r_fullbright`
        - `r_lightmaps`
        - `r_muzzleflash`
        - `r_scopefullrangelights`
        - `sp_autosave`
        - `sp_difficulty`
        - `sp_levelhardness`
        - `sp_unlimitedsemiauto`
        - `spectate_followkiller`
        - `sv_netfps`
        - `sv_pass`
        - `sv_rconpass`
        - `teleport`
	
- Revamped approach to dedicated server configuration, including many new config options and enhanced logging
	- Full documentation of dedicated server config options available in AF is here: https://www.redfactionwiki.com/wiki/Alpine_Faction_Dedicated_Server_Config
    - New dedicated server config options:
        - $Player Respawn Logic
        - $GunGame
        - $Critical Hits
        - $Overtime Enabled
        - $Weapon Stay Exemptions
        - $Desired Player Count
        - $Use SP Damage Calculation
        - $Dynamic Rotation
        - $Drop Amps On Death
        - $Allow Fullbright Meshes
        - $Allow Lightmaps Only Mode
        - $Allow Disable Screenshake
        - $Allow Disable Muzzle Flash Lights
        - $Allow Client Unlimited FPS
        - $Advertise Alpine Faction
        - $Clients Require Alpine Faction
        - $Kick Inactive Players
        - $Enforce Semi Auto Fire Rate Limit
        - $Item Respawn Time Override
	
- Miscellaneous changes and updates
	- Reimplement cut stock game gibbing feature for enemies
	- Add player headlamp (flashlight)
	- Allow picking up Super Health and Super Armor in single player
	- Spawn players at Player Start position in multiplayer if level has no respawn points
	- Improved handling for players leaving/joining games during votes
    - Handle tied votes after all players have voted
	- Add `/hasmap` chat command
	- Add handling for rfl extensions for `/vote level` chat command
	- Add "follow killer" option for first person spectate
	- Display current player count on scoreboard
	- Add missing help strings for builtin cheat commands
	- Alias `spectate` command to camera free look when issued in single player
	- Add `/vote rand` chat command
	- Fix multiple bugs that resulted in some fire requests being wrongfully dropped by servers
	- Lower minimum character count for console command and level filename tab complete to 1
	- Move placement of dedicated server config lines to above `$Map` lines
	- Add `/whosready` chat command (for match mode)
	- Set FPS maximum limit to 10000 for single player and menus, maintain 240 limit for multiplayer due to impactful bugs
	- Add link drawing for `debug event` and `debug trigger`
	- Add support for endgame voting through FFLink
	- Add `Ignore Resets` option to triggers to replicate legacy functionality (default is off)
    - Add first launch information window
    - UX-focused updates to installer application
    - Add HUD notifications for voting and match mode ready up system

[@natarii](https://github.com/natarii)
- Fix music desyncing when entering menus in multiplayer

[@HeyItsDuke](https://github.com/HeyItsDuke)
- Add Big HUD version of rocket lock on reticle




Dash Faction (Upstream) Changelog
=================================

NOTE: Alpine Faction was forked from the Dash Faction main branch in late Jan 2025 and has merged only a subset of commits made since then.

Version 1.9.0 (released 2025-04-06)
--------------------------------
[@rafalh](https://github.com/rafalh)
- Added experimental D3D11 renderer
- Added option to switch between D3D8, D3D9 and D3D11 renderer
- Fix possible crash when alt-tabbing in fullscreen mode before game is fully initialized
- Fix writing corrupted save files when autosaving some levels
- Add `gamma` command
- Fix holes in driller cockpit on a widescreen display
- Change default 'Use' key to E
- Fix "Play (camera)" editor button for level filenames with spaces
- Fix a patch for a possible buffer overflow in "Play" editor button caused by a long filepath
- Fix cull radius for particle emitters with growing particles
- Skip textures with too long names (32+ characters) in editor to avoid buffer overflow
- Speed up shadows rendering in levels with multiple detailed movers
- Add `debug particle_emitter` subcommand (shows emitter cull radius)
- Fix crash reporter URL
- Fix buffer-overflow when importing mesh with more than 8000 faces in the editor
- Fix various issues when server switches to a new level before player finishes downloading the previous one
- Adjust letterbox effects in cutscenes and after death for wide screens
- Add support for bik files (Bink videos) in mods
- Hide player riot shield third person model in cutscenes
- Fix player third person weapon model animations after loading the game from a save file
- Change default volume to 0.5
- Log a warning when sound file cannot be find
- Add Ogg Vorbis audio format support
- Shorten the wait between levels when the server is empty
- Support CIDR IP ranges in banlist (should help with banning VPNs)
- Fix alpha sorting regression in level L5S3 (and possibly others)
- Add more info to `level_info` command and add `map_info` alias
- Fix ambient sound panning when EAX is disabled
- Fix quiet 3D sounds being often skipped when EAX is enabled, e.g. first miner in L1S1 (DF bug)
- Allow saving in training levels
- Fix final level time left count-down in multi using wrong font (DF bug)
- Add Spawn Health/Armor settings for dedicated servers
- Add Kill Reward settings for dedicated servers
- Do not load unnecessary VPPs in dedicated server mode
- Add level filename to "Level Initializing" console message
- Properly handle WM_PAINT in dedicated server, may improve performance (DF bug)
- Disable adding faces to fix PS2 tiling in editor
- Disable red background in log window if geometry limits are crossed in editor
- Update geometry limits in editor so they show static pools size (crossing it can have tiny performance impact)

[@GooberRF](https://github.com/GooberRF)
- Fix crash when `verify_level` command is run without a level being loaded
- Fix cockpit not rendering for any jeeps after the first one entered each level load
- Add `server_password` command
- Add `$DF CTF Flag Return Time` option in dedicated server config
- Add mod name to main menu
- Make value of `spectate_mode_minimal_ui` persist between game launches
- Add `version` command
- Add support for bluebeard.bty (sound config file) in mods

[@is-this-c](https://github.com/is-this-c)
- Support `©` in TrueType fonts
- Improve frag message format
- Search command descriptions in `.` command
- Improve PF network protocol compatibility

[@Mystyle-48](https://github.com/Mystyle-48)
- Simplify installation detection in setup and launcher
- Add German and French RF 1.10 detection to setup
- Text improvements to setup
- Don't copy over the changelog during setup

Version 1.8.0 (released 2022-09-17)
-----------------------------------
[@rafalh](https://github.com/rafalh)
- Add autosave after a level transition
- Disable big HUD for resolutions lower than 1024x768 to prevent crashes
- Fix "Wrong player ID" warnings when multiplayer quick save/load is used (client-side fix)
- Restructure Options window
- Add option to disable beep sound when new player joins multiplayer game and window is not focused
- Change update checker URL
- Make editor window resizeable
- Add `debug_event_msg` command that allows to track event messages in console
- Do not panic when character animation cannot be loaded, instead fall back to the first animation - fixes
  "Too many animations" errors occuring in specific conditions in some run maps (note that this problem was
  not occuring in the stock game because it allowed memory corruption to happen)
- Log critical error message
- Do not show glock with silencer in 3rd person view if current primary weapon is not a glock (RF bug)
- Change screenshot filename template (it now includes date, time and level filename)
- Fix multiple out-of-bounds writes in save game code (fixes crash when saving the game in some custom levels)
- Do not use TTF fonts in game menu if VF fonts are modded (should fix some unofficial game localizations)
- Change transparency sorting algorithm to fix flamethrower particles rendering in rooms with liquid and/or
  semi-transparent details
- Optimize finding a new room for moving objects
- Fix possible OOB write in waypoint list read code
- Add server verification in update checker using Ed25519 signature
- Fix opacity of Display_Fullscreen_Image being affected by previous drawing operations
- Restore blackout from a save file if it was killing the player or ending the game
- Fix crash when skipping a cutscene that stared when blackout was in progress
- Remove limit of restored objects during a level transition
- Fix possible buffer overflow if transitioned object mesh name is longer than 31 characters
- Change default FPS limit to 120 to comply with the stock game
- Fix loading a save game when player entity is out of level bounds
- Fix possible freeze when burning entity is destroyed

[@GooberRF](https://github.com/GooberRF)
- Add `fps_counter` command

[@is-this-c](https://github.com/is-this-c)
- Add version and date to `/info` server chat command
- Fix particle damage on dedicated servers
- Add `.` command to make finding commands easier
- Fix blurry fonts in the launcher on HiDPI monitors

[@Mystyle-48](https://github.com/Mystyle-48)
- Allow start menu shortcut to be skipped in setup program
- Simplify installation name in Windows control panel (no longer includes "version [version]")
- Add icon for control panel entry
- Restore original Red Faction Launcher on uninstall if replaced with Dash Faction Launcher link
- Add game installation path autofill for German GOG RF to setup program
- Remove unnecessary "Unknown tables.vpp version" error from setup program (the launcher already displays an error for mismatched tables.vpp files)

[@natarii](https://github.com/natarii)
- Ignore browsers when calculating player count for info requests
- Fix Message event crash on dedicated server
- Prevent browsers from voting
- Add browser detection for RfServerBrowser 5.1.4
- Add `swap_grenade_controls` command
- Don't overwrite existing levels in `download_level` command
- Add `download_level_force` command that overwrites existing levels
- Allow the person who started a vote to cancel it
- Allow setting max players server setting to 1
- Change launcher window title
- Allow autocomplete for `map` command
- Enable `map` command in RCON

Version 1.7.0 (released 2021-06-05)
-----------------------------------
[@rafalh](https://github.com/rafalh)
- Change maximal value of Max Kills dedicated server config to 999
- Support Team DM scores above 255
- Display proper server name in the scoreboard when joining by link
- Level auto-downloader has new UI and does its job without leaving the server
- Use SSL for communication with FactionFiles in level auto-downloader
- Add `pow2_tex` command for forcing usage of power of two textures
- Add support for redirecting dedicated server standard output stream to a file in win32-console mode
- Add server-side part of Pure Faction client verification
- Add `$DF Anticheat Level` option in dedicated server config
- Send Kills/Deaths statistics to players joining an already started gameplay
- Send player statistics (kills, deaths, accuracy) in private message after round ends in Dash Faction server
- Update fpgun skin when switching players in spectate mode
- Update spectate mode UI
- Do not render the level twice when Message Log is open
- Add `spectate_mode_minimal_ui` command for disabling most of spectate mode texts
- Add welcome message function for dedicated servers
- Fix 3D sounds ignoring master volume during first frame after creation if EAX is enabled
- Fix restarting muted ambient sounds
- Change editor hotkey for lightmap+lighting calculation to Ctrl+Shift+L because old hotkey was conflicting with
  other function
- Fix handling conflicting Activated By property when editing multiple triggers in editor
- Fix copying bool properties in some events
- Fix move sound not being muted if entity is created hidden
- Fix console being rendered in wrong place on endgame screen
- Fix memory corruption when transitioning to 5th level in a sequence and the level has no entry in ponr.tbl
- Fix music being unstoppable by events after entering the game menu
- Calculate mesh static lighting when object mesh is switched to corpse
- Make sure GR/FR game localizations have priority over EN files in case someone messed his RF directory
- Fix persona messages being displayed too low in Big HUD mode in vehicles
- Fix rfl file extension association with Dash Editor not working properly for filenames containing space characters
- Add `mute_all_players` and `mute_player` commands for hiding chat messages from specific players
- Add server config option to give max ammo to the player when a weapon item is picked up
- Append dedicated server config name to the log file name so logs from multiple servers won't mix
- Change log entry time format
- Fix clients randomly losing connection to the server (RF bug)
- Fix 2D sound regression when EAX is enabled
- Remove limit of loaded skeletons (*.rfa) - fixes crash when loading L1S1 and then pdm-deathmatch-run-v2
- Remove memory corruption when too many skeletons/animations are added to a single character
- Optimize skeleton unlinking when character is destroyed
- Fix rendering menu background if its height is lower than 480 (for example AQuest Speedrun Edition mod)

[@GooberRF](https://github.com/GooberRF)
- Added additional textures from base game to level editor texture browser

Version 1.6.1 (released 2021-02-20)
-----------------------------------
[@rafalh](https://github.com/rafalh)
- Improve tbl parsing error message
- Bring back team icons in team scores HUD (left-bottom screen corner) in Team DM multiplayer game (1.5.0 regression)
- Fixed rarely occuring client-side crash in multiplayer (regression from 1.6.1-beta)
- Fix possible game freeze when scrolling the message log on a wide screen
- Add `$DF UPnP Enabled` option in dedicated server config that allows to disable UPnP
- Fix hit sound packet sometimes being sent from the client
- Do not play hit sounds if player damages themselves
- Fix possible network issues if multiple clients sharing one IP address connect to a server in a very short period of
  time (RF bug)
- Fix drawing main menu background on some graphics cards/drivers (1.6.1-rc1 regression)
- Change the key that crashes a frozen game process to Alt and change the minimal hold time to 1 second
- Add `$DF Max FOV` option in dedicated server config that allows to limit FOV used by clients for level rendering

[@GooberRF](https://github.com/GooberRF)
- Change launcher header image
- Add more textures from base game to the level editor texture browser

Version 1.6.1-rc1 (released 2021-02-13)
---------------------------------------
[@rafalh](https://github.com/rafalh)
- Fix background image being scrolled too fast in multiplayer menu
- Make sure CTF flag does not spin after level change if it was in dropped state in the previous level
- Make main menu background image scroll animation smooth on high resolution displays
- Add `fpgun_fov_scale` command that allows adjustment of fpgun (view model) FOV
- Remove UID limit (50k) in editor
- Fix shape and script name being overwritten if editing properties of multiple triggers that have those fields set
  differently
- Do not verify mod vpp checksum if `Require Client Mod` option is disabled in server config
- Fix near plane clipping issues happening when FOV is big
- Increase max FOV to 160
- Fix clicking "Fav" checkbox in the server list

Version 1.6.1-beta (released 2021-01-29)
----------------------------------------
[@rafalh](https://github.com/rafalh)
- Fix items not respawning in DF-hosted server (1.6.0 regression)
- Fix ambient sound volume not being affected by `levelsounds` command if EAX sounds are disabled (1.6.0 regression)
- Add `screenshot` command
- Add `d_profiler` command for Release builds (single player only)
- Fix vote not ending when level ends in hosted server (1.6.0 regression)
- Fix CTF flag sometimes not returning to the base automatically (RF bug)
- Fix spectate camera staying in fixed mode after level change
- Fix editor crash when building geometry after lightmap resolution for a face was set to Undefined (RF bug)
- Improve crash reporting for Dash Editor and launcher
- Do not print redundant new lines in `-win32-console` server mode and optimize it a little
- Fix unwanted server-side weapon fire when switching from a continous weapon or a weapon with burst fire
- Prevent shooting and reloading while switching weapon server-side
- Increase decals limits
- Add server-side CPS limit
- Separate maxfps cvar for dedicated server and client
- Clear console input field when Control+C is pressed
- Do not add repeated commands to the console history
- Rename option "Disable LOD models" to "High model details" - it now scales LOD distances by 10, scale can be updated
  using `lod_distance_scale` command
- Add `fov` command which allows to override horizontal FOV value
- Fix crash that is occuring when cutscene path node is copied in the level editor (RF bug)
- Fix out of ammo sounds being played when ammo got out of sync client-side
- Add missing `consolebutton2A.tga` texture which is used by "Console Button02" clutter object
- Fix chat input box rendering in big HUD mode when a very long message is being entered
- Improve scope weapons zoom in spectate mode

Version 1.6.0 (released 2021-01-07)
-----------------------------------
[@rafalh](https://github.com/rafalh)
- Fix sounds being often skipped if volume in game options is set very low (1.6.0-rc1 regression)
- Fix rockets not making damage after hitting a detail brush (fix included in 1.6.0-beta did not always work)
- Add `frametime_graph` command
- Small code improvements

Version 1.6.0-rc1 (released 2020-12-31)
---------------------------------------
[@rafalh](https://github.com/rafalh)
- Fix rocket launcher IR scanner in spectate mode (regression)
- Fix 3D sounds having wrong volume for a very short time (regression)
- Disable unsupported color depths in launcher options
- Open RF wiki instead of hlp file when F1 is pressed in editor
- Add more tools in editor menu
- Change editor hotkey for create packfile function to Ctrl+Shift+S
- Do not render CTF flag being hold by a spectated player
- Add more checks for buffer overflow errors when parsing tbl files
- Add a warning message when starting game with a mod that has a space in the name
- Add missing textures: `mtl_archway04-mip1.tga`, `pls_airlockmat01-mip2.tga`
- Add more textures from base game to the level editor texture browser
- Fix buffer overflow occuring when using Play Level command in level editor if level path and/or Dash Faction path is
  long
- Improve performance of sound function `ds_get_channel`
- Fix `level_sounds` command not affecting ambient sounds (1.6.0-beta regression)
- Refactor sounds allocation to avoid frequent allocation and freeing of DirectSound buffers when channels pool is
  full - should improve performance
- Add `kill_messages` command that allows to disable printing information about kills in the chatbox and the game console
- Fix hud msg never disappearing in spectate mode
- Fix Brush Cliping Tool window causing speed reduction for level editor
- Other stability fixes

Version 1.6.0-beta (released 2020-12-12)
----------------------------------------
[@rafalh](https://github.com/rafalh)
- fix alpha draw order issues in envirosuit1.vcm, Vet1.v3m, coffeesmokedtbl2.v3m, coffeesmokedtblAlt.v3m meshes
- add support for bitmaps with alpha channel in Display_Fullscreen_Image event
- fix level editor not using all space for rendering when used with a big monitor
- fix wrong aspect ratio in level editor when used with a wide screen
- use Hor+ FOV scaling method in level editor perspective view
- make level editor perspective view FOV depend on view aspect ratio
- add Save, Pack, Lighting, Play, Play (camera) buttons in top bar of main editor window
- remove "Packfile saved successfully!" message after packfile generation in the level editor
- do not reduce editor FPS when editor dialog box is open
- fix changing properties of multiple respawn points in level editor
- add multiplayer settings in trigger properties window in level editor
- load V3M meshes from `user_maps\meshes` and `red\meshes` in the level editor
- fix lights randomly stopping working after copying in the level editor
- fix rendering of VBM textures from `user_maps\textures` in the level editor
- fix level editor crash when selecting decal texture from 'All' folder
- no longer require "-sound" argument when launching level editor with sound support
- allow opening a level in the level editor by using `-level` command line argument
- add option to associate `rfl` file extension with Dash Faction level editor in the setup program
- fix level editor crash randomly occuring when opening cutscene properties
- add more textures from base game to the level editor texture browser
- fix packing a level that contains a particle emitter with a default texture in the level editor
- fix path node connections sometimes being rendered incorrectly in the level editor
- use dynamic allocation when pool is full for weapons, debris, corpses, decal polygons, faces, face vertices,
  bounding boxes, vertices, meshes (it was listed as a feature of Dash Faction 1.5.0 but the patch was actually
  broken)
- support starting the launcher from a symlink
- fix objects having invalid radius after Switch_Model event
- allow spectating in servers with Force Respawn enabled before player spawns for the first time
- fix crash when using Switch_Model event on object with collisions disabled
- fix replacing collision spheres when using Switch_Model event
- recalculate mesh static lighting after Switch_Model event
- optimize logging
- add an option to override RF launcher by a symbolic link in the setup program
- fix rockets not making damage after hitting a detail brush
- allow "debug network" command usage in multiplayer
- fix rotation interpolation (Y axis) in multiplayer when it goes from 360 to 0 degrees
- add links to Red Faction Wiki in RED Help menu replacing old "Help Topics" menu item that did not work on modern
  Windows versions because of the lack of support for WinHelp format
- fix F4 key (Maximize active viewport) in RED for screens larger than 1024x768
- fix shooting through transparent sections of DDS textures
- change default server update rate to 20
- add 'update_rate' command server-side and client-side
- fix object interpolation in multi-player being played too fast causing a possible jitter
- replace editor icon
- add P hotkey for packfile generation in editor
- add Ctrl+L hotkey for lightmaps and lighting calculation in editor
- add more items in editor main menu
- add option in setup program to enable Windows Visual Styles for the level editor
- performance optimizations
- fix memory corruption when saving game after 4 level transitions and current level does not have an entry in ponr.tbl
  (fixes crash in Bearskinner SP campaign)
- use DirectSound3D position and velocity parameters for 3D sounds instead of emulating 3D by panning (enables doppler effects and allows proper 3D experience in setups with more than 2 sound channels e.g. 5.1)
- improve compatibility with dsoal (allows EAX effects emulation)
- fix entity staying in crouched state in a liquid if it was crouching when entering the liquid
- use Direct3D 9 rendering API
- optimize dynamic textures for Direct3D 9
- send operating system version when checking for updates in the launcher

[@GooberRF](https://github.com/GooberRF)
- add icon for EAX Effect objects in the level editor

Version 1.5.0 (released 2020-09-05)
-----------------------------------
[@rafalh](https://github.com/rafalh)
- increase object limit from 1024 to 65536
- remove additional limits on number of allocated bullet, item, debris and corpse objects
- enable and fix items and clutters static lighting calculation
- enable Set_Liquid_Depth implementation - check out Geothermal Plant in single player and see what changed
- add DDS texture format support (useful for DXTn compressed textures)
- rewrite crash reporting system UI
- improve sound handling when active sounds pool is full
- allow custom meshes in Switch_Model event
- add 'rf' protocol handler (URLs has format: rf://IP:PORT)
- add setup program which installs Dash Faction and patch Red Faction if needed
- add '/save' and '/load' chat commands and quick save/load controls handling for saving and restoring player position
  in multiplayer (useful for runmap servers, can be enabled in dedicated_server.txt)
- add 'Big HUD' option and 'bighud' command for making the HUD larger
- add 'reticle_scale' command for changing reticle size
- make texts in main menu and in HUD sharp by using TrueType fonts
- log error when RFA cannot be loaded
- improve render to texture performance (e.g. mirrors and scanners)
- improve 2D drawing performance
- improve level loading time
- fix performance degradation occurring if no level with fog effect was played in current game session, for some levels
  it can double the FPS (RF bug)
- add 'damage_screen_flash' command for toggling damage screen flash effect
- render held corpse in monitors/mirrors
- add better support for non-US keyboard layouts
- add support for CTRL+V (paste from clipboard) in dialog boxes
- use SHA1 for files verification in launcher
- add support for RF.exe in version 1.20 NA with 4GB flag enabled
- stretch image header in launcher so it is properly displayed when system DPI is changed
- add option for switching game language (English, German or French)
- improve hiding HUD by 'hud' command
- add server-size validation of ammo when handling weapon fire
- use 24-bit depth buffer if supported even if video card is not Nvidia (fixes Z-fighting on Intel and AMD cards)
- use dynamic light detail texture for all cards if multi-texturing is available (improves graphics quality on Intel
  cards)
- not treat every chat message starting with 'server' as a server command
- add GOG install directory auto-detection
- add server-side support for late joiners aware triggers (improves Pure Faction compatibility)
- load .tbl files in user_maps (default files cannot be overridden) - allows inclusion of HUD messages in custom maps
  (*_text.tbl)
- increase maximal number of simultaneously playing sounds to 64
- use port 7755 for server hosting when 'Force port' option is disabled
- add UPnP automatic port forwarding when hosting a server
- add 'download_level' command which invokes level downloader
- improve algorithm for selecting texture D3D format (should reduce VRAM usage)
- add 'Rate' setting in Options window (allows specifying network connection speed)
- add 'Adapter' setting in Options window (allows selection of graphics card)
- insert server name in window title when hosting dedicated server
- display joining player IP address in dedicated server console
- add dedicated server option for forcing player character
- add '-exe-path' launcher command line argument that allows running multiple dedicated servers using separate RF
  directories
- add support for nearest neighbor texture filtering ('nearest_texture_filtering' command)
- try setting gamma using Direct3D in full-screen mode before falling back to WinAPI (can fix gamma issues)
- fix sending crash reports
- fix non-working face scrolling before first geomod use in custom levels (RF bug)
- fix memory and VRAM leak when quick saving (RF bug)
- fix VRAM leak when playing Bink video (RF bug)
- fix AI flee animation regression
- fix crash caused by AI state not being properly updated during level load for entites that are taken from the
  previous level (RF bug)
- fix crash caused by corpse pose pointing to not loaded entity action animation for corpses that are taken from the
  previous level (RF bug)
- fix buffer overflow on level load when too many objects are being preserved from the previous level; fixes crash in
  Spaceport Redux campaign (RF bug)
- fix crash when executing camera2 command in main menu (RF bug)
- fix crash when item cannot be created during RFL load in multi-player (RF bug)
- fix entity collisions with objects near absolute zero position (RF bug)
- fix bullets collisions with big objects, especially with high FPS (RF bug)
- fix Message Log window rendering if resolution ratio is not 4:3 (RF bug)
- fix flamethrower graphical issues when playing with high FPS (RF bug)
- reduce maximal particle emitter spawn rate to 60 particles per frame in order to improve graphics and performance
  (framerate dependent particle emitters like flamethrower weren't designed with 240 FPS in mind so they look bad with
  too many overlapping particles)
- fix rendering of liquids and details with alpha in Railgun scanner (RF bug)
- fix entity/fpgun ambient color being improperly calculated when 'True color textures' option is active
- fix invalid lightmap sometimes being used for rendering of details with alpha; fixes glass color being affected by
  shooting in glass_house.rfl (RF bug)
- fix items not being respawned after ~25 days of server uptime (RF bug)
- fix players' pings being improperly calculated after ~25 days of server uptime (RF bug)
- fix compatibility of Crash Handler module with Windows XP and Vista
- fix infinite loop when failed to load Bink video (RF bug)
- fix memory leak when trying to load non-existing Bink video (RF bug)
- fix crash caused by explosion near dying player-controlled entity (RF bug)
- fix unwanted fire after weapon switch from weapon with impact delay (RF bug)
- fix wall-peeking (RF bug)
- fix weapon being auto-switched to previous one after respawn even when auto-switch is disabled (RF bug)
- fix swap_assault_rifle_controls cvar issues with stopping the fire and shooting from vehicles
- fix team scores in TDM
- fix auto-detection of Steam based Red Faction installation directory
- fix crash if camera cannot be restored to first-person mode after cutscene (RF bug)
- fix handling of alpha-only (A8) texture format when 32-bit textures are used
- fix switch weapon UI resetting fire wait timer without checking old value (RF bug)
- fix crash when particle emitter allocation fails during entity ignition (RF bug)
- fix possible buffer overflow in console input buffer (RF bug)
- fix possible server side crash when kicking a player using rcon (RF bug)
- fix alpha draw order issues in Hendrix, Generator_Small01, Generator_Small02, LavaTester01, Weapon_RiotShield meshes
  (RF bug)
- fix corona lights being visible through clutters, items, corpses (RF bug)
- fix possible 'buzzing' sound in multi-player game if some players are in water (RF bug)
- fix dedicated server crash when loading level that uses directional light (RF bug)
- fix heap corruption when loading a bitmap with corrupted header (RF bug)
- fix stack corruption when loading a corrupted packfile (RF bug)

[@GooberRF](https://github.com/GooberRF)
- add textures for big HUD

Version 1.4.1 (released 2019-12-07)
-----------------------------------
[@rafalh](https://github.com/rafalh)
- add 'skip_cutscene_bind' command allowing to change the control used for skipping cutscenes (by default Multiplayer
  Stats - TAB)
- fix crash after exiting administration with Gryphon (regression)
- fix crash when joining Pure Faction servers (regression)

Version 1.4.0 (released 2019-12-04)
-----------------------------------
[@rafalh](https://github.com/rafalh)
- add free camera spectate mode support
- add vote system (server-side)
- rework fix for sticking to the ground when jumping - now it is based on PF code (by Trotskie) - should fix free-fall
  animation bug in multi-player and occasionally sticking to the ground in some levels
- add 'map_ext' command for extending round time (server-side)
- increase precision of output from 'ms' command
- add 'show_invisible_faces' subcommand in 'debug' command
- make sure log file is not spammed by errors happening every frame
- allow cursor movement outside of game window when in menu
- slightly optimize screenshot capturing
- add optional hit-sounds in dedicated server
- add 'map_rest', 'map_next', 'map_prev' commands
- add optional Win32 native console support in dedicated server mode
- remove stripping of '%' character in chat messages
- make sure required registry values are always created on game launch
- improve FPS limit accuracy
- add item replacements support in dedicated_server.txt
- add default player weapon class and ammo override support in dedicated_server.txt
- add 'pctf' level name prefix support (server-side)
- reset fpgun animation when player dies
- sync kills/deaths statistics when joining to Pure Faction servers
- reduce launcher size and allow building it on Linux after replacing MFC by Win32++ library
- skip processing of non-damaging particles on a dedicated server (optimization)
- improve particles simulation performance
- delete projectiles when they reach bounding box of the level (should fix playing space levels with huge amount of
  people)
- stop distant sounds when sound pool is full and a new sound is being started (should fix sounds sometimes stoping
  working when playing multiplayer with a lot of players)
- sort items and clutter by mesh to improve performance
- change cutscene skip control to Multiplayer Stats to avoid unintended skipping
- add control name in cutscene skip hint message
- increase entity simulation max distance (fixes far entities not being animated even when moving)
- add support for players_request PF packet (used by online server browser)
- fix VRAM leak on level load caused by font textures (RF bug)
- fix occasionally getting stuck on jump pads on high FPS
- fix 'debug' command not flushing geometry cache when disabling flags
- fix dedicated server crash when loading level with screens
- fix submarine exploding bug if L5S3 level was loaded using 'level' command
- fix killed glass restoration from a save file
- fix very long startup on Windows XP in some hardware configurations
- fix crash when saving/loading custom levels with a lot of objects
- fix debris object pool (used for ejected shells) easly getting exhausted when local player is dead
- fix loading images with color palette in 32-bit mode
- fix default player weapon being incorrect in listen server after playing on a modded server
- fix crash during texture load if it allocation in RAM fails
- fix RAM leak if texture creation by D3D fails
- fix cutscene cinema bars when MSAA is enabled (regression)
- fix improper alpha sorting for Invulnerability Power-up items (RF bug)
- fix flee animation on steep ground for AI controlled characters on high FPS

Version 1.3.0 (released 2019-05-07)
-----------------------------------
[@rafalh](https://github.com/rafalh)
- enable mip-mapping for textures bigger than 256x256
- change maximal FPS limit to 240
- speed up server list refreshing
- put not responding servers at the bottom of server list
- add linear pitch option (stops mouse movement from slowing down when looking up and down)
- fix bullet collision testing if mover is in the line of the shot
- add mod selector in launcher
- add "Keep launcher open" option
- increase resolution of monitors and mirrors
- change screen-shake emulated FPS to 150 to match PF default FPS
- fix invalid player entity model when undercover (RF bug)
- fix decal fade out effect (RF bug)
- open server list menu instead of main menu when leaving multiplayer game (affects level download too)
- optimize Flamethower rendering
- optimize particles and HUD rendering by reducing number of draw-calls (both in game and level editor)
- optimize rendering of railgun and rocket launcher scanners by using different back buffer capture technique
- optimize glare rendering
- use hardware vertex processing in game and level editor (optimization)
- reduce number of draw-calls when rendering lines in level editor (optimization)
- properly handle Team property in Spawnpoint object in TeamDM game (server-side) - improves PF compatibility
- client-side/solo/teleport triggers handling (server-side) - improves PF compatibility
- handle trigger team property (server-side) - improves PF compatibility
- fix 'Orion bug' - default 'miner1' entity spawning periodically on clients (server-side)
- fix beeping every frame if chat input buffer is full
- apply proper chat input limits client-side so PF server does not kick the sender
- preserve password case when processing rcon_request command (server-side)
- fix possible crash when loading a corrupted save file
- block creation of corrupted save files when cutscene starts
- allow skipping cutscenes by pressing jump key
- fix time synchronization on high FPS in cutscenes
- fix glares being visible through characters in some cutscenes
- add 'findlevel' command as alias for 'findmap'
- add 'map' command as alias for 'level'
- allow 'level' command outside of multiplayer game and remove now redundant 'levelsp' command
- add 'show_enemy_bullets' command for toggling enemy bullets visibility (configuration is persisted) - it was always
  enabled in previous versions
- add persisting of volumetric lights (glares) configuration changed by 'vli' command
- add 'fullscreen' and 'windowed' commands
- fix "Buffer overrun" message being displed in RED (level editor) when too many objects were selected
- optimize displaying selected objects in log view in RED (level editor)
- add 'debug' command for enabling RF built-in debugging features
- add 'playercount' command
- fix multiple security vulnerabilities
- stability improvements
- a lot of code was rewritten into modern C++

Version 1.2.1 (released 2017-08-15)
-----------------------------------
[@rafalh](https://github.com/rafalh)
- added high resolution scopes
- fixed camera shake dependence on FPS (e.g. for Assault Rifle)
- fixed Level Sounds option not working in most levels
- fixed Stretched Window Mode not using full screen if choosen framebuffer resolution was lower than screen
  resolution
- fixed Bink videos not working when True Color textures are enabled
- added Drag&Drop support in Level Editor for opening RFL files
- added auto-completition with TAB key for console commands: level, kick, ban, rcon
- improved crash reporting functionality
- adjust game configuration (default weapon, clip size, max ammo) based on packets from server (improves gameplay
  on highly modified servers like Afaction)
- fixed game crash when level geometry is highly modified by GeoMod and has too many vertices
- speed up game startup
- other stability improvements

Version 1.2.0 (released 2017-05-10)
-----------------------------------
[@rafalh](https://github.com/rafalh)
- added running and jumping animations in Spectate Mode
- added Rocket Launcher scanner rendering in Spectate Mode
- fixed Spectate Mode target entity being rendered (visible when player looks down)
- fixed keyboard layout for QWERTZ and AZERTY keyboards (automatic detection)
- added option to disable level ambient sounds (in launcher or by levelsounds command)
- added Game Type name to Scoreboard
- added fast show/hide animations to Scoreboard (configurable in launcher)
- added 'findmap' command
- fixed improper rendering after alt-tab in full screen (especially visible as glass rendered only from one side)
- fixed cursor being not visible in menu when changing level
- hidden client IP addresses in server packets
- fixed compatibility with old CPUs without SSE support
- removed error dialog box when launcher cannot check for updates
- changed chatbox color alpha component
- added small rendering optimizations
- other minor fixes

Version 1.1.0 (released 2017-02-27)
-----------------------------------
[@rafalh](https://github.com/rafalh)
- improved loading of 32 bit textures (improves quality of lightmaps and shadows)
- launch DashFaction from level editor (editor must be started from DF launcher)
- improved Scanner resolution (Rail Gun, Rocket Launcher, Fusion Launcher)
- added alive/dead indicators in Scoreboard
- added truncating text in Scoreboard if it does not fit
- added Kills/Deaths counters in Scoreboard
- fixed console not being visible when waiting for level change in Multiplayer (RF bug/feature)
- changed font size for "Time Left" timer in Multi Player
- hackfixed submarine exploding in Single Player level L5S3 on high FPS (RF bug)
- fixed bouncing on low FPS
- added support to setting custom screen resolution in Launcher Options (useful for Windowed mode)
- changed default tracker to rfgt.factionfiles.com
- stability fixes

Version 1.0.1 (released 2017-02-07)
-----------------------------------
[@rafalh](https://github.com/rafalh)
- fixed monitors/mirrors in MSAA mode
- fixed aspect ratio in windowed mode if window aspect ratio is different than screen aspect ratio
- fixed left/top screen edges not rendering properly in MSAA mode
- fixed right/bottom screen edges being always black due to bug in RF code
- fixed water waves animation on high FPS (with help from Saber)
- fixed invalid frame time calculation visible only on very high FPS
- player name, character and weapons preferences are no longer overwritten when loading game from save
- fixed exiting Bink videos by Escape
- other stability fixes
- launcher icon has higher resolution

Version 1.0.0 (released 2017-01-24)
-----------------------------------
[@rafalh](https://github.com/rafalh)
- Spectate Mode
- launcher GUI
- DirectInput support
- windowed and stretched mode support
- support for country specific game edition (German and French)
- added level author and filename information on scoreboard
- fixed jump, hit-screen and toggle console animations on high FPS
- added checking for new Dash Faction version in launcher
- fixed multiple Buffer Overflows in RF code (security)
- added "ms" command for changing mouse sensitivity
- added "vli" command for disabling volumetric lightining
- changed default sorting on Server List to player count

Version 0.61
------------
[@rafalh](https://github.com/rafalh)
- added widescreen fixes
- enabled anisotropic filtering
- enabled DEP to improve security
- implemented passing of launcher command-line arguments to game process

Version 0.60
------------
[@rafalh](https://github.com/rafalh)
- use exclusive full screen mode (it was using windowed-stretched mode before)
- check RF.exe checksum before starting (detects if RF.exe has compatible version)
- added experimental Multisample Anti-aliasing (to enable start launcher from console with '-msaa' argument)
- improved crashlog
- added icon

Version 0.52
------------
[@rafalh](https://github.com/rafalh)
- use working directory as fallback for finding RF.exe

Version 0.51
------------
[@rafalh](https://github.com/rafalh)
- first public release
