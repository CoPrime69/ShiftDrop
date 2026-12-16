#include "TestUtil.h"
#include "Utf.h"
#include "platform/FileNames.h"
#include "rename/RenamePattern.h"

#include <filesystem>
#include <set>

using namespace sd;
using namespace sd::rename;
using namespace sd::test;

namespace
{
    std::wstring Name(const Pattern& pattern, const Item& item, size_t n = 0)
    {
        std::wstring error;
        auto name = Expand(pattern, item, n, error);
        return error.empty() ? name : L"error: " + error;
    }

    Pattern With(std::wstring text)
    {
        Pattern p;
        p.text = std::move(text);
        return p;
    }

    // "name" in a folder of the root.
    std::wstring At(const std::wstring& name, const std::wstring& folder = L"a")
    {
        return (std::filesystem::temp_directory_path().root_path() / folder / name).wstring();
    }

    // A pretend folder: the names in it, compared as the system compares names.
    Exists Folder(const std::vector<std::wstring>& paths)
    {
        std::set<std::wstring> keys;
        for (const auto& p : paths)
            keys.insert(platform::NameKey(p));
        return [keys](const std::wstring& path) { return keys.contains(platform::NameKey(path)); };
    }
}

TEST(RenamePattern, Fields)
{
    const Item photo{ At(L"IMG_4411.JPG", L"Rome"), L"2026-10-21", false };
    EXPECT_EQ(Name(With(L"{name}"), photo), L"IMG_4411.JPG");   // the extension is always kept
    EXPECT_EQ(Name(With(L"Rome {n}"), photo, 0), L"Rome 1.JPG");
    EXPECT_EQ(Name(With(L"Rome {n}"), photo, 11), L"Rome 12.JPG");
    EXPECT_EQ(Name(With(L"Rome {n:000}"), photo, 4), L"Rome 005.JPG");
    EXPECT_EQ(Name(With(L"{date} {name}"), photo), L"2026-10-21 IMG_4411.JPG");
    EXPECT_EQ(Name(With(L"{folder}-{n:00}"), photo, 2), L"Rome-03.JPG");
    EXPECT_EQ(Name(With(L"{name} ({ext})"), photo), L"IMG_4411 (JPG).JPG");
    EXPECT_EQ(Name(With(L"{{draft}} {name}"), photo), L"{draft} IMG_4411.JPG");
    Pattern from10 = With(L"{n}");
    from10.start = 10;
    EXPECT_EQ(Name(from10, photo, 2), L"12.JPG");
    // A folder's whole name is {name}; it has no extension.
    const Item folder{ At(L"Rome.2026"), L"", true };
    EXPECT_EQ(Name(With(L"{name} done"), folder), L"Rome.2026 done");
    EXPECT_EQ(Name(With(L"[{ext}]"), folder), L"[]");
}

TEST(RenamePattern, FindAndReplace)
{
    const Item item{ At(L"IMG_img_0001.png"), L"", false };
    Pattern p;
    p.find = L"img_";
    p.replace = L"Photo ";
    EXPECT_EQ(Name(p, item), L"Photo Photo 0001.png");   // every match, any case
    p.matchCase = true;
    EXPECT_EQ(Name(p, item), L"IMG_Photo 0001.png");
    p.find = L"0001";
    p.replace = L"";
    p.text = L"{name}x";
    EXPECT_EQ(Name(p, item), L"IMG_img_x.png");
    p.find = L"zzz";   // no match: unchanged
    EXPECT_EQ(Name(p, item), L"IMG_img_0001x.png");
}

TEST(RenamePattern, BadPatternsSayWhy)
{
    const Item item{ At(L"b.txt"), L"", false };
    for (const wchar_t* bad : { L"{size}", L"{name", L"name}", L"{n:3}", L"{n:}", L"{}" })
    {
        std::wstring error;
        EXPECT_TRUE(Expand(With(bad), item, 0, error).empty()) << Narrow(bad);
        EXPECT_FALSE(error.empty()) << Narrow(bad);
    }
    const auto plan = MakePlan(With(L"{nmae}"), { item }, Folder({}));
    EXPECT_FALSE(plan.error.empty());
    EXPECT_TRUE(plan.items.empty());
    EXPECT_FALSE(plan.CanRun());
}

