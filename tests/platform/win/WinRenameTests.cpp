// What Windows' file names may be, and that it ignores their case (platform/FileNames.h).
#include "TestUtil.h"
#include "Utf.h"
#include "rename/RenamePattern.h"

using namespace sd;
using namespace sd::rename;

TEST(WinFileNames, InvalidNames)
{
    EXPECT_EQ(NameProblem(L"holiday.jpg"), L"");
    EXPECT_EQ(NameProblem(L"icon.txt"), L"");
    EXPECT_EQ(NameProblem(L"console.log"), L"");
    // Device names are reserved with any extension, however many dots follow.
    for (const wchar_t* bad : { L"", L".", L"a:b.txt", L"a/b", L"a\\b", L"what?.png", L"x*", L"<x>", L"a|b", L"q\".txt", L"trailing.",
                                L"trailing ", L"CON", L"con.txt", L"con.tar.gz", L"Nul", L"COM1.log", L"lpt9", L"tab\there" })
        EXPECT_FALSE(NameProblem(bad).empty()) << Narrow(bad);
    EXPECT_FALSE(NameProblem(std::wstring(256, L'a')).empty());
    EXPECT_TRUE(NameProblem(std::wstring(255, L'a')).empty());
}

TEST(WinFileNames, ATakenNameIsTakenInAnyCase)
{
    Pattern p;
    p.text = L"{n}";
    auto plan = MakePlan(p, { { L"C:\\a\\one.txt" } }, [](const std::wstring& path) { return path == L"C:\\a\\1.txt"; });
    EXPECT_FALSE(plan.CanRun());
    // Two files that would differ only in case.
    p.text = L"{name}";
    p.find = L"one";
    p.replace = L"TWO";
    plan = MakePlan(p, { { L"C:\\a\\one.txt" }, { L"C:\\a\\two.txt" } }, [](const std::wstring&) { return false; });
    EXPECT_EQ(plan.problems, 2u);
}
