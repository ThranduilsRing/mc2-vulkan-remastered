// tests/unit/test_script_music.cpp
// The music state an ABL script sees (mclib/script_music.h): the script's own request on the scenario clock, never the device.
#include "doctest.h"
#include "mclib/script_music.h"

#include <cstring>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <span>
#include <string>
#include <vector>

namespace {

// A RIFF/WAVE header with the given byte rate and data length; `before` is appended as an extra chunk ahead of `data`.
std::vector<unsigned char> wavHeader(unsigned byteRate, unsigned dataLength, unsigned extraChunkLength = 0)
{
	std::vector<unsigned char> b;
	auto u32 = [&b](unsigned v) { for (int i = 0; i < 4; ++i) b.push_back((unsigned char)((v >> (8 * i)) & 0xff)); };
	auto u16 = [&b](unsigned v) { for (int i = 0; i < 2; ++i) b.push_back((unsigned char)((v >> (8 * i)) & 0xff)); };
	auto tag = [&b](const char* t) { b.insert(b.end(), t, t + 4); };
	tag("RIFF"); u32(36 + dataLength); tag("WAVE");
	tag("fmt "); u32(16); u16(1); u16(2); u32(44100); u32(byteRate); u16(4); u16(16);
	if (extraChunkLength)
	{
		tag("LIST"); u32(extraChunkLength);
		b.insert(b.end(), extraChunkLength + (extraChunkLength & 1u), (unsigned char)0);
	}
	tag("data"); u32(dataLength);
	return b;
}

}  // namespace

TEST_CASE("ScriptMusic: a one-shot tune is current until its length has elapsed on the scenario clock")
{
	ScriptMusic m;
	CHECK(m.currentId(0.0) == -1);
	m.request(7, 100.0, 12.5, false);
	CHECK(m.currentId(100.0) == 7);
	CHECK(m.currentId(112.4) == 7);
	CHECK(m.currentId(112.5) == -1);
	CHECK(m.currentId(500.0) == -1);
}

TEST_CASE("ScriptMusic: a looping tune ends only by stop or by another request")
{
	ScriptMusic m;
	m.request(3, 0.0, 10.0, true);
	CHECK(m.currentId(1e6) == 3);
	m.request(4, 1e6, 1.0, false);
	CHECK(m.currentId(1e6) == 4);
	CHECK(m.currentId(1e6 + 1.0) == -1);
	m.request(3, 0.0, 10.0, true);
	m.stop();
	CHECK(m.currentId(0.0) == -1);
}

TEST_CASE("ScriptMusic: a crossfade request replaces the view at once, the old tune's length no longer matters")
{
	ScriptMusic m;
	m.request(7, 0.0, 100.0, false);
	CHECK(m.currentId(50.0) == 7);
	m.request(9, 50.0, 10.0, false);		// the second request starts while the first still plays
	CHECK(m.currentId(50.0) == 9);
	CHECK(m.currentId(59.9) == 9);
	CHECK(m.currentId(60.0) == -1);
}

TEST_CASE("wavDurationSeconds: data length over the fmt byte rate, chunks before data are skipped")
{
	const auto plain = wavHeader(176400, 1764000);
	CHECK(wavDurationSeconds(plain) == doctest::Approx(10.0));
	const auto list = wavHeader(176400, 882000, 33);			// odd-length chunk: word aligned
	CHECK(wavDurationSeconds(list) == doctest::Approx(5.0));
	// The payload need not be present; only the headers are read.
	CHECK(wavDurationSeconds(plain) == wavDurationSeconds(std::span<const unsigned char>(plain).first(44)));
}

TEST_CASE("wavDurationSeconds: anything that is not a readable WAVE header is 0")
{
	const auto plain = wavHeader(176400, 1764000);
	const std::span<const unsigned char> all(plain);
	CHECK(wavDurationSeconds({}) == 0.0);
	CHECK(wavDurationSeconds(all.first(11)) == 0.0);
	CHECK(wavDurationSeconds(all.first(30)) == 0.0);		// fmt present, data chunk header cut off
	std::vector<unsigned char> notRiff(plain);
	std::memcpy(notRiff.data(), "RIFX", 4);
	CHECK(wavDurationSeconds(notRiff) == 0.0);
	const auto zeroRate = wavHeader(0, 1764000);
	CHECK(wavDurationSeconds(zeroRate) == 0.0);
}

