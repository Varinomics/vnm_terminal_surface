# Qt Rendering Policy

`vnm_terminal` renders through a C++ `QQuickItem` and Qt Scene Graph nodes. QML
may host `VNM_TerminalSurface`, but QML is not the terminal rendering or input
implementation layer.

## Qt Dependency Posture

The direct Qt module allowlist is:

- `Qt6::Core`
- `Qt6::Gui`
- `Qt6::Quick`

Private Qt module use is limited to link-scope posture entries:

- `Qt6::GuiPrivate`
- `Qt6::QuickPrivate`

These private modules are not direct product modules. They expose private Qt
APIs with no source or binary compatibility guarantee across Qt releases.
Installed/binary `vnm_terminal_surface` packages are tied to the Qt major/minor
used to build them, and the generated package config rejects consumers that
resolve a different Qt minor. Source-tree consumers that use `add_subdirectory`
rebuild the surface against their selected Qt and are not an installed-package
minor-mismatch case.

The build embeds checked-in `.qsb` shader packages from `resources/shaders/`.
Shader regeneration is a source-tree maintenance step using Qt Shader Baker,
not a target build dependency. ShaderTools is not linked to
`vnm_terminal_surface`, not part of the Qt posture link allowlist, and not an
installed package dependency.

Automatic LCD layout comes from `vnm_msdf_text::qt_lcd`. On Windows it uses
the window's native monitor identity and DEVMODE physical rotation. Flat or
invalid per-monitor layout disables LCD; when the identified monitor has no
override, the global fallback requires enabled ClearType font smoothing.
Explicit application choices bypass display probing. Resolved rendering orders
use the shared LCD contract; the surface's QML enum is only the request boundary.

The MSDF fragment imports the filter from `vnm_msdf_text`'s installed
`share/vnm_msdf_text/shaders` directory (or its source `shaders` directory).
The checked-in MSDF vertex and fragment packages carry Shader Model 5.0 DXBC
so Direct3D can create the first text pipeline without compiling HLSL.
Both packages retain SPIR-V, GLSL ES 100, desktop GLSL 120 and 150, and
Metal 1.2. The vertex package also includes desktop GLSL 330.

Regenerate both packages on Windows with the Windows SDK's `fxc.exe` on
`PATH`. Run `tools/bake_msdf_shader.cmake` with `QSB`, `MSDF_SHADER_DIR`,
and a build-tree `STAGING_DIR` defined. On managed hosts, run
the configured preflight before using `queued-build --slots 1` for the
script. Qt Shader Baker's `--fxc` option transfers the native register
bindings to the bytecode. The script verifies both DXBC outputs in fresh
staging before updating either checked-in package.

The glyph coverage atlas is a texture array, so its OpenGL ES program requires
GLSL ES 3.00. `atlas_glyph.vert.qsb` and
`atlas_glyph_alpha.frag.qsb` must expose the same `300 es` target and must not
expose a `100 es` target. GLSL ES 1.00 cannot declare or sample a
`sampler2DArray`; including that generated variant makes Qt select source that
cannot compile on an ES 3 device. The alpha fragment package must also expose
desktop GLSL `120`, `130`, `150`, and `330` targets so Qt can select it on
desktop OpenGL. Bake it with `--glsl "120,130,150,300 es,330"` to retain the
required ES target without generating ES 1.00 source.

The image fragment (`atlas_image.frag.qsb`) runs behind `atlas_glyph.vert`, so
it carries the same `300 es` target and no `100 es` one, and the desktop GLSL
`120`, `130`, `150`, and `330` targets of the alpha fragment: bake it with
`--glsl "120,130,150,300 es,330" --hlsl 50 --msl 12`. Its inputs keep the vertex
outputs' names, which older GLSL targets link by name.

Dual-source atlas fragment shader packages must carry OpenGL GLSL 330 targets
and patched GLSL 150 replacements from the corresponding `.glsl150.frag`
source files. Qt Shader Baker's generated GLSL 150 output drops the explicit
fragment-output location while keeping `index = 1`, which some Mesa/OpenGL
drivers reject. The dual-source glyph fragment is not selected on the OpenGL ES
backend, so regenerate `atlas_glyph.frag.qsb` with explicit `--glsl
"120,150,330"` targets. Regenerate the other dual-source packages with the ES
targets their shader features support. Replace `glsl,150` from the checked-in
`.glsl150.frag` file before committing each `.qsb`.

The shaped glyph-atlas fallback uses alpha-blended grayscale glyph coverage.
LCD/subpixel glyph masks are not used for the glyph-atlas fallback. Known
software renderers use the shaped glyph-atlas path for MSDF text ownership.
Hardware and vendor names are not denylisted for MSDF ownership.

The MSDF path may use LCD subpixel sampling when the surface resolves an RGB,
BGR, VRGB, or VBGR subpixel order for the current window screen. `AUTO` uses
Qt's `QPlatformScreen` hint first, so an explicit Qt environment hint takes
precedence. On Windows, absent that hint, it uses the identified monitor's layout
and physical rotation, and falls back to the system ClearType setting only when
the monitor has no layout of its own. The shader samples the MSDF at filtered
horizontal or vertical subpixel positions. The LCD branch uses the text run
background to derive straight-alpha output for normal blending, so
distance-field padding from one glyph does not clear neighboring glyph ink.
Unknown, none, or non-opaque foreground/background cases use grayscale MSDF
coverage.

