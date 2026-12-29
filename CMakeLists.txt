cmake_minimum_required(VERSION 3.24)

# Static CRT (/MT) so the result is a single ShiftDrop.exe with no VC++ redistributable.
# Must be set before project(); CMP0091 is NEW because of the minimum version above.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# The version is written in VERSION and nowhere else: the project, the generated Version.h (the app
# and its .rc), the installer and the release all take it from there (docs/BUILDING.md, "Releases").
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" SHIFTDROP_VERSION LIMIT_COUNT 1)
string(STRIP "${SHIFTDROP_VERSION}" SHIFTDROP_VERSION)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")

project(ShiftDrop VERSION ${SHIFTDROP_VERSION} LANGUAGES CXX)
if(WIN32)
  enable_language(RC)   # the version resources (src/*.rc)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(SHIFTDROP_M0 "Build the placeholder gesture build: plain circle, every drop only logs + notifies" OFF)
option(SHIFTDROP_TESTS "Build the unit tests (ctest)" ON)
# Only CI's release build turns this on: it shows "0.7.0"; every other build is a pre-release of the
# next version, "0.7.1-dev.3+<commit>" (scripts/make-version-header.cmake).
option(SHIFTDROP_RELEASE "The build that publishes the release: the version without -dev.N+commit" OFF)
set(SHIFTDROP_COMMIT "" CACHE STRING "Commit the version names and counts from (empty: git's HEAD at build time)")

# Version.h, regenerated at every build (the commit moves without a configure) and rewritten only
# when its text changes. Targets that include it depend on shiftdrop_version.
set(SHIFTDROP_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
set(SHIFTDROP_VERSION_COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}"
  "-DOUT=${SHIFTDROP_GENERATED_DIR}/Version.h" "-DRELEASE=${SHIFTDROP_RELEASE}" "-DCOMMIT=${SHIFTDROP_COMMIT}"
  -P "${CMAKE_SOURCE_DIR}/scripts/make-version-header.cmake")
execute_process(COMMAND ${SHIFTDROP_VERSION_COMMAND} COMMAND_ERROR_IS_FATAL ANY)
add_custom_target(shiftdrop_version
  COMMAND ${SHIFTDROP_VERSION_COMMAND}
  BYPRODUCTS "${SHIFTDROP_GENERATED_DIR}/Version.h"
  COMMENT "Version.h"
  VERBATIM)

