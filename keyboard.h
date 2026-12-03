#pragma once

#include <windows.h>

enum class Command { Status, Enable, Disable, Toggle, Restore };
enum class State { Unknown, Locked, Unlocked };

enum class Error {
    None,
    NotFound,
    Unsupported,
    Access,
    Timeout,
    Transport,
    Rejected,
    Unreadable,
    Mismatch,
    Busy
};

struct Result {
    State state = State::Unknown;
    Error error = Error::None;
    DWORD systemError = 0;
    unsigned char protocolError = 0;
    bool writeAcknowledged = false;
    bool preferenceSaveFailed = false;
};

Result RunKeyboardCommand(Command command);
bool IsK380Interface(const wchar_t* path);
bool GetSettingsPath(wchar_t (&path)[MAX_PATH], bool createDirectory = false);
