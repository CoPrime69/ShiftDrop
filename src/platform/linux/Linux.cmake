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
# The fonts of text put on a PDF page (platform/linux/MarkText.cpp)
pkg_check_modules(HARFBUZZ REQUIRED IMPORTED_TARGET harfbuzz harfbuzz-subset)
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
  src/PanelModel.cpp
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
  src/WheelModel.cpp
  src/archive/ArchiveFormats.cpp
  src/archive/ArchiveModule.cpp
  src/archive/ArchiveReader.cpp
  src/archive/ArchiveSource.cpp
  src/archive/ArchiveWriter.cpp
  src/archive/Entries.cpp
  src/archive/EntryPipe.cpp
  src/archive/Sinks.cpp
  src/audiotools/AudioEngine.cpp
  src/audiotools/AudioTools.cpp
  src/canvas/Covers.cpp
  src/canvas/Editor.cpp
  src/canvas/EditorView.cpp
  src/canvas/Geometry.cpp
  src/canvas/PictureEngine.cpp
  src/canvas/RasterFormats.cpp
  src/canvas/Regions.cpp
  src/canvas/RegionTool.cpp
  src/canvas/SignatureView.cpp
  src/crop/CropMath.cpp
  src/crop/CropTool.cpp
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
  src/inspect/InspectModule.cpp
  src/inspect/InspectorView.cpp
  src/inspect/Metadata.cpp
  src/inspect/ProbeReport.cpp
  src/inspect/ReadMetadata.cpp
  src/keyboard/KeyNav.cpp
  src/keyboard/WheelLabels.cpp
  src/keyboard/WheelLayout.cpp
  src/mediaeditor/EditorApi.cpp
  src/mediaeditor/EditorLayout.cpp
  src/mediaeditor/EditorTools.cpp
  src/mediaeditor/EditorUi.cpp
  src/mediaeditor/MediaLoader.cpp
  src/mediaeditor/MediaProbe.cpp
  src/mediaeditor/MediaTools.cpp
  src/mediaeditor/MediaToolsModule.cpp
  src/mediaeditor/MediaView.cpp
  src/mediaeditor/Playback.cpp
  src/mediaeditor/Timeline.cpp
  src/metadata/Container.cpp
  src/metadata/Exif.cpp
  src/metadata/MediaMetadata.cpp
  src/metadata/Metadata.cpp
  src/ocr/Ocr.cpp
  src/ocr/OcrEngine.cpp
  src/ocr/TextLayer.cpp
  src/officebridge/LibreOffice.cpp
  src/officebridge/OfficeFiles.cpp
  src/officebridge/OfficeModule.cpp
  src/pdf/DocumentPages.cpp
  src/pdf/EditFolders.cpp
  src/pdf/FontSubset.cpp
  src/pdf/ImagePdf.cpp
  src/pdf/MergeView.cpp
  src/pdf/PageEdits.cpp
  src/pdf/PageMarks.cpp
  src/pdf/PagePlan.cpp
  src/pdf/PageRenderer.cpp
  src/pdf/PageView.cpp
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
  src/photo/AnnotateTool.cpp
  src/photo/Annotations.cpp
  src/photo/BackgroundTool.cpp
  src/photo/CollageTool.cpp
  src/photo/Drawing.cpp
  src/photo/EditTool.cpp
  src/photo/Filters.cpp
  src/photo/Layout.cpp
  src/photo/MarksToPdf.cpp
  src/photo/PhotoEngine.cpp
  src/photo/PhotoModule.cpp
  src/photo/Signatures.cpp
  src/photo/TextBox.cpp
  src/redact/Pii.cpp
  src/redact/RedactEngine.cpp
  src/redact/RedactTool.cpp
  src/redact/Vision.cpp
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
  src/videotools/VideoEngine.cpp
  src/videotools/VideoTools.cpp
  # The Linux app: its ties to the desktop over D-Bus (the tray, global shortcuts, the portals) and
  # what it needs no GTK for
  src/platform/linux/app/Background.cpp
  src/platform/linux/app/CommandLine.cpp
  src/platform/linux/app/FileManager.cpp
  src/platform/linux/app/FileManagerMenu.cpp
  src/platform/linux/app/GlobalShortcuts.cpp
  src/platform/linux/app/Notifications.cpp
  src/platform/linux/app/Portal.cpp
  src/platform/linux/app/StatusNotifier.cpp
  src/platform/linux/app/Style.cpp
  src/platform/linux/app/Terminal.cpp
  # The Linux versions of Windows files (named after them) and of src/platform/win/
  src/platform/linux/AccentColour.cpp
  src/platform/linux/ArchiveWorker.cpp
  src/platform/linux/Bmp.cpp
  src/platform/linux/CairoPainter.cpp
  src/platform/linux/Clipboard.cpp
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
  src/platform/linux/IconNames.cpp
  src/platform/linux/ImageFiles.cpp
  src/platform/linux/ImageMetadata.cpp
  src/platform/linux/ImagePipeline.cpp
  src/platform/linux/Ini.cpp
  src/platform/linux/MarkText.cpp
  src/platform/linux/MetadataReader.cpp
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
  src/platform/linux/PhotoRender.cpp
  src/platform/linux/Png.cpp
  src/platform/linux/PreviewPicture.cpp
  src/platform/linux/Process.cpp
  src/platform/linux/ProgramRun.cpp
  src/platform/linux/QuestionUi.cpp
  src/platform/linux/Raster.cpp
  src/platform/linux/RecycleBin.cpp
  src/platform/linux/Region.cpp
  src/platform/linux/Resize.cpp
  src/platform/linux/Rtf.cpp
  src/platform/linux/SaveFrame.cpp
  src/platform/linux/Seal.cpp
  src/platform/linux/SecureWipe.cpp
  src/platform/linux/SettingsPath.cpp
  src/platform/linux/Spawn.cpp
  src/platform/linux/Staging.cpp
  src/platform/linux/StdioFile.cpp
  src/platform/linux/SvgFonts.cpp
  src/platform/linux/TempPath.cpp
  src/platform/linux/Tesseract.cpp
  src/platform/linux/Text.cpp
  src/platform/linux/Threads.cpp
  src/platform/linux/Thumbnail.cpp
  src/platform/linux/Tiff.cpp
  src/platform/linux/Unshown.cpp
  src/platform/linux/WebP.cpp
  src/platform/linux/Worker.cpp
  src/platform/linux/Xdg.cpp
)
target_include_directories(shiftdrop_core PUBLIC src "${SHIFTDROP_GENERATED_DIR}")
# Sound in the video and audio editor. Without PipeWire's headers it still plays, with no sound.
pkg_check_modules(PIPEWIRE IMPORTED_TARGET libpipewire-0.3>=0.3.50)
if(PIPEWIRE_FOUND)
  target_sources(shiftdrop_core PRIVATE src/platform/linux/PipeWireOutput.cpp)
  target_link_libraries(shiftdrop_core PUBLIC PkgConfig::PIPEWIRE)
  # Its headers are C, written for other warnings than ours.
  set_source_files_properties(src/platform/linux/PipeWireOutput.cpp PROPERTIES COMPILE_OPTIONS "-Wno-missing-field-initializers;-Wno-pedantic")
