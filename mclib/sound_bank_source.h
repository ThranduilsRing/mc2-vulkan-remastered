#pragma once
// Which layer, archive and member serve each of the four sound bank files. Pure: no engine includes, so a unit test can drive it.
#include <array>
#include <string>

namespace mc2 {

struct SoundBankFile {
	bool		present = false;	// a missing file is its own value, not an empty name
	std::string	archive;			// the layer and archive File::open would read
	std::string	member;			// the member inside that archive, empty for a loose file
	bool operator== (const SoundBankFile&) const = default;
};

// sound.snd, sound.pak, betty.pak, support.pak
using SoundBankSources = std::array<SoundBankFile, 4>;

// The bank is read again only when one of the four files now comes from somewhere else, or went away or came back.
inline bool soundBankChanged (const SoundBankSources& loaded, const SoundBankSources& now)
{
	return loaded != now;
}

}
