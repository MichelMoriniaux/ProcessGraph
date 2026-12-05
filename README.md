# ProcessGraph — a node-based pipeline module for PixInsight

ProcessGraph lets you build processing pipelines as a node graph, like Blender's shader editor. Each node wraps an installed PixInsight process, such as HistogramTransformation, Curves, LRGBCombination or PixelMath. You connect nodes into a pipeline. When you change a parameter, only that node and the nodes after it run again, and the result windows update in place.

```
 [Source: M31] ──► [BackgroundNeutralization] ──► [HistogramTransformation] ──► [Output: M31_out]
                                   │
                                   └──► [StarMask] ──► $in1 ┐
                                                            ▼
                                      [PixelMath: $T*(1-$in1) + ...] ──► [Output: blend]
```

## Status

ProcessGraph builds on Windows (MSVC 2022) and runs in PixInsight. These work and have been tested:

* Building graphs: Source → process nodes → Output, with live recomputation of only the affected nodes when something changes.
* Image-input sockets for processes that take several images. For example, LRGBCombination gets L, R, G and B inputs.
* Processes that create their image instead of modifying one, such as ChannelCombination fed only by R, G and B inputs.
* Saving a graph as a ProcessGraph process icon and opening it again.
* Editing parameters in the ProcessGraph window. Processes whose own window is graphical, such as CurvesTransformation, are awkward to edit this way.

* Extra output sockets for the images a process creates (ChannelExtraction, StarNet star images), including saving and reloading their links.

This covers steps 1 to 3 of the roadmap below. The Linux/macOS `Makefile` has not been tried.

## Using it

* **Add nodes:** pick a process and click **Add Process**. If a node is selected, the new one is inserted after it and the existing connections are rerouted through it. **Add Icon** creates a node from a process icon in the workspace. Drag an image's view selector tab onto the canvas to add a Source, or use **+ Source** for the active image.
* **Link:** drag from a `result` socket to an input socket. Grabbing a connected input picks up its link, as in Blender.
* **Sockets:** a Process node has up to three kinds of input:
  * `image` is the image the process runs on.
  * Orange sockets are the process's own image parameters, such as the LRGBCombination channels. Connecting one sets that image and enables the channel.
  * Blue `$in1..$inN` sockets (set their number with **Aux inputs**) replace the tokens `$in1`, `$in2`, … in every text parameter, e.g. a PixelMath expression `$T*0.7 + $in1*0.3`.
* **Images a process creates** become extra output sockets on the right of the node (green), named after the image: ChannelExtraction gets `R`, `G`, `B`; StarNet with *create star image* gets `stars`; ImageIntegration gets `integration`, `rejection_low`, …. They appear after the node first runs and are remembered when the graph is saved. A node with nothing connected to `image` runs globally if the process allows it, so ImageIntegration can start a graph.
* **Edit parameters:** select a Process node. Its parameters are listed in the inspector; select one to edit it with a slider, checkbox, drop-down or text box, depending on its type. Table parameters (LRGB channels, curve points, file lists, …) expand to one entry per cell, with **Add Row** / **Remove Row** for tables of variable length. **Default** resets a parameter. The graph recomputes 250 ms after you stop editing.
* **The process's own window:** double-click a Process node (or click **Process Window**) to open the process's native window with the node's parameters. PCL can't read a native window's parameters back, so edits made there return through a process icon. The first new icon of that process that you create (by dragging the window's New Instance triangle onto the workspace) is linked to the node automatically. After that, dragging the triangle onto that icon updates the node. **Sync with icon** shows or changes the link.
* **Proxy 1:2 / 1:4 / 1:8** downsamples the sources for fast interactive work. Settings that depend on image scale, such as wavelet layers or star sizes, behave differently on a proxy. Applying the instance always runs at full resolution.
* **Output nodes** write to a named image window. Double-click one (or click **Publish**) to publish it now.
* **Apply for real:** drag the New Instance triangle onto an image to run the graph on it (the Source marked **Target** reads that image, and the single Output replaces it, with normal undo). Alternatively, use the global-apply button (circle) to write all outputs.

## How it works

