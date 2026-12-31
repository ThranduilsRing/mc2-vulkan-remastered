#include "Platform/Clock.hpp"
//=============================================================================
// FFmpeg-backed video decoder — sole translation unit with FFmpeg symbols.
//=============================================================================
#include "mc2_czstring.h"
#include <memory>
#include <string_view>
#include "../code/mc2video.h"
#include "../GameOS/gameos/gos_render.h"
#include "gos_crashbundle.h"
#include "gos_profiler.h"

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <algorithm>   // std::min
#include <bit>
#include <vector>

#include "file.h"   // fileExists
#include "vfs.h"
#include "gameos.hpp"  // gos_NewEmptyTexture, gos_DestroyTexture, gos_Texture_Alpha, RECT_TEX, gosHint_DisableMipmap, DWORD
#include "soundsys.h"  // SoundSystem — PCM push adapter (Task 12)
extern char moviePath[80];  // defined in mclib/paths.cpp
// soundSystem is the global GameSoundSystem* declared in code/gamesound.cpp.
// Forward-declare the subclass so the extern type matches the definition;
// SoundSystem methods are callable via the subclass pointer.
class GameSoundSystem;
extern GameSoundSystem* soundSystem;
extern void startup_phase(std::string_view name);



extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/imgutils.h>
#include <libavutil/time.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
}
#include "Gates/gate.h"
#include "mc2fmt.h"
#include <format>
#include <string>
#include <string_view>
#include <utility>

//-----------------------------------------------------------------------------
// Availability gate
//-----------------------------------------------------------------------------
bool g_ffmpegAvailable = true;

static const bool s_videoTrace = mc2::gate::get<"MC2_DEBUG_VIDEO">();
template <class... Args>
void VIDEO_TRACE(std::format_string<Args...> fmt, Args&&... args)
{
    if (s_videoTrace) crashbundle_printf<512>("[VIDEO] ", fmt, std::forward<Args>(args)...);
}

template <class... Args>
void VIDEO_LOG(std::format_string<Args...> fmt, Args&&... args)
{
    crashbundle_printf<512>("[VIDEO] ", fmt, std::forward<Args>(args)...);
}



void videoDelayLoadFailed(std::string_view dll, unsigned notification)
{
    if (!g_ffmpegAvailable) return;
    VIDEO_LOG("FFmpeg delay-load failed post-probe (dll={}, notify={:d}). "
              "This should not happen if the gate is respected.",
              dll, mc2::fmt::as_u32(notification));
    g_ffmpegAvailable = false;
}

void videoProbeFailed(std::string_view dll, unsigned error)
{
    VIDEO_LOG("FFmpeg unavailable: LoadLibraryA({}) failed (err={:d}). "
              "Video playback disabled for this session.", dll, mc2::fmt::as_u32(error));
    g_ffmpegAvailable = false;
}

void videoProbePassed() { VIDEO_TRACE("FFmpeg availability probe passed"); }

//-----------------------------------------------------------------------------
// Resolver — viable-index enumeration over the loose-file override chain
//-----------------------------------------------------------------------------
bool resolveVideoCandidate(mc2::czstring shortName, bool preferUpscaled,
                           int index, char* outPath, unsigned outPathSize)
{
    if (!shortName || !outPath || outPathSize < 2 || index < 0) return false;

    // The raw chain, in priority order.  Each entry is (extension,
    // requiresLooseFile).  The last entry (FST .bik) has
    // requiresLooseFile=false: it is always considered viable because
    // File::open consults the FST archive if the loose path is missing.
    struct Slot { const char* ext; bool looseRequired; };
    static constexpr Slot kUpscaleSlots[] = {
        { ".mp4",  true  },
        { ".mkv",  true  },
        { ".webm", true  },
    };
    static constexpr Slot kOriginalSlots[] = {
        { ".bik",  true  },   // loose .bik
        { ".bik",  false },   // FST-fallback .bik (always viable)
    };

    // Walk the raw chain in order, skipping loose slots whose file is absent.
    // The caller's index selects the Nth *viable* slot.
    int viableSoFar = 0;
    auto tryEmit = [&](const Slot& s) -> bool {
        char tmp[1024];
        mc2::fmt::to_buf(tmp, "{}{}{}", mc2::fmt::safe(moviePath), mc2::fmt::safe(shortName), mc2::fmt::safe(s.ext));
        // FFmpeg opens native paths, unlike File::open: preserve case and mod precedence.
        const auto entry = mc2::vfs::lookup(tmp);
        if (entry && !entry->physicalPath.empty())
            mc2::fmt::to_buf(tmp, "{}", entry->physicalPath);
        if (s.looseRequired && !fileExists(tmp)) return false;
        if (viableSoFar == index) {
            mc2::fmt::to_buf_n(outPath, outPathSize, "{}", mc2::fmt::safe(tmp));
            VIDEO_TRACE("resolver: viable idx={:d} ext={} path={}{}",
                        mc2::fmt::as_i32(index), mc2::fmt::safe(s.ext),
                        s.looseRequired ? "" : "(FST) ", mc2::fmt::safe(outPath));
            return true;
        }
        ++viableSoFar;
        return false;
    };

    if (preferUpscaled) {
        for (const Slot& s : kUpscaleSlots) {
            if (tryEmit(s)) return true;
        }
    }
    for (const Slot& s : kOriginalSlots) {
        if (tryEmit(s)) return true;
    }

    // Chain exhausted without reaching the requested viable index.
    return false;
}

//-----------------------------------------------------------------------------
// Session open/close/update/render — implemented in Tasks 9-15
//-----------------------------------------------------------------------------
struct VideoSession {
    VideoObjectiveReceipt objectiveReceipt;
    // Demuxer / video decoder
    AVFormatContext* fmt       = nullptr;
    int              vStream   = -1;
    AVCodecContext*  vCodec    = nullptr;
    SwsContext*      sws       = nullptr;
    AVFrame*         vFrame    = nullptr;
    AVFrame*         dueFrame  = nullptr;
    double           frameDuration = 0.0;
    AVPacket*        pkt       = nullptr;
    int              srcW = 0, srcH = 0;
    double           sar = 1.0;
    double           fps = 30.0;
    double           timeBase = 0.0;   // seconds per PTS unit
    double           videoOrigin = 0.0;
    double           decodedPTS = -1.0;
    double           nextSyncTrace = 0.0;

