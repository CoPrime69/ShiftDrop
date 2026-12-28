# The Linux build. The top-level CMakeLists.txt includes this instead of its Windows part on Linux,
# after it has set up Version.h (any other system still stops at its "built with MSVC" check). Paths are relative to the repository root.
#
# The libraries come from the distro (Fedora's packages, linked dynamically), not from vcpkg: the
# distro has every one, a cold build then only compiles ShiftDrop itself, and distro packages such as
# an RPM build against the system's libraries anyway.
#
# shiftdrop_core below holds the files ported so far: the shared ones that build on Linux, and the
# Linux versions in src/platform/linux/ of the Windows files they are named after. A file joins the
# list in the pull request that ports it.

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 13)
  message(FATAL_ERROR "The Linux build needs GCC 13 or later (std::format).")
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 17)
  message(FATAL_ERROR "The Linux build needs Clang 17 or later.")
endif()

find_package(SQLite3 REQUIRED)                 # history.db
# CMake 4.1 renamed FindSQLite3's target; older CMake only has the old name.
if(TARGET SQLite3::SQLite3)
  set(SHIFTDROP_SQLITE SQLite3::SQLite3)
else()
  set(SHIFTDROP_SQLITE SQLite::SQLite3)
endif()
find_package(nlohmann_json CONFIG REQUIRED)    # recipes
find_package(qpdf CONFIG REQUIRED)             # PDF structure
find_package(ZLIB REQUIRED)                    # Flate streams of the PDFs we write
find_package(miniz CONFIG REQUIRED)            # ZIP containers: DOCX, XLSX, ODS, EPUB
find_package(pugixml CONFIG REQUIRED)          # XML of those containers
find_package(md4c CONFIG REQUIRED)             # Markdown
# The image pipeline's codecs (platform/linux/ImageCodecs.h), where Windows has WIC
find_package(PkgConfig REQUIRED)
pkg_check_modules(TURBOJPEG REQUIRED IMPORTED_TARGET libturbojpeg)   # JPEG
find_package(PNG REQUIRED)
find_package(TIFF REQUIRED)
find_package(GIF REQUIRED)
find_package(WebP CONFIG REQUIRED)
find_package(libavif CONFIG REQUIRED)          # AVIF (formats/Avif.cpp, as on Windows)
find_package(lunasvg CONFIG REQUIRED)          # SVG (formats/Svg.cpp, as on Windows)
find_package(Fontconfig REQUIRED)              # the fonts SVG text is drawn with
pkg_check_modules(ARCHIVE REQUIRED IMPORTED_TARGET libarchive>=3.6)   # archives, as on Windows (src/archive)
pkg_check_modules(GSF REQUIRED IMPORTED_TARGET libgsf-1)   # old .xls workbooks (platform/linux/CompoundFile.cpp), where Windows has COM's structured storage
# Documents and spreadsheets to PDF (platform/linux/PdfPrint.cpp), where Windows has DirectWrite and its PDF printer
pkg_check_modules(PANGOCAIRO REQUIRED IMPORTED_TARGET pangocairo cairo-pdf)
pkg_check_modules(GIO REQUIRED IMPORTED_TARGET gio-2.0)   # the Trash, for Undo (platform/linux/RecycleBin.cpp)

set(SHIFTDROP_LINUX_OPTIONS -Wall -Wextra
  # Aggregates in the shared code leave their trailing fields to the defaults
  # (ItemResult{ false, false, {}, L"..." }), which -Wextra reports and MSVC does not.
  -Wno-missing-field-initializers)