TEST(RenamePattern, InvalidNames)
{
    EXPECT_EQ(NameProblem(L"holiday.jpg"), L"");
    EXPECT_EQ(NameProblem(std::wstring(255, L'a')), L"");
    for (const wchar_t* bad : { L"", L".", L"..", L"a/b" })
        EXPECT_FALSE(NameProblem(bad).empty()) << Narrow(bad);
    EXPECT_FALSE(NameProblem(std::wstring(256, L'a')).empty());

    // A pattern that makes an invalid name marks that item and stops the rename.
    const auto plan = MakePlan(With(L"{name}/"), { Item{ At(L"b.txt"), L"", false } }, Folder({}));
    ASSERT_EQ(plan.items.size(), 1u);
    EXPECT_FALSE(plan.items[0].problem.empty());
    EXPECT_FALSE(plan.CanRun());
}

TEST(RenamePattern, PlanNumbersInOrderAndFindsNoProblem)
{
    const std::vector<Item> items{ { At(L"x.jpg") }, { At(L"y.jpg") }, { At(L"z.png") } };
    const auto plan = MakePlan(With(L"Trip {n:00}"), items, Folder({ At(L"x.jpg"), At(L"y.jpg"), At(L"z.png") }));
    ASSERT_EQ(plan.items.size(), 3u);
    EXPECT_EQ(plan.items[0].to, At(L"Trip 01.jpg"));
    EXPECT_EQ(plan.items[1].to, At(L"Trip 02.jpg"));
    EXPECT_EQ(plan.items[2].to, At(L"Trip 03.png"));
    EXPECT_EQ(plan.changes, 3u);
    EXPECT_EQ(plan.problems, 0u);
    EXPECT_TRUE(plan.CanRun());
}

TEST(RenamePattern, NeverOverwritesAndRefusesCollisions)
{
    const std::vector<Item> items{ { At(L"one.txt") }, { At(L"two.txt") }, { At(L"three.md") } };
    // "{n}" with the same extension... but "1.txt" is already in the folder.
    auto plan = MakePlan(With(L"{n}"), items, Folder({ At(L"one.txt"), At(L"two.txt"), At(L"three.md"), At(L"1.txt") }));
    EXPECT_FALSE(plan.items[0].problem.empty());   // taken by a file that is not being renamed
    EXPECT_TRUE(plan.items[1].problem.empty());
    EXPECT_EQ(plan.problems, 1u);
    EXPECT_FALSE(plan.CanRun());

    // A fixed name for every file: the two .txt files clash with each other; the .md one does not.
    plan = MakePlan(With(L"notes"), items, Folder({}));
    EXPECT_FALSE(plan.items[0].problem.empty());
    EXPECT_FALSE(plan.items[1].problem.empty());
    EXPECT_TRUE(plan.items[2].problem.empty());
    EXPECT_EQ(plan.problems, 2u);
    EXPECT_FALSE(plan.CanRun());

    // Swapping two names is refused too: each new name is another item's current one.
    const std::vector<Item> pair{ { At(L"a.txt") }, { At(L"b.txt") } };
    Pattern swap;
    swap.find = L"a";
    swap.replace = L"b";
    plan = MakePlan(swap, { pair[0] }, Folder({ At(L"a.txt"), At(L"b.txt") }));
    EXPECT_FALSE(plan.CanRun());
}

TEST(RenamePattern, ChangingOnlyTheCaseIsFine)
{
    Pattern p;
    p.find = L"img";
    p.replace = L"IMG";
    p.matchCase = true;
    const auto plan = MakePlan(p, { Item{ At(L"img.png") } }, Folder({ At(L"img.png") }));
    ASSERT_EQ(plan.items.size(), 1u);
    EXPECT_EQ(plan.items[0].to, At(L"IMG.png"));
    EXPECT_TRUE(plan.items[0].problem.empty());
    EXPECT_TRUE(plan.CanRun());
}