    // gos texture (Path GL-A)
    DWORD            texHandle = 0;   // 0 == INVALID_TEXTURE_ID (caller must treat as invalid)

    // Draw geometry (screen-space, computed once)
    float            quadX0 = 0, quadY0 = 0, quadX1 = 0, quadY1 = 0;
    int              rectX = 0, rectY = 0, rectW = 0, rectH = 0;
    bool             frameReady = false;

    // Playback clock (audio-master, monotonic wall time for silent clips)
    double           clockStart   = 0.0;
    double           presentedPTS = -1.0;

    // Decoded-but-not-yet-due frame (Task 10 uses these)
    bool             pendingFrameValid = false;
    double           pendingFramePTS   = 0.0;

    // Audio — Task 12
    int              aStream   = -1;
    AVCodecContext*  aCodec    = nullptr;
    struct SidecarIO {
        File file;
        AVIOContext* io = nullptr;
        ~SidecarIO() {
            if (io) av_freep(&io->buffer);
            avio_context_free(&io);
        }
    };
    std::unique_ptr<SidecarIO> sidecarIO;
    AVFormatContext* aFmt      = nullptr;
    AVFrame*         aFrame    = nullptr;
    AVPacket*        aPkt      = nullptr;
    SwrContext*      swr       = nullptr;
    int              aOutRate     = 0;
    int              aOutChannels = 0;
    uint8_t*         aPCM = nullptr;
    size_t           aPCMBytes = 0;
    int              pcmOffset = 0, pcmRemaining = 0;
    bool             audioStreamStarted = false;
    bool             audioEOF = false;
    bool             audioFlushing = false;
    bool             audioSidecar = false;
    int64_t          audioFramesQueued = 0;
    int64_t          silenceFrames = 0;
    bool             audioFrameHeld = false;
    double           audioOrigin = 0.0;
    double           audioTailWall = -1.0;

    // Audio-master clock — Task 13
    bool             audioStallLogged = false;

    // Failure-handling log-once flags — Task 16
    bool             loggedDegenerateRect     = false;
    bool             loggedVideoDecodeError   = false;
    bool             loggedPresented = false;

    // Lifecycle
    bool             paused   = false;
    bool             eof      = false;
    double           pausedAt = 0.0;
};

//-----------------------------------------------------------------------------
// Audio-stream ownership. The mission-select screen is begun before the operation
// movie that plays over it opens (Logistics::update, MissionBegin::updateSplash), so
// its vidcom held the mixer's one video PCM stream and the operation movie went
// silent (player: "Day 35 cutscene has no audio"). The newcomer now takes the stream.
//-----------------------------------------------------------------------------
static VideoSession* g_audioOwner = nullptr;

static void markAudioStalled(VideoSession* s, mc2::czstring reason);

// Demuxer, decoder, resampler and queue counters back to the first sample.
static void rewindAudio(VideoSession* s)
{
    if (s->aFmt) av_seek_frame(s->aFmt, -1, 0, AVSEEK_FLAG_BACKWARD);
    if (s->aCodec) avcodec_flush_buffers(s->aCodec);
    if (s->swr) { swr_close(s->swr); swr_init(s->swr); }
    s->audioFramesQueued = 0;
    s->pcmOffset = s->pcmRemaining = 0;
    s->silenceFrames = 0;
    s->audioFrameHeld = false;
    s->audioOrigin = 0.0;
    s->audioTailWall = -1.0;
    s->audioEOF = s->audioFlushing = false;
}

static void releaseVideoAudio(VideoSession* s)
{
    if (g_audioOwner != s) return;
    g_audioOwner = nullptr;
    reinterpret_cast<SoundSystem*>(soundSystem)->endVideoPCMStream();
    s->audioStreamStarted = false;
}

static bool acquireVideoAudio(VideoSession* s, bool steal)
{
    if (!s->aCodec || !soundSystem) return false;
    if (g_audioOwner == s) return true;
    VideoSession* owner = g_audioOwner;
    if (owner && owner != s) {
        const VideoAudioClaim claim = videoAudioClaim(false, true, owner->decodedPTS >= 0.0, steal);
        if (claim == VideoAudioClaim::Blocked) return false;
        // The owner loses the stream and will never push into the newcomer's ring.
        releaseVideoAudio(owner);
        if (claim == VideoAudioClaim::TakeOverStall) markAudioStalled(owner, "stream taken by another movie");
        VIDEO_LOG("audio stream taken from a movie that presented={:d}", mc2::fmt::as_i32(claim == VideoAudioClaim::TakeOverStall ? 1 : 0));
    }
    if (!reinterpret_cast<SoundSystem*>(soundSystem)->beginVideoPCMStream(s->aOutRate, s->aOutChannels))
        return false;
    s->audioStreamStarted = true;
    g_audioOwner = s;
    return true;
}

// FFmpeg picks the reader and decoder from a film's content, not its name, so a mod's film could reach any of its several hundred decoders.
// bink: stock, MCO, MC2X. smk: the MC1 films (named .bik). mpeg and avi: the MW4 films. wav: speech beside a film.
static constexpr const char* kFilmFormats = "bink,smk,mov,matroska,mpeg,avi,wav";
static constexpr const char* kFilmDecoders =
    "binkvideo,binkaudio_rdft,binkaudio_dct,smackvid,smackaud,mpeg1video,mpeg2video,mpeg4,msvideo1,rawvideo,"
    "h264,hevc,vp8,vp9,av1,libdav1d,aac,mp2,mp2float,mp3,mp3float,opus,vorbis,flac,"
    "pcm_u8,pcm_s16le,pcm_s24le,pcm_s32le,pcm_f32le,adpcm_ms,adpcm_ima_wav";
struct FilmAllowList
{
    AVDictionary* options = nullptr;
    FilmAllowList()
    {
        av_dict_set(&options, "format_whitelist", kFilmFormats, 0);
        av_dict_set(&options, "codec_whitelist", kFilmDecoders, 0);
    }
    ~FilmAllowList() { av_dict_free(&options); }
    FilmAllowList(const FilmAllowList&) = delete;
    FilmAllowList& operator=(const FilmAllowList&) = delete;
};

