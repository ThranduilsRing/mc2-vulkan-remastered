// mclib/script_music.h
// The music state an ABL script sees: the tune it last requested and when that tune ends on the scenario clock.
//
// WHY: the sound system's own idea of "playing" comes from the audio device (gosAudio_GetChannelPlayMode), which is
// wall-clock state. Every stock mission script branches on getCurrentMusicId == -1 and then draws from the simulation
// RNG (`if (random(100) < 1) playDigitalMusic(...)`), so a tune that ended at a different wall moment in two runs of the
// same mission forked the simulation (mc2_16). Rule: the builtin
// reports what the SCRIPT asked for. Solo uses the local file length; matches use the compiled stock lengths below.
// Pure (no GameOS, no device): the doctest in tests/unit/test_script_music.cpp pins the semantics.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <iterator>
#include <span>
#include <optional>
#include <string_view>

struct WaveSampleView
{
	std::span<const unsigned char> format;
	std::span<const unsigned char> samples;
};

// Playback needs complete chunks, unlike the header-only duration query below.
// Bound every read by both the packet and the enclosing RIFF chunk.
inline std::optional<WaveSampleView> parseWaveSamples(std::span<const unsigned char> bytes)
{
	if (bytes.size() < 12)
		return std::nullopt;
	auto u32 = [bytes](std::size_t at) -> std::uint32_t {
		return std::uint32_t{bytes[at]} | (std::uint32_t{bytes[at + 1]} << 8)
			| (std::uint32_t{bytes[at + 2]} << 16) | (std::uint32_t{bytes[at + 3]} << 24);
	};
	if (u32(0) != 0x46464952 || u32(8) != 0x45564157)
		return std::nullopt;
	std::size_t riffSize = u32(4);
	if (riffSize < 4)
		return std::nullopt;
	// A RIFF size larger than the packet is clamped, not rejected: shipped sound.pak samples (the four sfx_sensorcontact*
	// pings and sfx_highlightbuttons2) state a size 4 bytes past their own end, and the original loader never checked it.
	// Every chunk read below is still bounded by the clamped end, so a hostile size cannot read past the packet.
	riffSize = std::min(riffSize, bytes.size() - 8);
	const std::size_t end = 8 + riffSize;
	WaveSampleView found;
	bool haveData = false;
	std::size_t at = 12;
	while (end - at >= 8)
	{
		const auto tag = u32(at);
		const std::size_t length = u32(at + 4);
		at += 8;
		if (length > end - at)
			return std::nullopt;
		if (tag == 0x20746d66 && found.format.empty())
		{
			// The engine consumes the first 14 bytes of WAVEFORMAT.
			if (length < 14)
				return std::nullopt;
			found.format = bytes.subspan(at, length);
		}
		else if (tag == 0x61746164 && !haveData)
		{
			found.samples = bytes.subspan(at, length);
			haveData = true;
		}
		if (!found.format.empty() && haveData)
			return found;
		at += length;
		if (length & 1u)
		{
			if (at == end)
				return std::nullopt;
			++at;
		}
	}
	return std::nullopt;
}

struct ScriptMusic
{
	long   id     = -1;		// the id the script last requested; -1 when it asked for none
	double endsAt = 0.0;		// scenario-clock second at which a one-shot tune ends
	bool   loops  = false;		// a looping tune ends only when the script stops it or asks for another

	void request(long musicId, double now, double seconds, bool loop)
	{
		id = musicId;
		endsAt = now + seconds;
		loops = loop;
	}

	void stop() { id = -1; }

	// What getCurrentMusicId returns at scenario time `now`.
	long currentId(double now) const
	{
		return (id >= 0 && (loops || now < endsAt)) ? id : -1;
	}
};

// Seconds of audio described by a RIFF/WAVE header: the data chunk length over the fmt chunk's average byte rate.
// 0 when the bytes are not a WAVE header whose fmt and data chunk headers both lie within `bytes` (the payload need not).
inline double wavDurationSeconds(std::span<const unsigned char> bytes)
{
	const std::size_t n = bytes.size();
	auto u32 = [bytes](std::size_t at) -> std::uint32_t {
		return std::uint32_t{bytes[at]} | (std::uint32_t{bytes[at + 1]} << 8) | (std::uint32_t{bytes[at + 2]} << 16)
			| (std::uint32_t{bytes[at + 3]} << 24);
	};
	auto tag = [bytes](std::size_t at, std::span<const char, 4> four) {
		for (std::size_t i = 0; i < 4; ++i)
			if (bytes[at + i] != static_cast<unsigned char>(four[i]))
				return false;
		return true;
	};
	using Tag = std::span<const char, 4>;
	if (n < 12 || !tag(0, Tag{"RIFF", 4}) || !tag(8, Tag{"WAVE", 4}))
		return 0.0;
	std::uint32_t byteRate = 0;
	std::size_t at = 12;
	while (at + 8 <= n)
	{
		const std::uint32_t length = u32(at + 4);
		if (tag(at, Tag{"fmt ", 4}))
		{
			if (length < 16 || at + 8 + 16 > n)
				return 0.0;
			byteRate = u32(at + 8 + 8);		// MC2_WAVEFORMATEX::nAvgBytesPerSec
		}
		else if (tag(at, Tag{"data", 4}))
		{
			return byteRate ? static_cast<double>(length) / static_cast<double>(byteRate) : 0.0;
		}
		at += 8 + std::size_t{length} + (length & 1u);	// RIFF chunks are word aligned
	}
	return 0.0;
}