TEST(RenamePattern, NothingToDoWhenNoNameChanges)
{
    const auto plan = MakePlan(Pattern{}, { Item{ At(L"b.txt") } }, Folder({ At(L"b.txt") }));
    EXPECT_EQ(plan.changes, 0u);
    EXPECT_EQ(plan.problems, 0u);
    EXPECT_FALSE(plan.items[0].Changes());
    EXPECT_FALSE(plan.CanRun());
}

TEST(RenamePattern, NameAndExtensionEditsTheWholeName)
{
    const Item photo{ At(L"IMG_4411.jpeg"), L"2026-10-21", false };
    Pattern p = With(L"{name}.{ext}");
    p.change = Change::NameAndExtension;
    EXPECT_EQ(Name(p, photo), L"IMG_4411.jpeg");   // the name as it is
    p.text = L"{name}.jpg";
    EXPECT_EQ(Name(p, photo), L"IMG_4411.jpg");     // a new extension
    p.text = L"Rome {n:00}.{ext}";
    EXPECT_EQ(Name(p, photo, 2), L"Rome 03.jpeg");
    p.text = L"{name}";
    EXPECT_EQ(Name(p, photo), L"IMG_4411");         // no extension at all

    // Find and replace works on the whole name, extension included.
    p.text = L"{name}.{ext}";
    p.find = L".jpeg";
    p.replace = L".jpg";
    EXPECT_EQ(Name(p, photo), L"IMG_4411.jpg");
    p.find = L".jpeg";
    p.replace = L"";
    EXPECT_EQ(Name(p, photo), L"IMG_4411");         // no lone dot left where {ext} was

    // Name only (the default) keeps the extension whatever the pattern says.
    Pattern nameOnly = With(L"{name}.jpg");
    EXPECT_EQ(Name(nameOnly, photo), L"IMG_4411.jpg.jpeg");

    // A folder, and a file without an extension, take "{name}.{ext}" as their name.
    Pattern whole = With(L"{name}.{ext}");
    whole.change = Change::NameAndExtension;
    EXPECT_EQ(Name(whole, Item{ At(L"Rome.2026"), L"", true }), L"Rome.2026");
    EXPECT_EQ(Name(whole, Item{ At(L"README"), L"", false }), L"README");
}

TEST(RenamePattern, SwitchingTheChangeKeepsTheNames)
{
    EXPECT_EQ(PatternFor(Change::NameAndExtension, L"{name}"), L"{name}.{ext}");
    EXPECT_EQ(PatternFor(Change::NameAndExtension, L"{name}.{ext}"), L"{name}.{ext}");   // already there
    EXPECT_EQ(PatternFor(Change::Name, L"Trip {n}.{ext}"), L"Trip {n}");
    EXPECT_EQ(PatternFor(Change::Name, L"Trip {n}.png"), L"Trip {n}.png");   // the user's own: kept

    // Either way round, the plan gives every file the name it would have had.
    const std::vector<Item> items{ { At(L"x.jpg") }, { At(L"y.png") } };
    Pattern name = With(L"Trip {n}");
    Pattern whole = With(PatternFor(Change::NameAndExtension, name.text));
    whole.change = Change::NameAndExtension;
    const auto a = MakePlan(name, items, Folder({}));
    const auto b = MakePlan(whole, items, Folder({}));
    ASSERT_EQ(a.items.size(), 2u);
    ASSERT_EQ(b.items.size(), 2u);
    EXPECT_EQ(a.items[0].to, b.items[0].to);
    EXPECT_EQ(b.items[1].to, At(L"Trip 2.png"));
    EXPECT_EQ(b.warnings, 0u);
}

