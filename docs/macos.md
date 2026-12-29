# ShiftDrop for macOS (early prototype)

A native Swift menu-bar app for Apple Silicon (arm64, macOS 13.4 or later) with the same idea as the
Windows app: drag a file in Finder, press **Shift**, drop it on a slice of the wheel. It is a prototype,
not a release: it is signed ad hoc, not notarized, and has no installer or updater yet.

## What works

- The wheel: drag files, press Shift, scroll or press Tab/arrows/1-9 to change ring, drop on a slice.
- Images: convert (PNG, JPG, WebP, AVIF, HEIC, TIFF, BMP), rotate, flip, resize, compress, under 1 MB.
- Video and audio (ffmpeg): convert, compress by percent or to a size target.
- PDF (pages to images, text, merge, compress), documents, subtitles (SRT, VTT, TXT), CSV/TSV, archives.
- **PDF editors** (PDFKit and Core Graphics, as on Windows; nothing is ever saved over the dropped file):
  - **Pages** (Tools): a grid of page thumbnails for each PDF. Drag to reorder (⌥ + arrows move too), Rotate
    left/right (R, ⇧R), Duplicate (⌘D), Delete, Add files… (the pages of another PDF), Undo/Redo (⌘Z, ⇧⌘Z),
    right-click for the same. Save writes `name (organized).pdf`.
  - **Edit** (Tools), for PDFs and for any document the Mac reads (DOCX, DOC, RTF, ODT, HTML, Markdown, text),
    which is laid out as pages first, the way Convert makes its PDF: the same page grid plus **Edit page**
    (right-click, double-click or the tool row) on the selected pages, with Previous/Next:
    - **Redact…**: drag boxes over what to hide, **Find text to cover** (every match on those pages) and
      **Personal info** (email addresses, phone numbers, card numbers, IBANs, with Windows' rules). A redacted
      page is saved as a picture at 200 dpi with the covers burnt into its pixels, so the text under a cover is
      gone from the file, not hidden behind a box (Windows does the same).
    - **Annotate…**: Text (32 pt by default, 8–96 pt), Highlighter, Pen, Box, Circle, Arrow, six colours; Select
      moves a mark, double-click edits text, Delete removes. Marks go over the page as PDF content: the page keeps
      its own text, and typed text stays real text.
    - **Fill and sign…**: fill the PDF's text fields and tick its check boxes (AcroForm, through PDFKit), Text,
      Date, Tick, Cross, and **Signature…**: draw it with the mouse or trackpad, or type it in a handwriting face;
      "Remember for next time" keeps it in the app's defaults on this Mac. Pages with filled fields are flattened
      on save.
    - Revert gives a page back its original. Save writes `name (edited).pdf`, or `name (merged).pdf` for several files.
  - **Merge** (Tools, two or more PDFs) opens the list first: drag to reorder, ⌥↑/↓, Leave out, Undo; Merge writes
    `name (merged).pdf`, and More… opens every page in the page view (with Edit page) to save from there.
  - The editors share one window shell (`EditorShell.swift`: tool row, Undo/Redo, status line, Cancel/Save, the
    output naming), which the photo, video and audio editors can use as well.
- Copy text (OCR), Float shelf, copy/move/duplicate/reveal/terminal.
- Recipes: the same JSON format as Windows, user recipes in `~/Library/Application Support/ShiftDrop/recipes`.
- **Finder selection:** select files in Finder and press **Control-Shift-Space**. The wheel opens at the pointer
  in click mode: point at a slice and click it, scroll or press Tab to change section, click outside or press Esc
  to close. (Windows does the same with Ctrl+Shift+Space in Explorer.) Turn it off in the menu or in Settings.
- **Settings window** (menu bar icon > Settings…, or ⌘,), with the Windows app's pages and wording:
  - General: Start at login, Text recognition language (the languages Vision reads on this Mac, or Automatic),
    Show Float shelf, Wheel on Finder's selection, Sounds.
  - Appearance: Theme (System, Light, Dark), Style (Solid, Glass), Size (Auto, Small, Medium, Large, or any
    percent from 50% to 300% on the slider), Accent colour (the Mac's accent colour by default, or a preset; Tide first).
  - Wheel: turn each section, and each action in it, on or off; Reset to default.
  - Output: Output naming (`photo (converted).jpg`, `photo-converted.jpg`, `photo_converted.jpg`, or a ShiftDrop folder).
  - Advanced: the recipes folder, and shortcuts to the Privacy & Security panes ShiftDrop uses.
  - About: version, source code, privacy.
- **History window** (menu > History…): every job, newest first, with search, an action filter and Any time /
  Today / Last 7 days. Undo (sends the outputs to the Trash, unless one was changed since), Open, Show files
  (double-click a run), and Clear history (clears the list only; no file is touched).
- **Menu bar menu**, in the Windows tray menu's order: Undo, Size, Style, Text recognition language, Show Float
  shelf, History…, Settings…, Open recipes folder, Wheel on Finder's selection, Sounds, Start at login, Quit.

Settings are kept in the app's defaults (`defaults read dev.shiftdrop.mac`). Keys from earlier builds still work:
`accent`, `wheelScale` (an old saved size is kept as that percent; with nothing saved the size is Auto) and `soundsOn`.

Not in the Mac's PDF editors yet: the page tools Crop and Light and colour, Redact's Find faces (it would need
on-device vision), the Callout, Number and Magnifier marks, a signature from a photo, rich text (bold, italic,
alignment) in text marks, the large single-page view of Pages, and laying documents out through Microsoft Office
or LibreOffice (the Mac uses its own layout, the one the Convert wheel's PDF uses).

Not on the Mac (Windows-only): the updater and update settings, the right-click menu entry, Save browser drops to,
Terminal app and Command line, the logs folder, Top panel size, custom accent colours, and Find a setting.

## Build

You need Xcode (or its command-line tools) and [Homebrew](https://brew.sh), but only to build. The
finished app needs no Homebrew: ffmpeg and libwebp are inside it.

```sh
brew install cmake ninja meson pkgconf   # once: tools that compile the engines, never part of the app
scripts/build-engines-macos.sh   # once (about 10 minutes): static libwebp and an LGPL ffmpeg
scripts/build-mac-app.sh         # builds src/platform/mac/build/ShiftDrop.app
open src/platform/mac/build/ShiftDrop.app
```

The engines go to `src/platform/mac/vendor/`, which git ignores, so a fresh clone must run
`build-engines-macos.sh` once. After that, only `build-mac-app.sh` is needed for rebuilds.

`build-engines-macos.sh` builds both engines from pinned sources (a git tag and its commit, or a tarball
and its SHA-256) into `src/platform/mac/vendor/`:

- **libwebp** (BSD), linked statically into the app. ImageIO can't write WebP.
- **ffmpeg** (LGPL only, no x264 or x265), copied into the app at `Contents/Resources/engines/ffmpeg`.
  H.264 and HEVC use the Mac's VideoToolbox hardware encoders. It links only macOS system libraries,
  so the app needs no Homebrew on the Mac it runs on. The build uses the same component list as the
  Windows build (`scripts/ffmpeg-components.txt`) minus the Windows-only GPU encoders.

The app bundle also carries `Contents/Resources/licenses/`: the licences of ffmpeg and the libraries
inside it, the exact configure line, and `ffmpeg-sources.tar.xz` (the complete corresponding source),
as the LGPL asks.

## Test

```sh
scripts/build-libwebp-macos.sh        # once: the package links libwebp (ffmpeg is not needed)
cd src/platform/mac && swift test     # needs Xcode (XCTest)
```

The tests cover the pure parts: ffmpeg log parsing (`Media.parseInfo`, `parseProgress`), `planSizeFit`,
subtitles, CSV/TSV, output file names and naming styles, settings defaults and old keys, wheel size clamping,
the History window's filters and texts, reading Finder's selection, and the PDF editors' model: page plan
operations (move, rotate, duplicate, remove, insert, revert), page and redaction geometry (turns, PDF to page
space, covers rounded outwards to whole pixels), personal-details finding, the editor shell's undo stack, the page
grid's layout, and the marks and signatures the page tools make. `.github/workflows/macos.yml` runs
`swift build` and `swift test` on macOS for changes to the Mac code, its scripts or the shared recipes.

## Share it (no Apple Developer account)

The app is signed ad hoc, not with a Developer ID, and it is not notarized. That is fine for you and a
few people you trust; macOS will warn the first time it opens. It is not suitable for public download.

1. Zip it: `ditto -c -k --keepParent src/platform/mac/build/ShiftDrop.app ShiftDrop.zip`, and send the zip.
2. The other person needs an **Apple Silicon Mac on macOS 13.4 or later**. Nothing else to install.
3. They unzip it and open `ShiftDrop.app`. macOS blocks it the first time. They open
   **System Settings > Privacy & Security**, scroll down and click **Open Anyway**. (On recent macOS
   versions, right-click > Open no longer skips the warning.)
   Or, in Terminal: `xattr -dr com.apple.quarantine ShiftDrop.app`, then open it.
4. They allow **Input Monitoring** for ShiftDrop when asked (see First run).

A notarized `.dmg` for the public needs the Apple Developer Program. That is a later step.

## First run

macOS asks for **Input Monitoring** (System Settings > Privacy & Security) so the app can see the
Shift key during a drag. Two more permissions are asked for only when needed:

- **Automation > Finder**: the first time you press Control-Shift-Space, so ShiftDrop can read Finder's selection.
  If you said no, turn it on in System Settings > Privacy & Security > Automation (Settings > Advanced has a shortcut).
- **Accessibility** (optional): keeps the wheel's keys from also reaching the app in front (see below).

**Start at login** is turned on at the first launch (System Settings > General > Login Items lists ShiftDrop);
turn it off in the menu or in Settings.

By default `build-mac-app.sh` signs ad hoc, so you grant the permissions again after each build.
To keep the permission across rebuilds, sign with your own local identity: set `SHIFTDROP_SIGN_KEYCHAIN`
(path to a keychain holding a "ShiftDrop Dev" code-signing certificate) and
`SHIFTDROP_SIGN_KEYCHAIN_PASSWORD` before running it.

## Prototype limits

- **Wheel keys** (Tab, arrows, `[` `]`, `` ` ``, 1-9, Esc) are swallowed while the wheel is open only if you also
  allow ShiftDrop under **Accessibility**; without it they work in the wheel but also reach the app in front.

## Layout

The Mac app follows the repository's layout: platform code under `src/platform/<os>/`, scripts in `scripts/`.

- `src/platform/mac/` the Swift package (`Package.swift`, `Sources/ShiftDrop`, `Tests/ShiftDropTests`); the PDF
  editors are `EditorShell.swift` (the shared editor window), `PagePlan.swift` (the model), `PdfEdits.swift`
  (drawing and writing pages), `PdfPagesEditor.swift` (Pages, Edit, Merge), `PdfMarkupEditor.swift` (Redact,
  Annotate, Fill and sign) and `SignaturePad.swift`; and
  `vendor/` (built engines, ignored)
- `src/recipes/builtin.json` the built-in wheel slices, the one file the Windows, Linux and Mac apps share
  ([recipes.md](recipes.md#the-built-in-slices)); `build-mac-app.sh` copies it into the app
- `scripts/build-mac-app.sh`, `scripts/build-engines-macos.sh`, `scripts/build-libwebp-macos.sh`,
  `scripts/build-ffmpeg-macos.sh`
