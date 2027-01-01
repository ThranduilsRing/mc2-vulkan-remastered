#ifndef GAMEOS_GRAPHICS_INTERNAL_H
#define GAMEOS_GRAPHICS_INTERNAL_H

// GAMEOS-GRAPHICS-SPLIT-1: shared internals for the gameos_graphics_*.cpp
// extraction TUs. Rules (see docs/splits/gameos-graphics-split-1-plan.md on
// nifty): class definitions moved here must be VERBATIM (every field — the
// classes were TU-internal, so any drift is an ODR bug); gosRenderer and gVAO
// stay in the main TU, extraction TUs reach the renderer only through the
// shim functions declared at the bottom (defined in gameos_graphics.cpp).

#include "gameos.hpp"
#include "gos_font.h"
#include "../../RenderCore/HudSegmentLayout.h"
#include "texture_decode.h"   // mc2tex::decodeBc7 for the pre-compressed RGBA8 mirror
#include "utils/texture_format.h"
#include "utils/Image.h"
#include "utils/mc2log.h"

#include <cstring>

#include <cstdint>
#include <span>
#include <string>
#include <memory>   // VK-HUD-MIRRORCOPY-1: shared_ptr rgba mirror
#include <vector>

class gosRenderer;

struct gosTextureInfo {
    gos_TextureFormat format_;
    int width_;
    int height_;
};

// One decoded or generated image owned by the renderer's texture table.
// Texel changes bump texelGeneration (a process-wide stamp) and the per-texture content serial.
class gosTexture {
    public:
        static inline uint64_t texelGeneration = 0; // render owner only

        // From a file name and/or a compressed byte blob; decoded later by prepareSource().
        gosTexture(gos_TextureFormat fmt, const char* fname, DWORD hints,
                   BYTE* pdata, DWORD size, bool from_memory)
            : format_(fmt), filename_(copyName(fname)), hints_(hints), is_from_memory_(from_memory)
        {
            if (size != 0) {
                pcompdata_ = new BYTE[size];
                std::memcpy(pcompdata_, pdata, size);
                size_ = size;
            }
        }

        // A blank texture of a given size; its texels arrive through Lock / Unlock or a mirror.
        gosTexture(gos_TextureFormat fmt, DWORD hints,
                   DWORD w, DWORD h, const char* texname)
            : format_(fmt), texname_(copyName(texname)), hints_(hints), is_from_memory_(true)
        {
            tex_.w = w;
            tex_.h = h;
        }

        // Pre-compressed BC7 source: retain its CPU descriptor and immutable
        // level-0 blocks for the native consumer (vkFormat 145 / 146).
        gosTexture(const CpuTextureDesc& prebuilt, gos_TextureFormat fmt, const char* name, uint32_t blockVkFormat,
                   std::shared_ptr<const std::vector<uint8_t>> blocks, uint32_t mipCount = 1)
            : tex_(prebuilt), format_(fmt), texname_(copyName(name)), is_from_memory_(true), content_serial_(1),
              blocks_(std::move(blocks)), block_vk_format_(blockVkFormat), mip_count_(mipCount ? mipCount : 1)
        {
            // A cooked chain exists to be sampled: it asks for mip filtering whatever the legacy caller's hint said.
            hints_ = mip_count_ > 1 ? gosHint_MipmapFilter0 : 0;
            ++texelGeneration;
        }

        gosTexture(const gosTexture&) = delete;
        gosTexture& operator=(const gosTexture&) = delete;

        bool prepareSource();

        ~gosTexture() {
            ++texelGeneration;
            gosASSERT(!lockActive_);
            delete[] pcompdata_;
            delete[] filename_;
            delete[] texname_;
            delete[] plocked_area_;
        }

        uint32_t getContentSerial() const { return content_serial_; }
        const char* sourceName() const {
            if (filename_) return filename_;
            return texname_ ? texname_ : "<unnamed>";
        }
        bool wantsMipmaps() const { return mc2tex::wantsMipmaps(hints_); }
        void markContentMutated() { ++content_serial_; }
        // VK-HUD-MIRRORCOPY-1: the mirror is held as a shared immutable vector so
        // VkHudDraw can reference it by refcount bump instead of deep-copying the
        // full atlas per textured HUD draw. INVARIANT: the pointee is NEVER
        // mutated after publication: a new mirror is always a fresh vector swapped
        // in, so queued draws holding an older serial's bytes stay valid across
        // mid-frame re-bakes and texture destruction.
        std::shared_ptr<const std::vector<uint8_t>> getRgbaMirror() const { return rgba_mirror_; }
        bool hasRgbaMirror() const {
            return rgba_mirror_ && !rgba_mirror_->empty() && mirror_w_ == tex_.w && mirror_h_ == tex_.h;
        }

