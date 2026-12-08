# CLAUDE.md — ProcessGraph (PixInsight PCL module)

Context for Claude Code. Read this first; README.md has the user-facing description.

## What this is
A PixInsight process module (C++17, PCL) that provides **node-based processing pipelines**, Blender-shader-editor style.
Nodes wrap arbitrary installed PixInsight processes; changing a parameter recomputes only the affected downstream nodes.

## Status
- Compiles and links cleanly on Windows (MSVC 2022, `/W3`, no warnings) and exports the three PixInsight entry points. Loads and runs in PixInsight (2026-12-01): LRGBCombination image-input sockets, editing in the native process window with icon auto-link, save/reload of the ProcessGraph icon, no crashes in manual testing. As of 2026-12-04 the inspector parameter editor and roadmap step 3 (extra outputs for created images: ChannelExtraction, StarNet stars, save/reload of those links) are also tested and working. Builds are signed with PixInsight's `--sign-module-file` (key file and password are the user's; the password lives in the git-ignored `.signingpass`, never print it).
- The previously uncertain API calls (ImageWindow/View, EnumerationElements, TreeBox, VectorGraphics, IntegerResample, Timer, `Categories()`) were checked against the headers and match. `VectorGraphics` is declared in `pcl/Graphics.h` (no `VectorGraphics.h`); `Label` uses `EnableWordWrapping()`.
- Still unverified (runtime behavior only): nested `ProcessInstance::ExecuteOn` inside `ProcessGraphInstance::ExecuteOn`.
- **Core API facts, verified in PixInsight (2026-11) with LRGBCombination:**
  - Scalar (non-table) parameters must be read/written with `rowIndex = 0` (`ScalarRow` in `GraphModel.cpp`). PCL's default `~0` makes the core fail with "Invalid table row index: <param>".
  - Every failed core API call also pops up a modal "PixInsight API Error" dialog, so validate ids (e.g. against `Process::Parameters()`) before calling instead of relying on try/catch.
  - Table calls with an explicit row (`ParameterValue/SetParameterValue(col, row)`, `TableRowCount`) work.
  - Don't use `ProcessInstance::Icons()` / `IconsByProcessId()`: a crash dump showed heap corruption detected when `IconsByProcessId()` frees its buffer. Use `WorkspaceIcons()` in `ProcessGraphInterface.cpp` (direct `API->Process->EnumerateProcessIcons` call, oversized buffer, trivial callback) plus `FromIcon()` to get an icon's process.
  - `ProcessInstance::FromSource()` returns null (not implemented in PCL); don't use it.

## Layout
| File | Responsibility |
|---|---|
| `ProcessGraphModule.*` | MetaModule + `InstallPixInsightModule()` entry point, version macros |
| `ProcessGraphProcess.*` | MetaProcess (id `ProcessGraph`), views + global execution |
| `ProcessGraphParameters.*` | Single `MetaString` parameter `graph` = serialized pipeline |
| `ProcessGraphInstance.*` | ExecuteOn(View) (target Source -> single Output) and ExecuteGlobal (publish all Outputs) |
| `GraphModel.*` | **UI-free** graph: nodes/links, cycle check, dirty propagation, lazy cached evaluation, (de)serialization |
| `GraphCanvas.*` | Custom-painted node editor `pcl::Control` (VectorGraphics), mouse/keyboard/view-drop |
| `ProcessGraphInterface.*` | ProcessInterface: toolbar, canvas, inspector with generic parameter editor (tree + type-matched editor), icon auto-link, timers |
| `rsc/icons/ProcessGraph.svg` | Process icon (`@module_icons_dir/ProcessGraph.svg`) |

