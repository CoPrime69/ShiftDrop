// The output-path tests for Linux's own rules (POSIX paths). Windows' are in
// tests/platform/win/WinOutputPathTests.cpp; the others are in tests/OutputPathTests.cpp.
#include "OutputPath.h"
#include "TestUtil.h"

using namespace sd;

TEST(OutputPath, LowerExtension)
{
    EXPECT_EQ(LowerExtension(L"/home/a/Photo.JPEG"), L".jpeg");
    EXPECT_EQ(LowerExtension(L"/home/a.b/noext"), L"");
    EXPECT_EQ(LowerExtension(L"archive.tar.GZ"), L".gz");
    EXPECT_EQ(LowerExtension(L"/home/a/.hidden"), L"");   // a dot file has a name, not an extension
}
