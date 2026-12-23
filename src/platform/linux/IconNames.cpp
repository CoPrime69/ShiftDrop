#include "platform/linux/IconNames.h"

namespace sd::linuxapp
{
    const char* IconName(wchar_t icon)
    {
        switch (icon)
        {
        case 0xE73E: return "object-select-symbolic";             // Check
        case 0xE7BA: return "dialog-warning-symbolic";            // Warning
        case 0xE783: return "dialog-error-symbolic";              // Error
        case 0xE8BB: return "window-close-symbolic";              // Close
        case 0xE8E5: return "text-x-generic-symbolic";            // Open file (document-open is a folder here too)
        case 0xE838: return "folder-open-symbolic";               // Show in folder
        case 0xE718: return "view-pin-symbolic";                  // Pin, the shelf
        case 0xE77A: return "view-pin-symbolic";                  // Unpin (ThemeIcons strikes it through: no theme has one)
        case 0xE711: return "window-close-symbolic";              // Cancel: off the list
        case 0xE8B7: return "folder-symbolic";                    // Folder
        case 0xE70D: return "pan-down-symbolic";                  // Chevrons
        case 0xE70E: return "pan-up-symbolic";
        case 0xE712: return "view-more-horizontal-symbolic";      // More
        case 0xE72E: return "system-lock-screen-symbolic";        // Strip metadata
        case 0xE73F: return "view-restore-symbolic";              // Half the size
        case 0xE740: return "view-fullscreen-symbolic";           // Fit within
        case 0xE756: return "utilities-terminal-symbolic";        // Terminal
        case 0xE7AD: return "object-rotate-right-symbolic";       // Rotate (mirrored for the other way)
        case 0xE8A5: return "text-x-generic-symbolic";            // Duplicate
        case 0xE8AB: return "object-flip-horizontal-symbolic";    // Flip
        case 0xE8AC: return "document-edit-symbolic";             // Rename
        case 0xE8C8: return "edit-copy-symbolic";                 // Copy
        case 0xE8DE: return "folder-symbolic";                    // Move to folder
        case 0xE9F5: return "emblem-system-symbolic";             // Processing (a recipe of the user's, Compress)
        // Documents and spreadsheets
        case 0xEA90: return "x-office-document-symbolic";         // PDF
        case 0xE774: return "web-browser-symbolic";               // Globe: HTML
        case 0xE736: return "accessories-dictionary-symbolic";    // Reading mode: EPUB
        case 0xE943: return "format-text-rich-symbolic";          // Code: Markdown
        case 0xE8D2: return "format-text-plaintext-symbolic";     // Font: plain text
        case 0xE8EF: return "x-office-spreadsheet-symbolic";      // Calculator: XLSX, ODS
        case 0xE8FD: return "view-list-bullet-symbolic";          // Bulleted list: CSV, TSV
        // PDFs
        case 0xE91B: return "image-x-generic-symbolic";           // Photo: pages as JPG or PNG
        case 0xE7C3: return "view-dual-symbolic";                 // Merge
        case 0xE8A9: return "view-grid-symbolic";                 // View all: Pages
        case 0xE70F: return "document-edit-symbolic";             // Edit
        // Pictures' tools
        case 0xED1A: return "view-conceal-symbolic";              // Hide: Redact
        case 0xEA18: return "security-high-symbolic";             // Shield: Private
        case 0xE8EC: return "edit-clear-all-symbolic";            // Tag: Remove metadata
        case 0xE710: return "list-add-symbolic";                  // Add: a colour of one's own
        case 0xE721: return "edit-find-symbolic";                 // Search
        case 0xE72C: return "view-refresh-symbolic";              // Refresh: Reset
        case 0xE74D: return "user-trash-symbolic";                // Delete
        case 0xE76B: return "go-previous-symbolic";               // ChevronLeft: the file before
        case 0xE76C: return "go-next-symbolic";                   // ChevronRight: the next file
        case 0xE77B: return "avatar-default-symbolic";            // Contact: personal info
        case 0xE7A6: return "edit-redo-symbolic";                 // Redo
        case 0xE7A7: return "edit-undo-symbolic";                 // Undo
        case 0xE706: return "display-brightness-symbolic";        // Brightness: Edit Photos
        case 0xE71E: return "zoom-in-symbolic";                   // Zoom: Magnifier
        case 0xE72A: return "go-next-symbolic";                   // Forward: Arrow
        case 0xE739: return "checkbox-symbolic";                  // Checkbox: Box
        case 0xE76D: return "input-tablet-symbolic";              // InkingTool: Pen
        case 0xE787: return "x-office-calendar-symbolic";         // Calendar: Date
        case 0xE790: return "preferences-color-symbolic";         // Color: Add a Background
        case 0xE7C9: return "edit-select-symbolic";               // TouchPointer: Select
        case 0xE7E6: return "color-select-symbolic";              // Highlight: Highlighter
        case 0xE80A: return "view-grid-symbolic";                 // Tiles: Collage
        case 0xE894: return "edit-clear-all-symbolic";            // Clear: the signature pad
        case 0xE898: return "go-up-symbolic";                     // Upload
        case 0xE8B1: return "media-playlist-shuffle-symbolic";    // Shuffle
        case 0xE8BD: return "chat-message-new-symbolic";          // Message: Callout
        case 0xE8CB: return "view-sort-descending-symbolic";      // Sort: Reverse
        case 0xE8DB: return "format-text-italic-symbolic";        // Italic
        case 0xE8DC: return "format-text-underline-symbolic";     // Underline
        case 0xE8DD: return "format-text-bold-symbolic";          // Bold
        case 0xE8E2: return "format-justify-right-symbolic";      // AlignRight
        case 0xE8E3: return "format-justify-center-symbolic";     // AlignCenter
        case 0xE8E4: return "format-justify-left-symbolic";       // AlignLeft
        case 0xE8E7: return "zoom-in-symbolic";                   // FontIncrease
        case 0xE8E8: return "zoom-out-symbolic";                  // FontDecrease
        case 0xEA3A: return "radio-symbolic";                     // CircleRing: Circle
        case 0xEB9F: return "image-x-generic-symbolic";           // Photo
        case 0xEE56: return "document-edit-symbolic";             // Signature
        case 0xE946: return "dialog-information-symbolic";        // Info: Inspect
        case 0xE72D: return "send-to-symbolic";                   // Share
        case 0xE7B8: return "package-x-generic-symbolic";         // Package: archives
        // Video and audio
        case 0xE71F: return "zoom-out-symbolic";
        case 0xE8A3: return "zoom-in-symbolic";
        case 0xE9A6: return "zoom-fit-best-symbolic";             // Fit page: the whole timeline
        case 0xE768: return "media-playback-start-symbolic";
        case 0xE769: return "media-playback-pause-symbolic";
        case 0xE722: return "camera-photo-symbolic";              // Camera: Frames
        case 0xE8C6: return "edit-cut-symbolic";                  // Cut: Split
        case 0xEC49: return "power-profile-performance-symbolic"; // SpeedHigh: Speed
        case 0xE74F: return "audio-volume-muted-symbolic";        // Mute: Bleep
        case 0xE767: return "audio-volume-high-symbolic";         // Volume: Normalize
        case 0xE7F5: return "audio-speakers-symbolic";            // Speakers: Channels
        case 0xE8D6: return "audio-x-generic-symbolic";           // Audio
        default: return nullptr;
        }
    }