TEST_CASE("WaveSamples: bounded playback chunks preserve sample offsets")
{
	for (unsigned extra : {0u, 1u, 32u, 33u})
	{
		auto bytes = wavHeader(176400, 4, extra);
		bytes.insert(bytes.end(), {1, 2, 3, 4});
		const unsigned riffSize = static_cast<unsigned>(bytes.size() - 8);
		for (int i = 0; i < 4; ++i)
			bytes[4 + i] = static_cast<unsigned char>(riffSize >> (8 * i));
		const auto view = parseWaveSamples(bytes);
		REQUIRE(view.has_value());
		CHECK(view->format.data() == bytes.data() + 20);
		CHECK(view->samples.data() == bytes.data() + bytes.size() - 4);
		CHECK(view->samples.size() == 4);
		for (std::size_t n = 0; n < bytes.size(); ++n)
		{
			CHECK_FALSE(parseWaveSamples(std::span<const unsigned char>(bytes).first(n)).has_value());
		}
		// The packet may have bytes following the RIFF container.
		bytes.push_back(99);
		CHECK(parseWaveSamples(bytes).has_value());
	}
}

TEST_CASE("WaveSamples: a RIFF size past the packet end is clamped (sound.pak sfx_sensorcontact6-22m layout)")
{
	// Layout of the shipped 89620-byte clip: fmt(20, PCM mono 22050) + inst(7, odd, padded) + data; the RIFF size says
	// 4 bytes more than the packet holds. It used to be rejected ("no readable wave header") and the ping was silent.
	std::vector<unsigned char> b;
	auto put32 = [&](unsigned v) { for (int i = 0; i < 4; ++i) b.push_back(static_cast<unsigned char>(v >> (8 * i))); };
	auto put16 = [&](unsigned v) { b.push_back(static_cast<unsigned char>(v)); b.push_back(static_cast<unsigned char>(v >> 8)); };
	b.insert(b.end(), {'R', 'I', 'F', 'F'});
	put32(0);
	b.insert(b.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
	put32(20); put16(1); put16(1); put32(22050); put32(44100); put16(2); put16(16); put16(0); put16(0);
	b.insert(b.end(), {'i', 'n', 's', 't'});
	put32(7);
	for (int i = 0; i < 8; ++i) b.push_back(0);			// 7 payload bytes + pad
	b.insert(b.end(), {'d', 'a', 't', 'a'});
	put32(8);
	for (int i = 0; i < 8; ++i) b.push_back(static_cast<unsigned char>(i));
	const unsigned honest = static_cast<unsigned>(b.size() - 8);
	for (unsigned stated : {honest, honest + 4, 0x7fffffffu})
	{
		for (int i = 0; i < 4; ++i)
			b[4 + i] = static_cast<unsigned char>(stated >> (8 * i));
		const auto view = parseWaveSamples(b);
		REQUIRE(view.has_value());
		CHECK(view->format.size() == 20);
		CHECK(view->samples.size() == 8);
		CHECK(view->samples.data() == b.data() + b.size() - 8);
	}
	// Clamping must not let a data chunk run past the packet.
	b[b.size() - 8 - 4] = 9;
	CHECK_FALSE(parseWaveSamples(b).has_value());
}

TEST_CASE("WaveSamples: reject hostile chunk sizes and missing format")
{
	auto bytes = wavHeader(176400, 4);
	bytes.insert(bytes.end(), {1, 2, 3, 4});
	bytes[4] = 40;
	REQUIRE(parseWaveSamples(bytes).has_value());
	for (std::size_t field : {std::size_t{16}, std::size_t{40}})
	{
		auto bad = bytes;
		std::memset(bad.data() + field, 0xff, 4);
		CHECK_FALSE(parseWaveSamples(bad).has_value());
	}
	bytes[4] = 3;
	CHECK_FALSE(parseWaveSamples(bytes).has_value());
	bytes[4] = 40;
	bytes[16] = 13;
	CHECK_FALSE(parseWaveSamples(bytes).has_value());
	bytes[16] = 16;
	std::memcpy(bytes.data() + 12, "JUNK", 4);
	CHECK_FALSE(parseWaveSamples(bytes).has_value());
	std::memcpy(bytes.data() + 12, "fmt ", 4);
	// RIFF permits data before fmt; return only after finding both.
	std::rotate(bytes.begin() + 12, bytes.begin() + 36, bytes.end());
	const auto view = parseWaveSamples(bytes);
	REQUIRE(view.has_value());
	CHECK(view->samples.data() == bytes.data() + 20);
	CHECK(view->format.data() == bytes.data() + 32);
}

namespace {

std::string scriptSoundSource(const char* relative)
{
	std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + relative, std::ios::binary);
	REQUIRE_MESSAGE(in.good(), "cannot read " << relative);
	std::ostringstream text;
	text << in.rdbuf();
	return text.str();
}

std::string scriptSoundBody(const char* relative, const char* signature)
{
	const auto text = scriptSoundSource(relative);
	const auto begin = text.find(signature);
	REQUIRE_MESSAGE(begin != std::string::npos, signature);
	const auto end = text.find("\n}", begin);
	REQUIRE(end != std::string::npos);
	return text.substr(begin, end - begin);
}

void checkScriptSoundBeforeDevice(const char* file, const char* signature,
	const char* clockCall, const char* deviceCall)
{
	const auto body = scriptSoundBody(file, signature);
	const auto clock = body.find(clockCall);
	const auto device = body.find(deviceCall);
	REQUIRE_MESSAGE(clock != std::string::npos, signature << " must update the script clock inside the step");
	REQUIRE(device != std::string::npos);
	CHECK(body.find("mc2::net::active()") < clock);
	CHECK(clock < device);
}

} // namespace