        // Publishes a copy of `pixels` (RGBA8 or RGB8, w*h of them) as the mirror; anything else clears it.
        void setRgbaMirror(int w, int h, TexFormat format, const void* pixels) {
            ++texelGeneration;
            const bool usable = w > 0 && h > 0 && pixels != nullptr && (format == TF_RGBA8 || format == TF_RGB8);
            if (!usable) {
                dropMirror();
                return;
            }
            const size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);
            auto fresh = std::make_shared<std::vector<uint8_t>>(count * 4u);
            uint8_t* out = fresh->data();
            if (format == TF_RGBA8) {
                std::memcpy(out, pixels, count * 4u);
            } else {
                const uint8_t* in = static_cast<const uint8_t*>(pixels);
                for (size_t n = 0; n < count; ++n, in += 3, out += 4) {
                    out[0] = in[0];
                    out[1] = in[1];
                    out[2] = in[2];
                    out[3] = 0xffu;
                }
            }
            mirror_w_ = w;
            mirror_h_ = h;
            rgba_mirror_ = std::move(fresh);
        }

        // Publishes already-RGBA8 texels as the mirror without a copy (the decoded upload source).
        void adoptRgbaMirror(int w, int h, std::vector<uint8_t>&& rgba) {
            ++texelGeneration;
            const bool sized = w > 0 && h > 0 && rgba.size() == static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
            if (!sized) {
                dropMirror();
                return;
            }
            mirror_w_ = w;
            mirror_h_ = h;
            rgba_mirror_ = std::make_shared<const std::vector<uint8_t>>(std::move(rgba));
        }

        // The level-0 BC7 blocks of a pre-compressed texture (null for every other flavour) and their VK_FORMAT (145 / 146).
        std::shared_ptr<const std::vector<uint8_t>> getBlocks() const { return blocks_; }
        uint32_t getBlockVkFormat() const { return block_vk_format_; }
        uint32_t getMipCount() const { return mip_count_; }

        // Gives a pre-compressed texture an RGBA8 mirror for the consumers that only take RGBA8 (the Vulkan HUD / VFX tail):
        // its blocks decoded on the CPU, once per content. Every other flavour sets its mirror at upload, so false means the
        // texture has no CPU texels at all.
        bool ensureRgbaMirror() {
            if (hasRgbaMirror())
                return true;
            const bool decodable = blocks_ && tex_.w > 0 && tex_.h > 0 && mirror_decode_serial_ != content_serial_;
            if (!decodable)
                return false;
            mirror_decode_serial_ = content_serial_;   // a failed decode is not retried per frame
            std::vector<uint8_t> rgba = mc2tex::decodeBc7(*blocks_, static_cast<uint32_t>(tex_.w), static_cast<uint32_t>(tex_.h));
            if (rgba.empty()) {
                MC2_LOG(Core, Warn, "[TEXTURE_DECODE v1] {}: BC7 blocks do not decode at {:d}x{:d}; drawn untextured",
                        texname_ ? texname_ : "NO NAME", tex_.w, tex_.h);
                return false;
            }
            adoptRgbaMirror(tex_.w, tex_.h, std::move(rgba));
            return true;
        }

        // Hands out a BGRA copy of the texels (zeroes when there are none); the pitch is in pixels.
        BYTE* Lock(int /*mip level*/, bool is_read_only, int* pitch) {
            gosASSERT(!lockActive_);
            gosASSERT(pitch);
            gosASSERT(!plocked_area_);
            lockActive_ = true;
            *pitch = tex_.w;
            lock_type_read_only_ = is_read_only;
            const uint32_t bytes = tex_.w * tex_.h * getTexFormatPixelSize(TF_RGBA8);
            plocked_area_ = new BYTE[bytes];
            const std::span<const uint8_t> texels = ensureRgbaMirror() ? std::span<const uint8_t>(*rgba_mirror_)
                                                                        : std::span<const uint8_t>{};
            mc2tex::writeBgraLockPixels({plocked_area_, bytes}, texels);
            return plocked_area_;
        }

        // Ends a Lock. A writable lock turns the edited BGRA back into RGBA and makes it the texture's content.
        void Unlock() {
            gosASSERT(lockActive_);
            if (!lock_type_read_only_) {
                uint32_t* pixels = reinterpret_cast<uint32_t*>(plocked_area_);
                const size_t count = static_cast<size_t>(tex_.w) * static_cast<size_t>(tex_.h);
                for (size_t i = 0; i < count; ++i) {
                    const uint32_t v = pixels[i];
                    // exchange the byte lanes 0 and 2, keep 1 and 3
                    pixels[i] = (v & 0xff00ff00u) | ((v & 0x000000ffu) << 16) | ((v >> 16) & 0x000000ffu);
                }
                blocks_.reset();
                block_vk_format_ = 0;
                mip_count_ = 1;
                setRgbaMirror(tex_.w, tex_.h, TF_RGBA8, plocked_area_);
                markContentMutated();
            }
            delete[] plocked_area_;
            plocked_area_ = nullptr;
            lockActive_ = false;
        }
        void getTextureInfo(gosTextureInfo* destination) const
        {
            gosASSERT(destination != nullptr);
            *destination = gosTextureInfo{format_, tex_.w, tex_.h};
        }

    private:
        static char* copyName(const char* s) {
            if (!s) return nullptr;
            const size_t n = std::strlen(s) + 1;
            return static_cast<char*>(std::memcpy(new char[n], s, n));
        }
        void dropMirror() {
            rgba_mirror_.reset();
            mirror_w_ = 0;
            mirror_h_ = 0;
        }

        CpuTextureDesc tex_;
        gos_TextureFormat format_;
        char* filename_ = nullptr;
        char* texname_ = nullptr;
        DWORD hints_ = 0;
        bool is_from_memory_;   // not loaded from file
        BYTE* pcompdata_ = nullptr;
        DWORD size_ = 0;

        BYTE* plocked_area_ = nullptr;
        bool lockActive_ = false;
        bool lock_type_read_only_ = false;

        uint32_t content_serial_ = 0;
        std::shared_ptr<const std::vector<uint8_t>> rgba_mirror_;   // VK-HUD-MIRRORCOPY-1: immutable-after-publication
        int mirror_w_ = 0;
        int mirror_h_ = 0;
        std::shared_ptr<const std::vector<uint8_t>> blocks_;   // pre-compressed level 0, immutable
        uint32_t block_vk_format_ = 0;
        uint32_t mip_count_ = 1;   // levels held in blocks_, level 0 first
        uint32_t mirror_decode_serial_ = 0xffffffffu;   // content serial of the last blocks -> RGBA8 decode attempt
};

