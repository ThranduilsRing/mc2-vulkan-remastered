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

// The title tune after a layer switch: the id the new layers' menu file names, else the one already held. A layer with no readable
// menu file must not turn the tune into a number that means something else in the new bank.
inline long menuTuneAfterSwitch (bool readOk, long fromNewLayers, long held)
{
	return readOk ? fromNewLayers : held;
}

}
