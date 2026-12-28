#pragma once
#include <span>
#include <string>
#include <vector>

#include <sys/types.h>

// How our own child processes start (ffmpeg, LibreOffice, the archive worker).
namespace sd::platform
{
    // Starts `exe` with `argv` (its last element null): `files` become its descriptors 0, 1, 2 and on, and it
    // gets no other; in a process group of its own, at nice 10 (Windows: below-normal priority), with every
    // signal at its default, as posix_spawn leaves them, and killed if the calling thread ends. With
    // `environment` (null-terminated too) instead of ours when it is given. Returns its pid, or -1 with
    // `error` ("cannot start <name>: ...").
    pid_t Spawn(const std::string& exe, const std::vector<char*>& argv, std::span<const int> files, std::wstring_view name, std::wstring& error,
                char* const* environment = nullptr);
}
