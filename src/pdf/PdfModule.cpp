#include "pdf/PdfModule.h"
#include "ImageRecipe.h"
#include "OutputPath.h"
#include "PathUtil.h"
#include "ocr/OcrEngine.h"
#include "pdf/PdfEditors.h"
#include "share/Share.h"

#include <filesystem>
#include <fstream>

namespace sd::pdf
{
    EditorHooks& Editors()
    {
        static EditorHooks hooks;   // the app fills these in at startup (InstallEditors, PageEditors.h)
        return hooks;
    }

    namespace
    {
        void RegisterActions(ActionRegistry& registry)
        {
            registry.Add(ActionDescriptor{ "pdf.to_images", L"PDF to images", StepKind::Engine,
                                           { ParamSpec{ "format", ParamType::Enum, 0, 0, { "png", "jpg" }, "png" },
                                             ParamSpec{ "dpi", ParamType::Int, 36, 600, {}, 300 },
                                             ParamSpec{ "quality", ParamType::Int, 1, 100, {}, 90 } } });
            registry.Add(ActionDescriptor{ "pdf.to_text", L"PDF to text", StepKind::Engine,
                                           { ParamSpec{ "format", ParamType::Enum, 0, 0, { "txt", "md" }, "txt" },
                                             ParamSpec{ "ocr", ParamType::Bool, 0, 0, {}, true } } });
            registry.Add(ActionDescriptor{ "pdf.from_images", L"Images to PDF", StepKind::Engine, {} });
            registry.Add(ActionDescriptor{ "pdf.merge", L"Merge PDFs", StepKind::Engine, {} });
            // The page plan is added by the Organize window, not written in recipes.
            registry.Add(ActionDescriptor{ "pdf.organize", L"Organize PDF pages", StepKind::Engine, {} });
            // The page plan (with any edited pages) is added by the page view.
            registry.Add(ActionDescriptor{ "pdf.edit", L"Edit PDF", StepKind::Engine, {} });
            // Edit on a document: its pages laid out as a PDF first (DocumentPages.h). Made by the
            // engine for Edit, never a slice of its own.
            registry.Add(ActionDescriptor{ "pdf.lay_out", L"Lay out pages", StepKind::Engine, {} });
            registry.Add(ActionDescriptor{ "pdf.compress", L"Compress PDF", StepKind::Engine,
                                           { ParamSpec{ "dpi", ParamType::Int, 36, 600, {}, 150 },
                                             ParamSpec{ "quality", ParamType::Int, 10, 100, {}, 70 },
                                             // A target, as a percentage of the source's size: dpi and
                                             // quality step down until it fits (Reduce size)
                                             ParamSpec{ "percent", ParamType::Int, 0, 99, {}, 0 } } });
            registry.Add(ActionDescriptor{ "ocr.copy_text", L"Copy text", StepKind::Engine, {} });
            registry.Add(ActionDescriptor{ "ocr.searchable_pdf", L"Searchable PDF", StepKind::Engine, {} });
            registry.Add(ActionDescriptor{ "share.files", L"Share", StepKind::Engine, {} });
        }

        // One engine for the module: each recipe goes to the area engine that owns its action.
        class ModuleEngine final : public IEngine
        {
        public:
            explicit ModuleEngine(const EngineServices& services)
            {
                m_engines.push_back(MakePdfEngine(services));
                m_engines.push_back(ocr::MakeOcrEngine(services));
                m_engines.push_back(share::MakeShareEngine(services));
            }

            bool Handles(const Recipe& recipe) const override { return For(recipe) != nullptr; }
            bool Applies(const Recipe& r, const std::wstring& path) const override { return For(r)->Applies(r, path); }
            bool Accepts(const Recipe& r, const std::wstring& path, std::wstring* why) const override { return For(r)->Accepts(r, path, why); }
            bool IsNoOp(const Recipe& r, const std::wstring& path) const override { return For(r)->IsNoOp(r, path); }
            JobLane Lane(const Recipe& r) const override { return For(r)->Lane(r); }
            ItemResult Run(const Recipe& r, int64_t runId, const std::wstring& source, std::stop_token stop, const ProgressFn& progress) const override
            {
                return For(r)->Run(r, runId, source, stop, progress);
            }
            bool IsBatch(const Recipe& r) const override { return For(r)->IsBatch(r); }
            ItemResult RunBatch(const Recipe& r, int64_t runId, const std::vector<std::wstring>& sources, std::stop_token stop,
                                const ProgressFn& progress) const override
            {
                return For(r)->RunBatch(r, runId, sources, stop, progress);
            }
            bool NeedsEditor(const Recipe& r) const override { return For(r)->NeedsEditor(r); }
            bool EditorAvailable(const Recipe& r, std::wstring* why) const override { return For(r)->EditorAvailable(r, why); }
            void OpenEditor(HWND owner, const Recipe& r, const std::vector<std::wstring>& files,
                            std::function<void(Recipe, std::vector<std::wstring>)> done) const override
            {
                For(r)->OpenEditor(owner, r, files, std::move(done));
            }
            std::optional<Recipe> EditorInput(const Recipe& r, const std::vector<std::wstring>& files) const override { return For(r)->EditorInput(r, files); }
            void OpenEditorOn(HWND owner, const Recipe& r, const std::vector<std::wstring>& files, const std::vector<std::wstring>& made, bool cancelled,
                              std::function<void(Recipe, std::vector<std::wstring>)> done) const override
            {
                For(r)->OpenEditorOn(owner, r, files, made, cancelled, std::move(done));
            }

        private:
            const IEngine* For(const Recipe& recipe) const
            {
                for (const auto& e : m_engines)
                    if (e && e->Handles(recipe))
                        return e.get();
                return nullptr;
            }
            std::vector<std::unique_ptr<IEngine>> m_engines;
        };

        std::unique_ptr<IEngine> MakeEngine(const EngineServices& services) { return std::make_unique<ModuleEngine>(services); }
    }

    FeatureModule Module()
    {
        return FeatureModule{ "pdf", &RegisterActions, nullptr, &MakeEngine };
    }

    bool HasPdfExtension(const std::wstring& path) { return LowerExtension(path) == L".pdf"; }

    bool LooksLikePdf(const std::wstring& path, std::wstring* why)
    {
        if (!IsFile(path))
        {
            if (why)
                *why = L"file not found";
            return false;
        }
        std::ifstream in(std::filesystem::path(path), std::ios::binary);
        char head[1024] = {};
        in.read(head, sizeof(head));
        // The header may follow some junk (PDF readers allow up to 1 KB of it).
        const std::string_view text(head, static_cast<size_t>(in.gcount()));
        if (text.find("%PDF-") == std::string_view::npos)
        {
            if (why)
                *why = L"not a PDF file";
            return false;
        }
        return true;
    }

    bool IsReadableImage(const std::wstring& path)
    {
        // The same decoder list the image converters use (WIC at runtime, plus libwebp).
        static const ImageCodecs codecs;
        const auto ext = LowerExtension(path);
        return ext != L".pdf" && codecs.CanDecode(ext);
    }
}
