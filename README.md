# Free camera and timeline for Factorio replays

- **Timeline**: jump to any moment of a replay, forward and back. Mark moments and give them names.
- **Free camera**: look around freely while the replay runs: other parts of the base, other planets, platforms.
- **Play from here**: open a copy of any moment as a real game, look at everything or play on, and go back to the replay.
- **Share** a replay with checkpoints in it: others can jump there at once.

Tested with Factorio **2.1.28** and **2.0.77**, on Linux and Windows, also with Steam. Other 2.0 and 2.1 versions may work;
if the timeline does not, the program says so, and the camera still works.
This is an unofficial tool, not made or supported by Wube.

## Use

Download the archive for your system from [Releases](https://github.com/Thue/factorio-replay-freecam/releases)
(`...-windows.zip` or `...-linux.tar.gz`) and unpack the whole archive anywhere.

**Windows**: run `factorio-freecam.exe`. Windows shows "Windows protected your PC" the first time, because the program is new and not
signed: click "More info" and then "Run anyway". The program finds Factorio in Steam by itself. Otherwise it asks where `factorio.exe` is
(in `bin\x64` of the Factorio folder). To use another Factorio, drop its folder on the program: it remembers that one.

**Linux**: run `./factorio-freecam`. If it does not find Factorio: `./factorio-freecam path/to/factorio`.

**Steam**: start Factorio with this program, not from Steam. If Steam is not running, the game says so and works anyway.

**Watch a replay**: Load game -> select the save -> the small play button above the picture. The button is only there if "Record
replay" was on when the map was made. The timeline appears at the bottom of the screen.

Factorio only plays a replay in the version it was recorded with and with the same mods. To change the version in Steam: right click on
Factorio -> Properties -> Game Versions & Betas. Steam has only some of the old versions; factorio.com has all of them.

**A replay from somebody else**: drop the file on `factorio-freecam.exe`, or run `./factorio-freecam replay.zip` (needs python3). This puts
it in your saves and starts Factorio; then open it as above. If it needs another version of Factorio, the program tells you which one.

**Try it with a world record**: [RSNG_WR_3_13_49_demo.zip](https://github.com/Thue/factorio-replay-freecam/releases/download/v1.4/RSNG_WR_3_13_49_demo.zip)
(227 MB) is the RSNG+ world record of 3:13:49, with checkpoints and their pictures, so you can jump around in it at once. Do not unpack it; open it as
described in "A replay from somebody else" above. It needs Factorio **2.0.77** with Space Age.

## Timeline

| Input | Action |
|---|---|
| click on the timeline | go there |
| F9 / F10 | 10 seconds back / forward; with Shift 1 minute; with Ctrl the previous / next checkpoint |
| , / . (right of M) | one tick (1/60 second) back / forward, and pause; with Shift 5 ticks, with Ctrl 60 (one second) |
| Shift+F8 | hide / show the buttons for single ticks |
| F7 | mark this moment: the replay pauses, type a name, then Enter (Escape: no mark). With the mouse on a mark: change its name |
| Shift+F7 | remove the mark under the mouse, or at this time |
| Ctrl+Shift+F9 / F10 | previous / next mark |
| F8 | hide / show the timeline |

While a replay plays, the program saves a checkpoint every minute of the replay, or less often if the disk space is limited. A jump
loads the last checkpoint before that moment and simulates the rest. The lighter parts of the timeline have checkpoints: jumps there
take seconds. The first jump far ahead has to simulate everything until there, which can take long for a large base. For a long
run: click "Prepare all..." above the timeline (move the mouse there) and leave it alone for a while. It makes the checkpoints for the whole replay. After a slow jump the replay is paused: press Space or click the message to go on.

With the mouse on the timeline you see a picture of that moment, if there is a checkpoint near it. Going one tick back can take some
seconds with a large base, as the game cannot run backwards: it loads a checkpoint and simulates up to there.

On Windows the game stops for a moment for each checkpoint. On Linux they are saved in the background, which needs up to about 1 GB
more memory for a large base.

**Right after your own run**: your autosaves are checkpoints too. When you open a replay, the program looks in your saves folder for
autosaves and other saves of the same run, and you can jump there at once, without simulating everything first. For a speedrun:

- Turn on autosaves in Factorio's settings, every 5 or 10 minutes. For a very large base choose a shorter time: jumps are then faster.
- Factorio only keeps the last 3. To keep more, close Factorio and set `autosave-slots=100` in `config.ini`, without the `;` in front. The
  file is in `%appdata%\Factorio\config` on Windows and in `~/.factorio/config` on Linux, or in `config` in the game's folder if you use the zip version.
- Save at the end, and open the replay once before your next runs: the program then copies the autosaves, which Factorio overwrites sooner or later.

**Play from here**: a replay does not let you open the player's inventory, see circuit conditions, or watch the production statistics. Click "Play from here" above the timeline (move
the mouse there) and the game opens a copy of this moment as a real game. You are the player who was shown. Time stands still at first,
so you can look at everything; "Let time run" at the top of the screen lets you play on. "Back to the replay" goes back to the same moment, paused.

- The copy is thrown away when you leave it, and there are no autosaves in it. To keep it, save it in the game's menu, under a new name.
- There are no achievements in the copy, nor later in a game saved from it.
- In a replay with several players you are alone: the others are offline. If you save the copy and load it later, Factorio
  gives you a new character, as in any multiplayer game in which you did not take part.

**Sharing**: "Share..." above the timeline (move the mouse there; it appears when there are checkpoints) saves a copy of the replay with
some checkpoints in it. You choose how many. The moments you marked are always included. People who have this program can jump to those
checkpoints at once. For everybody else it is a normal save with a normal replay.

**Disk space**: checkpoints of a large run take many GB: at most 20 GB for each replay, and 5 GB of the disk always stay
free (you can change both, see [Settings](#settings)). Move the mouse to the timeline to see how much is used; click "Open folder" there to see the files
(`replay-checkpoints`, next to your saves). Nothing is deleted automatically: delete what you do not need any more. Your marks are in the same
folders, in `marks.txt`: keep that file if you want to keep them. Your own saves are never changed.

## Camera

| Input | Action |
|---|---|
| WASD / arrows | move the camera, which then no longer follows the player ("detached"); Shift = 3x faster |
| right or middle mouse drag | move the camera |
| mouse wheel | zoom (while detached) |
| point at something | show its info panel on the right: contents of chests and platform hubs, recipes, status (while detached) |
| M | toggle map view (while detached) |
| click in the Surfaces list (top left) | go to that planet or platform |
| Page Up / Page Down | previous / next surface (planets, platforms) |
| Home | jump to the player, stay detached |
| E | show / hide the player's own windows, held item, messages and overlays (hidden by default while detached) |
| F | toggle between following the player and free camera |

The Surfaces list is shown as soon as there is more than one surface. Its "Add space platform" and
space map buttons do nothing.

The normal replay controls (speed, player selection) still work. The minimap follows the free camera too. Areas that the game never
generated are black, on the minimap also those that the player has not charted.

## Settings

These are environment variables. On Linux put them in front of the command: `SEEK_MAX_GB=50 ./factorio-freecam`. On Windows open a
command prompt, run for example `setx SEEK_MAX_GB 50`, close that window, and start the program again. This stays set until you change it.

| Variable | Default | Meaning |
|---|---|---|
| `SEEK_MAX_GB` | 20 | most disk space for the checkpoints of one replay, in GB |
| `SEEK_FREE_GB` | 5 | disk space that checkpoints leave free, in GB |
| `SEEK_EVERY` | 60 | seconds of the replay between checkpoints |
| `SEEK_DIR` | `replay-checkpoints`, next to your saves | folder for the checkpoints |
| `SEEK_WAIT` | 3 | after a jump that took longer than this many seconds, the replay is paused until you press Space. Also `never` or `always` |
| `SEEK_PICTURES` | 1 | save a picture with each checkpoint, for the timeline. 0 turns this off |
| `SEEK_FORK` | 1 | Linux: save checkpoints in the background. 0 turns this off |
| `FREECAM_SPEED` | 1200 | speed of the camera with the keys, in pixels per second |
| `FREECAM_DRAG_SCALE` | 1 | change this if dragging with the mouse does not follow the cursor on a scaled display |
| `FACTORIO_DIR` | found automatically | only on Linux: folder of the Factorio to start. On Windows, drop that folder on the program instead |

## How it works

This cannot be a normal mod: a replay ignores live input, and only plays with exactly the mods it was recorded with.

Instead, a library is loaded into the game: with `LD_PRELOAD` on Linux, by `factorio-freecam.exe` on Windows. No
game file or save is changed. The library finds the game's functions by name, in the symbol table of the Linux binary or
in `factorio.pdb` on Windows, and hooks them in memory. Some have other names or are split differently on
Windows, see `src/win_init.h`.

### Camera

The simulation runs from the recorded inputs and never looks at where our camera is. Biters, platform hubs
etc. therefore behave as they did for the recorded player, not as if you were standing there. These functions are hooked:

- `ReplayGui::logic` runs only during a replay, so it tells us when to be active.
- `GameView::calculateSurfaceView() const` returns the surface, position and zoom to draw.
  We replace that return value.
- `GameView::loadGuiForController` builds the window for whatever the player opened. We skip it while
  windows are hidden, like the game does when "Show GUI" is off. It runs after the simulation has
  handled the "open" action, so a platform hub is still sorted when the player opens it.
- These only draw things, and are skipped under the same condition:
  `CursorDrawer::draw` and `GameControllerCursorDrawer::draw` (held item),
  `BuildingRenderer::prepareBuildingInGame` and `BlueprintChartRenderer::prepare` (held blueprint or
  building, in the world and on the map), `GameAdapter::showGuiFlyingText` (messages at the cursor)
  and `PlayerDamageRenderer::render` (red flash when the player is hurt),
  `CursorRenderer::renderPlayerCursor` (brackets around the hovered entity) and
  `ChartRenderer::drawCursorStackVisualization` (coverage of the held item on the map).
- `SelectedInfoRenderer::update` (info panel on the right) gets the entity under your mouse instead of the player's, and
  `RenderParametersPlayerContext::fill` gives the renderer no held or hovered entity, so that e.g. the
  robot network is not drawn. The player's own state is not changed.
  While the camera is free we also set the renderer's "see everything" flag there. Otherwise the game
  draws the map instead of the world outside radar range whenever the player is in remote view.
- `GameView::getMapPosition` is how the game converts your mouse position each frame; we remember the
  result and look up the entity there with `EntitySelector::deduceSelectedEntity`, using an empty
  selector instead of the player's. It only searches, so nothing in the simulation changes.
- `RemoteControllerView::update`: when the player enters remote view, we make the GUI area full screen
  as in other views and hide the frame. To show it again we ask the game to rebuild the view.
- `RemoteControllerView::shouldShowMinimap` keeps the minimap while the player has the map open.
- `MinimapBase::paint` gets the position to show as an argument and asks `MinimapGui::getSurface` for
  the surface. For the main minimap we substitute the camera's; maps of trains and stations are untouched.
- `SurfaceList` is the game's own list, normally shown only in remote view. We create one for the replay
  and hook `showSurface`, so that a click moves our camera instead of sending an action. It is removed
  in `GameView::unloadControllerView`, before the game tears down the player's GUI.

### Timeline

`src/seek/jump.cpp`, on Linux a library of its own (`replay_seek.so`), on Windows part of `replay_freecam.dll`.

- `InGame::process` runs every frame: there it makes checkpoints with the game's own `Scenario::saveAs`, and simulates
  tick by tick after a jump, like the game's own `MainTasks::runReplay`.
- A save with a replay contains the state at the start (`level-init.dat`) and the recorded inputs (`replay.dat`). For a jump
  it writes a temporary save with the state of a checkpoint as the start and the inputs from there on, and has the game
  load it with `Scenario::loadReplayFactory`. The game's checksums in the inputs stay, so a difference would be noticed.
- The player's own saves contain the same as a checkpoint. One belongs to the replay if it began with the same map and its recorded
  inputs are exactly the beginning of the replay's.
- `BlueprintLibrary::onPlayerJoinGame` marks the player's blueprint library as not yet synchronised, and the recorded
  synchronisation is at the start of the replay. One instruction of it is left out while a checkpoint is loaded.
- `GuiRenderer::prepare` draws the timeline with the game's own functions and font.
- "Play from here" saves the moment with `Scenario::saveAs` and gives it to the game's own `InLoadingGameBox`, as the "Load game" window does. While time stands still,
  `Scenario::updateStep` sees the same flag as with `game.tick_paused`. The way back is a jump with that save as the checkpoint.
- Shared checkpoints are in the save as `replay-checkpoints/checkpoints.zst` (compressed together with
  [zstd](https://github.com/facebook/zstd), in `src/seek/zstd`), which the game ignores.

## Limits

- Windows and Linux on x86-64 only, no macOS.
- If the replay itself goes wrong ("desync"), the program says so.
- When Factorio shows its victory window, a jump past it waits until you close that window.
- A Factorio update can break it. If functions are missing or look different it says so and the game runs
  normally. On Windows the data layout is read from `factorio.pdb`. On Linux a changed layout would
  not be detected and could crash the game.
- If something does not work on Windows: messages of the program are in `replay_freecam.log` next to it.

## Build

On Linux: `make` (needs gcc and g++). Release archives for both systems, also on Linux:
`python3 -m venv v && . v/bin/activate && pip install ziglang==0.17.1 && make dist`. The published archives are built from this source by GitHub
(`.github/workflows/release.yml`).
