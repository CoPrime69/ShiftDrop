#include "AppCore.h"
#include "FormatText.h"
#include "Log.h"
#include "PathUtil.h"
#include "Utf.h"
#include "platform/DraggedFiles.h"

#include <algorithm>
#include <format>

namespace sd
{
    namespace
    {
        constexpr size_t kMaxSlices = 60;            // two rings hold 16; past that the wheel pages (keyboard/WheelLayout.h)

        // A Reduce size recipe's target, as a percentage of the source's size (10 for "90% smaller").
        int ReducePercent(const Recipe& recipe)
        {
            for (const auto& step : recipe.steps)
                if (const int percent = step.params.value("percent", 0); percent > 0)
                    return percent;
            return 0;
        }
    }

    Look SliceLook(const Recipe& recipe)
    {
        if (recipe.icon)
            return { recipe.icon };   // the recipe names its own (feature modules, user recipes)
        if (recipe.NameOnlySlice())
            return {};
        const auto& step = recipe.steps.front();
        const auto& a = step.action;
        if (a == "image.rotate")
        {
            // Rotate (clockwise arrow); counter-clockwise is the same glyph mirrored.
            const auto degrees = step.params.value("degrees", std::string("90"));
            return { 0xE7AD, degrees == "270" };
        }
        if (a == "image.flip") return { 0xE8AB };              // Switch (two arrows)
        if (a == "image.scale") return { 0xE73F };             // BackToWindow (shrink)
        if (a == "image.resize") return { 0xE740 };            // FullScreen (fit)
        if (a == "image.strip_metadata") return { 0xE72E };    // Lock
        if (a == "file.copy") return { 0xE8C8 };               // Copy
        if (a == "file.move") return { 0xE8DE };               // MoveToFolder
        if (a == "file.copy_path") return { 0xE71B };          // Link
        if (a == "file.terminal") return { 0xE756 };           // CommandPrompt
        if (a == "file.duplicate") return { 0xE8A5 };          // Document
        if (a == "file.rename") return { 0xE8AC };             // Rename
        return { 0xE9F5 };                                     // Processing (a generic recipe)
    }

    WheelContent AppCore::ContentFor(const std::vector<std::wstring>& files, Ring ring) const
    {
        WheelContent content;
        content.centerText = files.size() == 1 ? std::wstring(L"1 file") : std::format(L"{} files", files.size());
        const char* ringId = RingId(ring);
        // Files dragged out of a browser or a mail app are not on disk until they are dropped, so
        // until then their names alone decide; the job checks the rest once they are saved.
        const bool unsaved = !files.empty() && platform::OnlyANameYet(files.front());
        const auto accepts = [&](const Recipe& recipe, const std::wstring& f, std::wstring* why) {
            if (!unsaved)
                return m_runner->Accepts(recipe, f, why);
            if (recipe.IsMedia() && !m_media->Available())
            {
                *why = L"the media engine is missing; reinstall to convert video and audio";
                return false;
            }
            if (m_runner->Applies(recipe, f))
                return true;
            *why = L"not for this kind of file";
            return false;
        };
        // Each wheel shows the recipes meant for these files: video formats for videos, image formats
        // for photos. With nothing meant for all of them (a photo and a video), the ones meant for
        // some; with nothing meant for any (a PDF), all of them, disabled, so the wheel still says
        // what it does.
        std::vector<const Recipe*> forAll, forAny, onRing;
        for (const auto& recipe : m_recipes.All())
        {
            if (recipe.ring != ringId || !m_features.RecipeOn(recipe) || !m_runner->AppliesToDrop(recipe, files.size()))
                continue;
            onRing.push_back(&recipe);
            const auto applies = [&](const std::wstring& f) { return m_runner->Applies(recipe, f); };
            if (std::all_of(files.begin(), files.end(), applies))
                forAll.push_back(&recipe);
            else if (std::any_of(files.begin(), files.end(), applies))
                forAny.push_back(&recipe);
        }
        const bool meantForThese = !forAll.empty();
        if (forAll.empty())
            forAll.insert(forAll.end(), forAny.begin(), forAny.end());
        const auto& shown = forAll.empty() ? onRing : forAll;

        // Reduce size: the centre shows how big the files are now.
        uint64_t totalBytes = 0;
        if (ring == Ring::Reduce)
        {
            for (const auto& f : files)
                if (!IsFolder(f))
                    totalBytes += FileSize(f);
            if (totalBytes > 0)
                content.centerText = SizeText(totalBytes);
        }

        std::wstring firstReason;
        bool anyEnabled = false;
        for (const Recipe* recipe : shown)
        {
            if (content.slices.size() == kMaxSlices)
            {
                log::Warn(L"wheel: more than {} recipes fit these files on the {} wheel; '{}' and later ones are not shown",
                          kMaxSlices, RingTitle(ring), recipe->label);
                break;
            }
            // Mixed selections only get recipes every file supports. A slice is also disabled when
            // it would do nothing for every file (to PNG on PNGs).
            std::wstring reason;
            const bool all = std::all_of(files.begin(), files.end(),
                                         [&](const std::wstring& f) { return accepts(*recipe, f, &reason); });
            const bool anyToDo = std::any_of(files.begin(), files.end(),
                                             [&](const std::wstring& f) { return !m_runner->IsNoOp(*recipe, f); });
            if (!all && firstReason.empty())
                firstReason = reason;
            const auto look = SliceLook(*recipe);
            // A slice dimmed for a reason (HEIC without Windows' codec) carries that reason as its detail.
            std::wstring detail = !all && !reason.empty() ? reason : recipe->description.empty() ? recipe->label : recipe->description;
            if (!all && !reason.empty())
                log::Info(L"wheel: '{}' dimmed: {}", recipe->label, reason);
            content.slices.push_back(WheelSlice{ recipe->label, Widen(recipe->id), all && anyToDo, look.icon, look.mirror, std::move(detail) });
            if (ring == Ring::Reduce && totalBytes > 0)
            {
                // Hovered, the centre shows the size it comes out at over the size it has now.
                const int percent = ReducePercent(*recipe);
                if (percent > 0)
                {
                    content.slices.back().headline = L"\u2248 " + SizeText(totalBytes * static_cast<uint64_t>(percent) / 100);
                    content.slices.back().detail = L"was " + SizeText(totalBytes);
                }
            }
            anyEnabled |= all && anyToDo;
        }
        if (!anyEnabled && !firstReason.empty())
        {
            log::Info(L"wheel: nothing applies: {}", firstReason);
            if (ring != Ring::Files)
                content.centerText = NothingHereText(files);
            content.explains = meantForThese;   // e.g. video formats for a video, but no engine
        }
        return content;
    }

