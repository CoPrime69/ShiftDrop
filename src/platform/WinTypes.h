#pragma once
// The Win32 types and constants that shared headers name: HRESULT, HWND, UINT, the error codes and
// the like. A shared header that needs nothing else from Windows includes this rather than
// <windows.h>, so that another platform can supply those types alone, and never stand-ins for Win32
// functions. On Windows this is <windows.h> itself, so nothing changes there.
#ifdef _WIN32
#include <windows.h>
#else
#include <cstdint>

// Elsewhere: the types, with Windows' sizes, and the codes shared code compares results with, with
// Windows' values, so an HRESULT means the same on every platform. SUCCEEDED, FAILED and
// HRESULT_FROM_WIN32 are the arithmetic Windows defines on those codes, not Win32 API calls. Each
// name is here because code the Linux build compiles uses it.
using HRESULT = std::int32_t;
using UINT = unsigned int;
using ULONGLONG = unsigned long long;
using LONG = std::int32_t;
using DWORD = std::uint32_t;
struct SIZE
{
    LONG cx;
    LONG cy;
};
using HWND = struct HWND__*;   // a window handle: passed along, never looked into

// A dialog's answer (winuser.h): what a job's question window returns for OK (Ask.h).
inline constexpr int IDOK = 1;

inline constexpr UINT VK_SHIFT = 0x10;
inline constexpr UINT VK_CONTROL = 0x11;
inline constexpr UINT VK_MENU = 0x12;   // Alt

// The keys the Float shelf and the picture editor take, besides letters and digits (which are their own
// upper-case code).
inline constexpr UINT VK_BACK = 0x08;
inline constexpr UINT VK_TAB = 0x09;
inline constexpr UINT VK_RETURN = 0x0D;
inline constexpr UINT VK_ESCAPE = 0x1B;
inline constexpr UINT VK_SPACE = 0x20;
inline constexpr UINT VK_PRIOR = 0x21;   // Page Up
inline constexpr UINT VK_NEXT = 0x22;    // Page Down
inline constexpr UINT VK_END = 0x23;
inline constexpr UINT VK_HOME = 0x24;
inline constexpr UINT VK_LEFT = 0x25;
inline constexpr UINT VK_UP = 0x26;
inline constexpr UINT VK_RIGHT = 0x27;
inline constexpr UINT VK_DOWN = 0x28;
inline constexpr UINT VK_DELETE = 0x2E;
inline constexpr UINT VK_NUMPAD0 = 0x60;
inline constexpr UINT VK_NUMPAD1 = 0x61;
inline constexpr UINT VK_ADD = 0x6B;
inline constexpr UINT VK_SUBTRACT = 0x6D;
inline constexpr UINT VK_INSERT = 0x2D;
inline constexpr UINT VK_APPS = 0x5D;   // the menu key
inline constexpr UINT VK_F2 = 0x71;
inline constexpr UINT VK_F10 = 0x79;
inline constexpr UINT VK_OEM_PLUS = 0xBB;
inline constexpr UINT VK_OEM_COMMA = 0xBC;
inline constexpr UINT VK_OEM_MINUS = 0xBD;
inline constexpr UINT VK_OEM_PERIOD = 0xBE;
inline constexpr UINT VK_OEM_4 = 0xDB;   // [
inline constexpr UINT VK_OEM_6 = 0xDD;   // ]

inline constexpr HRESULT S_OK = 0;
inline constexpr HRESULT E_NOTIMPL = static_cast<HRESULT>(0x80004001u);
inline constexpr HRESULT E_ABORT = static_cast<HRESULT>(0x80004004u);
inline constexpr HRESULT E_FAIL = static_cast<HRESULT>(0x80004005u);
inline constexpr HRESULT E_UNEXPECTED = static_cast<HRESULT>(0x8000FFFFu);
inline constexpr HRESULT E_OUTOFMEMORY = static_cast<HRESULT>(0x8007000Eu);
inline constexpr HRESULT E_INVALIDARG = static_cast<HRESULT>(0x80070057u);
inline constexpr HRESULT WINCODEC_ERR_BADIMAGE = static_cast<HRESULT>(0x88982F60u);   // a picture that can't be read
inline constexpr HRESULT WINCODEC_ERR_BADHEADER = static_cast<HRESULT>(0x88982F61u);   // its header can't be read

constexpr bool SUCCEEDED(HRESULT hr) { return hr >= 0; }
constexpr bool FAILED(HRESULT hr) { return hr < 0; }

// Win32 error codes (winerror.h).
inline constexpr unsigned long ERROR_FILE_NOT_FOUND = 2;
inline constexpr unsigned long ERROR_FILE_EXISTS = 80;
inline constexpr unsigned long ERROR_ALREADY_EXISTS = 183;
inline constexpr unsigned long ERROR_FILE_TOO_LARGE = 223;
inline constexpr unsigned long ERROR_DIRECTORY = 267;
inline constexpr unsigned long ERROR_ARITHMETIC_OVERFLOW = 534;
inline constexpr unsigned long ERROR_CANCELLED = 1223;

// A Win32 error code as an HRESULT (facility 7, FACILITY_WIN32), as winerror.h defines it.
constexpr HRESULT HRESULT_FROM_WIN32(unsigned long code)
{
    return static_cast<HRESULT>(code) <= 0 ? static_cast<HRESULT>(code) : static_cast<HRESULT>((code & 0x0000FFFFu) | (7u << 16) | 0x80000000u);
}
#endif
