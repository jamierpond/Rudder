> This is a vibe-coded app for my personal productivity, it is not intended for other people or to represent great engineering work. Use at your own risk!

<p align="center">
  <img src="Assets/Icon/Icon.png" width="160" alt="Rudder icon: a cow-spotted jet on a black tile">
</p>

<h1 align="center">Rudder</h1>

An fzf-style app switcher for macOS and Windows. Hit **⌥Space** (**Alt+Space**
on Windows), type, **Enter**. The panel appears instantly over everything,
filters running apps (and their windows, and installed apps that aren't
running) as you type, and brings the selection to the front behind it while
you type. **⌥`** (**Alt+`**) jumps back to where you were before, and keeps
walking back on each press. **⌃Tab** (**Ctrl+Tab**) works like cmd-tab over
the panel's resting list: hold Control, tap Tab to walk down the recent apps,
panes and tabs, and let go to switch.

Drawn with eacp's GPU component tier (one `ComponentHost`), no web view.

## Build and run

Needs [just](https://github.com/casey/just), CMake 3.31+, Ninja and Node: each
recipe runs a Node script in `scripts/`. On Windows also Visual Studio with
the "Desktop development with C++" workload.

```sh
just build   # configure + build with Ninja (deps via lockstep, pinned in lockstep.lock)
just run     # build, quit any running Rudder (macOS: and reset its dev Accessibility grant), open it
just test    # unit tests
just install # Release build into ~/.local/libexec/rudder/Rudder.app (macOS) or
             # %LOCALAPPDATA%\Programs\Rudder with a Start Menu shortcut
             # (Windows), then start it so it starts at login from there.
             # On macOS it is the line-coverage build for now (see below)
just install-without-coverage  # the same install, without line coverage
just update-deps  # move eacp and the other branch-pinned deps to their branch heads and rewrite lockstep.lock
```

For now `just install` on macOS installs a build with line-coverage counters
(PondDev's `POND_LINE_COVERAGE`, built with clang in `build-coverage/`), so the
features nobody uses can be found. It keeps a copy of the old and new programs
each time, because counts map to lines only through the program that wrote
them. `just coverage-report` prints the files and functions that never ran in
any kept build, largest first, and writes an HTML per-line view;
`just coverage-reset` deletes the counts and kept programs. Counts are in
`~/Library/Application Support/pond/Rudder/coverage/`.
`just coverage-collect-from-host user@host` copies another Mac's counts here,
and the report then includes them.

`just install` needs no Apple certificate on macOS: it signs with a
self-signed "Rudder Local Signing" identity it makes once in its own keychain.
The signature stays the same between installs, so the Accessibility grant
survives reinstalling.

### Dogfood cycle: install the moment it builds

Jamie runs the installed Rudder all day, so a change only exists once it is
installed. The cycle must be extremely fast: write the change, `just test`,
commit, push, `just install`, in that order, immediately, every time. Never
leave a built change sitting in `build-release/`, and never wait to be asked
to install. `just install` quits and relaunches the running Rudder; that is
expected and wanted. The same goes for agents working in this repo: install as
soon as the change is written.

Rudder is an agent app: no Dock icon or taskbar button, a menu-bar / tray icon
(Open, Settings…, on macOS Permissions… and Reset all permissions…, Quit), and it registers itself to start at login (on Windows
under `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`). Launching it again
while it runs opens the panel.

## Permissions

Windows needs none: any app may read and raise another's windows, so there is
no grant to ask for and the unlock overlay never shows.

On macOS, Accessibility, for the live preview, window rows and the keyboard while the
panel is up. Without it the panel shows an unlock overlay: drag the Rudder
icon into System Settings › Privacy & Security › Accessibility and switch it
on. Every dev build is ad-hoc signed with a new cdhash, so `just run` resets
Accessibility and Screen Recording first. The grants belong to the bundle id
`audio.pond.rudder`, which dev builds share with the installed Rudder, so
`just run` resets the installed Rudder's grants too.

On macOS, Screen Recording, for the preview snapshots: while the panel is up,
Rudder shows a captured image of the selected window at its place behind the
panel, and never brings the real window forward. macOS asks for the grant the
first time a preview needs it, and gives it to a running Rudder only after a
relaunch. Without it the panel works the same with no snapshots; the footer
says so, and a button in the preview pane opens the Permissions… panel.

The Permissions… panel (tray menu) lists both grants with their live state.
It sets each one up, resets them all, and relaunches Rudder after a reset or
after its Screen Recording button opened System Settings. From a shell,
`Rudder --reset-permissions [service]` runs `tccutil reset <service>` (All
when left out) for Rudder's bundle id.

## Keys

| macOS | Windows | |
|---|---|---|
| ⌥Space | Alt+Space | open / close the panel (rebindable) |
| ⌥\` | Alt+\` | go back (rebindable) |
| ⌃Tab, ⌃⇧Tab | Ctrl+Tab, Ctrl+Shift+Tab | cycle: opens the panel on the previous row; each further Tab moves down (Shift: up), wrapping round; letting go of Control switches. In a panel opened with ⌥Space it only moves (rebindable) |
| ⌃⌘Y ⌃⌘U ⌃⌘I ⌃⌘O ⌃⌘P | Ctrl+Alt+Y … Ctrl+Alt+P | jump straight to slot 1 to 5, no panel (rebindable in the settings file) |
| ⌃⇧⌘Y … ⌃⇧⌘P | Ctrl+Alt+Shift+Y … Ctrl+Alt+Shift+P | put where you are in that slot; with the panel up, the selected row (rebindable in the settings file) |
| ↑ ↓, ⌃N ⌃P | ↑ ↓, Ctrl+N Ctrl+P | move |
| Enter | Enter | switch (launches a closed app, focuses a window row) |
| Esc | Esc | close and put the screen back |
| ⌃Q | Ctrl+Q | quit the selected app (rebindable) |
| ⌘D | Ctrl+D | favourite / unfavourite the selection (rebindable) |
| ⌃R | Ctrl+R | rename the selected pane or tab: Enter saves, Esc cancels, an empty name clears it (rebindable) |
| ⌃W ⌃U ⌃K ⌃A ⌃E ⌃B ⌃F ⌃H ⌃D, ⌥B ⌥F ⌥⌫ | the same with Ctrl and Alt | readline editing |

On Windows, Alt+Space normally opens the focused window's menu (Restore, Move,
Close…). That menu is the app's own reaction to the key rather than a
registered hotkey, so Rudder's RegisterHotKey takes the chord before any app
sees it. Only another app that registered it first (PowerToys Run, say) wins;
Settings then says so, and you can pick another chord.

## Recent work and renames

With nothing typed, the list is the running apps and favourites by when you
last used them, with the panes and tabs you used in the last 36 hours (at
most six) among them. An app whose panes or tabs are listed isn't listed again
as an app, typed query or not. Rudder learns that from what you do, not only from what
you pick in the panel: every app activation, and every time a provider's
focused context changes while its app is in front. A context that stays
focused for 5 seconds also earns a quarter of a pick's frecency, so the
panes you work in rise when you type.

A context is remembered by its repository and git branch (else its
directory), not by the provider's id, so a new shell on the same branch of a
repo and the unopened place for it are one thing. That's also what a rename (⌃R) sticks to: the name becomes
the row's title, the provider's title moves to the subtitle, and typing
either finds it. Names live in Rudder's own store, so they work for every
provider.

## Slots

Five places you jump to with one chord each, no panel, like harpoon in
Neovim. ⌃⇧⌘Y puts where you are now in slot 1: the front app's focused pane or
tab if its provider reports one, otherwise the app. With the panel up it puts
the selected row there instead, and the row shows the slot's key (Y). ⌃⌘Y
then takes you there from anywhere, closing the panel if it is up. A place is
in one slot at most: putting it in another slot moves it.

A pane is remembered like a rename, by its repository and git branch (else its
directory), so the slot outlives the pane. If no pane is open there, the slot
opens the provider's unopened place for it when it lists one, and otherwise
just brings its app forward (launching it if it isn't running). A url slot
switches to a tab already showing it, or opens it; an empty slot does nothing.

On Windows Ctrl+Win+O is the On-Screen Keyboard and Ctrl+Win+P was taken too,
so the Windows defaults are Ctrl+Alt+Y to Ctrl+Alt+P (Shift added to put).
Windows treats Ctrl+Alt as AltGr, so on a layout that types a character with
AltGr+Y…P, that character can't be typed while Rudder runs.

Slots live in `~/.config/rudder.json` beside the favourites, by position, an
empty object for an empty slot:

```json
{
  "slots": [
    {"title": "Rudder main", "app": "audio.pond.cowterm",
     "repo": "/Users/me/projects/Rudder", "branch": "main",
     "directory": "/Users/me/projects/Rudder"},
    {"title": "tamber-web PRs", "url": "https://github.com/tamber-inc/tamber-web/pulls"},
    {},
    {"title": "Notes", "app": "com.apple.Notes"},
    {"title": "Projects", "path": "~/projects"}
  ]
}
```

Each slot has one of `url`, `path` or `app`; `repo` with `branch`, or
`directory`, make an `app` slot one of its panes. The chords are the
`jumpToSlot` and `putInSlot` lists (one chord per slot, in order) in the
`keybindings` document of Rudder's settings store
(on macOS `~/Library/Application Support/pond/Rudder/settings.json`); Settings
doesn't show them. Restart Rudder after editing that file.

## Favourites

Starred places you can find by typing; they take their place in the list by
when you last used them, like apps. They live in
`~/.config/rudder.json` (also shown in Settings), which Rudder reloads
whenever it changes on disk:

```json
{
  "favourites": [
    {"title": "tamber-web PRs", "url": "https://github.com/tamber-inc/tamber-web/pulls",
     "keywords": ["prs", "pulls"]},
    {"title": "Notes", "app": "com.apple.Notes"},
    {"title": "Projects", "path": "~/projects"}
  ]
}
```

Each needs a `title` and one of `url`, `app` (bundle id) or `path`; `openWith`
(bundle id) picks the app a url opens in. On Windows an app's id is its
executable's file name: `"app": "notepad.exe"`, `"openWith": "firefox.exe"`. A url that's already open in a
provider's tab (Grazer) switches to that tab instead of opening another.

The same file holds where you left the panel. Drag the handle on its top edge
to move it, its edges to resize it, and double-click the handle to put it back; Rudder
writes the result under `panel`, one frame per screen (keyed by the screen's
usable area, so a different display or arrangement starts fresh):

```json
{
  "panel": {
    "0,33 1512x949": {"x": 850, "y": 84, "width": 640, "height": 420}
  }
}
```

No `panel`, or no entry for a screen, opens the panel centred at the default
size. Each of `x`, `y`, `width` and `height` must be a number, the size above 0.
Rudder rewrites the file only when a drag or resize ends, or on a reset.

## Icons

`Assets/Icon/Source.png` is the art; `scripts/make-icons.sh` (ImageMagick 7)
turns it into the macOS app icon (`Icon.png`, Apple's 824-on-1024 grid), the
Windows `Icon.ico` (near full-bleed tile, plain silhouette at 16–48 px) and the
tray glyphs (`Tray.png` template for the menu bar, `TrayWindows.png`). The
outputs are committed; rerun the script only when the art changes.

## Debugging

- Rudder always logs to `~/Library/Logs/Rudder/rudder.log`: launch, the
  show/hide handshake, previews, activation reclaims, the back stack and
  latency (hotkey → first frame, key → frame). Over 10 MB at launch it moves
  to `rudder.log.1`. Read it first when something misbehaves.
- `RUDDER_LOG=1` mirrors the same lines to stderr.
- `Rudder --snapshot <dir>` renders the panel and the unlock overlay to PNGs.
- `Rudder --reset-permissions [service]` resets Rudder's privacy grants
  (tccutil service names such as `Accessibility` or `ScreenCapture`; All
  when left out).
- `Rudder crashes list` prints this machine's crash reports nobody has marked
  fixed, grouped by where they happened, newest first.

## Publishing contexts from an app

Apps can list their own places (tabs, sessions) in Rudder. Rudder listens for
newline-delimited JSON (see `Client/RudderProtocol.h`): on macOS on
`~/Library/Application Support/Rudder/rudder.sock`, posting the distributed
notification `rudder.started` when it starts; on Windows on a per-user named
pipe (an eacp IPC channel), keeping the named event `Local\rudder.started` set
while it runs. The `RudderClient` library does the client
side; pull in just that with lockstep:

```cmake
lockstep_add_package(NAME Rudder GIT_REPOSITORY <rudder repo> GIT_TAG main
                     OPTIONS "RUDDER_CLIENT_ONLY ON")
target_link_libraries(MyApp PRIVATE RudderClient)
```

```cpp
auto rudder = rudder::RudderClient {{"MyApp", "com.example.myapp"}};
rudder.onActivate = [](const std::string& id) { /* bring that place forward */ };
rudder.pushContexts({{"1", "Title", "subtitle", "https://..."}});
```

An app can also hand Rudder the raw materials of its own ordering, so Rudder
lists the app's rows exactly as the app's palette does. Rudder asks with
`rankingMaterialsRequest` when the app connects and on every summon; the app
answers with every input its palette ordering reads, as recorded, and Rudder
runs the same PondDev function on them (`GrazerPalette`, `CowTermPalette`):

```cpp
rudder.onRankingMaterialsRequest = [this]
{
    return std::optional {rudder::protocol::RankingMaterials {
        grazer::paletteRankingMaterialsName, Miro::toJSON(collectPaletteRankingMaterials())}};
};
```

Rudder still decides where an app's rows sit among other apps' rows and its
own: it sorts every row as it always has, then puts each app's rows, in the
places they hold, in the app's own order. An app that never answers keeps
Rudder's own order.

It reconnects when Rudder restarts and is silent when Rudder isn't running.
Grazer is the first provider. The client-only build gives the app only
`RudderClient` and `RudderProtocol`; the libraries the pond apps share
(`PondApp`, `SessionLog`, `SearchKeys`, ...) come from
[PondDev](https://github.com/jamierpond/PondDev).

## Version strings for apps

Every pond app reports one version, `<semver>+<commit>` (`0.1.0+f30059f`,
`0.1.0+f30059f.dirty` when tracked files have uncommitted changes, the semver
alone when built outside a git checkout). The function that makes it comes
with [PondDev](https://github.com/jamierpond/PondDev), the libraries every pond
app shares; see `cmake/PondVersion.cmake` there:

```cmake
pond_add_version_library(MyAppVersion)
target_link_libraries(MyApp PRIVATE MyAppVersion)
pond_add_version_test(MyApp myapp) # ctest: `myapp --version` prints "myapp <version>", exits 0
```

```cpp
#include <PondVersion.h>
std::printf("myapp %s\n", pond::getVersionString().c_str());
```

The commit is read on every build into one generated source file, so a new
commit shows after `just build` and recompiles only that file.
