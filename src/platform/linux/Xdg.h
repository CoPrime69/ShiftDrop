#pragma once
#include <string>

// ShiftDrop's folders on Linux, after the XDG Base Directory spec: what Windows keeps together in
// %LOCALAPPDATA%\ShiftDrop is split by kind here.
namespace sd::platform
{
    enum class XdgKind
    {
        Config,   // $XDG_CONFIG_HOME/ShiftDrop (~/.config/ShiftDrop): settings.ini
        Data,     // $XDG_DATA_HOME/ShiftDrop (~/.local/share/ShiftDrop): history, recipes, the shelf
        State,    // $XDG_STATE_HOME/ShiftDrop (~/.local/state/ShiftDrop): logs
        Cache,    // $XDG_CACHE_HOME/ShiftDrop (~/.cache/ShiftDrop): temporary files
    };
    // The folder, without a trailing slash; empty when neither the variable nor $HOME is set. Not
    // created: see MakeFolders.
    std::wstring XdgFolder(XdgKind kind);
    // Creates `path` and the folders above it that are missing, each readable by this user alone
    // (0700). True when the folder is there afterwards.
    bool MakeFolders(const std::wstring& path);
}