    std::span<const IconStroke> IconStrokes(wchar_t icon)
    {
        static constexpr IconStroke kCrop[] = { { { 4, 1, 4, 12, 15, 12 }, 3 }, { { 1, 4, 12, 4, 12, 15 }, 3 } };
        static constexpr IconStroke kTrim[] = { { { 5, 2.5f, 2, 2.5f, 2, 13.5f, 5, 13.5f }, 4 }, { { 11, 2.5f, 14, 2.5f, 14, 13.5f, 11, 13.5f }, 4 }, { { 5.5f, 8, 10.5f, 8 }, 2 } };
        static constexpr IconStroke kLink[] = { { { 7, 4.5f, 4, 4.5f, 1.5f, 8, 4, 11.5f, 7, 11.5f }, 5 }, { { 9, 4.5f, 12, 4.5f, 14.5f, 8, 12, 11.5f, 9, 11.5f }, 5 }, { { 5, 8, 11, 8 }, 2 } };
        static constexpr IconStroke kBars[] = { { { 2, 13.5f, 2, 8 }, 2 }, { { 5, 13.5f, 5, 3 }, 2 }, { { 8, 13.5f, 8, 6 }, 2 }, { { 11, 13.5f, 11, 1.5f }, 2 }, { { 14, 13.5f, 14, 9 }, 2 } };
        switch (icon)
        {
        case 0xE71B: return kLink;   // Copy path, Join
        case 0xE7A8: return kCrop;
        case 0xE78A: return kTrim;
        case 0xE9E9: return kBars;   // Equalizer: Visualizer
        default: return {};
        }
    }
}
