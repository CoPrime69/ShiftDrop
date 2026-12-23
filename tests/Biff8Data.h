#pragma once
#include <cstdint>
#include <cstring>
#include <string>

// A small Excel 97-2003 workbook stream, record by record, for the spreadsheet tests (SheetsTests.cpp,
// and platform/win/WinSheetsTests.cpp, which puts it in a compound file).
namespace sd::test::biff8
{
    inline std::string Rec(uint16_t type, const std::string& data)
    {
        std::string r;
        r += static_cast<char>(type & 0xFF);
        r += static_cast<char>(type >> 8);
        r += static_cast<char>(data.size() & 0xFF);
        r += static_cast<char>(data.size() >> 8);
        return r + data;
    }
    inline std::string U16(uint16_t v) { return { static_cast<char>(v & 0xFF), static_cast<char>(v >> 8) }; }
    inline std::string U32(uint32_t v) { return U16(static_cast<uint16_t>(v)) + U16(static_cast<uint16_t>(v >> 16)); }
    inline std::string F64(double v)
    {
        std::string s(8, '\0');
        std::memcpy(s.data(), &v, 8);
        return s;
    }
    inline std::string Cell3(uint16_t row, uint16_t col, uint16_t xf) { return U16(row) + U16(col) + U16(xf); }

    // A small BIFF8 workbook stream: one sheet with every record kind the reader knows.
    inline std::string Biff8Stream()
    {
        const auto bof = [](uint16_t kind) { return Rec(0x0809, U16(0x0600) + U16(kind) + std::string(12, '\0')); };
        std::string globals = bof(0x0005);
        for (int i = 0; i < 16; ++i)
            globals += Rec(0x00E0, U16(0) + U16(0) + std::string(16, '\0'));     // XF 0..15: General
        globals += Rec(0x00E0, U16(0) + U16(14) + std::string(16, '\0'));        // XF 16: a date
        globals += Rec(0x0022, U16(0));                                          // DATEMODE: 1900
        // SST: "Name", "Café" (compressed, Latin-1), "Hello world" split across a CONTINUE.
        const std::string sst = U32(3) + U32(3) + U16(4) + '\0' + "Name" + U16(4) + '\0' + "Caf\xE9" + U16(11) + '\0' + "Hello ";
        const std::string cont = std::string(1, '\x01') + std::string("w\0o\0r\0l\0d\0", 10);   // the rest, now UTF-16
        const std::string sheetName = "Sheet A";
        const size_t boundSize = 4 + 8 + sheetName.size();
        const size_t sheetOffset = globals.size() + boundSize + (4 + sst.size()) + (4 + cont.size()) + 4;
        globals += Rec(0x0085, U32(static_cast<uint32_t>(sheetOffset)) + '\0' + '\0' + static_cast<char>(sheetName.size()) + '\0' + sheetName);
        globals += Rec(0x00FC, sst);
        globals += Rec(0x003C, cont);
        globals += Rec(0x000A, "");

        std::string sheet = bof(0x0010);
        sheet += Rec(0x00FD, Cell3(0, 0, 0) + U32(0));                     // A1 "Name"
        sheet += Rec(0x00FD, Cell3(0, 1, 0) + U32(1));                     // B1 "Café"
        sheet += Rec(0x0203, Cell3(1, 0, 0) + F64(3.5));                   // A2 3.5
        sheet += Rec(0x027E, Cell3(1, 1, 0) + U32((42u << 2) | 2));        // B2 42 (integer RK)
        sheet += Rec(0x00BD, U16(2) + U16(0) + U16(0) + U32((125u << 2) | 3) + U16(16) + U32((45000u << 2) | 2) + U16(1));   // A3 1.25, B3 a date
        sheet += Rec(0x0205, Cell3(3, 0, 0) + '\x01' + '\0');               // A4 TRUE
        sheet += Rec(0x0205, Cell3(3, 1, 0) + '\x2A' + '\x01');             // B4 #N/A
        sheet += Rec(0x0006, Cell3(4, 0, 0) + std::string(6, '\0') + U16(0xFFFF) + std::string(8, '\0'));   // A5: string formula...
        sheet += Rec(0x0207, U16(4) + '\0' + "calc");                       // ...whose result is "calc"
        sheet += Rec(0x0204, Cell3(4, 1, 0) + U16(1) + '\x01' + std::string("\xA9\x03", 2));   // B5 "Ω" (UTF-16)
        sheet += Rec(0x00FD, Cell3(5, 0, 0) + U32(2));                     // A6 "Hello world"
        sheet += Rec(0x000A, "");
        return globals + sheet;
    }
}