# BuiltinRecipes.h: src/recipes/builtin.json, the built-in slices the Windows, Linux and Mac apps share
# (docs/recipes.md), as bytes compiled into the program (a byte list, since MSVC limits string
# literals to 64 KB). Made at configure time, which a change to the file triggers; it is rewritten only
# when its text changes.
set(SHIFTDROP_RECIPES_JSON "${CMAKE_CURRENT_SOURCE_DIR}/src/recipes/builtin.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SHIFTDROP_RECIPES_JSON}")
file(READ "${SHIFTDROP_RECIPES_JSON}" SHIFTDROP_RECIPES_BYTES HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," SHIFTDROP_RECIPES_BYTES "${SHIFTDROP_RECIPES_BYTES}")
string(REGEX REPLACE "((0x..,){32})" "\\1\n" SHIFTDROP_RECIPES_BYTES "${SHIFTDROP_RECIPES_BYTES}")
file(CONFIGURE OUTPUT "${SHIFTDROP_GENERATED_DIR}/BuiltinRecipes.h" @ONLY CONTENT [[
// Made by CMakeLists.txt from src/recipes/builtin.json; edit that file instead.
#pragma once
#include <string_view>
namespace sd
{
    inline constexpr unsigned char kBuiltInRecipesBytes[] = {
@SHIFTDROP_RECIPES_BYTES@};
    inline std::string_view BuiltInRecipesJson()
    {
        return { reinterpret_cast<const char*>(kBuiltInRecipesBytes), sizeof(kBuiltInRecipesBytes) };
    }
}
]])

# Linux builds from src/platform/linux/Linux.cmake, with the distro's libraries; everything below is
# the Windows build.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  include(src/platform/linux/Linux.cmake)
  return()
endif()

if(NOT MSVC)
  message(FATAL_ERROR "ShiftDrop is built with MSVC (Visual Studio 2022). Use the presets in CMakePresets.json.")
endif()

# All from vcpkg.json (manifest mode), linked statically (x64-windows-static triplet).
find_package(wil CONFIG REQUIRED)
find_package(unofficial-sqlite3 CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(WebP CONFIG REQUIRED)
find_package(qpdf CONFIG REQUIRED)   # PDF structure: merge, organize, compress, text layer (Apache-2.0)
find_package(ZLIB REQUIRED)          # Flate streams of the PDFs we write
find_package(libavif CONFIG REQUIRED)   # AVIF: dav1d decodes, aom encodes (BSD-2-Clause)
find_package(lunasvg CONFIG REQUIRED)   # SVG input (MIT)
find_package(miniz CONFIG REQUIRED)    # ZIP containers: DOCX, XLSX, ODS, EPUB (MIT)
find_package(pugixml CONFIG REQUIRED)  # XML of those containers (MIT)
find_package(md4c CONFIG REQUIRED)     # Markdown parsing, CommonMark + GitHub tables (MIT)
find_package(LibArchive REQUIRED)    # ZIP, TAR, 7z, RAR (BSD-2); vcpkg's wrapper adds its static codecs
# QPDF's exported link interface names its static dependencies by bare name (zlib's "zs"), so the
# linker must be able to find them in vcpkg's lib folder.
if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
  link_directories("${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}$<$<CONFIG:Debug>:/debug>/lib")
endif()
get_target_property(SHIFTDROP_QPDF_LINKS qpdf::libqpdf INTERFACE_LINK_LIBRARIES)
message(STATUS "qpdf links: ${SHIFTDROP_QPDF_LINKS}")

set(SHIFTDROP_DEFINES
  UNICODE _UNICODE            # wide-character Win32 APIs only
  WIN32_LEAN_AND_MEAN NOMINMAX
  _WIN32_WINNT=0x0A00 WINVER=0x0A00   # Windows 10/11 API surface
)
set(SHIFTDROP_OPTIONS /W4 /permissive- /utf-8 /EHsc /Zc:__cplusplus /MP)
# Smaller Release exes: each global in its own section (/Gw) so the linker can drop unreferenced
# functions and data (/OPT:REF) and fold identical ones (/OPT:ICF). No debug info is written.
list(APPEND SHIFTDROP_OPTIONS $<$<CONFIG:Release>:/Gw>)
add_link_options($<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)

# Everything that does not need the gesture UI: recipes, the image pipeline, history, undo, file
# actions. The app and the tests both link it.
add_library(shiftdrop_core STATIC
  src/Action.cpp
  src/AppCore.cpp       # the app's logic, shared with the Linux app: the wheel's contents, drops and batches (unit-tested)
  src/AppVersion.cpp   # the version the app shows (the only core file that includes Version.h)
  src/Ask.cpp       # questions a running job asks (a password, print every row?) on the UI thread
  src/Clipboard.cpp
  # Small helpers every area shares: text, paths, whole files, error codes, %TEMP%, sizes and times
  src/ErrorText.cpp
  src/FileIo.cpp
  src/FormatText.cpp
  src/PathUtil.cpp
  src/Strings.cpp
  src/Theme.cpp         # Windows' colours, fonts and bitmaps for what draws with Direct2D
  src/TempPath.cpp
  # The Win32 side of shared code, behind small seams (src/platform/*.h)
  src/platform/win/ArchiveWorker.cpp
  src/platform/win/AudioOutput.cpp
  src/platform/win/PreviewPicture.cpp
  src/platform/win/SaveFrame.cpp
  src/platform/win/AccentColour.cpp
  src/platform/win/Clock.cpp
  src/platform/win/CodePages.cpp
  src/platform/win/CompoundFile.cpp
  src/platform/win/D2DPainter.cpp   # Painter.h with Direct2D and DirectWrite
  src/platform/win/MarkText.cpp     # text on pictures, laid out by DirectWrite
  src/platform/win/PhotoRender.cpp  # the photo tools' results on the GPU
  src/platform/win/DraggedFiles.cpp
  src/platform/win/Editors.cpp
  src/platform/win/EntryNames.cpp
  src/platform/win/Errors.cpp
  src/platform/win/FileNames.cpp
  src/platform/win/Files.cpp
  src/platform/win/FrameFiles.cpp
  src/platform/win/Ini.cpp
  src/platform/win/MoveItems.cpp   # Move and Rename, through the shell
  src/platform/win/OwnFiles.cpp
  src/platform/win/Process.cpp
  src/platform/win/ProgramRun.cpp
  src/platform/win/QuestionUi.cpp
  src/platform/win/RecycleBin.cpp
  src/platform/win/Region.cpp
  src/platform/win/RichText.cpp
  src/platform/win/SecureWipe.cpp
  src/platform/win/SettingsPath.cpp
  src/platform/win/Staging.cpp
  src/platform/win/StagingStream.cpp   # staging files as COM streams, for the WIC encoders
  src/platform/win/StdioFile.cpp
  src/platform/win/SvgFonts.cpp
  src/platform/win/Text.cpp
  src/platform/win/Threads.cpp
  src/platform/win/Worker.cpp
  src/Ffmpeg.cpp
  src/FileActions.cpp
  src/FileMove.cpp
  src/Hash.cpp
  src/HistoryStore.cpp
  src/HistoryView.cpp   # what the History window shows: search, filters, row states
  src/KitButtons.cpp    # the editors' push buttons and what the mouse does to them
  src/KitDrawing.cpp    # how the windows' buttons look, drawn through Painter.h on every platform
  src/ImagePipeline.cpp
  src/ImageRecipe.cpp
  src/JobQueue.cpp
  src/Log.cpp
  src/Media.cpp
  src/Modules.cpp          # the list of feature modules (Windows)
  src/ModuleRegistry.cpp   # what the core does with that list
  src/OutputPath.cpp
  src/PanelDrawing.cpp  # how the top panel looks, drawn through Painter.h on every platform
  src/PanelLayout.cpp   # the top panel's size and the switcher's layout
  src/PipelineRunner.cpp
  src/Recipe.cpp
  src/RecipeStore.cpp
  src/Settings.cpp
  src/TrayMenu.cpp     # what the tray menu holds, on every platform
  src/TrayPopupMenu.cpp   # ...as a Win32 popup menu
  src/Accent.cpp    # the accent colour: its presets, their tones and the one every window draws with
  src/Palette.cpp       # the brand's colour tokens, the wheel's and the top panel's palette, and motion
  src/ThemeTokens.cpp   # what the editors and the standard controls take from the tokens
  src/EditorChrome.cpp  # where an editor's tool bar, panel and footer go, and the kit's sizes
  src/Features.cpp
  src/SettingsPages.cpp   # the Settings window's pages: where every setting lives (unit-tested)
  src/WheelContents.cpp   # Settings › Wheel: sections, kinds of file and slices on and off (unit-tested)
  src/StagedOutput.cpp
  src/Startup.cpp
  src/Undo.cpp
  src/WheelDrawing.cpp  # how the wheel looks, drawn through Painter.h on every platform
  src/VirtualDrop.cpp
  src/Wic.cpp       # the WIC factory, EXIF orientation and pixel copies every image area shares
  src/DropTarget.cpp       # the wheel's OLE drop target and the drag picture over it
  src/DropDescription.cpp
  src/rename/RenamePattern.cpp   # File actions › Rename…: names from a pattern
  src/toast/ToastXml.cpp         # what a finished batch's toast says
  src/updates/Updates.cpp        # check for updates: versions, the release, the 7 days, SHA256SUMS, update.json
  # Keyboard picking and the wheel without a drag, predicted output, metadata inspector
  src/keyboard/Hotkey.cpp
  src/keyboard/KeyNav.cpp
  src/keyboard/ShellVerb.cpp
  src/keyboard/WheelLabels.cpp   # how each slice label fits its tile, and the centre beside the drag picture
  src/keyboard/WheelLayout.cpp
  src/keyboard/WheelRequest.cpp
  src/preview/Prediction.cpp
  src/preview/Predictor.cpp
  src/inspect/InspectModule.cpp
  src/inspect/Metadata.cpp
  src/inspect/MetadataReader.cpp
  src/inspect/ProbeReport.cpp
  src/shelf/Carry.cpp
  src/shelf/ShelfCore.cpp      # the Float shelf's logic, shared with the Linux app (unit-tested)
  src/shelf/ShelfDrawing.cpp   # how the shelf looks, drawn through Painter.h on every platform
  src/shelf/ShelfGeometry.cpp
  src/shelf/ShelfModule.cpp
  src/shelf/ShelfStore.cpp
  src/canvas/Covers.cpp
  src/canvas/Editor.cpp
  src/canvas/EditorView.cpp      # the picture editor itself; its window is the platform's
  src/canvas/SignatureView.cpp   # the signature pad, the same way
  src/pdf/MergeView.cpp          # Merge PDFs' list
  src/pdf/PageView.cpp           # and every page of the PDFs
  src/canvas/Geometry.cpp
  src/canvas/PictureEngine.cpp   # what Crop, Redact and the photo tools share: the files they take, edited copies
  src/canvas/Raster.cpp
  src/canvas/RegionTool.cpp
  src/canvas/Regions.cpp
  src/crop/CropEngine.cpp
  src/crop/CropMath.cpp
  src/crop/CropTool.cpp
  src/imagetools/ImageToolsModule.cpp
  src/metadata/Container.cpp
  src/metadata/Exif.cpp
  src/metadata/MediaMetadata.cpp
  src/metadata/Metadata.cpp
  src/redact/Pii.cpp
  src/redact/RedactEngine.cpp
  src/redact/RedactTool.cpp
  src/redact/Vision.cpp
  src/sharesafe/ShareSafeEngine.cpp
  # PDF module: plain C++ and QPDF; the WinRT and UI parts are in the libraries below
  src/pdf/EditFolders.cpp
  src/pdf/FontSubset.cpp
  src/pdf/ImagePdf.cpp
  src/pdf/PageEdits.cpp
  src/pdf/PageMarks.cpp
  src/pdf/PageRenderer.cpp
  src/pdf/PagePlan.cpp
  src/pdf/PdfCompress.cpp
  src/pdf/PdfContent.cpp
  src/pdf/PdfDoc.cpp
  src/pdf/PdfImages.cpp
  src/pdf/DocumentPages.cpp
  src/pdf/PdfEngine.cpp
  src/pdf/PdfModule.cpp
  src/pdf/PdfText.cpp
  src/pdf/PdfWriter.cpp
  src/pdf/TextLayout.cpp
  src/pdf/Wic.cpp
  src/ocr/Ocr.cpp
  src/ocr/OcrEngine.cpp
  src/ocr/TextLayer.cpp
  src/share/ShareEngine.cpp
  # Documents, spreadsheets, subtitles and the Office bridge
  src/docs/Bytes.cpp
  src/docs/DocModel.cpp
  src/docs/DocsModule.cpp
  src/docs/DocumentPdf.cpp
  src/docs/Docx.cpp
  src/docs/Epub.cpp
  src/docs/Html.cpp
  src/docs/Markdown.cpp
  src/docs/PageLayout.cpp
  src/docs/Pages.cpp
  src/docs/Paper.cpp
  src/docs/PdfPrint.cpp
  src/docs/PdfSource.cpp
  src/docs/PlainText.cpp
  src/docs/Rtf.cpp
  src/docs/Zip.cpp
  src/sheets/Ods.cpp
  src/sheets/SheetsModule.cpp
  src/sheets/Workbook.cpp
  src/sheets/Xls.cpp
  src/sheets/Xlsx.cpp
  src/subtitles/Subtitles.cpp
  src/subtitles/SubtitlesModule.cpp
  src/officebridge/LibreOffice.cpp
  src/officebridge/OfficeBridge.cpp
  src/officebridge/OfficeCom.cpp
  src/officebridge/OfficeFiles.cpp
  src/officebridge/OfficeModule.cpp
  # Video and audio tools: engines and the editor's pure maths; the editor window is in the app
  src/mediaeditor/EditorApi.cpp
  src/mediaeditor/EditorLayout.cpp
  src/mediaeditor/EditorTools.cpp
  src/mediaeditor/EditorUi.cpp
  src/mediaeditor/MediaLoader.cpp
  src/mediaeditor/MediaView.cpp   # the video and audio editor itself; its window is the platform's
  src/mediaeditor/Playback.cpp
  src/mediaeditor/MediaProbe.cpp
  src/mediaeditor/MediaTools.cpp
  src/mediaeditor/MediaToolsModule.cpp
  src/mediaeditor/Timeline.cpp
  src/videotools/VideoEngine.cpp
  src/videotools/VideoTools.cpp
  src/audiotools/AudioEngine.cpp
  src/audiotools/AudioTools.cpp
  src/archive/ArchiveFormats.cpp
  src/archive/ArchiveModule.cpp
  src/archive/ArchiveReader.cpp
  src/archive/ArchiveSource.cpp
  src/archive/ArchiveWriter.cpp
  src/archive/Entries.cpp
  src/archive/EntryPipe.cpp
  src/archive/Sinks.cpp
  src/sandbox/MediaSandbox.cpp
  src/sandbox/Sandbox.cpp
  src/sandbox/SandboxSettings.cpp
  src/sandbox/Worker.cpp
  # Image formats beyond WIC (AVIF, SVG, HEIC through Windows' codec), plugged into ImagePipeline,
  # and every frame of an animated GIF or multi-page TIFF
  src/formats/Avif.cpp
  src/formats/AvifHook.cpp
  src/formats/Formats.cpp
  src/formats/Frames.cpp
  src/formats/Heic.cpp
  src/formats/Pixels.cpp
  src/formats/Svg.cpp
  src/formats/SvgHook.cpp
  # Photo tools: Edit Photos, Annotate, Background, Collage; Direct2D on the GPU (WARP without one)
  src/photo/Adjust.cpp
  src/photo/AnnotateTool.cpp
  src/photo/Annotations.cpp
  src/photo/BackgroundTool.cpp
  src/photo/CollageTool.cpp
  src/photo/Compose.cpp
  src/photo/Drawing.cpp      # the results of Annotate, Background and Collage, through Painter.h on every platform
  src/photo/EditTool.cpp
  src/photo/Effects.cpp
  src/photo/Filters.cpp
  src/photo/Gpu.cpp
  src/photo/Layout.cpp
  src/photo/MarksToPdf.cpp
  src/photo/PhotoEngine.cpp
  src/photo/PhotoModule.cpp
  src/photo/Signatures.cpp
  src/photo/TextBox.cpp
)
target_include_directories(shiftdrop_core PUBLIC src "${SHIFTDROP_GENERATED_DIR}")
add_dependencies(shiftdrop_core shiftdrop_version)
target_compile_definitions(shiftdrop_core PUBLIC ${SHIFTDROP_DEFINES})
target_compile_options(shiftdrop_core PRIVATE ${SHIFTDROP_OPTIONS})
target_link_libraries(shiftdrop_core PUBLIC
  WIL::WIL
  unofficial::sqlite3::sqlite3
  nlohmann_json::nlohmann_json
  WebP::webp
  WebP::libwebpmux   # animated WebP (a GIF converted to WebP stays animated)
  qpdf::libqpdf
  ZLIB::ZLIB
  avif
  lunasvg::lunasvg
  miniz::miniz
  pugixml::pugixml
  md4c::md4c
  LibArchive::LibArchive
  windowscodecs bcrypt shlwapi ole32 oleaut32 shell32 user32 advapi32 propsys
  dwrite gdi32 winspool   # documents to PDF: DirectWrite layout printed to Microsoft Print to PDF
  d2d1 d3d11 dxgi dxguid  # photo tools: Direct2D on the GPU (WARP without one); dxguid has the effect CLSIDs
  dwmapi shcore           # Theme.cpp
)

# Windows Runtime parts of the PDF module: Windows.Data.Pdf rendering, Windows.Media.Ocr, the
# share sheet and toasts, through C++/WinRT (Windows SDK headers). Object libraries, so each file's static
# initialiser that installs it into the core's hooks is always linked in.
add_library(shiftdrop_winrt OBJECT
  src/pdf/WinPdfRenderer.cpp
  src/ocr/WinOcr.cpp
  src/share/WinShare.cpp
  src/redact/WinFaces.cpp
  src/toast/WinToasts.cpp
)
target_compile_options(shiftdrop_winrt PRIVATE ${SHIFTDROP_OPTIONS} /bigobj)
target_link_libraries(shiftdrop_winrt PUBLIC shiftdrop_core windowsapp)

# The PDF editor windows (Merge, Organize): app-only UI on the editors' frame (src/EditorFrame.cpp).
add_library(shiftdrop_pdf_ui OBJECT
  src/pdf/PageEditors.cpp
  src/pdf/PageWindows.cpp
)
target_compile_options(shiftdrop_pdf_ui PRIVATE ${SHIFTDROP_OPTIONS})
target_link_libraries(shiftdrop_pdf_ui PUBLIC shiftdrop_core d2d1 dwrite dwmapi)

add_executable(ShiftDrop WIN32
  src/main.cpp
  src/MouseHook.cpp
  src/Overlay.cpp
  src/Island.cpp
  src/Accessibility.cpp   # screen readers: the wheel and the top panel through UI Automation
  src/Canvas.cpp
  src/PanelWindow.cpp   # what the wheel, the top panel, the shelf and the preview card share
  src/Tray.cpp
  src/DialogWindow.cpp   # the frame of Settings, History, Rename and the inspector
  src/AskWindow.cpp      # the question window: a password, how loud, print every row?
  src/EditorFrame.cpp    # the frame of the PDF, picture and video/audio editors
  src/HistoryWindow.cpp
  src/SettingsWindow.cpp
  src/rename/RenameWindow.cpp
  src/keyboard/ExplorerSelection.cpp
  src/keyboard/KeyboardController.cpp
  src/preview/PreviewCard.cpp
  src/inspect/InspectorWindow.cpp
  src/shelf/ShelfWindow.cpp
  # The video and audio tools' timeline editor, its window
  src/mediaeditor/MediaWindow.cpp
  src/canvas/EditorWindow.cpp
  src/canvas/SignaturePad.cpp   # draw or pick a signature, over the picture editor
  src/updates/UpdateController.cpp   # when to start the updater, the update window, the tray item
  src/ShiftDrop.rc
  src/app.manifest      # CMake passes .manifest sources to the linker (/MANIFESTINPUT), which embeds it
)
target_compile_definitions(ShiftDrop PRIVATE $<$<BOOL:${SHIFTDROP_M0}>:SHIFTDROP_M0=1>)
add_dependencies(ShiftDrop shiftdrop_version)   # ShiftDrop.rc includes Version.h
target_compile_options(ShiftDrop PRIVATE ${SHIFTDROP_OPTIONS})
target_link_libraries(ShiftDrop PRIVATE shiftdrop_core shiftdrop_winrt shiftdrop_pdf_ui d2d1 dwrite dwmapi shcore gdi32 comctl32 uxtheme uiautomationcore oleacc)

# The sealed engine host: parses archives inside an AppContainer with no capabilities. A
# separate small exe (no UI, COM or shell code) so the sandboxed image holds only the parsers. It
# lives in "engines" next to ffmpeg.exe; every build copies it there so the build folder runs like
# an install.
add_executable(ShiftDropWorker WIN32 src/sandbox/WorkerExe.cpp src/Worker.rc)
target_compile_options(ShiftDropWorker PRIVATE ${SHIFTDROP_OPTIONS})
target_link_libraries(ShiftDropWorker PRIVATE shiftdrop_core)
add_dependencies(ShiftDropWorker shiftdrop_version)   # Worker.rc includes Version.h
add_dependencies(ShiftDrop ShiftDropWorker)
add_custom_command(TARGET ShiftDropWorker POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:ShiftDropWorker>/engines"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:ShiftDropWorker>" "$<TARGET_FILE_DIR:ShiftDropWorker>/engines/ShiftDropWorker.exe"
  COMMENT "Copying ShiftDropWorker.exe into engines")

# The updater: checks for, downloads and installs a new release (src/updates/). The one program of an
# install that goes online, so WinHTTP is linked here and nowhere else (scripts/check-imports.ps1).
# ShiftDrop.exe starts it from the same folder; every build puts it next to the app.
add_executable(ShiftDropUpdater WIN32 src/updates/UpdaterMain.cpp src/updates/Http.cpp src/Updater.rc src/app.manifest)
set_target_properties(ShiftDropUpdater PROPERTIES OUTPUT_NAME ShiftDrop-Updater)
target_compile_options(ShiftDropUpdater PRIVATE ${SHIFTDROP_OPTIONS})
target_link_libraries(ShiftDropUpdater PRIVATE shiftdrop_core winhttp)
add_dependencies(ShiftDropUpdater shiftdrop_version)   # Updater.rc includes Version.h
add_dependencies(ShiftDrop ShiftDropUpdater)

# Video and audio go through ffmpeg.exe in "engines" next to ShiftDrop.exe. scripts/get-ffmpeg.ps1
# downloads it into build/engines; when it is there, every build copies it next to the exe so the
# build folder runs like an install. Without it the app still builds and runs, with media disabled.
set(SHIFTDROP_ENGINES_DIR "${CMAKE_SOURCE_DIR}/build/engines" CACHE PATH "Folder holding ffmpeg.exe (scripts/get-ffmpeg.ps1)")
if(EXISTS "${SHIFTDROP_ENGINES_DIR}/ffmpeg.exe")
  add_custom_command(TARGET ShiftDrop POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:ShiftDrop>/engines"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SHIFTDROP_ENGINES_DIR}/ffmpeg.exe" "$<TARGET_FILE_DIR:ShiftDrop>/engines/ffmpeg.exe"
    COMMENT "Copying engines/ffmpeg.exe next to ShiftDrop.exe")
else()
  message(STATUS "No ffmpeg.exe in ${SHIFTDROP_ENGINES_DIR}: run scripts/get-ffmpeg.ps1 to enable video and audio")
endif()

if(SHIFTDROP_TESTS)
  enable_testing()
  find_package(GTest CONFIG REQUIRED)
  add_executable(shiftdrop_tests
    tests/TestMain.cpp
    tests/OutputPathTests.cpp
    tests/AskTests.cpp
    tests/RecipeTests.cpp
    tests/HistoryTests.cpp
    tests/PipelineTests.cpp
    tests/MediaTests.cpp
    tests/KeyboardTests.cpp
    tests/WheelLabelTests.cpp
    tests/PreviewTests.cpp
    tests/InspectTests.cpp
    tests/KitDrawingTests.cpp
    tests/ShelfCoreTests.cpp
    tests/ShelfTests.cpp
    tests/PdfTests.cpp
    tests/OcrTests.cpp
    tests/DocsTests.cpp
    tests/SheetsTests.cpp
    tests/SubtitlesTests.cpp
    tests/OfficeTests.cpp
    tests/VideoToolsTests.cpp
    tests/AudioToolsTests.cpp
    tests/CanvasTests.cpp
    tests/CropTests.cpp
    tests/RedactTests.cpp
    tests/SignatureViewTests.cpp
    tests/PageViewTests.cpp
    tests/MediaViewTests.cpp
    tests/ShareSafeTests.cpp
    tests/ArchiveTests.cpp
    tests/SandboxTests.cpp
    tests/VirtualDropTests.cpp
    tests/PanelTests.cpp
    tests/AccentTests.cpp
    tests/AppCoreTests.cpp
    tests/ThemeTests.cpp
    tests/TrayIconTests.cpp
    tests/TrayMenuTests.cpp
    tests/FormatsTests.cpp
    tests/FramesTests.cpp
    tests/PhotoTests.cpp
    tests/FillSignTests.cpp
    tests/BenchTests.cpp
    tests/FileActionsTests.cpp
    tests/FileMoveTests.cpp
    tests/RenameTests.cpp
    tests/ToastTests.cpp
    tests/FfmpegComponentsTests.cpp
    tests/HelperTests.cpp
    tests/SettingsTests.cpp
    tests/UpdatesTests.cpp
    tests/VersionTests.cpp
    tests/PlatformTests.cpp   # the platform seams (src/platform), the same tests as on Linux
    # Cases that need Windows (Win32 calls, COM streams, Windows paths, every feature module); Linux
    # has its own in tests/platform/linux
    tests/platform/win/WinArchiveTests.cpp
    tests/platform/win/WinAskTests.cpp
    tests/platform/win/WinDocsTests.cpp
    tests/platform/win/WinEditorDrawingTests.cpp
    tests/platform/win/WinFormatsTests.cpp
    tests/platform/win/WinFramesTests.cpp
    tests/platform/win/WinHelperTests.cpp
    tests/platform/win/WinHistoryTests.cpp
    tests/platform/win/WinKitDrawingTests.cpp
    tests/platform/win/WinMediaDrawingTests.cpp
    tests/platform/win/WinOfficeTests.cpp
    tests/platform/win/WinOutputPathTests.cpp
    tests/platform/win/WinPagesDrawingTests.cpp
    tests/platform/win/WinPanelDrawingTests.cpp
    tests/platform/win/WinPhotoDrawingTests.cpp
    tests/platform/win/WinRecipeTests.cpp
    tests/platform/win/WinRenameTests.cpp
    tests/platform/win/WinShelfDrawingTests.cpp
    tests/platform/win/WinShelfTests.cpp
    tests/platform/win/WinSheetsTests.cpp
    tests/platform/win/WinTrayMenuTests.cpp
    tests/platform/win/WinWheelDrawingTests.cpp
    # The wheel, the top panel, the Float shelf, the picture, PDF and media editors and the windows' controls themselves,
    # which are the app's: how they look is compared with recorded pictures.
    src/Accessibility.cpp
    src/Canvas.cpp
    src/DialogWindow.cpp
    src/EditorFrame.cpp
    src/Island.cpp
    src/Overlay.cpp
    src/PanelWindow.cpp
    src/canvas/EditorWindow.cpp
    src/canvas/SignaturePad.cpp
    src/mediaeditor/MediaWindow.cpp
    src/pdf/PageEditors.cpp
    src/pdf/PageWindows.cpp
    src/shelf/ShelfWindow.cpp
  )
  target_compile_options(shiftdrop_tests PRIVATE ${SHIFTDROP_OPTIONS})
  # tests: TestUtil.h for the test files in tests/platform/win. tests/platform/win: TestUtil.h's
  # helpers that need WIC or the sandbox (PlatformTestUtil.h).
  target_include_directories(shiftdrop_tests PRIVATE tests tests/platform/win)
  # What the bundled ffmpeg.exe is built with; FfmpegComponentsTests checks it covers every argument builder.
  target_compile_definitions(shiftdrop_tests PRIVATE SHIFTDROP_FFMPEG_COMPONENTS="${CMAKE_SOURCE_DIR}/scripts/ffmpeg-components.txt"
    SHIFTDROP_VERSION_FILE="${CMAKE_SOURCE_DIR}/VERSION"   # VersionTests reads it
    SHIFTDROP_PICTURES="${CMAKE_SOURCE_DIR}/tests/platform/win/pictures")   # Pictures.h
  # ws2_32: only the sandbox test's probe (a socket that must fail inside the AppContainer).
  target_link_libraries(shiftdrop_tests PRIVATE shiftdrop_core shiftdrop_winrt GTest::gtest ws2_32 d2d1 dwrite dwmapi shcore gdi32 comctl32 uxtheme uiautomationcore oleacc)
  include(GoogleTest)
  # The MediaEngine tests run the real ffmpeg.exe when there is one; they are skipped otherwise.
  if(EXISTS "${SHIFTDROP_ENGINES_DIR}/ffmpeg.exe")
    file(TO_NATIVE_PATH "${SHIFTDROP_ENGINES_DIR}/ffmpeg.exe" SHIFTDROP_FFMPEG_NATIVE)
    gtest_discover_tests(shiftdrop_tests DISCOVERY_MODE PRE_TEST PROPERTIES ENVIRONMENT "SHIFTDROP_FFMPEG=${SHIFTDROP_FFMPEG_NATIVE}")
  else()
    gtest_discover_tests(shiftdrop_tests DISCOVERY_MODE PRE_TEST)
  endif()
endif()