else()
  message(STATUS "PipeWire: not found (libpipewire-0.3); the video and audio editor won't have sound")
  target_sources(shiftdrop_core PRIVATE src/platform/linux/NoPipeWire.cpp)
endif()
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
  PkgConfig::HARFBUZZ
  PkgConfig::ARCHIVE
)

# The app (2d of #96): GTK 4.12 or later from the distribution, linked dynamically (#97). Everything
# that needs no GTK is in shiftdrop_core, where the tests reach it.
pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4>=4.12)
add_executable(shiftdrop
  src/platform/linux/app/App.cpp
  src/platform/linux/app/ApplyStyle.cpp
  src/platform/linux/app/Carry.cpp
  src/platform/linux/app/DrawnWindow.cpp
  src/platform/linux/app/HistoryWindow.cpp
  src/platform/linux/app/InspectorWindow.cpp
  src/platform/linux/app/Keys.cpp
  src/platform/linux/app/MediaWindow.cpp
  src/platform/linux/app/PageWindows.cpp
  src/platform/linux/app/PictureEditorWindow.cpp
  src/pdf/PageEditors.cpp
  src/platform/linux/app/JobPanel.cpp
  src/platform/linux/app/QuestionWindow.cpp
  src/platform/linux/app/RenameWindow.cpp
  src/platform/linux/app/SettingsWindow.cpp
  src/platform/linux/app/ShelfWindow.cpp
  src/platform/linux/app/Main.cpp
  src/platform/linux/app/WheelIcons.cpp
  src/platform/linux/app/WheelWindow.cpp
)
target_compile_options(shiftdrop PRIVATE ${SHIFTDROP_LINUX_OPTIONS})
target_link_libraries(shiftdrop PRIVATE shiftdrop_core PkgConfig::GTK4)

