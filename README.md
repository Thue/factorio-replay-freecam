# Free camera and timeline for Factorio replays

- **Timeline**: jump to any moment of a replay, forward and back. Mark moments and give them names.
- **Free camera**: look around freely while the replay runs: other parts of the base, other planets, platforms.
- **Share** a replay with checkpoints in it: others can jump there at once.

The replay itself is not affected.

Tested with Factorio **2.1.28** and **2.0.77** (Space Age), on Linux and Windows. The timeline was also tested with
2.0.64, 2.0.72, 2.0.76 and 2.1.8 on Linux and 2.0.76 on Windows. The Steam version: 2.0.76, 2.0.77 and 2.1.28 on Windows;
only the camera with 2.0.77 on Linux. Other 2.0 and 2.1 versions may work; if the timeline does not, the program says so, and the camera still works.
This is an unofficial tool, not made or supported by Wube.

## Use

Download the archive for your system from
[Releases](https://github.com/Thue/factorio-replay-freecam/releases) and unpack the whole archive anywhere.

**Windows**: run `factorio-freecam.exe`. It finds Factorio in Steam by itself. Otherwise it asks the first time where
`factorio.exe` is (in `bin\x64` of the Factorio folder). It needs the `factorio.pdb` that comes with the game in the same folder.
To use another Factorio, drop its folder on the program, or give the path: `factorio-freecam.exe "D:\factorio 2.0"`.

**Linux**: run `./factorio-freecam`, or `./factorio-freecam path/to/factorio`.

**Steam**: start Factorio with this program, not from Steam. It is in `steamapps/common/Factorio` in the
Steam library. If Steam is not running, the game says so and works anyway.

Then start a replay as usual: Load game -> play button on the save. Only saves with a replay have this button (a setting when a
new map is made). The timeline appears at the bottom of the screen. Start the game normally when you are not watching replays.

**A replay from somebody else**: drop the file on `factorio-freecam.exe`, or run `./factorio-freecam replay.zip` (needs python3). This puts
it in your saves. Factorio only plays a replay in the version it was recorded with and with the same mods. If you have
another version, the program tells you which one is needed. In Steam: right click on Factorio -> Properties -> Game
Versions & Betas. Steam has only some of the old versions; factorio.com has all of them.

**Try it with a world record**: [RSNG_WR_3_13_49_demo.zip](https://github.com/Thue/factorio-replay-freecam/releases/download/v1.1/RSNG_WR_3_13_49_demo.zip)
(216 MB) is the RSNG+ world record of 3:13:49, shown with the runner's permission. Checkpoints are included, so you can jump around in it at once. Open it as described
above; do not unpack it. It needs Factorio **2.0.77** with Space Age.

Windows shows "Windows protected your PC" the first time, because the program is new and not signed: click
"More info" and then "Run anyway". Microsoft Defender itself found nothing wrong in our test. The program
works by loading a library into the game, which some other antivirus programs may dislike. If you would
rather not run the binaries, build them yourself (see below).

## Timeline

| Input | Action |
|---|---|
| click on the timeline | go there |
| F9 / F10 | 10 seconds back / forward; with Shift 1 minute; with Ctrl the previous / next checkpoint |
| F7 | mark this moment: the replay pauses, type a name, then Enter (Escape: no mark). With the mouse on a mark: change its name |
| Shift+F7 | remove the mark under the mouse, or at this time |
| Ctrl+Shift+F9 / F10 | previous / next mark |
| F8 | hide / show the timeline |

While a replay plays, a checkpoint (a save) is made every minute of the replay, or less often if they would not fit in the
limits below. A jump loads the last checkpoint before that moment
and simulates the rest. The lighter parts of the timeline have checkpoints: jumps there take seconds. The first jump far
ahead has to simulate everything until there, which can take long for a large base; after that it is quick too. For a long
run: click near the end and leave it alone for a while. After a slow jump the replay waits until you click or press Space.

On Linux the checkpoints are saved in the background, by a copy of the game that needs some memory for a few seconds (about
1 GB extra for a very large base). On Windows the game stops for a moment for each one.

**Sharing**: "Share..." above the timeline (move the mouse there) saves a copy of the replay with some checkpoints in it.
You choose how many. The moments you marked are always included. It is a normal save, also for people without this program; with it, they
can jump to these moments at once. Checkpoints from somebody else are only used for their file, never for your own copy of the same
replay. They could show something that never happened, so to verify a run, play it from the start without them.

**Disk space**: checkpoints of a large run take many GB: at most 20 GB for each replay, and 5 GB of the disk always stay
free. Above the timeline you see how much is used; click there to open the folder (`replay-checkpoints`, next to your
saves). Nothing is deleted automatically: delete what you do not need any more. Your marks are in the same
folders, in `marks.txt`: keep that file if you want to keep them. Your own saves are never changed.

Environment variables: `SEEK_MAX_GB` (20) and `SEEK_FREE_GB` (5), the limits above; `SEEK_EVERY` (60), seconds between
checkpoints; `SEEK_DIR`, another folder for them; `SEEK_WAIT` (3), wait for Space after jumps that took longer (seconds, `never` or
`always`); `SEEK_FORK=0`, do not save in the background (Linux).

## Camera

| Input | Action |
|---|---|
| WASD / arrows | move the camera (detaches it from the player); Shift = 3x faster |
| right or middle mouse drag | move the camera |
| mouse wheel | zoom (while detached) |
| point at something | show its info panel on the right: contents of chests and platform hubs, recipes, status (while detached) |
| M | toggle map view (while detached) |
| click in the Surfaces list (top left) | go to that planet or platform |
| Page Up / Page Down | previous / next surface (planets, platforms) |
| Home | jump to the player, stay detached |
| E | show / hide what belongs to the player: windows, held item, placement preview, cursor messages, damage flash, info panel and overlays of what the player points at, remote view frame (hidden by default while detached) |
| F | toggle between following the player and free camera |

The Surfaces list is shown as soon as there is more than one surface. Its "Add space platform" and
space map buttons do nothing.

The normal replay controls (speed, player selection) still work. The minimap
follows the free camera, on other surfaces too; areas the player's force has not charted are black.
The quickbar, shortcut bar and research panel keep showing the recorded player's. While that player is
in remote view, the "Add tag" / "Add ping" buttons under the minimap appear too.

Environment variables: `FREECAM_SPEED` (pan speed in pixels/s, default 1200),
`FREECAM_DRAG_SCALE` (default 1; set it if dragging does not track the cursor on a scaled display).

## How it works

A library is loaded into the game: with `LD_PRELOAD` on Linux, by `factorio-freecam.exe` on Windows. No
game file or save is changed. It finds these functions by name, in the symbol table of the Linux binary or
in `factorio.pdb` on Windows, and hooks them in memory (some have other names or are split differently on
Windows, see `src/win_init.h`):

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
- `BlueprintLibrary::onPlayerJoinGame` marks the player's blueprint library as not yet synchronised, and the recorded
  synchronisation is at the start of the replay. One instruction of it is left out while a checkpoint is loaded.
- `GuiRenderer::prepare` draws the timeline with the game's own functions and font.
- Shared checkpoints are in the save as `replay-checkpoints/checkpoints.zst` (compressed together with
  [zstd](https://github.com/facebook/zstd), in `src/seek/zstd`), which the game ignores.

### Camera

The simulation runs from the recorded inputs and never reads this value. Biters, platform hubs
etc. therefore behave as they did for the recorded player, not as if you were standing there.

A mod cannot do this: replays ignore live input, and adding a mod invalidates the replay.

## Limits

- Windows and Linux on x86-64 only, no macOS.
- A replay has to be played in the version and with the mods it was recorded with. This is a limit of Factorio.
- The timeline makes checkpoints of what your game simulates. If a replay goes wrong there ("desync"), it says so.
- When Factorio shows its victory window, a jump past it waits until you close that window.
- A Factorio update can break it. If functions are missing or look different it says so and the game runs
  normally. On Windows the data layout is read from `factorio.pdb`. On Linux a changed layout would
  not be detected and could crash the game.
- On Windows, messages go to `replay_freecam.log` next to the program.
- Areas the game never generated are black.

## Build

Linux: `make` (needs gcc and g++). Release archives for both systems, on Linux:
`python3 -m venv v && . v/bin/activate && pip install ziglang==0.17.1 && make dist`. The published archives are built from this source by GitHub
(`.github/workflows/release.yml`).