// These source contracts compile on origin/main as well: copying this test alone
// to base fails assertions about the real callers, rather than a missing new API.
// They also catch deletion of a reset/start/stop call that pure clock tests cannot.
TEST_CASE("Match sound wiring: music requests and queries bypass local audio state")
{
	checkScriptSoundBeforeDevice("code/ablmc2_objects.cpp", "void execPlayDigitalMusic",
		"requestMatchScriptMusic(soundNum, scenarioTime)", "soundSystem->playDigitalMusic(soundNum)");
	checkScriptSoundBeforeDevice("code/ablmc2_roster.cpp", "void execSetMissionTune",
		"requestMatchScriptMusic(tuneId, scenarioTime)", "soundSystem->playDigitalMusic(tuneId)");
	const auto query = scriptSoundBody("code/ablmc2_objects.cpp", "void execGetCurrentMusicId");
	CHECK(query.find("mc2::net::active() ? matchScriptMusic.currentId(scenarioTime) : soundSystem->getCurrentMusicId()") != std::string::npos);
	CHECK(query.find("[LOADMUSIC]") != std::string::npos);
	const auto stop = scriptSoundBody("code/ablmc2_objects.cpp", "void execStopMusic");
	CHECK(stop.find("if (mc2::net::active()) matchScriptMusic.stop();") != std::string::npos);
}

TEST_CASE("Match sound wiring: every voice producer starts its clock before deferred playback")
{
	checkScriptSoundBeforeDevice("code/ablmc2_roster.cpp", "void execPlayWave",
		"matchScriptVoice.queueWave(fileName ? fileName : \"\", scenarioTime)", "soundSystem->playSupportSample");
	checkScriptSoundBeforeDevice("code/ablmc2_objects.cpp", "void execPlayVideo",
		"matchScriptVoice.playFilm(fileName ? fileName : \"\", scenarioTime)", "mission->missionInterface->playMovie");
	checkScriptSoundBeforeDevice("code/objective.cpp", "int CPlayBIK::Execute",
		"matchScriptVoice.playFilm(m_pathname, scenarioTime)", "ControlGui::instance->playMovie");
	checkScriptSoundBeforeDevice("code/objective.cpp", "int CPlayWAV::Execute",
		"matchScriptVoice.queueWave(m_pathname, scenarioTime)", "soundSystem->playDigitalStream");
}