    std::vector<WheelRing> AppCore::BuildRings()
    {
        std::vector<WheelRing> rings;
        m_sections.clear();
        // Tab icons (Segoe Fluent Icons / MDL2): Sync, Repair (wrench), BackToWindow (arrows in), Folder.
        constexpr wchar_t kRingIcons[kRingCount] = { 0xE895, 0xE90F, 0xE73F, 0xE8B7 };
        for (int i = 0; i < kRingCount; ++i)
        {
            const auto ring = static_cast<Ring>(i);
            if (!m_features.SectionOn(ring))
                continue;
            m_sections.push_back(ring);
            rings.push_back(WheelRing{ RingTitle(ring), m_settings.keys[i] ? m_settings.keyNames[i] : L"", kRingIcons[i],
                                       ring == Ring::Convert });
        }
        return rings;
    }

    Ring AppCore::SectionAt(int index) const
    {
        return index >= 0 && static_cast<size_t>(index) < m_sections.size() ? m_sections[static_cast<size_t>(index)] : Ring::Convert;
    }

    int AppCore::SectionIndex(Ring ring) const
    {
        const auto it = std::find(m_sections.begin(), m_sections.end(), ring);
        return it == m_sections.end() ? -1 : static_cast<int>(it - m_sections.begin());
    }

    std::array<UINT, kRingCount> AppCore::SectionKeys() const
    {
        std::array<UINT, kRingCount> keys{};
        for (size_t i = 0; i < m_sections.size() && i < keys.size(); ++i)
            keys[i] = m_settings.keys[static_cast<size_t>(m_sections[i])];
        return keys;
    }

    std::wstring AppCore::NothingHereText(const std::vector<std::wstring>& files) const
    {
        bool video = false, audio = false, other = false;
        for (const auto& f : files)
        {
            switch (MediaKindOfExtension(LowerExtension(f)))
            {
            case MediaKind::Video: video = true; break;
            case MediaKind::Audio: audio = true; break;
            default: other = true; break;
            }
        }
        if ((video || audio) && !m_media->Available())
            return L"Media engine missing";
        if (int(video) + int(audio) + int(other) > 1)
            return L"Mixed files";
        if (video)
            return L"Not for videos";
        if (audio)
            return L"Not for audio";
        for (const auto& f : files)   // a HEIC on a PC without Windows' HEIF codec says what to install
            if (auto label = m_codecs->MissingCodecLabel(LowerExtension(f)); !label.empty())
                return label;
        return files.size() == 1 ? L"Not an image" : L"Not all images";
    }
}
