#include <string>
#include <cstdlib>
// Pure helpers for the multiplayer front-end screens (chat, lobby, prefs, stats).
// Header-only so the unit tests can exercise the guards without the engine.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace mc2::mpui
{

// A layout-derived line count may never exceed the backing array, and never reach zero
// (the ring buffer indexes with `% capacity`).
constexpr long clampChatCapacity(long fromLayout, long arraySize)
{
	if (arraySize < 1)
		return 1;
	if (fromLayout < 1)
		return 1;
	return fromLayout > arraySize ? arraySize : fromLayout;
}

// Storage for MultiPlayer::getChatMessages(). Starts empty so a stub that writes
// nothing leaves count 0 and null text pointers.
template <std::size_t N>
struct ChatSnapshot
{
	char* texts[N] = {};
	long playerIDs[N] = {};
	long count = 0;

	// Never trust a count a backend wrote: clamp to what the arrays hold and stop at the
	// first entry that has no text.
	long usableCount() const
	{
		long n = count < 0 ? 0 : (count > static_cast<long>(N) ? static_cast<long>(N) : count);
		for (long i = 0; i < n; ++i)
			if (!texts[i])
				return i;
		return n;
	}
};

// A session list is only usable when the pointer and the count agree.
inline long usableSessionCount(const void* sessions, long count)
{
	return (sessions && count > 0) ? count : 0;
}

// A buffer filled by a FIT string read: usable only when the read succeeded and the
// buffer holds a non-empty NUL-terminated string.
inline bool fitStringUsable(long readResult, std::string_view buffer)
{
	return readResult == 0 && !buffer.empty() && buffer[0] != '\0' && std::memchr(buffer.data(), '\0', buffer.size()) != nullptr;
}

// DropWeightLimit arrives as a float from a mission FIT; reject anything that cannot
// convert to a 32-bit long without undefined behaviour.
inline bool dropWeightToLong(float value, long& out)
{
	if (!std::isfinite(value) || value < 0.f || value >= 2147483648.f)
		return false;
	out = static_cast<long>(value);
	return true;
}

// Whole-name, case-insensitive equality (the insignia preference is a file name).
inline bool insigniaNamesEqual(std::string_view a, std::string_view b)
{
	if (a.size() != b.size())
		return false;
	for (std::size_t i = 0; i < a.size(); ++i)
	{
		const unsigned char ca = static_cast<unsigned char>(a[i]);
		const unsigned char cb = static_cast<unsigned char>(b[i]);
		const unsigned char la = (ca >= 'A' && ca <= 'Z') ? ca + 32 : ca;
		const unsigned char lb = (cb >= 'A' && cb <= 'Z') ? cb + 32 : cb;
		if (la != lb)
			return false;
	}
	return true;
}

// Colors the local player held when the prefs screen opened; cancel puts them back.
struct ColorSnapshot
{
	char base = 0;
	char stripe = 0;

	void capture(char currentBase, char currentStripe)
	{
		base = currentBase;
		stripe = currentStripe;
	}
	void restore(char& currentBase, char& currentStripe) const
	{
		currentBase = base;
		currentStripe = stripe;
	}
};

// A TGA header read is only meaningful when the whole header was read.
inline bool tgaHeaderReadComplete(long bytesRead, std::size_t headerSize)
{
	return bytesRead >= 0 && static_cast<std::size_t>(bytesRead) == headerSize;
}

} // namespace mc2::mpui

namespace mc2::mpui
{
inline bool validAddress(std::string_view address)
{
    if (address.empty() || address.front() == '.' || address.back() == '.')
        return false;
    std::size_t start = 0;
    for (int part = 0; part < 4; ++part)
    {
        const auto end = address.find('.', start);
        if ((part == 3) != (end == std::string_view::npos))
            return false;
        const std::string number(address.substr(start, end - start));
        const int value = std::atoi(number.c_str());
        if (value < 0 || value > 255)
            return false;
        start = end + 1;
    }
    return true;
}
inline bool insertSessionBefore(const char* existing, const char* incoming, bool ascending)
{
    std::string_view a = existing ? existing : "";
    std::string_view b = incoming ? incoming : "";
    auto fold = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
    std::size_t i = 0;
    while (i < a.size() && i < b.size())
    {
        const int difference = fold(a[i]) - fold(b[i]);
        if (difference)
            return ascending ? difference > 0 : difference < 0;
        ++i;
    }
    return ascending ? a.size() > b.size() : a.size() < b.size();
}
inline std::string mapStem(std::string_view name)
{
    const auto dot = name.rfind('.');
    if (dot != std::string_view::npos && name.size() - dot == 4 &&
        (name[dot + 1] == 'f' || name[dot + 1] == 'F') &&
        (name[dot + 2] == 'i' || name[dot + 2] == 'I') &&
        (name[dot + 3] == 't' || name[dot + 3] == 'T'))
        name = name.substr(0, dot);
    return std::string(name);
}
inline std::string multiplayerFolder(std::string_view child, std::string_view separator)
{
    return std::string("data") + std::string(separator) + "multiplayer" +
        std::string(separator) + std::string(child) + std::string(separator);
}
}