`VNM_TerminalSurface::textRendererMode` controls text-path selection. `AUTO`
selects MSDF text when available and permits shaped glyph-atlas fallback.
`MSDF` and `GLYPH` force one text path for diagnostics; forced modes do not
silently switch to the other text path.

Normal native product and library builds use Qt through a commercial Qt license
held by the distributor or an LGPL route recorded in `THIRD_PARTY_NOTICES.md`
and `THIRD_PARTY/`. The standalone, opt-in
[browser example](../examples/browser_terminal/demo_notices.md) has a separate
GPLv3 distribution contract, including Qt's WebAssembly platform plugin. That
example does not change the native build defaults or the contracts below.
`VNM_TERMINAL_QT_LICENSE_ROUTE` selects the linkage contract:

- `lgpl_dynamic` is the default and requires shared Qt libraries. Product
  packaging keeps those libraries separately replaceable.
- `lgpl_static` requires static Qt libraries, including the official Qt iOS kit.
  The consuming application owns a relinking package containing its object code
  (or source), other required link inputs, resources, and build instructions so
  recipients can relink against a modified Qt. It must supply the corresponding
  Qt source and applicable notices and license texts, permit the required
  modifications and reverse engineering, and provide any required installation
  information. The consumer must validate that package against its actual final
  link inputs before distributing the application. Selecting this route checks
  linkage; it does not certify a distribution package or distribution channel.
- `commercial` requires the distributor's applicable commercial Qt license.

No GPL-only Qt module is allowed in the native product dependency graph in any
of these commercial/LGPL routes.
Qt source is not vendored in this repository. Every LGPL distribution supplies
the applicable notices and license texts. Distribution terms must preserve the
recipient's LGPL rights; an app store is not an exception to those obligations.
See [LGPLv3 section 4](https://www.gnu.org/licenses/lgpl-3.0.html#section4) and
[Qt's LGPL guidance](https://www.qt.io/licensing/open-source-lgpl-obligations).

## Renderer Shape

The production renderer consumes immutable render snapshots and updates reusable
Qt Scene Graph nodes through one renderer contract. It does not allocate one
child `QQuickItem` per cell, and it does not render terminal rows or frames by
painting text into `QImage` with `QPainter`.

Current production text input is `Terminal_render_frame::text_runs` plus cursor
inverse-text input from `Terminal_render_frame::cursor_text_runs`. The canonical
atlas renderer rasterizes glyph coverage through Qt's font engine, caches it in
atlas textures, and composites cells through QRhi-backed scene graph render
nodes. `frame.text_runs` remains the canonical terminal text input; cursor text
runs are overlay input derived from it.

Geometry routes may use public QSG geometry and material APIs. The canonical
atlas renderer may use QRhi through `Qt6::GuiPrivate` and Qt `rhi/` private
headers only under the private Qt module posture above; that private-API use is
part of the renderer contract and is guarded by the package minor-version
checks. Private Qt text APIs remain outside the terminal text ownership
contract.

`QImage` and `QPainter` are acceptable for test framebuffer readback and narrow
diagnostics. They are not the production terminal-row renderer and are not a
`QImage`-to-texture text route.

Sixel images are the one `QImage`-to-texture route, and they are never text.
Each visible row's image slice (`Terminal_render_frame::image_quads`) is
uploaded once, unchanged, into an RGBA8 texture of its own, keyed by the slice
revision, and drawn with linear filtering by `atlas_image.frag`: its
premultiplied texels times the inherited opacity, never brightness-inverted.
The image pass draws after cell backgrounds and before selection, search,
preedit, text, decorations, cursors, and the visual bell, so overlays stay
visible over images; the model erases the text of cells an image covers, so
text and image pixels do not share a cell. The textures the committed frame
draws are kept; other image textures stay for reuse up to a fixed byte limit,
least recently used first out. When the textures absent from the complete next
draw plan would exceed that limit, unpinned same-size textures may be reassigned
to new slice revisions. Only a committing
prepare creates, uploads, or retires image textures, and a failed image resource
drops images only, never the frame's text.

The GPU glyph-atlas renderer caches glyphs rasterized by Qt's font engine
(`QRawFont::alphaMapForGlyph`) into atlas textures and composites cells through
instanced QRhi draws. Direct HarfBuzz, FreeType, and ICU dependencies remain
prohibited; shaping, rasterization, and fallback stay with Qt's font engine.
`QGlyphRun` may be used only for validation around Qt font behavior; it does not
move text ownership away from `frame.text_runs`.

The atlas render node may keep reusable QRhi resources and row/layer upload
state keyed by active buffer, logical row, and exact content or layer
descriptors. Clean-row reuse is internal and must respect dirty rows, viewport
identity, geometry, style/color state, and descriptor equality before preserving
renderer-local GPU state.

## Cell Ownership

Terminal cell identity belongs to the parser/model layer. Qt shaping, fallback,
and glyph advances are normalized into model-owned cell rectangles. Renderer
overlays such as selection, cursor, underline, strike, hyperlink underline,
preedit, reverse video, and visual bell use snapshot cell spans rather than
glyph bounds.