TEST_CASE("Match sound wiring: voice query and stop use the script clock only in a match")
{
	const auto query = scriptSoundBody("code/ablmc2_camera.cpp", "void execIsPlayingVoiceOver");
	const auto clock = query.find("matchScriptVoice.isPlaying(scenarioTime)");
	CHECK(query.find("ABLi_pushBoolean(playing)") > clock);
	REQUIRE(clock != std::string::npos);
	CHECK(query.find("if (mc2::net::active())") < clock);
	CHECK(clock < query.find("else"));
	const auto solo = query.find("ABLi_pushBoolean(soundSystem->scriptVoiceBusy())");
	REQUIRE(solo != std::string::npos);
	CHECK(query.find("else") < solo);
	checkScriptSoundBeforeDevice("code/ablmc2_camera.cpp", "void execStopVoiceOver",
		"matchScriptVoice.stop()", "soundSystem->stopSupportSample");
}

TEST_CASE("Match sound wiring: mission load resets both clocks with the scenario clock")
{
	const auto source = scriptSoundSource("code/mission_init_load.cpp");
	const auto timeReset = source.find("scenarioTime = 0.0;");
	const auto reset = source.find("if (mc2::net::active()) { resetMatchScriptSounds();", timeReset);
	REQUIRE(timeReset != std::string::npos);
	REQUIRE(reset != std::string::npos);
	CHECK(reset < source.find("actualTime = 0.0;", timeReset));
}

// The behavioral tests use the added pure API. The base-compatible RED contracts
// above remain enabled when running this test file against origin/main.
#if __has_include("mclib/script_sound_lengths.inc")

TEST_CASE("Match music: stock loops and literal lengths, unknown duration and negative ids")
{
	resetMatchScriptSounds();
	CHECK(std::size(stockScriptTunes) == 34);
	CHECK(stockScriptTunes[18].seconds == doctest::Approx(2957312.0 / 44359.0));
	requestMatchScriptMusic(18, 0.0);
	CHECK(matchScriptMusic.currentId(100000.0) == 18);
	requestMatchScriptMusic(-1, 5.0);
	CHECK(matchScriptMusic.currentId(100000.0) == 18);
	requestMatchScriptMusic(999, 10.0);
	CHECK(matchScriptMusic.currentId(189.999) == 999);
	CHECK(matchScriptMusic.currentId(190.0) == -1);
	requestMatchScriptMusic(0, 20.0);
	CHECK(matchScriptMusic.currentId(20.0 + 1421312.0 / 44359.0 - 0.001) == 0);
	CHECK(matchScriptMusic.currentId(20.0 + 1421312.0 / 44359.0) == -1);
	matchScriptMusic.stop();
	CHECK(matchScriptMusic.currentId(20.0) == -1);
}

TEST_CASE("Match music: shipped table has no NONE; a NONE request preserves the current tune")
{
	for (const auto tune : stockScriptTunes)
		CHECK_FALSE(tune.none);
	ScriptMusic music;
	music.request(18, 0.0, 1.0, true);
	requestScriptTune(music, 7, 4.0, {0.0, false, true});
	CHECK(music.currentId(1000.0) == 18);
}

TEST_CASE("Match voice: stock films and waves use separate tables and normalized names")
{
	CHECK(std::size(stockScriptWaves) == 424);
	CHECK(std::size(stockScriptFilms) == 215);
	CHECK(scriptVoiceLength("V1A.bik", true).voiceSeconds == doctest::Approx(318.0 / 15.0));
	CHECK(scriptVoiceLength("data/movies/V1C.BIK", true).voiceSeconds == doctest::Approx(220.0 / 15.0));
	CHECK(scriptVoiceLength("BUBBA1", true).voiceSeconds == 0.0);
	CHECK(scriptVoiceLength("BUBBA1", true).filmSeconds == 4.0);
	CHECK(scriptVoiceLength("data\\sound\\mc2_01.WAV", false).voiceSeconds == doctest::Approx(151390.0 / 44100.0));
	CHECK(scriptVoiceLength("tut_1cii", false).voiceSeconds == doctest::Approx(503280.0 / 44100.0));
	CHECK(scriptVoiceLength("V1A.wav", false).voiceSeconds == doctest::Approx(236544.0 / 11155.0));
	CHECK(scriptVoiceLength("MOD\\unknown.WAV", false).voiceSeconds == 10.0);
	CHECK(scriptVoiceLength("unknown.bik", true).voiceSeconds == 10.0);
	CHECK(scriptVoiceLength("unknown.bik", true).filmSeconds == 10.0);
}