add_library(shiftdrop_core STATIC
  src/Accent.cpp
  src/Action.cpp
  src/AppCore.cpp
  src/AppVersion.cpp
  src/Ask.cpp
  src/ErrorText.cpp
  src/Features.cpp
  src/FileMove.cpp
  src/FormatText.cpp
  src/HistoryStore.cpp
  src/HistoryView.cpp
  src/EditorChrome.cpp
  src/KitButtons.cpp
  src/KitDrawing.cpp
  src/ImageRecipe.cpp
  src/JobQueue.cpp
  src/Media.cpp
  src/ModuleRegistry.cpp
  src/OutputPath.cpp
  src/PipelineRunner.cpp
  src/Palette.cpp
  src/PanelDrawing.cpp
  src/PanelLayout.cpp
  src/Recipe.cpp
  src/RecipeStore.cpp
  src/rename/RenamePattern.cpp
  src/Settings.cpp
  src/SettingsPages.cpp
  src/StagedOutput.cpp
  src/Strings.cpp
  src/TrayMenu.cpp
  src/Undo.cpp
  src/WheelContents.cpp
  src/WheelDrawing.cpp
  src/archive/ArchiveFormats.cpp
  src/archive/ArchiveModule.cpp
  src/archive/ArchiveReader.cpp
  src/archive/ArchiveSource.cpp
  src/archive/ArchiveWriter.cpp
  src/archive/Entries.cpp
  src/archive/EntryPipe.cpp
  src/archive/Sinks.cpp
  src/audiotools/AudioTools.cpp
  src/canvas/Geometry.cpp
  src/canvas/Regions.cpp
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
  src/docs/PdfSource.cpp
  src/docs/PlainText.cpp
  src/docs/Zip.cpp
  src/formats/Avif.cpp
  src/formats/Frames.cpp
  src/formats/Pixels.cpp
  src/formats/Svg.cpp
  src/inspect/Metadata.cpp
  src/inspect/ProbeReport.cpp
  src/keyboard/KeyNav.cpp
  src/keyboard/WheelLabels.cpp
  src/keyboard/WheelLayout.cpp
  src/mediaeditor/EditorLayout.cpp
  src/mediaeditor/MediaProbe.cpp
  src/mediaeditor/Timeline.cpp
  src/metadata/Container.cpp
  src/metadata/Exif.cpp
  src/metadata/MediaMetadata.cpp
  src/ocr/Ocr.cpp
  src/ocr/TextLayer.cpp
  src/officebridge/LibreOffice.cpp
  src/officebridge/OfficeFiles.cpp
  src/officebridge/OfficeModule.cpp
  src/pdf/DocumentPages.cpp
  src/pdf/EditFolders.cpp
  src/pdf/FontSubset.cpp
  src/pdf/ImagePdf.cpp
  src/pdf/PagePlan.cpp
  src/pdf/PageRenderer.cpp
  src/pdf/PdfCompress.cpp
  src/pdf/PdfContent.cpp
  src/pdf/PdfDoc.cpp
  src/pdf/PdfEngine.cpp
  src/pdf/PdfImages.cpp
  src/pdf/PdfModule.cpp
  src/pdf/PdfText.cpp
  src/pdf/PdfWriter.cpp
  src/pdf/TextLayout.cpp
  src/photo/Adjust.cpp
  src/photo/Annotations.cpp
  src/photo/Layout.cpp
  src/photo/TextBox.cpp
  src/redact/Pii.cpp
  src/sandbox/SandboxSettings.cpp
  src/sandbox/Worker.cpp
  src/sheets/Ods.cpp
  src/sheets/SheetsModule.cpp
  src/sheets/Workbook.cpp
  src/sheets/Xls.cpp
  src/sheets/Xlsx.cpp
  src/shelf/ShelfCore.cpp
  src/shelf/ShelfDrawing.cpp
  src/shelf/ShelfGeometry.cpp
  src/shelf/ShelfModule.cpp
  src/shelf/ShelfStore.cpp
  src/subtitles/Subtitles.cpp
  src/toast/ToastXml.cpp
  src/videotools/VideoTools.cpp
  # The Linux app's ties to the desktop over D-Bus: the tray, global shortcuts, the portals
  src/platform/linux/app/GlobalShortcuts.cpp
  src/platform/linux/app/Portal.cpp
  src/platform/linux/app/StatusNotifier.cpp
  # The Linux versions of Windows files (named after them) and of src/platform/win/
  src/platform/linux/AccentColour.cpp
  src/platform/linux/ArchiveWorker.cpp
  src/platform/linux/Bmp.cpp
  src/platform/linux/Clock.cpp
  src/platform/linux/CodePages.cpp
  src/platform/linux/CompoundFile.cpp
  src/platform/linux/DesktopSettings.cpp
  src/platform/linux/DraggedFiles.cpp
  src/platform/linux/Editors.cpp
  src/platform/linux/EntryNames.cpp
  src/platform/linux/Errors.cpp
  src/platform/linux/Ffmpeg.cpp
  src/platform/linux/FileIo.cpp
  src/platform/linux/FileNames.cpp
  src/platform/linux/Files.cpp
  src/platform/linux/FormatHooks.cpp
  src/platform/linux/FrameFiles.cpp
  src/platform/linux/Gif.cpp
  src/platform/linux/Hash.cpp
  src/platform/linux/ImageFiles.cpp
  src/platform/linux/ImagePipeline.cpp
  src/platform/linux/Ini.cpp
  src/platform/linux/MoveItems.cpp
  src/platform/linux/NoPdfium.cpp
  src/platform/linux/OwnFiles.cpp
  src/platform/linux/Jpeg.cpp
  src/platform/linux/Log.cpp
  src/platform/linux/Modules.cpp
  src/platform/linux/OfficeBridge.cpp
  src/platform/linux/OpenFile.cpp
  src/platform/linux/Orientation.cpp
  src/platform/linux/PathUtil.cpp
  src/platform/linux/PdfPrint.cpp
  src/platform/linux/PdfWic.cpp
  src/platform/linux/Png.cpp
  src/platform/linux/Process.cpp
  src/platform/linux/ProgramRun.cpp
  src/platform/linux/QuestionUi.cpp
  src/platform/linux/RecycleBin.cpp
  src/platform/linux/Region.cpp
  src/platform/linux/Resize.cpp
  src/platform/linux/Rtf.cpp
  src/platform/linux/Seal.cpp
  src/platform/linux/SecureWipe.cpp
  src/platform/linux/SettingsPath.cpp
  src/platform/linux/Spawn.cpp
  src/platform/linux/Staging.cpp
  src/platform/linux/StdioFile.cpp
  src/platform/linux/SvgFonts.cpp
  src/platform/linux/TempPath.cpp
  src/platform/linux/Text.cpp
  src/platform/linux/Threads.cpp
  src/platform/linux/Tiff.cpp
  src/platform/linux/Unshown.cpp
  src/platform/linux/WebP.cpp
  src/platform/linux/Worker.cpp
  src/platform/linux/Xdg.cpp
)
target_include_directories(shiftdrop_core PUBLIC src "${SHIFTDROP_GENERATED_DIR}")
add_dependencies(shiftdrop_core shiftdrop_version)   # AppVersion.cpp includes Version.h
target_compile_options(shiftdrop_core PRIVATE ${SHIFTDROP_LINUX_OPTIONS})
target_link_libraries(shiftdrop_core PUBLIC
  ${SHIFTDROP_SQLITE}
  nlohmann_json::nlohmann_json
  qpdf::libqpdf
  ZLIB::ZLIB
  miniz::miniz
  pugixml::pugixml
  md4c::md4c
  PkgConfig::TURBOJPEG
  PNG::PNG
  TIFF::TIFF
  GIF::GIF
  WebP::webp
  WebP::libwebpmux   # animated WebP (a GIF converted to WebP stays animated)
  avif
  lunasvg::lunasvg
  Fontconfig::Fontconfig
  PkgConfig::GIO
  PkgConfig::GSF
  PkgConfig::PANGOCAIRO
  PkgConfig::ARCHIVE
)