//-----------------------------------------------------------------------------
// Audio-source helpers (Task 14)
//-----------------------------------------------------------------------------

// Sidecars use the same decoder/resampler and consumed-sample clock as
// embedded audio. Missing or unsupported WAVs fall back to embedded audio.
extern char soundPath[80];   // mclib/paths.cpp
static bool tryOpenAudio(VideoSession* s, std::string_view path, bool sidecar = false);
static bool tryStartSidecarWAV(VideoSession* s, mc2::czstring waveShortName)
{
    if (!soundSystem || !waveShortName || !waveShortName[0]) return false;
    char wavPath[1024];
    mc2::fmt::to_buf(wavPath, "{}{}.wav", mc2::fmt::safe(soundPath), mc2::fmt::safe(waveShortName));
    if (!tryOpenAudio(s, wavPath, true)) return false;
    s->audioSidecar = true;
    return true;
}

// Returns true iff an audio stream was found, its decoder
// opened, SwrContext was initialised, and beginVideoPCMStream succeeded.
// On any failure, partial state (aCodec/swr) is torn down cleanly and
// s->aStream is reset to -1.
static bool tryOpenAudio(VideoSession* s, std::string_view path, bool sidecar)
{
    // Audio must decode ahead even while a future video frame is held. A separate
    // demux cursor also puts WAV sidecars on the same consumed-sample clock.
    const std::string inputPath(path); // FFmpeg requires a NUL-terminated path.
    std::unique_ptr<VideoSession::SidecarIO> sidecarIO;
    if (sidecar) {
        sidecarIO = std::make_unique<VideoSession::SidecarIO>();
        if (sidecarIO->file.open(inputPath.c_str(), READ, 0) != NO_ERR) return false;
        constexpr int bufferSize = 32768;
        auto* buffer = static_cast<unsigned char*>(av_malloc(bufferSize));
        if (!buffer) return false;
        sidecarIO->io = avio_alloc_context(buffer, bufferSize, 0, &sidecarIO->file,
            [](void* opaque, uint8_t* data, int size) {
                const auto read = static_cast<File*>(opaque)->read(data, size);
                return read > 0 ? static_cast<int>(read) : AVERROR_EOF;
            }, nullptr,
            [](void* opaque, int64_t offset, int whence) -> int64_t {
                auto& file = *static_cast<File*>(opaque);
                whence &= ~AVSEEK_FORCE;
                if (whence == AVSEEK_SIZE) return file.getLength();
                const int64_t base = whence == SEEK_END ? file.getLength() :
                                     whence == SEEK_CUR ? file.getLogicalPosition() : 0;
                if (offset < -base || offset > static_cast<int64_t>(file.getLength()) - base)
                    return AVERROR(EINVAL);
                const auto target = static_cast<long>(base + offset);
                return file.seek(target) == NO_ERR ? target : AVERROR(EIO);
            });
        if (!sidecarIO->io) { av_free(buffer); return false; }
        s->aFmt = avformat_alloc_context();
        if (!s->aFmt) return false;
        s->aFmt->pb = sidecarIO->io;
        s->aFmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    }
    FilmAllowList allowed;
    if (avformat_open_input(&s->aFmt, inputPath.c_str(), nullptr, &allowed.options) < 0) return false;
    if (avformat_find_stream_info(s->aFmt, nullptr) < 0) {
        avformat_close_input(&s->aFmt);
        return false;
    }
    s->aStream = av_find_best_stream(s->aFmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (s->aStream < 0) { avformat_close_input(&s->aFmt); return false; }

    AVStream* ast = s->aFmt->streams[s->aStream];
    const AVCodec* ac = avcodec_find_decoder(ast->codecpar->codec_id);
    if (!ac) { avformat_close_input(&s->aFmt); s->aStream = -1; return false; }

    s->aCodec = avcodec_alloc_context3(ac);
    avcodec_parameters_to_context(s->aCodec, ast->codecpar);

    SoundSystem* snd = reinterpret_cast<SoundSystem*>(soundSystem);
    s->aCodec->codec_whitelist = av_strdup(kFilmDecoders);
    if (avcodec_open2(s->aCodec, ac, nullptr) != 0 ||
        !snd ||
        !snd->queryNativeFormat(&s->aOutRate, &s->aOutChannels))
    {
        if (s->aCodec) { avcodec_free_context(&s->aCodec); s->aCodec = nullptr; }
        avformat_close_input(&s->aFmt);
        s->aStream = -1;
        return false;
    }

    // Build SwrContext.
    // Zero-initialised: av_channel_layout_copy/default uninit their destination first, so stack garbage is freed.
    AVChannelLayout inLayout{};
    av_channel_layout_copy(&inLayout, &s->aCodec->ch_layout);
    AVChannelLayout outLayout{};
    av_channel_layout_default(&outLayout, s->aOutChannels);

    s->swr = nullptr;
    int swrRet = swr_alloc_set_opts2(&s->swr,
        &outLayout, AV_SAMPLE_FMT_S16, s->aOutRate,
        &inLayout,  s->aCodec->sample_fmt, s->aCodec->sample_rate,
        0, nullptr);
    av_channel_layout_uninit(&inLayout);
    av_channel_layout_uninit(&outLayout);

    if (swrRet < 0 || !s->swr || swr_init(s->swr) < 0) {
        if (s->swr)    { swr_free(&s->swr); }
        if (s->aCodec) { avcodec_free_context(&s->aCodec); s->aCodec = nullptr; }
        avformat_close_input(&s->aFmt);
        s->aStream = -1;
        return false;
    }

    if (!acquireVideoAudio(s, true)) {
        swr_free(&s->swr);
        avcodec_free_context(&s->aCodec);
        s->aCodec = nullptr;
        avformat_close_input(&s->aFmt);
        s->aStream = -1;
        return false;
    }

    std::fprintf(stderr, "[AUDIO_START] ticks=%llu path=%s channel=video-pcm caller=tryOpenAudio\n", static_cast<unsigned long long>(mc2::platform::TicksMilliseconds()), inputPath.c_str());
    s->sidecarIO = std::move(sidecarIO);
    s->aFrame = av_frame_alloc();
    s->aPkt = av_packet_alloc();
    VIDEO_TRACE("speech start: source={}", path);
    VIDEO_TRACE("audio: stream opened, rate={:d} ch={:d}",
                mc2::fmt::as_i32(s->aOutRate), mc2::fmt::as_i32(s->aOutChannels));
    return true;
}

VideoSession* video_open(const VideoOpenParams& p, VideoOpenResult* out)
{
    graphics::window_checkpoint("video_before");
    if (out) memset(out, 0, sizeof(*out));
    if (!g_ffmpegAvailable || !p.resolvedPath) return nullptr;

    auto sessionOwner = std::make_unique<VideoSession>();
    auto* s = sessionOwner.get();

    s->objectiveReceipt.capture(p.resolvedPath);

    FilmAllowList allowed;
    if (avformat_open_input(&s->fmt, p.resolvedPath, nullptr, &allowed.options) < 0) {
        VIDEO_LOG("avformat_open_input failed for '{}' (damaged, or not one of: {})", mc2::fmt::safe(p.resolvedPath), kFilmFormats);
        video_close(sessionOwner.release()); return nullptr;
    }
    if (avformat_find_stream_info(s->fmt, nullptr) < 0) {
        VIDEO_LOG("avformat_find_stream_info failed for '{}'", mc2::fmt::safe(p.resolvedPath));
        video_close(sessionOwner.release()); return nullptr;
    }

    s->vStream = av_find_best_stream(s->fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (s->vStream < 0) {
        VIDEO_LOG("no video stream in '{}'", mc2::fmt::safe(p.resolvedPath));
        video_close(sessionOwner.release()); return nullptr;
    }
    AVStream* vst = s->fmt->streams[s->vStream];
    const AVCodec* vcodec = avcodec_find_decoder(vst->codecpar->codec_id);
    if (!vcodec) { video_close(sessionOwner.release()); return nullptr; }
    s->vCodec = avcodec_alloc_context3(vcodec);
    avcodec_parameters_to_context(s->vCodec, vst->codecpar);
    s->vCodec->codec_whitelist = av_strdup(kFilmDecoders);
    if (avcodec_open2(s->vCodec, vcodec, nullptr) < 0) {
        VIDEO_LOG("video decoder {} refused or failed for '{}'", vcodec->name, mc2::fmt::safe(p.resolvedPath));
        video_close(sessionOwner.release()); return nullptr;
    }

    s->srcW = s->vCodec->width;
    s->srcH = s->vCodec->height;
    s->sar  = (vst->sample_aspect_ratio.num && vst->sample_aspect_ratio.den)
              ? av_q2d(vst->sample_aspect_ratio) : 1.0;
    const AVRational frameRate = av_guess_frame_rate(s->fmt, vst, nullptr);
    s->fps = frameRate.num > 0 && frameRate.den > 0 ? av_q2d(frameRate) : 30.0;
    s->timeBase = av_q2d(vst->time_base);
    s->videoOrigin = vst->start_time == AV_NOPTS_VALUE ? 0.0 : vst->start_time * s->timeBase;

    // BGRA matches the destination texture format.
    s->sws = sws_getContext(s->srcW, s->srcH, s->vCodec->pix_fmt,
                             s->srcW, s->srcH, AV_PIX_FMT_BGRA,
                             SWS_BILINEAR, nullptr, nullptr, nullptr);
    if (!s->sws) { video_close(sessionOwner.release()); return nullptr; }

    s->vFrame = av_frame_alloc();
    s->dueFrame = av_frame_alloc();
    s->pkt    = av_packet_alloc();
    if (!s->vFrame || !s->dueFrame || !s->pkt) { video_close(sessionOwner.release()); return nullptr; }

    s->texHandle = gos_NewEmptyTexture(gos_Texture_Alpha,
                                        "mc2video",
                                        RECT_TEX(static_cast<DWORD>(s->srcW), static_cast<DWORD>(s->srcH)),
                                        gosHint_DisableMipmap);
    if (s->texHandle == 0) {
        VIDEO_LOG("gos_NewEmptyTexture failed {}x{}", mc2::fmt::as_i32(s->srcW), mc2::fmt::as_i32(s->srcH));
        video_close(sessionOwner.release()); return nullptr;
    }

    // Briefing panels and pilot cameras require the destination origin.
    s->rectX = p.destRectX;
    s->rectY = p.destRectY;
    s->rectW = p.destRectW;
    s->rectH = p.destRectH;
    computeLetterboxQuad(s->srcW, s->srcH, s->sar,
                         s->rectX, s->rectY, s->rectW, s->rectH,
                         s->quadX0, s->quadY0, s->quadX1, s->quadY1);

    // Prefer the requested audio source; silent videos use the wall clock.
    {
        bool sidecarOK  = false;
        bool embeddedOK = false;
        if (p.useWaveFile) {
            sidecarOK = tryStartSidecarWAV(s, p.waveFileShortName);
            if (!sidecarOK) {
                embeddedOK = tryOpenAudio(s, p.resolvedPath);
                if (!embeddedOK) {
                    VIDEO_LOG("audio: sidecar and embedded both unavailable; silent video");
                }
            }
        } else {
            embeddedOK = tryOpenAudio(s, p.resolvedPath);
            if (!embeddedOK) {
                sidecarOK = tryStartSidecarWAV(s, p.waveFileShortName);
                if (!sidecarOK) {
                    VIDEO_LOG("audio: embedded and sidecar both unavailable; silent video");
                }
            }
        }
    }

    if (out) {
        out->srcW = s->srcW; out->srcH = s->srcH;
        out->sar  = s->sar;  out->fps  = s->fps;
        out->hasAudio = (s->aStream >= 0);
        out->hasAlpha = (s->vCodec->pix_fmt == AV_PIX_FMT_YUVA420P ||
                         s->vCodec->pix_fmt == AV_PIX_FMT_ARGB ||
                         s->vCodec->pix_fmt == AV_PIX_FMT_RGBA ||
                         s->vCodec->pix_fmt == AV_PIX_FMT_BGRA);
        out->glTextureId = 0;
        out->quadX0 = s->quadX0; out->quadY0 = s->quadY0;
        out->quadX1 = s->quadX1; out->quadY1 = s->quadY1;
    }

    VIDEO_LOG("init: opened '{}' ({}x{}, sar={:.3f}, fps={:.2f}, audio={:d})",
              mc2::fmt::safe(p.resolvedPath), mc2::fmt::as_i32(s->srcW), mc2::fmt::as_i32(s->srcH), s->sar, s->fps, mc2::fmt::as_i32(static_cast<int>((s->aStream >= 0))));

    s->clockStart   = static_cast<double>(av_gettime_relative()) / 1000000.0;
    s->presentedPTS = -1.0;

    return sessionOwner.release();
}

void video_close(VideoSession* s)
{
    std::unique_ptr<VideoSession> sessionOwner(s);
    if (!s) return;
    graphics::window_checkpoint("video_after");
    releaseVideoAudio(s);
    if (s->texHandle != 0) {
        gos_DestroyTexture(s->texHandle);
        s->texHandle = 0;
    }
    if (s->vFrame)  { av_frame_free(&s->vFrame); }
    if (s->dueFrame) { av_frame_free(&s->dueFrame); }
    if (s->pkt)     { av_packet_free(&s->pkt); }
    if (s->sws)     { sws_freeContext(s->sws); s->sws = nullptr; }
    if (s->vCodec)  { avcodec_free_context(&s->vCodec); }
    if (s->aCodec)  { avcodec_free_context(&s->aCodec); }
    if (s->aFrame)  { av_frame_free(&s->aFrame); }
    if (s->aPkt)    { av_packet_free(&s->aPkt); }
    if (s->aFmt)   { avformat_close_input(&s->aFmt); }
    if (s->swr)     { swr_free(&s->swr); }
    if (s->fmt)     { avformat_close_input(&s->fmt); }
    av_free(s->aPCM);
    sessionOwner.reset();
}

//-----------------------------------------------------------------------------
// Master-clock helpers
//-----------------------------------------------------------------------------
static double nowSeconds()
{
    return static_cast<double>(av_gettime_relative()) / 1000000.0;
}

// Path B: consumed-frame counter is a monotonic sample-count in
// the mixer's output rate. Dividing by sample rate yields seconds.
static double audioMasterClock(const VideoSession* s)
{
    if (!soundSystem) return 0.0;
    int frames = reinterpret_cast<SoundSystem*>(soundSystem)->videoPCMSamplesConsumed();
    int rate   = s->aOutRate > 0 ? s->aOutRate : 44100;
    return s->audioOrigin + static_cast<double>(frames) / static_cast<double>(rate);
}

// Anchor the wall-clock baseline at the current audio PTS so
// wall-clock continues from there — NO backward correction.
static void markAudioStalled(VideoSession* s, mc2::czstring reason)
{
    if (!s->audioStallLogged) {
        double lastAudioSec = audioMasterClock(s);
        s->clockStart = nowSeconds() - lastAudioSec;
        s->audioStallLogged = true;
        VIDEO_LOG("audio stalled ({}); master clock fallback to wall-clock", mc2::fmt::safe(reason));
    }
}

// Prefer audio-master clock when available and not stalled.
// On audio stall: re-anchor wall-clock to the last good audio position
// (one-shot, no recovery, no backward correction).
static double videoMasterClock(VideoSession* s)
{
    if (s->aCodec && s->aStream >= 0 && s->audioStreamStarted && !s->audioStallLogged) {
        double audio = audioMasterClock(s);
        // A video tail can outlast its audio. Only run it on wall time after
        // the decoder AND the PCM queue have drained, never on an underrun.
        if (s->audioEOF && reinterpret_cast<SoundSystem*>(soundSystem)->videoPCMSamplesConsumed() >= s->audioFramesQueued) {
            if (s->audioTailWall < 0.0) s->audioTailWall = nowSeconds();
            return audio + nowSeconds() - s->audioTailWall;
        }
        return audio;
    }
    return nowSeconds() - s->clockStart;
}

//-----------------------------------------------------------------------------
// Decode-one-frame helper — log-once error wrapper
//-----------------------------------------------------------------------------
static int logOnceDecodeError(VideoSession* s, mc2::czstring where, int ret)
{
    if (!s->loggedVideoDecodeError) {
        char errbuf[128] = {0};
        av_strerror(ret, errbuf, sizeof(errbuf));
        VIDEO_LOG("decode error at {}: {} (ret={:d})", mc2::fmt::safe(where), mc2::fmt::safe(errbuf), mc2::fmt::as_i32(ret));
        s->loggedVideoDecodeError = true;
    }
    return -1;
}

//-----------------------------------------------------------------------------
// Decode-one-frame helper
// Pulls packets and decodes until one video frame is produced in
// s->vFrame, or EOF. Returns: 1 = frame, 0 = yield, -1 = EOF/error.
// Audio has its own demux cursor, so holding video cannot starve the mixer.
//-----------------------------------------------------------------------------
static int decodeNextVideoFrame(VideoSession* s, VideoDecodeBudget& budget)
{
    ZoneScopedN("Video.DecodeFrame");
    for (;;) {
        if (!budget.take()) return 0;
        int ret = avcodec_receive_frame(s->vCodec, s->vFrame);
        if (ret == 0) return 1;
        if (ret != AVERROR(EAGAIN) && ret != AVERROR_EOF) return logOnceDecodeError(s, "avcodec_receive_frame", ret);

        // Need more input
        ret = av_read_frame(s->fmt, s->pkt);
        if (ret == AVERROR_EOF) {
            avcodec_send_packet(s->vCodec, nullptr);  // flush
            ret = avcodec_receive_frame(s->vCodec, s->vFrame);
            if (ret == 0) return 1;
            if (ret != AVERROR(EAGAIN) && ret != AVERROR_EOF)
                return logOnceDecodeError(s, "avcodec_receive_frame(flush)", ret);
            return -1;
        }
        if (ret < 0) return logOnceDecodeError(s, "av_read_frame", ret);

        if (s->pkt->stream_index == s->vStream) {
            avcodec_send_packet(s->vCodec, s->pkt);
        }
        av_packet_unref(s->pkt);
    }
}

// Keep half a second queued, independently of video presentation or the sim tick.
static void bufferAudio(VideoSession* s, VideoDecodeBudget& budget)
{
    ZoneScopedN("Video.Audio.Fill");
    if (s->audioEOF || s->audioStallLogged) return;
    if (!s->audioStreamStarted) {
        // The stream was taken before this session presented a frame: claim it back
        // once nobody holds it, with audio and video both still at zero.
        if (s->decodedPTS >= 0.0 || !acquireVideoAudio(s, false)) return;
        rewindAudio(s);
        VIDEO_LOG("audio stream reclaimed path={}", mc2::fmt::safe(s->fmt->url));
    }
    auto* snd = reinterpret_cast<SoundSystem*>(soundSystem);
    while (s->audioFramesQueued - snd->videoPCMSamplesConsumed() < s->aOutRate / 2) {
        // Below half a second queued, one more second always fits the two-second ring.
        // Drain the converted block before another decode can overwrite it.
        if (s->pcmRemaining > 0) {
            const int n = std::min(s->pcmRemaining, s->aOutRate);
            snd->pushVideoPCMSamples(reinterpret_cast<const int16_t*>(s->aPCM)
                + static_cast<size_t>(s->pcmOffset) * s->aOutChannels, n);
            s->pcmOffset += n;
            s->pcmRemaining -= n;
            s->audioFramesQueued += n;
            continue;
        }
        if (!budget.take()) return;
        if (s->silenceFrames > 0) {
            const int frames = static_cast<int>(std::min<int64_t>(s->silenceFrames, 4096));
            const std::vector<int16_t> silence(static_cast<size_t>(frames) * s->aOutChannels, 0);
            snd->pushVideoPCMSamples(silence.data(), frames);
            s->audioFramesQueued += frames;
            s->silenceFrames -= frames;
            continue;
        }
        int ret = s->audioFrameHeld ? 0 : avcodec_receive_frame(s->aCodec, s->aFrame);
        s->audioFrameHeld = false;
        bool draining = ret == AVERROR_EOF;
        if (ret == 0 || draining) {
            auto* af = s->aFrame;
            if (ret == 0 && s->audioFramesQueued == 0 && af->best_effort_timestamp != AV_NOPTS_VALUE) {
                s->audioOrigin = af->best_effort_timestamp * av_q2d(s->aFmt->streams[s->aStream]->time_base);
                if (!s->audioSidecar) s->audioOrigin -= s->videoOrigin;
                if (!s->audioSidecar && s->audioOrigin > 0.0) {
                    s->silenceFrames = static_cast<int64_t>(s->audioOrigin * s->aOutRate + 0.5);
                    s->audioOrigin = 0.0;
                    if (s->silenceFrames > 0) {
                        s->audioFrameHeld = true;
                        continue;
                    }
                }
            }
            int count = draining ? 0 : af->nb_samples;
            int capacity = static_cast<int>(av_rescale_rnd(
                swr_get_delay(s->swr, s->aCodec->sample_rate) + count,
                s->aOutRate, s->aCodec->sample_rate, AV_ROUND_UP));
            if (capacity <= 0) { s->audioEOF = draining; if (draining) return; continue; }
            const size_t bytes = capacity * s->aOutChannels * sizeof(int16_t);
            if (bytes > s->aPCMBytes) {
                auto* replacement = static_cast<uint8_t*>(av_malloc(bytes));
                if (!replacement) { markAudioStalled(s, "PCM allocation error"); return; }
                av_free(s->aPCM);
                s->aPCM = replacement;
                s->aPCMBytes = bytes;
            }
            uint8_t* pcm = s->aPCM;
            int frames = swr_convert(s->swr, &pcm, capacity,
                draining ? nullptr : const_cast<const uint8_t**>(af->extended_data), count);
            if (frames < 0) { markAudioStalled(s, "swr_convert error"); return; }
            {
                float gain = snd->getDigitalMasterVolume() / 256.0f;
                if (s->audioSidecar) gain *= snd->getBettyVolume() / 256.0f;
                auto* samples = std::bit_cast<int16_t*>(pcm);
                for (int i = 0; i < frames * s->aOutChannels; ++i)
                    samples[i] = static_cast<int16_t>(samples[i] * gain);
            }
            s->pcmOffset = 0;
            s->pcmRemaining = frames;
            if (frames > 0 && s->audioFramesQueued == 0) {
                startup_phase("first_audio_queued");
                VIDEO_LOG("audio samples submitted: path={} frames={:d} rate={:d} ch={:d}", mc2::fmt::safe(s->aFmt->url),
                          mc2::fmt::as_i32(frames), mc2::fmt::as_i32(s->aOutRate), mc2::fmt::as_i32(s->aOutChannels));
            }
            if (draining && frames == 0) { s->audioEOF = true; return; }
            continue;
        }
        if (ret != AVERROR(EAGAIN)) { markAudioStalled(s, "audio decode error"); return; }
        do {
            av_packet_unref(s->aPkt);
            if (!budget.take()) return;
            ret = av_read_frame(s->aFmt, s->aPkt);
        } while (ret >= 0 && s->aPkt->stream_index != s->aStream);
        if (ret == AVERROR_EOF && !s->audioFlushing) {
            avcodec_send_packet(s->aCodec, nullptr);
            s->audioFlushing = true;
        } else if (ret < 0) {
            markAudioStalled(s, "audio demux error"); return;
        } else {
            ret = avcodec_send_packet(s->aCodec, s->aPkt);
            av_packet_unref(s->aPkt);
            if (ret < 0) { markAudioStalled(s, "audio packet error"); return; }
        }
    }
}

//-----------------------------------------------------------------------------
// Upload helper — Path GL-A (gos_LockTexture, BGRA)
// sws_scale directly into the locked buffer. Linesize is in bytes;
// for a DWORD* BGRA buffer, bytes per row = Width * 4.
// NOTE: Pitch is in DWORDs — do NOT use for sws stride.
//-----------------------------------------------------------------------------
static void uploadFrameToTexture(VideoSession* s)
{
    if (s->texHandle == 0) return;

    TEXTUREPTR td = {};
    gos_LockTexture(s->texHandle, /*MipMapSize*/0, /*ReadOnly*/false, &td);
    if (!td.pTexture) {
        VIDEO_LOG("gos_LockTexture returned null pTexture");
        return;
    }

    // sws_scale directly into the locked buffer.
    // For a DWORD* BGRA buffer, bytes per row = Width * 4.
    uint8_t* dst[4]     = { reinterpret_cast<uint8_t*>(td.pTexture), nullptr, nullptr, nullptr };
    int      dstLine[4] = { static_cast<int>((td.Width * 4)), 0, 0, 0 };
    sws_scale(s->sws,
              s->vFrame->data, s->vFrame->linesize,
              0, s->srcH,
              dst, dstLine);

    gos_UnLockTexture(s->texHandle);
    if (!s->frameReady) {
        // RELEASE-10: the first picture of the first movie this process plays (the startup logo movie), for the launch timeline.
        static bool firstMovieFrame = true;
        if (std::exchange(firstMovieFrame, false)) startup_phase("first_movie_frame_uploaded");
    }
    s->frameReady = true;
    if (s_videoTrace && s->decodedPTS >= s->nextSyncTrace) {
        double audioPTS = videoMasterClock(s);
        VIDEO_TRACE("sync: video_pts={:.6f} audio_pts={:.6f} offset_ms={:.3f}",
                    s->decodedPTS, audioPTS, (s->decodedPTS - audioPTS) * 1000.0);
        s->nextSyncTrace = s->decodedPTS + 1.0;
    }
}

//-----------------------------------------------------------------------------
// video_update — decode loop with frame-hold for future PTS + late-frame drop
//-----------------------------------------------------------------------------
bool video_update(VideoSession* s)
{
    ZoneScopedN("Video.Update");
    if (!s || s->eof) return true;
    if (s->paused) return false;

    VideoDecodeBudget budget;
    bufferAudio(s, budget);
    double masterNow = videoMasterClock(s);

    // Future frames remain pending until their presentation time.
    bool due = false;
    double duePTS = 0.0;
    const auto retain = [&](double pts) {
        av_frame_unref(s->dueFrame);
        av_frame_move_ref(s->dueFrame, s->vFrame);
        duePTS = pts;
        due = true;
    };
    if (s->pendingFrameValid) {
        if (s->pendingFramePTS > masterNow) {
            return false;
        }
        retain(s->pendingFramePTS);
        s->pendingFrameValid = false;
    }

    // Only a newer due picture supersedes the current one.
    for (;;) {
        int r = decodeNextVideoFrame(s, budget);
        if (r == 0) break;
        if (r < 0) {
            if (due) break;
            // Keep the final picture until its duration and the audio tail finish.
            if (masterNow < s->decodedPTS + s->frameDuration ||
                (s->audioStreamStarted && !s->audioStallLogged &&
                 (!s->audioEOF || reinterpret_cast<SoundSystem*>(soundSystem)->videoPCMSamplesConsumed() < s->audioFramesQueued)))
                return false;
            s->eof = true;
            // The finished picture stays for replay; the PCM stream must not block later speech.
            releaseVideoAudio(s);
            return true;
        }
        if (s->decodedPTS < 0.0)
            VIDEO_LOG("first_frame_decoded path={}", mc2::fmt::safe(s->fmt->url));
        s->objectiveReceipt.decoded();

        double pts = (s->vFrame->best_effort_timestamp == AV_NOPTS_VALUE)
                     ? (s->decodedPTS < 0.0 ? 0.0 : s->decodedPTS + 1.0 / s->fps)
                     : s->vFrame->best_effort_timestamp * s->timeBase - s->videoOrigin;
        s->decodedPTS = pts;
#if LIBAVUTIL_VERSION_MAJOR >= 58
        const auto duration = s->vFrame->duration;
#else
        const auto duration = s->vFrame->pkt_duration;
#endif
        s->frameDuration = duration > 0 ? duration * s->timeBase : 1.0 / s->fps;
        masterNow = videoMasterClock(s);

        if (pts > masterNow) {
            s->pendingFrameValid = true;
            s->pendingFramePTS   = pts;
            break;
        }
        retain(pts);
    }
    if (due) {
        std::swap(s->vFrame, s->dueFrame);
        uploadFrameToTexture(s);
        std::swap(s->vFrame, s->dueFrame);
        av_frame_unref(s->dueFrame);
        s->presentedPTS = duePTS;
    }
    return false;
}

unsigned int video_get_texture(VideoSession* s)
{
    if (!s || !s->frameReady || s->texHandle == 0)
        return 0;
    return static_cast<unsigned int>(s->texHandle);
}

bool video_get_layout(VideoSession* s,
                      float* qx0, float* qy0, float* qx1, float* qy1,
                      int* rx, int* ry, int* rw, int* rh)
{
    if (!s)
        return false;
    if (qx0) *qx0 = s->quadX0;
    if (qy0) *qy0 = s->quadY0;
    if (qx1) *qx1 = s->quadX1;
    if (qy1) *qy1 = s->quadY1;
    if (rx)  *rx  = s->rectX;
    if (ry)  *ry  = s->rectY;
    if (rw)  *rw  = s->rectW;
    if (rh)  *rh  = s->rectH;
    return true;
}

void video_render(VideoSession* s)
{
    if (!s || !s->frameReady || s->texHandle == 0) {
        return;
    }

    // Set render states explicitly each call (mirrors mechicon.cpp / gametacmap.cpp pattern).
    gos_SetRenderState( gos_State_AlphaMode,  gos_Alpha_OneZero );
    gos_SetRenderState( gos_State_Specular,   FALSE );
    gos_SetRenderState( gos_State_AlphaTest,  FALSE );
    gos_SetRenderState( gos_State_Filter,     gos_FilterBiLinear );
    gos_SetRenderState( gos_State_ZWrite,     0 );
    gos_SetRenderState( gos_State_ZCompare,   0 );
    gos_SetRenderState( gos_State_Clipping,   1 );

    float qx0 = s->quadX0, qy0 = s->quadY0, qx1 = s->quadX1, qy1 = s->quadY1;
    const bool fullscreen = s->rectX == 0 && s->rectY == 0 &&
        s->rectW == Environment.screenWidth && s->rectH == Environment.screenHeight &&
        s->rectW > 0 && s->rectH > 0 && Environment.drawableWidth > 0 &&
        Environment.drawableHeight > 0;
    const int previousCanvasMode = gos_GetHudCanvasExemptMode();
    const bool previousScaleExempt = gos_GetHudScaleExempt();
    if (fullscreen) {
        // Fit the drawable in the logical coordinates of the full-surface HUD projection.
        const double pixelAspect = (static_cast<double>(Environment.drawableWidth) * s->rectH)
            / (static_cast<double>(Environment.drawableHeight) * s->rectW);
        computeLetterboxQuad(s->srcW, s->srcH, s->sar, 0, 0, s->rectW, s->rectH,
                             qx0, qy0, qx1, qy1, pixelAspect);
        gos_SetHudCanvasExemptMode(gos_HudQuadFullDrawable);
        gos_SetHudScaleExempt(true);
    }

    // Letterbox/pillarbox fill — draw a black background rect if the
    // video quad does not fully cover MC2Rect.
    const bool needsLetterbox = (qx0 > static_cast<float>(s->rectX))
                             || (qy0 > static_cast<float>(s->rectY))
                             || (qx1 < static_cast<float>((s->rectX + s->rectW)))
                             || (qy1 < static_cast<float>((s->rectY + s->rectH)));
    if (needsLetterbox) {
        gos_SetRenderState( gos_State_Texture, 0 );   // untextured
        gos_VERTEX bg[4];
        auto fillBg = [](gos_VERTEX& v, float x, float y) {
            v.x = x; v.y = y; v.z = 0.0f; v.rhw = 1.0f;
            v.argb = 0xFF000000;   // opaque black
            v.frgb = 0;
            v.u = 0.0f; v.v = 0.0f;
        };
        fillBg(bg[0], static_cast<float>(s->rectX),                      static_cast<float>(s->rectY));
        fillBg(bg[1], static_cast<float>((s->rectX + s->rectW)),         static_cast<float>(s->rectY));
        fillBg(bg[2], static_cast<float>((s->rectX + s->rectW)),         static_cast<float>((s->rectY + s->rectH)));
        fillBg(bg[3], static_cast<float>(s->rectX),                      static_cast<float>((s->rectY + s->rectH)));
        gos_DrawQuads(bg, 4);
    }

    // Textured video quad — full-bright, no modulation.
    gos_SetRenderState( gos_State_Texture, s->texHandle );
    gos_VERTEX vq[4];
    auto fillQ = [](gos_VERTEX& v, float x, float y, float u, float vv) {
        v.x = x; v.y = y; v.z = 0.0f; v.rhw = 1.0f;
        v.argb = 0xFFFFFFFF;
        v.frgb = 0;
        v.u = u; v.v = vv;
    };
    fillQ(vq[0], qx0, qy0, 0.0f, 0.0f);
    fillQ(vq[1], qx1, qy0, 1.0f, 0.0f);
    fillQ(vq[2], qx1, qy1, 1.0f, 1.0f);
    fillQ(vq[3], qx0, qy1, 0.0f, 1.0f);
    gos_DrawQuads(vq, 4);
    if (fullscreen) {
        gos_SetHudCanvasExemptMode(previousCanvasMode);
        gos_SetHudScaleExempt(previousScaleExempt);
    }
    if (!s->loggedPresented) {
        graphics::window_checkpoint("video_during");
        VIDEO_LOG("first_frame_presented path={}", mc2::fmt::safe(s->fmt->url));
        s->loggedPresented = true;
    }
}
void video_pause(VideoSession* s, bool paused)
{
    if (!s || s->paused == paused) return;
    s->paused = paused;
    if (paused) {
        s->pausedAt = nowSeconds();
        if (s->audioStreamStarted) reinterpret_cast<SoundSystem*>(soundSystem)->pauseVideoPCMStream(true);
    } else {
        if (s->audioStreamStarted) reinterpret_cast<SoundSystem*>(soundSystem)->pauseVideoPCMStream(false);
        if (s->audioTailWall >= 0.0) s->audioTailWall += nowSeconds() - s->pausedAt;
        // Resume: shift clock origin forward by pause duration so the
        // wall-clock fallback path doesn't think we lost time during pause.
        double delta = nowSeconds() - s->pausedAt;
        s->clockStart += delta;
        // Spec: up to one video frame of catch-up permitted — which falls
        // out naturally from the pending-frame hold in video_update.
    }
}

void video_stop(VideoSession* s)
{
    if (!s) return;
    s->eof = true;
    // End the audio stream if this session holds it. Texture is retained
    // until video_close (destructor) so a render() after stop still
    // shows the last frame harmlessly.
    releaseVideoAudio(s);
    VIDEO_LOG("stop path={}", mc2::fmt::safe(s->fmt->url));
}

void video_restart(VideoSession* s)
{
    if (!s) return;
    VIDEO_LOG("restart path={}", mc2::fmt::safe(s->fmt->url));
    if (s->fmt) {
        av_seek_frame(s->fmt, -1, 0, AVSEEK_FLAG_BACKWARD);
    }
    if (s->vCodec) avcodec_flush_buffers(s->vCodec);
    rewindAudio(s);
    s->decodedPTS = -1.0;
    s->frameDuration = 0.0;
    s->nextSyncTrace = 0.0;
    s->eof = false;
    s->paused = false;
    s->frameReady = false;
    s->pendingFrameValid = false;
    s->presentedPTS = -1.0;
    s->audioStallLogged = false;
    s->loggedDegenerateRect = false;
    s->loggedVideoDecodeError = false;
    s->clockStart = nowSeconds();
    // A fresh stream resets the consumed-frame counter the audio clock reads.
    releaseVideoAudio(s);
    if (s->aCodec && acquireVideoAudio(s, true)) {
        std::fprintf(stderr, "[AUDIO_START] ticks=%llu path=%s channel=video-pcm caller=video_restart\n", static_cast<unsigned long long>(mc2::platform::TicksMilliseconds()), s->aFmt->url);
    }
}

void video_setRect(VideoSession* s, int x0, int y0, int w, int h)
{
    if (!s) return;
    if (w <= 0 || h <= 0) {
        if (!s->loggedDegenerateRect) {
            VIDEO_LOG("setRect: degenerate rect ignored (w={:d} h={:d})", mc2::fmt::as_i32(w), mc2::fmt::as_i32(h));
            s->loggedDegenerateRect = true;
        }
        return;
    }
    s->rectX = x0;
    s->rectY = y0;
    s->rectW = w;
    s->rectH = h;
    computeLetterboxQuad(s->srcW, s->srcH, s->sar,
                         s->rectX, s->rectY, s->rectW, s->rectH,
                         s->quadX0, s->quadY0, s->quadX1, s->quadY1);
}