## Key design decisions (keep these unless the user says otherwise)
- **Nodes wrap `pcl::ProcessInstance`** — never hard-code knowledge of specific processes; use `Process::Parameters()` / `ProcessParameter` introspection.
- **Intermediate results live in hidden `ImageWindow`s** (`_PG<uid>_N<id>`), one fresh window per evaluation, `ExecuteOn(view, false)` to avoid swap files/history growth. Windows are owned by `GraphNode::owned` and force-closed in `ReleaseCache`.
- **Dirty propagation**: any edit → `ProcessGraph::MarkDirty(id)` (node + downstream). Evaluation is pull-based from Output nodes.
- **Parameters are edited in the inspector** (`Params_TreeBox` + one editor matched to the parameter type, in `ProcessGraphInterface.cpp`, "Parameter editor"), directly on the node's `ProcessInstance`. Scalars use `ScalarParameterRow` (0, declared in `GraphModel.h`), table cells their row; tables show up to 64 rows. Table rows are added or removed with `ProcessGraph::InsertTableRow/RemoveTableRow`, which copy the table and reallocate it, since the core can only reallocate a whole table. The 2026-11 version had no editor because of the row-index bug; the user then asked for it back (2026-12) to avoid the icon round trip.
- **Native process window**: double-clicking a Process node (or *Process Window*) calls `LaunchInterface()`. PCL can't read another interface's instance, so edits made there return through a process icon: opening an unlinked node's window arms an auto-link to the next new icon of that process (`PollIcons`). Single click only selects.
- **Don't use process notifications** (`WantsProcessNotifications()`): tried 2026-12-07 to capture instances from a node's native window (embedding a foreign process window is impossible in PCL: core-owned windows, no API to read another interface's instance, no process-drop events on controls). PixInsight crashed on startup: PCL's `InterfaceDispatcher::ProcessDeleted` builds a `ProcessInstance` from the dying handle and its `~UIObject` faults in the core (0xC0000409 via terminate). All four routines are registered together, so this can't be enabled without the Deleted one. The icon round trip is the only way back from a native window.
- Parameter edits are allowed while `m_busy`: the evaluation runs a clone of the instance, so editing the node's instance is safe, but the node is marked dirty only in `FinishBusy()` (`m_dirtyAfterBusy`), since the evaluation may mark it clean afterwards.
- **Process node sockets**: 0 = execution target; 1..B = *image inputs* (string params / string table columns whose names denote image ids, found by `ProcessGraph::DiscoverImageInputs`; one socket per table row; a boolean `enabled` column follows the connection); then B+1.. = `$inN` aux inputs substituted in string params of a *cloned* instance. Socket labels for well-known tables (LRGB channels R,G,B,L) come from a small cosmetic hint table in `GraphModel.cpp`; this is the one deliberate exception to "no process-specific knowledge" and must stay presentational.
- **Persistence**: whole graph is one string parameter. Node parameters are stored as explicit values (`EncodeParameters`/`DecodeParameters` in `GraphModel.cpp`: scalars, table row counts, table cells) and written back into a default instance, because `FromSource()` doesn't work. Unknown parameters are skipped so graphs survive process version changes. Current format is `#ProcessGraph 4` (v4 added extra output names per node and `fromSocket` per link); v3 loads with no extra outputs, v1-v2 (JS source) load with default node parameters, and v1 links are remapped. Line format documented in `GraphModel.cpp`. Keep it backward compatible (bump the header if the format changes and keep reading old versions).
- **Re-entrancy**: evaluation pumps GUI events (`Module->ProcessEvents()`, and process execution itself), so clicks, drops and icon imports arrive mid-evaluation. Every handler that changes the graph must check `IsBusy()`; `ImportProcess` defers to `FinishBusy()`. Never mutate `m_graph` while `m_busy`.
- **Global execution**: a Process node with `image` unconnected runs `ExecuteGlobal()` (if image inputs are connected, or if the process can run globally, e.g. ImageIntegration) and adopts the first new image window as its result (hidden, renamed to its cache id). This is how ChannelCombination-style nodes work.
- **Created images = extra outputs** (`AdoptNewWindows`): every evaluation diffs `ImageWindow::AllWindows()` ids around `ExecuteOn`/`ExecuteGlobal`; other new windows become output sockets 1..K, labelled by their id minus the node's cache-id prefix (`_PG1_N3_R` -> `R`), hidden and renamed `<cacheId>_o<k>`. Labels persist in `GraphNode::outputNames` so links survive reloads; matching is by label. Outputs neither produced nor linked are dropped and links renumbered *in place* (never erase links inside `Evaluate()`: callers hold `const GraphLink*`). `Evaluate( id, socket )` re-resolves the socket by name after evaluating. Caveat: a window the user opens while a node executes (events are pumped) would be adopted too.
- **Metadata travels with the images** (`CopyMetadata` in `GraphModel.cpp`, tested 2026-12-07): working copies and published Output windows get the input's FITS keywords, ICC profile, storable permanent view properties and, at equal size only (not proxies), the astrometric solution (`CopyAstrometricSolution`). Before this, astrometry was lost along the pipeline. `ExecuteOn` on a target view only replaces pixels, so the target keeps its own metadata.
- `ProcessGraphInstance::CanExecute*` use `Deserialize( text, false )` (structure only): the core calls them often, and restoring parameters makes many core API calls.
- **Interface live update**: edits call `ScheduleRecompute()` → 250 ms single-shot debounce timer → `Recompute()` (guarded by `m_busy` against re-entry from `ProcessEvents`).
- **Icon sync**: 1 s periodic timer polls `ProcessInstance::FromIcon` for nodes with `linkIcon`; compares `ToSource()` text to detect changes and then replaces the node's instance (inspector edits are kept until the icon changes).
- `GraphModel` must stay independent of the UI so `ProcessGraphInstance` can use it headless.

## PCL conventions to follow
- Everything in `namespace pcl`. Globals `TheXxxProcess`, `TheXxxInterface`, `TheXxxParameter`.
- GUI built in a nested `GUIData` struct; controls are value members added to sizers; event handlers named `e_Xxx`, registered with casts like `(Button::click_event_handler)&Class::e_Click, w`.
- Use `SetScaled*` / `DisplayPixelRatio()` for sizes (HiDPI). Canvas stores node positions in logical units.
- Errors: throw `pcl::Error`; catch `pcl::Exception&` and use `.Message()`.
- Do not use Qt or platform APIs directly — PCL only.
- Hold PCL strings in PCL containers (`IsoStringList`, `StringList`, `Array<T>`), not `std::vector`, and never run `std::sort`/`erase`/`insert`/`remove`/`rotate` on containers of PCL strings (or structs that contain them). A moved-from `GenericString` has a null data pointer, and move-assigning into it writes to address 0. That crashed the interface on open. `std::vector<std::unique_ptr<...>>` and vectors of plain ints are fine.
- Avoid `%s` in `String::Format` with narrow strings; concatenate instead.
- Don't use non-ASCII literals in `const char*` strings (they're not UTF-8-decoded); use `char16_type` values if needed.