TEST_CASE("Match voice: playWave drops while a wave plays without extending it")
{
	ScriptVoice voice;
	CHECK(voice.playWave("unknown", 5.0));
	CHECK_FALSE(voice.playWave("unknown", 6.0));
	CHECK(voice.isPlaying(14.999));
	CHECK_FALSE(voice.isPlaying(15.0));
}

TEST_CASE("Match voice: named WAVs wait for earlier speech")
{
	ScriptVoice voice;
	CHECK_FALSE(voice.isPlaying(0.0));
	voice.queueWave("unknown", 5.0);
	voice.queueWave("unknown", 6.0);
	CHECK(voice.isPlaying(24.999));
	CHECK_FALSE(voice.isPlaying(25.0));
	CHECK(voice.playFilm("V1A", 20.0));
	voice.queueWave("unknown", 40.0);
	CHECK(voice.isPlaying(51.199));
	CHECK_FALSE(voice.isPlaying(51.2));
}

TEST_CASE("Match voice: a film drops only while another film occupies the player")
{
	ScriptVoice voice;
	CHECK(voice.playFilm("BUBBA1", 0.0));
	CHECK_FALSE(voice.isPlaying(0.0));
	CHECK_FALSE(voice.playFilm("V1A", 3.999));
	CHECK_FALSE(voice.isPlaying(3.999));
	CHECK(voice.playFilm("V1C", 4.0));
	CHECK_FALSE(voice.playFilm("V1A", 5.0));
	CHECK(voice.isPlaying(4.0 + 220.0 / 15.0 - 0.001));
	CHECK_FALSE(voice.isPlaying(4.0 + 220.0 / 15.0));
	CHECK(voice.playWave("unknown", 30.0));
	CHECK(voice.playFilm("V1A", 31.0)); // A WAV does not occupy the film player.
	CHECK(voice.isPlaying(52.199));
	CHECK_FALSE(voice.isPlaying(52.2));
}

TEST_CASE("Match voice: silent films permit waves but still block films")
{
	ScriptVoice voice;
	CHECK(voice.playFilm("BUBBA1", 10.0));
	CHECK(voice.playWave("unknown", 11.0));
	CHECK_FALSE(voice.playFilm("V1A", 12.0));
	CHECK(voice.isPlaying(20.999));
	CHECK_FALSE(voice.isPlaying(21.0));
	voice.reset();
	CHECK(voice.playFilm("BUBBA1", 10.0));
	voice.queueWave("mc2_01", 10.0);
	CHECK_FALSE(voice.isPlaying(10.0 + 151390.0 / 44100.0));
}

TEST_CASE("Match voice: PlayWAV waits FIFO behind voices, independently of polling frequency")
{
	ScriptVoice sparse;
	CHECK(sparse.playFilm("V1A", 0.0));
	sparse.queueWave("unknown", 1.0);
	sparse.queueWave("mc2_01", 2.0);
	ScriptVoice frequent = sparse;
	const double end = 21.2 + 10.0 + 151390.0 / 44100.0;
	for (double now = 3.0; now < end; now += 0.25)
		CHECK(frequent.isPlaying(now));
	CHECK(sparse.isPlaying(end - 0.001));
	CHECK_FALSE(sparse.isPlaying(end));
	CHECK_FALSE(frequent.isPlaying(end));
	// A request after a long idle period starts now, not at the previous end.
	sparse.queueWave("unknown", 100.0);
	CHECK(sparse.isPlaying(109.999));
	CHECK_FALSE(sparse.isPlaying(110.0));
}

