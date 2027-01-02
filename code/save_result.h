#pragma once
// What a save inside a running mission did, and the sentence the player reads when it did not happen.
#include <string_view>

enum class SaveResult { written, notInNetGame, noName, noRoom, writeFailed, encodeFailed };

constexpr std::string_view saveFailureText(SaveResult result)
{
    switch (result) {
    case SaveResult::noName:       return "Save failed: no file name was given. The older save is untouched.";
    case SaveResult::noRoom:       return "Save failed: the disk is full. Free some space and try again; the older save is untouched.";
    case SaveResult::writeFailed:  return "Save failed: the file could not be written. Check that the save folder is writable; the older save is untouched.";
    case SaveResult::encodeFailed: return "Save failed: the game state could not be encoded. The mission goes on and the older save is untouched.";
    case SaveResult::written:
    case SaveResult::notInNetGame: break;
    }
    return {};
}