TEST(RenamePattern, ANewExtensionIsAllowedWithAWarning)
{
    const std::vector<Item> items{ { At(L"x.jpg") }, { At(L"y.JPG") }, { At(L"notes") }, { At(L"Album"), L"", true } };
    Pattern p = With(L"{name}.png");
    p.change = Change::NameAndExtension;
    auto plan = MakePlan(p, { items[0] }, Folder({}));
    ASSERT_EQ(plan.items.size(), 1u);
    EXPECT_EQ(plan.items[0].to, At(L"x.png"));
    EXPECT_EQ(plan.items[0].warning, L"the extension changes from .jpg to .png");
    EXPECT_TRUE(plan.items[0].problem.empty());
    EXPECT_EQ(plan.warnings, 1u);
    EXPECT_TRUE(plan.CanRun());   // a warning never stops the rename

    p.text = L"{name}";
    plan = MakePlan(p, { items[0] }, Folder({}));
    EXPECT_EQ(plan.items[0].warning, L"the extension .jpg is removed");
    p.text = L"{name}.txt";
    plan = MakePlan(p, { items[2] }, Folder({}));
    EXPECT_EQ(plan.items[0].warning, L"it gets the extension .txt");

    // Only the case of the extension, the same extension, or a folder: nothing to say.
    p.text = L"{name}.jpg";
    plan = MakePlan(p, { items[1] }, Folder({}));
    EXPECT_TRUE(plan.items[0].warning.empty());
    EXPECT_EQ(plan.items[0].to, At(L"y.jpg"));
    p.text = L"{name} 2.{ext}";
    plan = MakePlan(p, items, Folder({}));
    EXPECT_EQ(plan.warnings, 0u);
    EXPECT_EQ(plan.items[3].to, At(L"Album 2"));

    // A name that can't be used is a problem, not a warning.
    p.text = L"{name}/.png";
    plan = MakePlan(p, { items[0] }, Folder({}));
    EXPECT_FALSE(plan.items[0].problem.empty());
    EXPECT_TRUE(plan.items[0].warning.empty());
    EXPECT_EQ(plan.warnings, 0u);
}

TEST(RenamePattern, WhatTheWindowSays)
{
    const std::vector<Item> items{ { At(L"x.jpg") }, { At(L"y.jpg") }, { At(L"1.jpg") } };
    const auto says = [&](const Pattern& p, size_t count) {
        const std::vector<Item> some(items.begin(), items.begin() + static_cast<std::ptrdiff_t>(count));
        return Summarise(MakePlan(p, some, Folder({ At(L"x.jpg"), At(L"y.jpg"), At(L"1.jpg") })), count);
    };
    EXPECT_EQ(says(Pattern{}, 2).status, L"No name changes yet");
    EXPECT_EQ(says(Pattern{}, 2).count, L"2 files \u00B7 0 changing");
    EXPECT_EQ(says(With(L"Trip"), 1).status, L"Ready to rename");
    EXPECT_EQ(says(With(L"Trip"), 1).button, L"Rename");
    const auto all = says(With(L"Trip {n}"), 3);
    EXPECT_EQ(all.status, L"All 3 items get a new name");
    EXPECT_EQ(all.button, L"Rename 3 files");
    EXPECT_FALSE(all.attention);
    Pattern some;
    some.find = L"x";
    some.replace = L"z";
    EXPECT_EQ(says(some, 2).status, L"1 of 2 items get a new name");

    // What is in the way comes first, then what to be careful with.
    const auto clash = says(With(L"Trip"), 2);
    EXPECT_TRUE(clash.attention);
    EXPECT_EQ(clash.status, L"2 names can't be used, such as: another file gets the same name");
    EXPECT_EQ(clash.count, L"2 files \u00B7 2 can\u2019t be used");
    Pattern png = With(L"{name}.png");
    png.change = Change::NameAndExtension;
    EXPECT_EQ(says(png, 1).status, L"Careful: the extension changes from .jpg to .png, so it may not open the same way");
    EXPECT_TRUE(says(png, 1).attention);
    const auto wrong = says(With(L"{nmae}"), 2);
    EXPECT_TRUE(wrong.attention);
    EXPECT_FALSE(wrong.status.empty());

    const auto plan = MakePlan(With(L"{n}"), { items[0], items[2] }, Folder({}));
    EXPECT_EQ(Note(plan.items[0]), L"");
    EXPECT_EQ(Note(MakePlan(Pattern{}, { items[0] }, Folder({})).items[0]), L"unchanged");
}