struct ScriptTuneLength
{
	double seconds;
	bool loops;
	bool none;
};

struct ScriptVoiceLength
{
	std::string_view name;
	double voiceSeconds;
	double filmSeconds; // Silent films still occupy the film player.
};

#include "script_sound_lengths.inc"

static_assert(std::size(stockScriptTunes) == 34);

inline void requestScriptTune(ScriptMusic& music, long id, double now, ScriptTuneLength tune)
{
	// Like playABLDigitalMusic, negative ids and NONE requests leave the current tune alone.
	if (id >= 0 && !tune.none)
		music.request(id, now, tune.seconds, tune.loops);
}

// Independent of the sound system, including when no audio device exists.
inline ScriptMusic matchScriptMusic;
inline void requestMatchScriptMusic(long id, double now)
{
	if (id < 0)
		return;
	const ScriptTuneLength tune = static_cast<std::size_t>(id) < std::size(stockScriptTunes)
		? stockScriptTunes[id] : ScriptTuneLength{180.0, false, false};
	requestScriptTune(matchScriptMusic, id, now, tune);
}

// ASCII folding is intentional: asset names must not depend on the PC's locale.
inline bool scriptSoundNameEquals(std::string_view path, std::string_view name)
{
	const auto slash = path.find_last_of("/\\");
	if (slash != std::string_view::npos)
		path.remove_prefix(slash + 1);
	const auto dot = path.find_last_of('.');
	if (dot != std::string_view::npos)
		path = path.substr(0, dot);
	if (path.size() != name.size())
		return false;
	for (std::size_t i = 0; i < path.size(); ++i)
	{
		const char c = path[i];
		if ((c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c) != name[i])
			return false;
	}
	return true;
}

inline ScriptVoiceLength scriptVoiceLength(std::string_view name, bool film)
{
	const auto lengths = film ? std::span<const ScriptVoiceLength>(stockScriptFilms)
		: std::span<const ScriptVoiceLength>(stockScriptWaves);
	for (const auto& length : lengths)
		if (scriptSoundNameEquals(name, length.name))
			return length;
	return { {}, 10.0, film ? 10.0 : 0.0 };
}

// Simulation-owned voice state. No update from the audio/render thread: advancing
// lazily at script/objective calls gives the same deadlines regardless of polling.
// Radio, Betty and support-device activity remain presentation-only in a match.
// Admission here affects only the script's answer; callers retain local playback's
// existing device rules independently of whether this clock accepts a request.
class ScriptVoice
{
	double waveEndsAt = 0.0;
	double filmVoiceEndsAt = 0.0;
	double filmEndsAt = 0.0;
	std::deque<double> pendingWaves;

	void advance(double now)
	{
		while (!pendingWaves.empty())
		{
			const double startsAt = std::max(waveEndsAt, filmVoiceEndsAt);
			if (startsAt > now)
				break;
			waveEndsAt = startsAt + pendingWaves.front();
			pendingWaves.pop_front();
		}
	}

public:
	bool isPlaying(double now)
	{
		advance(now);
		return now < waveEndsAt || now < filmVoiceEndsAt;
	}

	bool playWave(std::string_view name, double now)
	{
		if (isPlaying(now))
			return false; // ABL playWave drops a request while a voice runs.
		waveEndsAt = now + scriptVoiceLength(name, false).voiceSeconds;
		return true;
	}

	void queueWave(std::string_view name, double now)
	{
		advance(now);
		// A newly queued request cannot start before its objective executed.
		waveEndsAt = std::max(waveEndsAt, now);
		pendingWaves.push_back(scriptVoiceLength(name, false).voiceSeconds);
		advance(now);
	}

	bool playFilm(std::string_view name, double now)
	{
		advance(now);
		if (now < filmEndsAt)
			return false; // Even a silent film holds the single film player.
		const auto length = scriptVoiceLength(name, true);
		filmEndsAt = now + length.filmSeconds;
		filmVoiceEndsAt = now + length.voiceSeconds;
		return true;
	}

	void stop()
	{
		waveEndsAt = filmVoiceEndsAt = 0.0;
		pendingWaves.clear();
		// stopVoiceOver ends speech, not the picture occupying the film player.
	}

	double speechEndsAt() const { return std::max(waveEndsAt, filmVoiceEndsAt); }
	size_t pendingCount() const { return pendingWaves.size(); }
	void reset() { *this = ScriptVoice{}; }
};

inline ScriptVoice matchScriptVoice;
inline void resetMatchScriptSounds()
{
	matchScriptMusic = {};
	matchScriptVoice.reset();
}