| Piece | File | Role |
|---|---|---|
| Graph model + evaluator | `GraphModel.h/.cpp` | Holds the nodes and links. Checks for cycles, tracks which nodes need recomputing, caches results, and saves the graph as text. Has no UI code. |
| Process | `ProcessGraphProcess.*`, `ProcessGraphParameters.*` | One string parameter, `graph`, holds the whole serialized pipeline. Instances therefore work like any other process: icons, projects, ProcessContainer and scripts all carry the graph with them. |
| Instance | `ProcessGraphInstance.*` | **Apply to a view:** the Source node marked *target* reads that view, and the single Output node's result replaces it. **Apply global:** every Output node writes to its named window. |
| Node editor | `GraphCanvas.*` | Custom-painted `pcl::Control` that draws nodes, sockets and Bézier links, and handles dragging, linking, panning and image drops. |
| Interface | `ProcessGraphInterface.*` | Toolbar, canvas, inspector with the parameter editor, live-update debounce timer, proxy resolution, and process-icon sync. |

* **Nodes run any process generically.** A Process node holds a `pcl::ProcessInstance` and uses PCL's introspection API (`Process::Parameters()`, `ProcessParameter`) to list, edit and save its parameters. No process is hard-coded; image-input sockets are found from parameter names (`id` table columns, `*ViewId`, `reference*Image`, …).
* **Intermediate results** live in hidden image windows (`_PG<graph>_N<node>`) that are never shown. Each evaluation of a node copies its input into a fresh hidden window and runs the process on it without a swap file, so no undo history builds up.
* **Recomputing only what changed:** every node has a `dirty` flag. Editing a node or a link marks that node and everything after it. Evaluation works backwards from each Output node and reuses the cached result of any clean node.
* **Processes that create images:** the node compares the list of image windows before and after running the process. When `image` is not connected, the process runs globally and the first new window becomes the node's result. Every other new window becomes an extra output socket, hidden and renamed like the other working images.
* **Saving:** node parameters are stored as explicit values (scalars, table sizes and table cells) inside the `graph` parameter (format `#ProcessGraph 4`). Parameters a process no longer has are skipped, so graphs survive process updates. Graphs saved by older versions still load.

## Building

You need the PCL SDK: clone `https://gitlab.com/pixinsight/PCL` and set `PCLDIR`, `PCLINCDIR`, `PCLSRCDIR`, `PCLLIBDIR64` and `PCLBINDIR64` as described in its README.

**Windows (MSVC 2022):**

1. The first time, run `build-windows.bat deps`. The PCL repository ships no prebuilt libraries, so this builds `PCL-pxi.lib` and the third-party libraries (lcms, lz4, zlib, zstd) into `%PCLLIBDIR64%`.
2. Run `build-windows.bat`. The output is `build\ProcessGraph-pxm.dll`, plus a `.map` file used for crash analysis.

The compiler flags match PCL's own Visual Studio projects. In particular, PCL and the module must both be built with `/EHa`; a build with `/EHsc` crashes in PixInsight.

**Linux / macOS:** `make` (or `make debug`); output in `build/`. `make install` copies the module into `$PCLBINDIR64` and the icon into PixInsight's icons folder. If the build files drift from PCL's flags, regenerate them with PixInsight's *Script ▸ Development ▸ MakefileGenerator*.

**Installing in PixInsight:**

1. Copy `rsc/icons/ProcessGraph.svg` to PixInsight's module icons folder (where `@module_icons_dir` points).
2. Sign the module, or enable loading unsigned modules (see PixInsight's module signing docs).
3. Install it with *Process ▸ Modules ▸ Install Modules*. Restart PixInsight to load a rebuilt module.

## Roadmap

1. ~~Compile and load in PixInsight.~~ Done.
2. ~~Smoke test: Source → process → Output with live updates.~~ Done.
3. ~~Processes that create several new images (ChannelExtraction, ImageIntegration, StarNet "create star image"): one output socket per new image.~~ Done.
3b. Better editing for processes with graphical windows (CurvesTransformation and similar).
4. Undo/redo for graph edits (a stack of serialized graph snapshots).
5. Canvas: mouse-wheel zoom, box select, frames and reroute nodes, thumbnails of each node's cached image.
6. Node groups (sub-graphs), and saving reusable groups.
7. Hide the working windows from the View Explorer and view lists, if PCL allows it.
