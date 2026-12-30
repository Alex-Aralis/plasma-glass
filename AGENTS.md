# plasma-glass: notes for development

Liquid Glass Plasma Styles, the Liquid Glass effect (a KWin plugin: the glass's shape, bevel and frost, the liquid), semantic
KRunner search (EmbeddingGemma 2 on the Intel iGPU via OpenVINO) and Portage patches for KRunner, notification popups, milou,
the panel and KWin (Window Behavior's tabs). Gentoo, Plasma 6.7.6, KDE Frameworks 6.30, Qt 6.11.2, Wayland.

User docs are in README.md; this file is how to work on it. **HISTORY.md** has why things are as they are: what was tried,
measured and asked for. Search it before changing a look, a motion or a constant, and add to it afterwards; keep this file short.

Fixes for KDE's and Qt's own bugs live in kde-fixes (`~/Projects/kde-fixes`, https://github.com/Alex-Aralis/kde-fixes), one patch
per fix. A fix stock KDE or Qt needs goes there; a change plasma-glass's look or search needs stays here. Both repos' patches sit
side by side in /etc/portage/patches (they change different files), and each repo's check applies the other's with its own.

## Layout

| Path | What |
|---|---|
| `theme/liquid-glass/generate.py` | draws the three styles (`liquid-glass`, `-light`, `-dark-frost`) into `~/.local/share/plasma/desktoptheme/`, and writes the numbers the effect draws their glass with (`liquidglassrc` in each) |
| `theme/icons/`, `theme/look-and-feel/` | the start menu's app grid; the global themes that KDE's Dark Mode switch goes between |
| `kwin-effect/` | the Liquid Glass effect, a plugin of its own (below); `portage-hook.sh` rebuilds it after KWin merges |
| `tools/kwin-effect.sh` | the effect: `build` (a new id each time), `install [LIB]` (root), `reload` (the running KWin swaps it in and is asked for its `Build()`), `enable`/`disable`, `status` |
| `patches/kde-*/*/*.patch` | Portage user patches, one file per package |
| `tools/patch-dev.sh`, `tools/check-patches.sh` | edit the patches as plain files (setup, refresh, install; dev builds of single programs); check them |
| `tools/preview/` | screenshots, videos and tests on a virtual KWin display ([README](tools/preview/README.md)) |
| `tools/liquid/` | a numpy model of the liquid, checked against the real one ([README](tools/liquid/README.md)); keep `liquid.py` in step with `fluid.frag` and `runLiquid()` |
| `tools/screenprobe/screen.sh` | probes on the real screens (small, never focused; ask first): frame rates, the glass over grey |
| `search/embedsearch.py` | the search service: indexer, KRunner D-Bus runner (`local.embedsearch`), CLI; installed in `~/.local/share/embedsearch/` |
| `search/settings_index.py`, `export_model.py` | the list of System Settings' options (re-run after a Plasma upgrade); the one-time model export |
| `desktop/` | launchers, systemd and D-Bus files, settings scripts, `plasma-glass-tune.qml` (Liquid Glass Tuning), `test-notifications.sh` |

The effect:

| File | What |
|---|---|
| `liquidglass.cpp` | KWin's blur effect, kept close to upstream, with calls into the rest: which windows, the blur's passes, when to repaint |
| `glasssettings` | the style in use and its `liquidglassrc`; `~/.config/plasma-glassrc`, followed live |
| `glasswindows.cpp` | what a window's glass is this frame (`plan`), popups coming and going, the volume popup |
| `glassmotion` | motion without KWin in it: the clock, edges on springs (`LiquidGlassSkin`), bubbles and splitting off (`LiquidGlassBubble`) |
| `glassliquid` | the liquid (`runLiquid()`, `LiquidGlassPool`) |
| `glassinput.cpp` | clicks and drags on it, KRunner's `Stir()` |
| `glassoutline` | the outline as the shaders take it, and corners read off a blur region |
| `glassdraw.cpp` | drawing: the bevel pass's uniforms, `drawShaped()`, `drawSheet()` (settings windows), `drawRim()` |
| `glasspower` | on battery, and the power profile |
| `shaders/` | `outline.glsl` (the shape, shared by the next four), `onscreen_bevel` (what's behind), `window` (the glass and what's on it), `sheet` (the same for a settings window), `rim` (the light on its edge); `fluid` and `surface` (the liquid), `underlay` (its waves beneath the frost) |

A window is drawn in this order: what's behind it is copied; the liquid steps; on frosted glass its waves go into the copy; that's
blurred and drawn through the bevel; the window's content on the glass; the rim's light.

## Dev loops

- **Style:** edit `generate.py`, look with `tools/preview/krunner.sh /tmp/k.png "query"` or `panel.sh` (`STYLE=repo-light`,
  `repo-dark-frost`). Apply with `./install.sh --no-search --no-settings`.
- **The effect:** edit, then `KWIN_EFFECT=repo tools/preview/...` (it builds this checkout), then
  `KWIN_EFFECT=repo tools/preview/jumps.sh /tmp/jumps`: it must find nothing. `plasma-glass-reload-kwin` swaps the build into the
  running KWin in seconds; nothing closes.
  To see whether a change alters anything it shouldn't, record both builds with jumps.sh: it runs on a clock of its own, so the
  frames can be compared one by one.
- **Patches:** `tools/patch-dev.sh setup`, edit under `~/.cache/plasma-glass/dev/b/<pkg>/`, `refresh`, `check`, then
  `sudo tools/patch-dev.sh install`; `systemctl --user restart plasma-plasmashell.service` and `kquitapp6 krunner` afterwards.
  A new KWin runs from the next login. To add a directory of a package, add it to DIRS and set up again.
- **Programs without an emerge:** `patch-dev.sh krunner`, `plasmashell`, `kickoff`, `kcm-keys` and `kwin` build one from the edited
  tree and say how to run it in a preview (`KRUNNER=`, `PLASMASHELL=`, `SHELL_PACKAGE=`, `QT_PLUGIN_PATH=`, `KWIN_WAYLAND=`). An
  applet's plugin found through `QT_PLUGIN_PATH` goes before the installed one.
- **Notifications:** `tools/preview/popup.sh OUT.png notify`; on the desktop `plasma-glass-test-notifications`, and
  `journalctl --user -u plasma-plasmashell.service` for QML errors.
- **Search:** edit `embedsearch.py`, copy it to `~/.local/share/embedsearch/`, `systemctl --user restart embedsearch`;
  `embedsearch search "q"`.
- **Smoothness:** `unfold.sh` (frames misplaced or stretched as KRunner unfolds), `frametimes.sh` (dropped frames; run it on the
  laptop), `record.sh` and `panel.sh OUT.mp4` (videos, a lossless `.mkv` beside each).

## Rules

Each has its story in HISTORY.md.

**Before anything runs**
- Run `tools/check-patches.sh` before every emerge. qmllint misses errors that only show at runtime.
- Never open KRunner or dialogs on the real screen to look at them: they take the user's focus. Use `tools/preview/`. Say so
  before putting anything on the user's screens.
- Global shortcuts belong to kglobalaccel while a session runs: set them over D-Bus, not in the file.
- `rm -rf "${VAR:?}/x"`, never `"$VAR/x"`. `grep` may be ugrep; use `/bin/grep` on a `.so`.

**The style (SVG)**
- Plasma measures an element by its bounding box, strokes included: build pieces from fills inside exact tiles (`tile()`), whole
  pixels each (`tools/preview/elements.sh`), with `hint-stretch-borders`.
- A file replaces Breeze's whole file: draw every element Plasma asks it for. A prefixed frame reads its own mask and margins.
- `dialogs/background` needs its zero insets, or PlasmoidHeading loops.
- Change the glass's radius, hairline, glow or shadow only through generate.py's constants: the effect draws from the same
  numbers. Light mustn't come from one side in the SVG; the effect lights the rim.
- Plasma caches renders (`~/.cache/plasma_theme_<id>.kcache`): switch away, delete, switch back.
- No adaptive transparency (`plasmarc`), or the panel turns into Breeze's opaque one as it docks.

**The effect: drawing**
- A shader that doesn't compile is left out and KWin draws on without it: look for "Failed to load" in KWin's log. The shaders that
  take `outline.glsl` share its uniforms' names.
- What's read off a blur region (corners, bounds) is exact only at scale 1: allow for a stretched mask, and look at a change at
  `SCALE=1.1` too. No window may switch between the effect's glass and the plain one from one frame to the next.
- At rest the glass must look as the style's SVG does, so that a window without the effect and one with it match.
- Never let the window's content bend, stretch or be cut hard at an edge: fade it.
- Nothing may change at once as a motion ends (noise, corners, what goes into the frost). Fade it, don't move an edge in.
- At rest KWin repaints a background effect only as far as its window's frame. What reaches past it (a neck, a shadow of another
  shape) has to be asked for: `postPaintScreen()`, `prePaintScreen()`'s damage, `m_painted`.
- A window next to another takes the other's place this frame, not the last one's (`shiftAt()`).
- Preview recordings repaint everything, the screen only what changed: leftovers show only in the output's own frames.
- Only repaint while something visibly moves; the light following the pointer goes by `rimChanges()`. With animations off
  (`effects->animationTimeFactor()` 0) everything keeps still.
- KDE's programs' windows (`isSheet()`) are glass by colour (`sheet.frag`): what's painted in one of the scheme's backgrounds
  (`GlassSettings::papers`) is. Lit rows are papers too: `s_lit`, `GlassPart.qml` (in the patches for systemsettings and for
  qqc2-desktop-style) and `breezeglassstyle.cpp` (widgets, in Breeze's) have the same shares, and nothing fades between them. A
  row painted twice is no paper any more. A lit part of a header and an open row below it are the same grey: keep the line between
  them on top (`GlassLine.qml`). Never lay a line over another: at 1.1 they come out two rows thick. Look at floating, maximized
  and tiled windows.
- Windows have corners of 20 px: at the end of a bar nothing sits in them (`clearCorners()` in Breeze's patch, `ToolBar.qml` in
  qqc2-desktop-style's), and what lights up there follows them (next rule). A scroll bar's handle
  stops where the curve begins, 17 px from the edge (`clearOfCorners()`, `ScrollBar.qml`'s `__room`); shorten the bar, not what's
  drawn, or it's clicked elsewhere than seen. Look at all four corners of a window, with the pointer on what's in them and
  scrolled to the very end.
- Corners are small (5 px, Breeze's), and no pills: the user doesn't like them ("would rather see a matched squircle bottom right
  corner on the button instead of a whole pill"). Only the one corner of a button or field that lies in a window's corner follows
  it, as the effect's own curve moved in by the gap (`breezeglasscorner.cpp` in Breeze's patch; outline.glsl's `softBox()`, so
  change them together). What draws a frame there passes `GlassCorner::window()` on; for QML `glassWindow()` in
  qqc2-desktop-style's `kquickstyleitem.cpp` says where the window is. It can only keep its distance if the button is as far from
  one edge as from the other: give bars such margins (`GlassCorner::evened()` takes a few px off what's lit where a program doesn't).
  Maximized windows have square corners and so do their buttons; a tiled one's buttons keep the curve, as Qt doesn't tell a program
  that it's tiled.
- On the panel what's lit fills it from edge to edge, square, without a rim ("use this version instead", of a picture of that), at
  the end up to the screen's edge or the glass's round end. "make sure to properly pad the icons so they don't impinge": what's lit
  never reaches a neighbour's icon, and is 7 px wider than its own on either side ("a smidge wider" than 5), with the icon in the
  middle, to half a pixel of the screen ("some of the icons don't look quite centered"): measure it with `tools/preview/centred.py`,
  floating and docked, since at a scale like 1.1 KSvg, layouts and icons each round in their own way. The middle is that of the lit
  shape's area: halfway between the edges, an icon looks pushed into a round end. Look at the widest icon
  (Bluetooth connected, with its dots) beside a lit one: 3 px are left there. Don't move the icons apart for a wider highlight ("the
  tray icons now appear too far apart"): they're 35 px from middle to middle at scale 1.1, the highlight 40. And look
  at the update icon beside the tray (its widget is in gentoo-maint).
- Tabs in Plasma's popups have 5 px, and what's in the popup's own corner follows it, 4 px off all round (`matched_corner()` in
  generate.py: the start menu's first tab). Such a frame, and the one at the panel's round end, starts at the glass's edge, so
  whatever draws it has to reach out to there (plasma-desktop's patch). Rows of tiles that are higher than the frame lie over each
  other, a bright line: on a 32 px panel two of 15 px fit.
- Which programs: the same list in three places, `s_sheetApps` here, `GlassStyle::wanted()` in Breeze's patch and `GlassParts` in
  qqc2-desktop-style's. No program that shows pictures or pages (Gwenview, Okular, Spectacle): what's in a background's colour in
  them would be see-through.
- In qqc2-desktop-style, never read a `ScrollView`'s `contentItem` before it's complete, or give it plain children: it makes an
  empty view of its own then, and the page's list stays empty. Check a change with the light style and BreezeLight as well. KWin takes them for opaque: `prePaintWindow()` has to say otherwise.
- A picture of a window (`takeWindow()`) is taken through the effects after this one: pass `crossFadeProgress()` on, or KWin's
  maximize effect draws only the old window into it.
- The user's windows have no title bars (a rule in `kwinrulesrc`, which the previews copy): don't go by `decoration()` alone.
- What a preview's programs write must stay under `$WORK`: config, data and state (`run_session`).
- Never `pkill` a program for a preview: it runs as the user, whose own would go too. Close it through the preview's KWin.
- Docks and tooltips' edges keep still. Popups next to each other keep `s_skinClear` apart unless `[Shape] merge` is set.

**The effect: motion and the liquid**
- `LiquidGlassBubble`'s box and neck are functions of its two clocks alone, so closing runs the same way back from anywhere. A
  window may still grow while it comes: that's what `follow()`, `held` and the second clock are for.
- A popup opened again before its old window has gone takes that one's drop over (`takeOver()`): never draw both.
- The split's constants (`s_splitSnap`, `s_splitPinch`, `s_splitSettleAt`, `s_splitGrow`) move together; `Tuning` scales them.
- The liquid steps up to the frame's target pageflip time in even steps, and lives in the glass's own coordinates, from its top
  left. Its grid starts outside the glass; new cells take their neighbour's level.
- Take momentum from the glass's box, not the window's frame: a popup that splits off has a frame that stands still.
- How long it runs on goes by both of the glass's sides (`fluid`'s settle time): thin glass settles sooner.
- `Stir()` clients are matched by PID and forgotten when the effect is swapped, till they call again.

**The effect as a plugin**
- KWin takes an effect's name from its file's name, and Qt keeps every library it has loaded: so each build is
  `<id>/liquidglass.so`, with its shaders under `:/plasma-glass/<id>/`, and KWin's folder holds a link.
- It loads only into the KWin version it was built for (`supported()`). Before swapping one into a KWin that has run for long, make
  sure its libkwin is still the installed file.

**The panel and its applets**
- Panel.qml tries the `docked` prefix first; docked glass has no rim, glow or shadow, and popups keep their gap.
- The panel's open item asks for `open-item` in `widgets/tabbar`, and shows nothing at the panel's edge in other styles. The pager's
  desktops are square, and its windows as round as the frame's inset hints say, or square where the real ones are. Other styles must look as they do without the patches.
- The panel makes the cell of what lights up (`containments/panel/main.qml`: `openHighlight`, `room`, `pastStart`, `pastEnd`, and
  `reachStart`, `reachEnd` for the applet in it, which keeps its size while the panel docks, or its icon jitters); the
  highlight only fills it. An applet with a highlight of its own sets the container's `openHighlight` to it. KSvg draws a frame in
  whole logical pixels, rounded down: start it on a whole pixel of the screen (`toPixel`), or one side is a pixel short.
- A binding follows only what it reads: `mapToItem` isn't followed, so add up the ancestors' places.

**KRunner, milou, Qt Quick**
- KRunner is a layer-shell surface: it can't be moved by KWin or change screens, it places itself with margins, which apply only on
  a commit (`update()`), and pointer positions in it lag its moves (the drag uses relative motion).
- `Layout.maximumHeight` alone animates growing, not shrinking: set `preferredHeight` too. Animate 0..1 and scale by the size, not
  `to` a size, which is fixed at the start.
- ListView makes rows as they're uncovered: `cacheBuffer` keeps the unfold smooth. The results model ends every refresh with
  `layoutChanged`, so per-row transitions replay on every key.
- An item that takes a press doesn't hide it from pointer handlers beneath it. QQuickWindow sees every press as accepted. A menu
  opened while its press is being delivered closes at once (`Qt.callLater`).
- Qt 6.12 skips an item's children for a point outside it: a HoverHandler with a `margin` widens it.
- `Kirigami.Icon` rounds to standard sizes (`roundToIconSize`). Keep Timers out of a QQC2 ScrollView.
- Jumping and stuttering were Qt's and KWin's bugs more often than KRunner's: measure (kde-fixes' AGENTS.md) before blaming QML.

**Settings**
- `plasma-glassrc` is read by KConfig and written by QSettings: numbers as numbers, no comments after a value. The tuning window reads
  each value in `Component.onCompleted`.
- A global theme's defaults win over `plasmarc` after a Dark Mode switch: style, colours and icons are set by applying ours.

**Search**
- Similarity scores are compressed (junk about 0.65, matches about 0.7): show the top few, no threshold.
- KRunner sends Teardown before Run: keep a session's matches until the next Match.
- Keep `OPENBLAS_NUM_THREADS=1` and the padding of queries to 16 tokens: without them each key costs a second of CPU.
- `take_signals()` has to run before numpy starts its threads (Intel's compiler takes the signal handlers over); start apps with
  `launch()`.
- `text_folders`, `all_file_names` and `folders` in a user's config.toml win over new defaults.

## Machines

- **Laptop (t14):** i5-1245U, Iris Xe, `intel-compute-runtime:legacy`. Search on the GPU, about 40 ms a query. The user's glass there
  is heavy: `[Glass] frost=15`, `bevelWidth=60`.
- **Main box:** i9-14900K, UHD 770 and an RTX 2080 Ti; KWin composites on the NVIDIA card (`KWIN_DRM_DEVICES`), search runs on the
  CPU (`device = "CPU"`), since the UHD 770 is slower. Random compiler crashes: suspect the CPU or RAM, not the code.
- Both can take their packages from the build VM (gentoo-maint); `tools/check-patches.sh` runs in its roots too.

## Open items

- KWin's own window shortcuts (Alt+F4, Meta+Q) once died during preview work, fixed by a relogin (main box, 2026-10-12). If it comes
  back, see whether `globalShortcutPressed` reaches `/component/kwin` before relogging.
- `popup.sh notify` at `WIDTH=1600 HEIGHT=1000 SCALE=1.1` crashes the preview's plasmashell every time, in Qt's
  `QWaylandXdgSurface::applyConfigure()` (a black picture; 2026-12-30, with the packages of the day before too). At 1920x1200 it
  never did. Not looked into; plasmashell's own crash there would be the same Qt code.
- The preview's plasmashell also crashes about every other time it's shut down after `popup.sh OUT.png config` (`exit()` while a window's
  render thread still runs; with the versions before and after 2026-12-30 alike). The picture is taken by then.