# The sealed engine host: parses archives in a process that can open nothing and reach no network
# (platform/linux/Seal.cpp). It lives in "engines" beside the program, with ffmpeg.
add_executable(ShiftDropWorker src/platform/linux/WorkerExe.cpp)
target_compile_options(ShiftDropWorker PRIVATE ${SHIFTDROP_LINUX_OPTIONS})
target_link_libraries(ShiftDropWorker PRIVATE shiftdrop_core)
target_link_options(ShiftDropWorker PRIVATE -Wl,--gc-sections -Wl,--as-needed)
set_target_properties(ShiftDropWorker PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/engines")
add_dependencies(shiftdrop ShiftDropWorker)

# Installed as the desktop expects: the program, its desktop entry (Open With, the app grid), its
# AppStream entry (software centres) and its icon, all named by the app ID.
include(GNUInstallDirs)
# The program has a folder of its own, with its ffmpeg in engines/ beside it (PathUtil.h's EngineExe),
# and a link in bin.
set(SHIFTDROP_INSTALL_DIR ${CMAKE_INSTALL_LIBEXECDIR}/shiftdrop)
install(TARGETS shiftdrop RUNTIME DESTINATION ${SHIFTDROP_INSTALL_DIR})
install(TARGETS ShiftDropWorker RUNTIME DESTINATION ${SHIFTDROP_INSTALL_DIR}/engines)
# ffmpeg from scripts/build-ffmpeg-linux.sh. Without it the app still installs, for pictures only.
set(SHIFTDROP_FFMPEG_DIR "${CMAKE_SOURCE_DIR}/build/ffmpeg-linux" CACHE PATH "Where scripts/build-ffmpeg-linux.sh put ffmpeg")
install(PROGRAMS ${SHIFTDROP_FFMPEG_DIR}/ffmpeg DESTINATION ${SHIFTDROP_INSTALL_DIR}/engines OPTIONAL)
install(FILES ${SHIFTDROP_FFMPEG_DIR}/FFMPEG-LICENSE.txt ${SHIFTDROP_FFMPEG_DIR}/FFMPEG-SOURCE.txt LICENSE THIRD-PARTY-NOTICES.md
        DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/shiftdrop OPTIONAL)
file(RELATIVE_PATH SHIFTDROP_BIN_LINK ${CMAKE_INSTALL_FULL_BINDIR} ${CMAKE_INSTALL_FULL_LIBEXECDIR}/shiftdrop/shiftdrop)
install(CODE "file(MAKE_DIRECTORY \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}\")
file(CREATE_LINK \"${SHIFTDROP_BIN_LINK}\" \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/shiftdrop\" SYMBOLIC)")
install(FILES packaging/linux/io.github.CoPrime69.ShiftDrop.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES packaging/linux/io.github.CoPrime69.ShiftDrop.metainfo.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
install(FILES website/assets/img/app-icon.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
        RENAME io.github.CoPrime69.ShiftDrop.svg)

if(SHIFTDROP_TESTS)
  enable_testing()
  find_package(GTest CONFIG REQUIRED)
  # The test files whose code runs on Linux so far, one per module as on Windows.
  add_executable(shiftdrop_tests
    tests/AudioToolsTests.cpp
    tests/FillSignTests.cpp
    tests/InspectorViewTests.cpp
    tests/MediaViewTests.cpp
    tests/PageViewTests.cpp
    tests/PanelModelTests.cpp
    tests/PanelTests.cpp
    tests/SignatureViewTests.cpp
    tests/TestMain.cpp
    tests/AccentTests.cpp
    tests/AppCoreTests.cpp
    tests/ArchiveTests.cpp
    tests/AskTests.cpp
    tests/FormatsTests.cpp
    tests/FramesTests.cpp
    tests/HelperTests.cpp
    tests/HistoryTests.cpp
    tests/OcrTests.cpp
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
    tests/VideoToolsTests.cpp
    tests/WheelModelTests.cpp
    # Linux's own cases where the rules differ (POSIX paths, the XDG folders, fewer feature modules);
    # Windows' are in tests/platform/win
    tests/platform/linux/LinuxArchiveTests.cpp
    tests/platform/linux/LinuxBackgroundTests.cpp
    tests/platform/linux/LinuxCodecTests.cpp
    tests/platform/linux/LinuxCommandLineTests.cpp
    tests/platform/linux/LinuxDesktopTests.cpp
    tests/platform/linux/LinuxFfmpegTests.cpp
    tests/platform/linux/LinuxFileManagerMenuTests.cpp
    tests/platform/linux/LinuxFileManagerTests.cpp
    tests/platform/linux/LinuxHelperTests.cpp
    tests/platform/linux/LinuxHistoryTests.cpp
    tests/platform/linux/LinuxImageTests.cpp
    tests/platform/linux/LinuxInspectTests.cpp
    tests/platform/linux/LinuxMoveTests.cpp
    tests/platform/linux/LinuxNotificationTests.cpp
    tests/platform/linux/LinuxOfficeTests.cpp
    tests/platform/linux/LinuxOutputPathTests.cpp
    tests/platform/linux/LinuxPdfTests.cpp
    tests/platform/linux/LinuxPipelineTests.cpp
    tests/platform/linux/LinuxPlatformTests.cpp
    tests/platform/linux/LinuxRasterTests.cpp
    tests/platform/linux/LinuxRecipeTests.cpp
    tests/platform/linux/LinuxSheetsTests.cpp
    tests/platform/linux/LinuxShortcutTests.cpp
    tests/platform/linux/LinuxStyleTests.cpp
    tests/platform/linux/LinuxSymbolTests.cpp
    tests/platform/linux/LinuxTerminalTests.cpp
    tests/platform/linux/LinuxTextTests.cpp
    tests/platform/linux/LinuxThumbnailTests.cpp
    tests/platform/linux/LinuxTrayTests.cpp
    tests/platform/linux/LinuxUndoTests.cpp
    tests/platform/linux/LinuxTestMain.cpp   # what TestMain.cpp needs from Windows' SandboxTests.cpp
  )
  # tests: TestUtil.h; tests/platform/linux: TestUtil.h's helpers that need the platform.
  target_include_directories(shiftdrop_tests PRIVATE tests tests/platform/linux)
  target_compile_options(shiftdrop_tests PRIVATE ${SHIFTDROP_LINUX_OPTIONS})
  target_compile_definitions(shiftdrop_tests PRIVATE SHIFTDROP_FFMPEG_COMPONENTS="${CMAKE_SOURCE_DIR}/scripts/ffmpeg-components.txt"
    SHIFTDROP_VERSION_FILE="${CMAKE_SOURCE_DIR}/VERSION")
  # GTK only for checking that it parses the app's style sheet; no test opens a window.
  target_link_libraries(shiftdrop_tests PRIVATE shiftdrop_core GTest::gtest PkgConfig::GTK4)
  include(GoogleTest)
  gtest_discover_tests(shiftdrop_tests DISCOVERY_MODE PRE_TEST)
endif()
