# ShiftDrop

![ShiftDrop: drag, press Shift, drop. Convert, shrink and edit files from a wheel at your cursor.](docs/images/banner.png)

[![CI](https://github.com/CoPrime69/ShiftDrop/actions/workflows/ci.yml/badge.svg)](https://github.com/CoPrime69/ShiftDrop/actions/workflows/ci.yml)
[![Licence: MIT](https://img.shields.io/badge/licence-MIT-blue.svg)](LICENSE)
[![Release](https://img.shields.io/github/v/release/CoPrime69/ShiftDrop)](https://github.com/CoPrime69/ShiftDrop/releases)

Convert and edit files without opening an app. Start dragging a file, press **Shift**, and a wheel
of actions opens under the cursor. Drop the file on a slice: a photo becomes a WebP, a video shrinks
to fit under 25 MB, two PDFs become one. The result lands next to the original, which is never
touched.

ShiftDrop is a small native Windows app (C++20, Win32, COM) that lives in the tray. It works
offline: the only thing that goes online is a daily check for a new version, which you can turn off.

<!-- Demo GIF goes here: docs/images/demo.gif, about 10 seconds. Drag a phone photo out of Explorer,
     press Shift, scroll from Convert to Reduce size, hover -70% (the centre shows the new size),
     drop, and the top panel says it is done. -->

## What a drop looks like

You drag `IMG_2041.jpg` out of Explorer and press Shift. The wheel opens on **Convert** and shows
only formats that make sense for a photo. Hover **WebP** and a card under the wheel tells you what
you'll get: about 1.2 MB instead of 3.4 MB, saved as `IMG_2041 (converted).webp`. Drop it there. A
panel at the top of the screen shows the progress, then "1 file converted to WebP". Click the panel
to see the file in Explorer. Changed your mind? Tray menu > History > Undo sends it to the Recycle
Bin.

## Features

The wheel has four sections. Each one shows only what fits the files you drag: a song gets audio
formats, a folder gets archive formats, and two PDFs get Merge.

### Convert

| Files | Convert to |
|---|---|
| Images (also from AVIF, HEIC and SVG) | PNG, JPG, WebP, AVIF, HEIC, TIFF, BMP, Web (resize + WebP), PDF (one PDF from all of them). An animated GIF or a multi-page TIFF keeps every frame |
| Video | MP4, MOV, MKV, WebM, AVI, WMV, GIF, MP3 |
| Audio | MP3, M4A, WAV, FLAC, OGG, Opus, AIFF, WMA |
| PDF | JPG or PNG (every page), TXT, Markdown, DOCX, EPUB, HTML |
| Documents (DOCX, Markdown, HTML, TXT, RTF, RTFD, Pages) | DOCX, PDF, Markdown, HTML, EPUB, TXT |
| Spreadsheets (XLSX, XLS, ODS, CSV, TSV) | XLSX, ODS, CSV, TSV, PDF |
| Subtitles (SRT, VTT) | SRT, VTT, TXT |
| Word, Excel and PowerPoint files | Exact PDF, and PNG or JPG slides, when Microsoft Office or LibreOffice is installed |
| Archives (ZIP, TAR, TGZ, GZ, 7z, RAR) | Extract, ZIP, TAR.GZ, 7z |
| Folders | ZIP, TAR.GZ, 7z |

Streams that already fit the new container are copied, not re-encoded, so a phone's `.mov` to MP4
takes a second or two.

### Tools

- **Images:** Rotate right and left, Flip, 1920 px, 1080 px, 50%, Compress, Under 1 MB, Crop, and Inspect (every
  metadata field, searchable).
- **Photo editors**, with a live preview drawn on the GPU: Edit (light, colour, detail, dehaze,
  clarity, noise, grain), Annotate (arrows, text, shapes, callouts, numbers, magnifiers, pictures,
  pen, highlighter), Background (solid, gradient, blur or picture, with spacing, corners and shadow),
  and Collage for two or more pictures. Edit, Annotate and Background keep the photo's format and
  its camera, date and location details.
- **Privacy:** Redact covers text, faces and personal details such as emails and card numbers.
  Share-safe removes metadata, checks that the result really is clean, and shows you what it found
  first. Share-safe also works on video and audio.
- **Text:** Copy text (OCR from pictures and scanned PDFs, to the clipboard) and Searchable PDF.
- **PDF:** Merge (More… shows every page to reorder, turn and edit), Organize (reorder, rotate,
  duplicate and delete pages), Edit (redact, annotate, fill and sign, crop or adjust pages), Compress, Smallest.
- **Edit any document:** Word, Excel, PowerPoint, OpenDocument, RTF, Markdown, HTML, TXT, CSV and
  Pages files get the same Edit. Their pages are laid out as Convert's PDF lays them out (exactly as
  Office or LibreOffice prints them when one is installed) and open in the PDF page editor; Save
  writes `name (edited).pdf` next to the document, which stays as it was.
- **Video:** Compress, 50% size, Under 10 MB, Under 25 MB, and a timeline editor for Trim, Crop,
  Speed, Join, Frames, Split and Redact.
- **Audio:** the same Compress slices, Normalize, and a waveform editor for Trim, Channels, Bleep
  and Visualizer.

### Reduce size

90%, 80% and so on down to 20% smaller, for photos, video, audio and PDFs. The centre of the wheel
shows the size now, and hovering a slice shows the size it will come out at.

### File actions

Copy, Move to folder, Copy path, Terminal (opens in the file's folder), Duplicate, Rename (new names from
a pattern), Float (a shelf at the screen edge that holds files until you drag them into any app; drop
files on it straight from Explorer or a browser too),
Share (the Windows share sheet), Remove metadata, and Zip (one ZIP of everything dropped).

### Also

- Pictures dragged straight out of a browser, and attachments dragged out of Outlook or Thunderbird,
  work too. Their results go to your Desktop, to Downloads, or to a folder you pick each time.
- Every slice is a recipe, a small JSON file, and you can add your own. See
  [docs/recipes.md](docs/recipes.md).
- Every run is in History and can be undone. Undo refuses if you edited the output since, so it
  never throws away your work.
- Long jobs show their progress in the top panel and can be cancelled there.

## Install

1. Download `ShiftDrop-Setup-<version>.exe` from the
   [Releases](https://github.com/CoPrime69/ShiftDrop/releases) page.
2. Run it. It installs for your user only, into `%LOCALAPPDATA%\Programs\ShiftDrop`, with no admin
   rights and nothing else to install. It adds a Start menu entry and can start ShiftDrop when you
   sign in.

The installer isn't code-signed yet (see [Code signing policy](#code-signing-policy)), so Windows SmartScreen may
say "Windows protected your PC". Choose **More info**, then **Run anyway**.

ShiftDrop needs Windows 10 22H2 or Windows 11, 64-bit. To uninstall, use Settings > Apps. Your
settings, recipes and history in `%LOCALAPPDATA%\ShiftDrop` are kept.

## How to use it

- **Drag and press Shift.** Start dragging one or more files, from Explorer, the desktop or any app
  that drags real files, and press Shift. The wheel stays open when you let go of Shift. Drop on a
  slice to run it. Drop on the centre or press Esc to cancel. Drag off the wheel and the drop goes
  wherever you release it, as usual.
- **Switch sections.** Turn the mouse wheel to step through Convert, Tools, Reduce size and File
  actions. No mouse wheel? Keep Shift held and press 1, 2, 3 or 4.
- **Use the keyboard.** While the wheel is open, the arrow keys pick a slice and Enter runs it.
- **Without dragging.** Select files in Explorer and press **Ctrl+Shift+Space**, or right-click them
  and choose **ShiftDrop…** (on Windows 11 it's under Show more options). The wheel opens at the
  cursor; click a slice.
- **The tray menu** has History (with Undo), Settings, Show Float shelf (the shelf stays on screen,
  empty or not, until you untick it or press its ×), the wheel's size (Auto,
  Small, Medium, Large) and style (Solid or Glass), where browser drops are saved, Start with
  Windows, and the recipes and logs folders.
- **The Settings window** turns sections or single slices off, and sets the theme, the output name
  style (`photo (converted).png`, `photo-converted.png`, `photo_converted.png`, or a `ShiftDrop`
  subfolder) and which terminal File actions › Terminal opens.

Outputs are named `photo (converted).png`, then `photo (converted 2).png` and so on. An existing
file is never replaced.

## Privacy

- **Offline.** ShiftDrop itself makes no network connections: no telemetry, no accounts. CI fails
  the build if ShiftDrop.exe or the archive worker imports a networking library.
- **Updates** are the one exception, and only `ShiftDrop-Updater.exe` (installed next to the app)
  goes online. Once a day, and when you press **Check now**, it sends one GET to
  `https://api.github.com/repos/CoPrime69/ShiftDrop/releases/latest` with the User-Agent
  `ShiftDrop-Updater/<version>`, no cookies and no sign-in. When you update (or with Install
  automatically) it downloads that release's `ShiftDrop-Setup-<version>.exe` and `SHA256SUMS.txt`
  from GitHub's release downloads and refuses the installer unless its SHA-256 matches. Nothing about
  you, your files or your settings is sent. To turn it off: **Settings › Updates › When an update is
  available › Off** (or `[Updates] Mode=off` in `settings.ini`); then nothing goes online unless you
  press Check now.
- **Video and audio** go through a bundled LGPL build of [FFmpeg](https://ffmpeg.org), run as a
  separate process. It is built without network support, and ShiftDrop only lets it open local
  files.
- **Archives** are read by a separate worker inside a Windows AppContainer with no permissions. It
  can't open your files or reach the network, and it only gets the one archive it reads. ShiftDrop
  checks every name before writing anything, refuses `..` and absolute paths, skips links, and stops
  zip bombs at a size limit.
- **OCR and face detection** use what Windows already has. Nothing is downloaded.
- Everything ShiftDrop keeps (settings, history, recipes, logs) stays in `%LOCALAPPDATA%\ShiftDrop`
  on your PC.

## Limitations

- **Office layouts.** Exact PDFs of Word, Excel and PowerPoint files need Microsoft Office or
  LibreOffice installed, and slides as pictures need PowerPoint itself. ShiftDrop drives the
  installed app invisibly and closes it again. Without one, those slices don't appear. If you install
  Office while ShiftDrop runs, restart ShiftDrop.
- **HEIC** needs Windows' "HEIF Image Extensions" to read and "HEVC Video Extensions" to save, both
  from the Microsoft Store. Without them the HEIC slices are dimmed and say what to install. Edits to
  a HEIC (Rotate, Crop and so on) are saved as HEIC when Windows can save HEIC, and as JPG otherwise.
- **RAR** files can be extracted and converted to other archive formats, but not created.
- **Editing a document** saves a PDF. The edits are not written back into the DOCX, XLSX or PPTX.
  PowerPoint, older Word and Excel files (DOC, XLS through Office) and OpenDocument files need
  Microsoft Office or LibreOffice to be edited.
- **Pages** files can be read only when they carry the preview PDF most of them have. ShiftDrop
  can't write Pages files.
- **PDF to DOCX, EPUB or HTML** gives the text, reflowed with its headings and lists, and the
  pictures between the paragraphs. Page layout is not kept. There is no PDF to XLSX or PDF to PPTX.
- **No background removal**, or anything else that needs a machine-learning model.
- **H.264 video** is encoded with your graphics card's encoder, Windows' Media Foundation encoder or
  OpenH264. x264 and x265 are GPL, so they aren't included.
- **Elevated windows.** Windows blocks drops from a normal Explorer onto an app running as
  administrator, so don't run ShiftDrop elevated.
- **Metadata** can be inspected and removed, but not edited field by field.
- **Plugins** are designed ([docs/plugins.md](docs/plugins.md)) but not built.

## Building

You need Visual Studio 2022 with the C++ workload, Git and vcpkg. In a Developer PowerShell for VS
2022, with `VCPKG_ROOT` pointing at vcpkg:

```powershell
./scripts/get-ffmpeg.ps1
cmake --preset x64-release
cmake --build --preset x64-release
ctest --preset x64-release
.\build\x64-release\Release\ShiftDrop.exe
```

[docs/BUILDING.md](docs/BUILDING.md) is the full guide: setting up vcpkg, where ffmpeg comes from,
the presets, the tests and the installer.

## Documentation

- [docs/BUILDING.md](docs/BUILDING.md): build, test and package from a fresh clone
- [docs/macos.md](docs/macos.md): the Mac app (no release yet): build, test and share it
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md): how it works inside, from the mouse hook to undo
- [docs/recipes.md](docs/recipes.md): writing your own slices
- [docs/TESTING.md](docs/TESTING.md): the manual test checklist
- [docs/plugins.md](docs/plugins.md): the plugin design
- [docs/adr/](docs/adr/): records of the main design decisions
- [CHANGELOG.md](CHANGELOG.md): what changed in each release

## Contributing

Bug reports and pull requests are welcome. Read [CONTRIBUTING.md](CONTRIBUTING.md) first. It covers
the rules the code keeps (offline, no GPL, never overwrite a file) and how a new feature plugs in.
Please follow the [code of conduct](CODE_OF_CONDUCT.md), and report security problems privately as
described in [SECURITY.md](SECURITY.md).

## Code signing policy

Free code signing provided by [SignPath.io](https://about.signpath.io), certificate by
[SignPath Foundation](https://signpath.org). ShiftDrop is applying to their program for open-source
projects; until then releases are unsigned, and Windows SmartScreen may say "Windows protected your
PC": choose **More info**, then **Run anyway**. The full policy, with who builds, reviews and approves
each signed release, is at https://getshiftdrop.vercel.app/code-signing.html.

Privacy: this program transfers no information about you to other networked systems. Its only
network use is the daily check for a new version, which asks GitHub for the latest release and can be
turned off during setup or in Settings › Updates. See [Privacy](#privacy).

## Licence

ShiftDrop is released under the [MIT licence](LICENSE). It is built with third-party libraries
under their own licences, and the bundled `ffmpeg.exe` is under the LGPL. See
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