TEST_CASE("Match voice: a new film delays queued WAVs but does not interrupt an active WAV")
{
	ScriptVoice voice;
	CHECK(voice.playWave("unknown", 0.0));
	voice.queueWave("unknown", 1.0);
	voice.queueWave("mc2_01", 2.0);
	CHECK(voice.playFilm("V1A", 3.0));
	const double end = 3.0 + 21.2 + 10.0 + 151390.0 / 44100.0;
	CHECK(voice.isPlaying(end - 0.001));
	CHECK_FALSE(voice.isPlaying(end));
	voice.reset();
	CHECK(voice.playWave("unknown", 0.0));
	CHECK(voice.playFilm("BUBBA1", 1.0));
	CHECK(voice.isPlaying(9.999));
	CHECK_FALSE(voice.isPlaying(10.0));
}

TEST_CASE("Match voice: queued WAV order survives a film starting between queued requests")
{
	ScriptVoice voice;
	CHECK(voice.playFilm("V1A", 0.0));
	voice.queueWave("mc2_01", 1.0); // short WAV starts at 21.2
	voice.queueWave("unknown", 2.0); // long WAV must remain queued
	CHECK(voice.playFilm("V1A", 23.0));
	// FIFO ends at 54.2. Reversing the WAVs would end at about 47.63.
	CHECK(voice.isPlaying(54.199));
	CHECK_FALSE(voice.isPlaying(54.2));
}

TEST_CASE("Match voice: stopVoiceOver clears current and queued speech but retains film occupancy")
{
	ScriptVoice voice;
	CHECK(voice.playWave("unknown", 0.0));
	CHECK(voice.playFilm("V1A", 1.0));
	voice.queueWave("unknown", 2.0);
	voice.queueWave("unknown", 3.0);
	voice.stop();
	CHECK_FALSE(voice.isPlaying(4.0));
	CHECK_FALSE(voice.playFilm("V1C", 4.0));
	CHECK_FALSE(voice.isPlaying(30.0));
	CHECK(voice.playFilm("V1C", 30.0));
	voice.stop();
	CHECK(voice.playWave("unknown", 31.0));
	CHECK_FALSE(voice.isPlaying(41.0));
}

TEST_CASE("Match sound: mission reset clears music, voice, pending WAVs and silent film occupancy")
{
	resetMatchScriptSounds();
	requestMatchScriptMusic(18, 0.0);
	CHECK(matchScriptVoice.playWave("unknown", 0.0));
	CHECK(matchScriptVoice.playFilm("V1A", 1.0));
	matchScriptVoice.queueWave("unknown", 2.0);
	resetMatchScriptSounds();
	CHECK(matchScriptMusic.currentId(0.0) == -1);
	CHECK_FALSE(matchScriptVoice.isPlaying(0.0));
	CHECK_FALSE(matchScriptVoice.isPlaying(100.0));
	CHECK(matchScriptVoice.playFilm("BUBBA1", 100.0));
	resetMatchScriptSounds();
	CHECK(matchScriptVoice.playFilm("V1C", 0.0));
	resetMatchScriptSounds();
}

TEST_CASE("Match voice: speechEndsAt and pendingCount name what the diagnostic line prints")
{
	ScriptVoice voice;
	CHECK(voice.speechEndsAt() == 0.0);
	CHECK(voice.playFilm("V1A", 10.0));
	CHECK(voice.speechEndsAt() == doctest::Approx(10.0 + 318.0 / 15.0));
	voice.queueWave("unknown", 11.0);
	CHECK(voice.pendingCount() == 1);
	voice.stop();
	CHECK(voice.pendingCount() == 0);
	CHECK(voice.speechEndsAt() == 0.0);
}

TEST_CASE("Bank reload: the outgoing bank's script music request is retired before any script can ask")
{
	const auto body = scriptSoundBody("mclib/soundsys.cpp", "void SoundSystem::reloadForModLayers");
	const auto stop = body.find("scriptMusic.stop()");
	REQUIRE(stop != std::string::npos);
	CHECK(body.find("init(\"sound\")") < stop);
}

#endif