// A loaded bitmap font: glyph metrics plus the id of the texture page that holds the glyphs.
class gosFont {
    public:
        // The font starts with one reference; null when the name is empty or its files do not load.
        static gosFont* load(const char* requestedName);
        // Font-wide metrics in pixels.
        int getMaxCharWidth() const { return static_cast<int>(gi_.max_advance_); }
        int getMaxCharHeight() const { return static_cast<int>(gi_.font_line_skip_); }
        int getFontAscent() const { return static_cast<int>(gi_.font_ascent_); }
        // A character the font lacks advances by the maximum width and has the metrics of slot 0.
        int getCharAdvance(int codepoint) const;
        const gosGlyphMetrics& getGlyphMetrics(int codepoint) const;
        const gosGlyphInfo& getGlyphInfo() const { return gi_; }
        DWORD getTextureId() const { return tex_id_; }
        const char* getName() const { return font_name_.c_str(); }
        const char* getId() const { return font_id_.c_str(); }

        // A font starts with one reference; destroy() frees it once the count reaches zero.
        uint32_t addRef()
        {
            return ++ref_count_;
        }
        uint32_t decRef() {
            gosASSERT(ref_count_ > 0);
            return --ref_count_;
        }

    private:
        friend class gosRenderer;

        static uint32_t destroy(gosFont* font);
        gosFont() = default;
        ~gosFont();

        std::string font_name_;
        std::string font_id_;
        gosGlyphInfo gi_;
        DWORD tex_id_ = 0;
        uint32_t ref_count_ = 1;
};

extern float s_hud_scale;
extern bool  s_hud_scale_active;
extern bool  s_hud_scale_exempt;
extern bool  s_hud_world_fx;
extern int   s_hud_canvas_exempt_mode;
extern mc2::HudSegmentSpec s_hud_segment_spec;
extern int s_hud_text_group;
extern float g_hudPostOffsetFx, g_hudPostOffsetFy;
extern bool  s_uiCanvasAssert;
extern bool  s_uiCanvasLatch;
extern bool  s_hudCanvasActive;

// Logical canvas size shims (defined in gameos_graphics.cpp; 0 = no renderer).
int gosRendererLogicalWidth();
int gosRendererLogicalHeight();


// ── Renderer shims (defined in gameos_graphics.cpp) ─────────────────────────
// The gosRenderer class definition stays private to the main TU; extraction
// TUs use these instead of member calls.

// .bmp+.glyph fallback: create the font page gosTexture, prepareSource
// (STOPs on failure, matching the old inline behavior) and register it with
// the renderer. Returns the gos texture handle.
DWORD gosRendererAddFontBmpTexture(const char* textureName);
// MERGE-WAVE-1 (VK-HUD-MIRRORCOPY-1 port): fetch a texture by id so the font
// TU can publish the rgba mirror on the freshly-built atlas.
gosTexture* gosRendererGetTexture(DWORD texId);

void gosRendererDeleteTexture(DWORD texId);

#endif // GAMEOS_GRAPHICS_INTERNAL_H
