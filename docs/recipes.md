# Recipes

Every wheel slice is a recipe: a small JSON file that names one or more steps. The built-in slices
are recipes too, so anything a built-in slice does, a file of your own can do with other
settings. Your own recipes live in `%LOCALAPPDATA%\ShiftDrop\recipes\*.json` and are read at
startup (tray menu > Open recipes folder, then quit ShiftDrop from the tray and start it again).

```jsonc
{
  // Comments are allowed.
  "id": "web-ready",            // letters, digits, - _ . ; the same id as a built-in replaces it
  "label": "Web",               // text on the slice
  "description": "Resize to 2048 px, WebP quality 80, no metadata",
  "ring": "convert",            // section: convert, tools, reduce or files; default convert
  "suffix": "converted",        // output "photo (converted).webp"; default converted
  "steps": [
    { "action": "image.resize", "params": { "maxEdge": 2048 } },
    { "action": "image.strip_metadata" },
    { "action": "image.encode", "params": { "format": "webp", "quality": 80 } }
  ]
}
```

Rules:
- Image recipes end with exactly one `image.encode`, and only the last step may be one.
- A file action (`file.*`) must be the recipe's only step.
- Unknown fields and out-of-range values are errors. A broken file is skipped and named in a
  notification and in the log; the other recipes still load.
- Built-ins come first in a section, then your files sorted by file name. Up to 8 slices fit on one
  ring, 9 to 16 on two, and more page through a "More" slice. Settings can hide any slice.
- All steps run in memory, so a recipe never writes intermediate files and encodes only once.
- A file with the same `id` as a built-in slice replaces it, which is how you change a built-in's
  quality or size.

## Actions

| Action | Parameters | Notes |
|---|---|---|
| `image.resize` | `maxEdge` 16–65535 (default 2048) | Longest edge at most this; never upscales |
| `image.scale` | `percent` 1–100 (default 50) | |
| `image.rotate` | `degrees` "90", "180", "270" (default "90") | Clockwise |
| `image.flip` | `axis` "horizontal", "vertical" | |
| `image.strip_metadata` | | Recipe outputs never carry the source's metadata anyway; this step documents the intent. For a verified scrub use the Share-safe slice |
| `image.encode` | `format` png, jpg, webp, avif, heic, tiff, bmp, same (default png); `quality` 1–100 (default 90) | `same` keeps the source format (HEIC only where Windows can save it, else JPG), or PNG if it can't be written. `heic` needs Windows' HEIF codec |
| `image.compress` | `maxKB` 0–10000000, `percent` 0–99, `quality` 1–100 (default 75) | Last step. JPEG (WebP stays WebP). With `maxKB` or `percent` (of the source's size): the highest quality that fits, scaling the picture down only when even quality 40 is too big; never writes a file over the target. With neither: one encode at `quality`, refused if it isn't smaller than the source |
| `media.convert` | `format` mp4, mov, mkv, webm, avi, wmv, gif, mp3, m4a, wav, flac, ogg, opus, aiff, wma | Only step. Streams the target can hold are copied (no quality loss, near instant) |
| `media.compress` | `targetMB` 0–100000, `percent` 0–99, `maxHeight` 0–4320 (default 1080, 0 = keep) | Only step. H.264 + AAC MP4 (AAC M4A for audio). With a target: bitrates and height planned from the duration, up to 3 tries, never over the target. With neither: a quality preset that must come out smaller |
| `file.copy` | | Clipboard; paste in Explorer |
| `file.move` | | Asks for a folder, then moves; undoable |
| `file.copy_path` | | Quoted paths, one per line |
| `file.terminal` | | Windows Terminal, else PowerShell, in the file's folder |
| `file.duplicate` | | "name (copy).ext" next to the original; undoable |
| `file.rename` | | Opens the Rename… window (names from a pattern); undoable |

Orientation from EXIF is always applied first, and transparent pixels become white for formats
without alpha (JPG, BMP).

## Actions from feature modules

The PDF, archive, document, photo, video and audio features register their own actions, such as
`pdf.merge`, `archive.extract`, `video.speed` or `audio.normalize`. Each is the only step of its
recipe. Their parameters are defined in the module's source (`src/<area>/`), next to its built-in
recipes, which make good examples to copy. Tools that normally open a window first, like Speed or
Normalize, take `"ask": false` to run straight away with the parameters in the recipe:

```json
{ "id": "speed-2x", "label": "2× speed", "description": "Twice as fast, same pitch", "ring": "tools", "icon": "EC4A",
  "steps": [ { "action": "video.speed", "params": { "factor": 2, "ask": false } } ] }
```

`icon` is optional: a Segoe Fluent Icons code point as four hex digits.

## The built-in slices

The built-in slices are recipes too, all written in one file,
[src/recipes/builtin.json](../src/recipes/builtin.json), which the Windows, Linux and Mac apps share.
Windows and Linux compile it in (CMake turns it into `BuiltinRecipes.h` at configure time, and a
change to the file reconfigures); the Mac app reads it from its Resources folder. The file is a JSON
array of recipes in the format above, in wheel order, plus three keys that only it has. The apps
remove them before a recipe is parsed, so they are not part of a recipe of your own:

| Key | Meaning |
|---|---|
| `module` | The feature module whose actions the slice runs, by its `FeatureModule` name (`pdf`, `archive`, `docs`...). Windows and Linux add the slice only when that module is in the build, as part of that module's slices. Without it the slice is the core's. |
| `platforms` | Where the slice exists: any of `"windows"`, `"linux"`, `"mac"`. Without it, everywhere. Show in Finder is `["mac"]`; Rename and the PDF page tools are `["windows", "linux"]`. |
| `mac` | Fields that replace the slice's own on the Mac, such as `"icon"` (an SF Symbol name there, where `icon` itself is a Segoe Fluent Icons code point) or a `"description"` that differs. |

Windows is the reference for ids, labels, descriptions and parameters, and an id never changes, since
your settings and your own recipes name slices by id. Every feature module's slices are in the file
except Inspect's and the Office bridge's, which the Mac app doesn't have; they are still made in the
module's own source (`builtInRecipes` in `src/<area>/`). A slice the Mac doesn't run yet (Redact
Video, Private, Frame, Collage) is `["windows", "linux"]`.
