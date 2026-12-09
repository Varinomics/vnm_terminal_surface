# Browser demo distribution

This example uses the full `vnm_terminal_surface` application and Qt 6.12.1
compiled into WebAssembly. The application is licensed under the repository's
GPLv3 license. Qt's WebAssembly platform plugin is offered under GPLv3 or a
commercial Qt license; this open-source demonstration uses the GPLv3 route.
The build's `lgpl_static` configuration value checks static linkage. It does not
describe or certify the license of this browser distribution.

Distributors provide the application source, build instructions, corresponding
Qt source, license texts, and the notices for embedded fonts and libraries.
Recipients can modify the source, rebuild against a modified Qt, and serve the
resulting HTML, JavaScript, and Wasm on their own static host. The build commands
are in this example's README. No private signing key is needed to run a rebuilt
browser application.

The browser-only shell uses separately loaded Wasmer SDK 0.19.1, the unmodified
WASIX Bash module from package 1.0.25, and coreutils package 1.0.19. Run
`prepare_demo.py` after compiling to reproduce the pinned runtime downloads,
their preserved licenses, and the compressed terminal and runtime binaries. The exact
distribution hashes and source links are in `runtime_notices.txt`; the script
copies these notices into the prepared `runtime/` directory.
It also supplies the MIT-licensed `coi-serviceworker` 0.1.7 script and license
for static hosts without cross-origin isolation headers.

The Qt 6.12.1 source packages are available from:

- https://download.qt.io/official_releases/qt/6.12/6.12.1/submodules/
- https://doc.qt.io/qt-6.12/wasm.html#license

The static Site distribution includes a source/build receipt and the license
texts for Qt, Emscripten's runtime libraries, and the fonts embedded by
`vnm_fonts`. Its license page links the matching published application source.
Keep those links and source materials available alongside any distribution.