## Build
Prereqs: PCL SDK (https://gitlab.com/pixinsight/PCL) and environment variables `PCLDIR`, `PCLINCDIR`, `PCLSRCDIR`, `PCLLIBDIR64`, `PCLBINDIR64` (see PCL README).

- Linux/macOS: `make` (Release) or `make debug`; output in `build/`. `make install` copies the module into `$PCLBINDIR64` and the icon into the PixInsight icons dir.
- Windows (MSVC 2022): `build-windows.bat` → `build\ProcessGraph-pxm.dll`. The first time, run `build-windows.bat deps`: the PCL clone ships no prebuilt libs and no vc17 project for the core library, so this builds `PCL-pxi.lib` (directly with `cl`/`lib`) and lcms/lz4/zlib/zstd (their vc17 projects) into `%PCLLIBDIR64%` (default `%PCLDIR%\lib\windows\x64`). Compiler flags must match PCL's vc17 projects; in particular **`/EHa`, not `/EHsc`**, for both PCL and the module (an `/EHsc` build crashed in PixInsight with a null write during exception unwinding).
- If the hand-written build files drift from PCL's flags: regenerate build files with PixInsight's *Script ▸ Development ▸ MakefileGenerator* and prefer those.
- **Crash analysis**: Windows keeps full dumps in `%LOCALAPPDATA%\CrashDumps\PixInsight.exe.<pid>.dmp`, and `cdb` is installed (`C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\cdb.exe`): `cdb -z <dump> -logo <log> -c ".ecxr;kn 60;lmvm ProcessGraph_pxm;q"`. The Event Log (Application, ids 1000/1001) has the exception code. Heap corruption (0xC0000374) is detected after the fact; if a stack isn't conclusive, enable full PageHeap for PixInsight.exe (`gflags /p /enable PixInsight.exe /full`, ask the user first, disable afterwards) to stop at the faulting write.
- Every Windows build writes `build\ProcessGraph-pxm.map`. A crash address in the PixInsight console resolves through it: the low 16 bits of the address are the RVA modulo 0x10000 (DLLs load at 64 KB-aligned bases), so look for the function covering RVA `0x....XXXX` in the map, then confirm with `dumpbin /disasm`.
- VS Code: *Terminal ▸ Run Build Task* (Ctrl/Cmd+Shift+B) runs `make`. IntelliSense reads PCL headers via `${env:PCLINCDIR}`.
- There are no unit tests yet. `GraphModel` serialization and dirty propagation are good candidates, but they depend on PCL types; a test target would need to link PCL.

Testing in PixInsight: *Process ▸ Modules ▸ Install Modules*, select the built `ProcessGraph-pxm.*`. Unsigned modules require the developer settings that allow loading them (see PixInsight docs on module signing). Restart PixInsight to reload a rebuilt module.

## Roadmap (suggested order)
1. Make it compile and load; fix API mismatches. Done and tested (2026-12-04).
2. Smoke test: Source → HistogramTransformation → Output; slider changes update the output window live. Done and tested (2026-12-04).
3. ~~Processes that create new images: adopt new windows as extra outputs.~~ Done and tested (2026-12-04).
   - Open item: processes with graphical windows (CurvesTransformation: many point tables) are awkward in the inspector. Only the red table showed because reading `Rt` threw and ended the whole list. Now `RebuildParamTree`/`EncodeParameters` catch per parameter. The cause: the core can't list the elements of Curves' `Rt`/`Gt`/... enumerations (`GetParameterElementIdentifier()` fails), so `ReadEnumeration` (inspector) remembers failures and those values are shown and edited as integers. Tested and working (2026-12-07). Curves is usable from the inspector now, but still clumsy (points as table cells, interpolation as a number); a curve widget would be a later improvement.
4. Undo/redo for graph edits (stack of `Serialize()` snapshots).
5. Canvas: wheel zoom, box select, frames/reroutes, node thumbnails from cached images (`ImageVariant` → `Bitmap`).
6. Node groups (sub-graphs) and saving reusable groups.
7. Hide working windows from View Explorer / view lists if PCL allows.

## Future features (requested 2026-12-07, not started)
- **Script nodes**: support PixInsight scripts (PJSR) in addition to processes, e.g. a node that runs a script file on its input image. Needs a way to run a script on a hidden view from PCL (look at running a `Script` process instance / the core's script execution API) and a way to pass parameters; keep the generic, no-process-specific-knowledge design.
- **Show the identifier of each result image** in the canvas so it can be typed into PixelMath expressions. Options, from simplest: the image id as a label on the link or next to the output socket; or a clickable thumbnail of the node's result with the identifier overlaid (overlaps roadmap step 5, thumbnails). Note that the working ids (`_PG<uid>_N<id>`, `<cacheId>_o<k>`) change with the graph uid; `$inN` aux inputs are the stable way to reference images, so the display should make the relation between the id and `$inN` clear.
