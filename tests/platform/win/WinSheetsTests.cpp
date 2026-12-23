// The .xls workbook read whole on Windows: through COM's structured storage (platform/CompoundFile.h).
#include "../../Biff8Data.h"
#include "sheets/SheetsModule.h"
#include "sheets/Workbook.h"

#include <objbase.h>
#include <wrl/client.h>

#include <gtest/gtest.h>

using namespace sd;
using namespace sd::sheets;
using namespace sd::test::biff8;

TEST(Sheets, XlsThroughStructuredStorage)
{
    using Microsoft::WRL::ComPtr;
    // An in-memory compound file holding a "Workbook" stream, like a real .xls.
    ComPtr<ILockBytes> lockBytes;
    ASSERT_HRESULT_SUCCEEDED(CreateILockBytesOnHGlobal(nullptr, TRUE, &lockBytes));
    {
        ComPtr<IStorage> storage;
        ASSERT_HRESULT_SUCCEEDED(StgCreateDocfileOnILockBytes(lockBytes.Get(), STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &storage));
        ComPtr<IStream> stream;
        ASSERT_HRESULT_SUCCEEDED(storage->CreateStream(L"Workbook", STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &stream));
        const auto biff = Biff8Stream();
        ULONG written = 0;
        ASSERT_HRESULT_SUCCEEDED(stream->Write(biff.data(), static_cast<ULONG>(biff.size()), &written));
        stream.Reset();
        ASSERT_HRESULT_SUCCEEDED(storage->Commit(STGC_DEFAULT));
    }
    STATSTG stat{};
    ASSERT_HRESULT_SUCCEEDED(lockBytes->Stat(&stat, STATFLAG_NONAME));
    std::string file(static_cast<size_t>(stat.cbSize.QuadPart), '\0');
    ULONG read = 0;
    ULARGE_INTEGER zero{};
    ASSERT_HRESULT_SUCCEEDED(lockBytes->ReadAt(zero, file.data(), static_cast<ULONG>(file.size()), &read));
    ASSERT_EQ(read, file.size());

    Workbook book;
    std::string error;
    ASSERT_TRUE(ReadXls(file, book, error)) << error;
    EXPECT_EQ(book.sheets.at(0).rows.at(5).at(0).text, "Hello world");

    // A zip is not an .xls.
    Workbook other;
    EXPECT_FALSE(ReadXls("PK\x03\x04 nothing", other, error));
}