# The sealed engine host: parses archives in a process that can open nothing and reach no network
# (platform/linux/Seal.cpp). It lives in "engines" beside the program, with ffmpeg.
add_executable(ShiftDropWorker src/platform/linux/WorkerExe.cpp)
target_compile_options(ShiftDropWorker PRIVATE ${SHIFTDROP_LINUX_OPTIONS})
target_link_libraries(ShiftDropWorker PRIVATE shiftdrop_core)
target_link_options(ShiftDropWorker PRIVATE -Wl,--gc-sections -Wl,--as-needed)
set_target_properties(ShiftDropWorker PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/engines")

if(SHIFTDROP_TESTS)
  enable_testing()
  find_package(GTest CONFIG REQUIRED)
  # The test files whose code runs on Linux so far, one per module as on Windows.
  add_executable(shiftdrop_tests
    tests/TestMain.cpp
    tests/AccentTests.cpp
    tests/AppCoreTests.cpp
    tests/ArchiveTests.cpp
    tests/AskTests.cpp
    tests/FormatsTests.cpp
    tests/FramesTests.cpp
    tests/HelperTests.cpp
    tests/HistoryTests.cpp
    tests/OfficeTests.cpp
    tests/OutputPathTests.cpp
    tests/PipelineTests.cpp
    tests/RecipeTests.cpp
    tests/DocsTests.cpp
    tests/FileMoveTests.cpp
    tests/SheetsTests.cpp
    tests/RenameTests.cpp
    tests/SettingsTests.cpp
    tests/KitDrawingTests.cpp
    tests/ShelfCoreTests.cpp
    tests/ShelfTests.cpp
    tests/ToastTests.cpp
    tests/TrayIconTests.cpp
    tests/TrayMenuTests.cpp
    tests/VersionTests.cpp
    tests/PlatformTests.cpp   # the platform seams (src/platform), the same tests as on Windows
    # Linux's own cases where the rules differ (POSIX paths, the XDG folders, fewer feature modules);
    # Windows' are in tests/platform/win
    tests/platform/linux/LinuxArchiveTests.cpp
    tests/platform/linux/LinuxCodecTests.cpp
    tests/platform/linux/LinuxDesktopTests.cpp
    tests/platform/linux/LinuxFfmpegTests.cpp
    tests/platform/linux/LinuxHelperTests.cpp
    tests/platform/linux/LinuxHistoryTests.cpp
    tests/platform/linux/LinuxImageTests.cpp
    tests/platform/linux/LinuxMoveTests.cpp
    tests/platform/linux/LinuxOfficeTests.cpp
    tests/platform/linux/LinuxOutputPathTests.cpp
    tests/platform/linux/LinuxPdfTests.cpp
    tests/platform/linux/LinuxPipelineTests.cpp
    tests/platform/linux/LinuxPlatformTests.cpp
    tests/platform/linux/LinuxRecipeTests.cpp
    tests/platform/linux/LinuxSheetsTests.cpp
    tests/platform/linux/LinuxShortcutTests.cpp
    tests/platform/linux/LinuxTextTests.cpp
    tests/platform/linux/LinuxTrayTests.cpp
    tests/platform/linux/LinuxUndoTests.cpp
    tests/platform/linux/LinuxTestMain.cpp   # what TestMain.cpp needs from Windows' SandboxTests.cpp
  )
  # tests: TestUtil.h; tests/platform/linux: TestUtil.h's helpers that need the platform.
  target_include_directories(shiftdrop_tests PRIVATE tests tests/platform/linux)
  target_compile_options(shiftdrop_tests PRIVATE ${SHIFTDROP_LINUX_OPTIONS})
  target_compile_definitions(shiftdrop_tests PRIVATE SHIFTDROP_FFMPEG_COMPONENTS="${CMAKE_SOURCE_DIR}/scripts/ffmpeg-components.txt"
    SHIFTDROP_VERSION_FILE="${CMAKE_SOURCE_DIR}/VERSION")
  target_link_libraries(shiftdrop_tests PRIVATE shiftdrop_core GTest::gtest)
  include(GoogleTest)
  gtest_discover_tests(shiftdrop_tests DISCOVERY_MODE PRE_TEST)
endif()
