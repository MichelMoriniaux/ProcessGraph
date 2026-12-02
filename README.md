# ProcessGraph — a node-based pipeline module for PixInsight

ProcessGraph lets you build processing pipelines as a node graph, like Blender's shader editor. Each node wraps an installed PixInsight process, such as HistogramTransformation, Curves, MultiscaleLinearTransform or PixelMath. You connect nodes into a pipeline. When you change a parameter, only that node and the nodes after it run again, and the result windows update in place.

```
 [Source: M31] ──► [BackgroundNeutralization] ──► [HistogramTransformation] ──► [Output: M31_out]
                                   │
                                   └──► [StarMask] ──► $in1 ┐
                                                            ▼
                                      [PixelMath: $T*(1-$in1) + ...] ──► [Output: blend]
```

## How it works

| Piece | File | Role |
|---|---|---|
| Graph model + evaluator | `GraphModel.h/.cpp` | Holds the nodes and links. Checks for cycles, tracks which nodes need recomputing, caches results, and saves the graph as text. Has no UI code. |
| Process | `ProcessGraphProcess.*`, `ProcessGraphParameters.*` | One string parameter, `graph`, holds the whole serialized pipeline. Instances therefore work like any other process: icons, projects, ProcessContainer and scripts all carry the graph with them. |
| Instance | `ProcessGraphInstance.*` | **Apply to a view:** the Source node marked *target* reads that view, and the single Output node's result replaces it (full undo/history like any process). **Apply global:** every Output node writes to its named window. |
| Node editor | `GraphCanvas.*` | Custom-painted `pcl::Control` that draws nodes, sockets and Bézier links, and handles dragging, linking, panning and image drops. |
| Interface | `ProcessGraphInterface.*` | Toolbar, canvas, node inspector with a generic parameter editor, live-update debounce timer, proxy resolution, and process-icon sync. |

### How nodes run other processes
* A Process node holds a `pcl::ProcessInstance`. PCL's own introspection API is enough to create one for any installed process (`ProcessInstance( Process( id ) )`), list its parameters (`Process::Parameters()` / `ProcessParameter`), read and write them (`ParameterValue` / `SetParameterValue`), and run it (`ExecuteOn( View& )`).
* Each node's result is a **hidden `ImageWindow`** (`_PG<graph>_N<node>`) that is never shown. Running a node copies its input into a fresh hidden window, so no undo history builds up, and then calls `ExecuteOn( view, false /*no swap file*/ )`. Arbitrary processes can only run on a view, which is why the windows exist.
* **Recomputing only what changed:** every node has a `dirty` flag. Editing a node or a link calls `MarkDirty( node )`, which marks that node and everything after it. Evaluation works backwards from each Output node and reuses the cached result of any clean node.
* **Multiple inputs:** socket 0 is the image the process runs on. Sockets `$in1..$inN` are extra inputs. Before a node runs, their hidden view ids replace the tokens `$in1`, `$in2`, … in *every string parameter* of the instance, including string columns of tables. This makes PixelMath (`$T*0.7 + $in1*0.3`), reference-image parameters, mask ids and similar work without any per-process code.
* **Saving:** each node stores its parameters as `ProcessInstance::ToSource("JavaScript")` and loads them back with `ProcessInstance::FromSource()`. This is the same mechanism process icons use, so it survives process version updates.

## Using it

* **Add nodes:** pick a process and click **Add Process**. If a node is selected, the new one is inserted after it and the existing connections are rerouted through it. **Add Icon** creates a node from a process icon in the workspace. Drag an image's view selector tab onto the canvas to add a Source.
* **Link:** drag from a `result` socket to an input socket. Grabbing a connected input picks up its link, as in Blender.
* **Edit:** select a node. Its parameters appear in the inspector. Numbers get a slider when they have a range, and there are toggles for on/off values, drop-downs for fixed choices and text boxes for text. Moving a slider recomputes the graph 250 ms after you stop.
* **Table parameters** (curves points, ImageIntegration file lists, …) can't be edited in the inspector. To edit them, double-click the node to open the process's own window, drag its *New Instance* triangle onto a process icon, and tick **Sync with icon** on the node. The icon is checked every second, and any change triggers a recompute.
* **Proxy 1:2 / 1:4 / 1:8** downsamples the sources for fast interactive work. Settings that depend on image scale, such as wavelet layers or star sizes, behave differently on a proxy. Applying the instance always runs at full resolution.
* **Run it for real:** drag the blue New Instance triangle onto an image to apply it to a view, or use the global-apply button (circle) to write all outputs.

## Building

1. Install the PCL SDK: clone `https://gitlab.com/pixinsight/PCL` and set `PCLDIR`, `PCLBINDIR`, `PCLLIBDIR`, `PCLINCDIR` and `PCLSRCDIR` as described in its README.
2. Copy this folder to `$PCLSRCDIR/modules/processes/contrib/ProcessGraph` (anywhere works, but this matches the other modules).
3. In PixInsight, run the **Makefile Generator** script (*Script ▸ Development ▸ MakefileGenerator*). Point it at the folder and generate makefiles or projects for your platform: g++ makefile, Xcode, or a VS project.
4. Build. The output is `ProcessGraph-pxm.so` / `.dylib` / `.dll`.
5. Copy `rsc/icons/ProcessGraph.svg` to PixInsight's module icons folder (the location `@module_icons_dir` points to).
6. Install the module in PixInsight with *Process ▸ Modules ▸ Install Modules*. Unsigned modules need code signing turned off or a developer signature (see PixInsight's module signing docs).

## Status — what to check first

This code has **not been compiled yet**. It was written against the PCL API reference, and these are the calls most likely to need small fixes:

* `ImageWindow::Regenerate()`, `ZoomToFit()`, and `View::Lock()/Unlock()` when updating an output window in place (`GraphModel.cpp → Publish`).
* Running other processes (`ProcessInstance::ExecuteOn`) **from inside** `ProcessGraphInstance::ExecuteOn`. This is the same pattern ProcessContainer uses. If the core refuses it, run the graph from `ExecuteGlobal` and copy the result into the target afterwards.
* `ProcessParameter::EnumerationElements()` element field names (`.id`, `.value`) and `TreeBox::node_navigation_event_handler`.
* `VectorGraphics` overloads (`DrawCircle`, `DrawText` with doubles).

## Known limitations / next steps

* Processes that **create new images** instead of changing their target (ChannelExtraction, ChannelCombination, ImageIntegration, StarNet with "create star image") are not captured yet. A natural extension is a node mode that compares `ImageWindow::AllWindows()` before and after running and adopts the new windows as extra outputs.
* Hidden working windows may still show up in the View Explorer and in view lists.
* There's no undo for graph edits yet. Because the whole graph is a single string, a simple undo stack of `Serialize()` snapshots would do it.
* Possible next steps: zoom (mouse wheel), frame and reroute nodes, grouping nodes into reusable groups, and a thumbnail preview drawn on each node from its cached image (`ImageVariant` → `Bitmap`).
