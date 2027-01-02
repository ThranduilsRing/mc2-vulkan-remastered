#pragma once
//===========================================================================//
// File:	 gameos/textures.hpp
//
// Texture manager API
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
#include "prelude.hpp"
#include "debug.hpp"
#include "types.hpp"
#include "video.hpp"
#include "sound.hpp"
#include "localization.hpp"
#include "font.hpp"
#include "memory.hpp"
#include "input.hpp"
#include "time.hpp"
#include "registry.hpp"
#include "net_status.hpp"
#include "utility.hpp"
#include "render.hpp"

#pragma pack(push,4)

//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
// *************************    Texture Manager API	  ************************* //
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
//
//
// Used when loading a texture - the source file will be loaded into a surface with this type (exact format may vary on each card)
//
enum gos_TextureFormat
{
	gos_Texture_Detect=-1,		// Looks at the texture alpha channel and makes it a solid, keyed or alpha
	gos_Texture_Solid=0,		// 565 or 555 (no transparency or translucency)
	gos_Texture_Keyed=1,		// 1555 (only a single bit of alpha)
	gos_Texture_Alpha=2,		// 4444 or failing that 8888 (maximum alpha with at least 12 bits of RGB - ie: not 8332)
	gos_Texture_Bump=3,			// dUdV bump map (create from monochrome image)
	gos_Texture_Normal=4,		// texture map of normals (create from monochrome image)
};

//
// Texture hints - These help improve the performance of the texture manager. The more hints you
// use the better the application will run. Leaving the hints as 0 (default) may result in poor
// performance.
//
// Each texture has specific hints - if you want the same texture image to have two different
// hints you must load it twice into memory.
//
enum gos_TextureHints
{
	gosHint_DisableMipmap=1,		// Do not mipmap this texture (HUD textures, fonts, animating textures maybe? etc...)
	gosHint_AGPMemory=2,			// Store in AGP memory if possible (allows processor and video card fast access, not as fast rendering as VideoMemory though)
	gosHint_VideoMemory=4,			// Store in "Local" memory on the video card, this is the fastest for the card to texture, but very slow for the processor to page or animate
	gosHint_ReloadFromDisk=8,		// GameOS will not store a DWORD copy of the texture, it will reload it from disk on mode changes. (You cannot lock these textures)
	gosHint_PageLast=16,			// Frequently used textures should have this set. These textures will be paged ONLY if there are no other HighPriority texture that could be paged
	gosHint_PageFirst=32,			// Rarely used textures should have this set. These will be the first textures paged if paging needs to occur.
	gosHint_DontShrink=64,			// GOS may shrink textures on a low memory card - this flag will prevent it. (ie: for fonts or HUD textures)
	gosHint_Try32bpp=128,			// Use 8888 format on this texture if available
	gosHint_MipmapFilter0=256,
	gosHint_MipmapFilter1=512,		// These bits can specify 8 different types of Mipmap filtering (0=Box filter - fast/accurate, 1=Point sample - very fast/ok
	gosHint_ROMFile=1024,			// For resource or ROM files (where GetFile was hooked) - doesn't free memory when used
	gosHint_UserMipMaps=2048,		// The user must load or write all mipmap levels (filter ignored) - invalid when used with gos_NewTextureFromMemory
	gosHint_PinkColorKey=4096,		// When the texture is loaded, any pink colored pixels (0xff00ff) will be set to ALPHA=0, all other colors to ALPHA=0xff
	gosHint_ForceAlpha=8192,		// When gos_Texture_Detect is specified as a format, an alpha texture (KEYED or ALPHA) will be returned. If a solid texture is loaded, the blue channel will be used as the alpha
	gosHint_Compress0=16384,		// Bit 0 of compression
	gosHint_Compress1=32768,		// Bit 1 of compression.  00=no compress, 01=some compress 10=very compressed
};

//
// Used when locking and unlocking a texture
//
struct TEXTUREPTR
{
	DWORD*				pTexture;
	DWORD				Width;				// In pixels
	DWORD				Height;				// In pixels
	DWORD				Pitch;				// In DWORDS (so can be added to pTexture to move down a line)
	gos_TextureFormat	Type;				// Internal format of texture (Solid, Keyed or Alpha) - Useful when you have used DETECT	
};

using gos_RebuildFunction = void (__stdcall *)( DWORD, void *);

//
// Load a texture, returns a texture handle that can be passed as a renderstate
//
// Detect		- will look at the file's alpha channel, if no alpha found, 'Solid', within 10% varience of 0 and 255 'keyed', varied alpha means 'alpha'
// Solid		- will load into a 555 or 565 texture (no transparentcy or translucency)
// Keyed		- will load into the smallest alpha surface ie: 1555
// Alpha		- will load into the largest alpha + at least 15 bit RGB surface ie: 4444 or 8888
//
// The file can only be a 24 or 32 bit compressed or uncompressed .TGA file currently
//
// Hints should be set to any combination of gos_TextureHints or 0 is a good default.
//
//
DWORD __stdcall gos_NewTextureFromFile( gos_TextureFormat Format, mc2::czstring FileName, DWORD Hints=0, gos_RebuildFunction pFunc=nullptr, void *pInstance=nullptr );

//
// Loads a texture from a memory image, returns a texture handle
//
// Detect		- will look at the file alpha channel, if no alpha found, 'Solid', within 10% varience of 0 and 255 'keyed', varied alpha means 'alpha'
// Solid		- will load into a 555 or 565 texture (no transparentcy or translucency)
// Keyed		- will load into the smallest alpha surface ie: 1555
// Alpha		- will load into the largest alpha + at least 15 bit RGB surface ie: 4444 or 8888
//
// The filename is used to decode the image (if .TGA or .JPG) and for friendlier debugging
//
// GameOS does not require the texture memory after this call - it can be reused or freed by the application
//
// Hints should be set to any combination of gos_TextureHints or 0 is a good default.
//
DWORD __stdcall gos_NewTextureFromMemory( gos_TextureFormat Format, mc2::czstring FileName, BYTE* pBitmap, DWORD Size, DWORD Hints=0, gos_RebuildFunction pFunc=nullptr, void *pInstance=nullptr );

//
// TEXMGR-COMPRESSED-UPLOAD-1: create a single-level block-compressed (BC7) 2D
// texture from a pre-loaded compressed block stream and return a texture handle.
// glInternalFormat is a GL compressed internal format (e.g.
// GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM). Uploaded via glCompressedTexImage2D,
// MipCount levels: BlockData holds the whole chain, level 0 first, tightly packed. Returns INVALID_TEXTURE_ID on
// failure so callers can fall back to the uncompressed path.
//
DWORD __stdcall gos_NewCompressedTexture2D( uint32_t vkFormat, int Width, int Height, std::span<const uint8_t> BlockData, mc2::czstring Name, gos_TextureFormat Format = gos_Texture_Solid, uint32_t MipCount = 1 );

#define RECT_TEX(width,height) (((height)<<16)|(width))

//
//
// Creates and empty texture, returns a texture handle
//
// Only square textures can be created, so only a width is specified.
//
// Only textures with sizes already allocated in heaps can be created (ie: 512, 256, 128, 64, 32 or 16*16)
//
// Detect       - Not a valid option
// Solid		- will load into a 555 or 565 texture (no transparentcy or translucency)
// Keyed		- will load into the smallest alpha surface ie: 1555
// Alpha		- will load into the largest alpha + at least 15 bit RGB surface ie: 4444 or 8888
//
// The name passed is only used for better debugging - it can be NULL.
//
// Hints should be set to any combination of gos_TextureHints or 0 is a good default.
//
// For square textures, place the width in HeightWidth
// For Rectangular textures, use RECT_TEX(width,height) to pack the width and height values
//
DWORD __stdcall gos_NewEmptyTexture( gos_TextureFormat Format, mc2::czstring Name, DWORD HeightWidth, DWORD Hints=0, gos_RebuildFunction pFunc=nullptr, void *pInstance=nullptr );

//
// Destroy a texture handle (unload from memory)
//
void __stdcall gos_DestroyTexture( DWORD Handle );

//
// Locks a texture so you can modify it
//
// MipmapSize should be set to 0 - the TextureInfo will then be correct for the largest texture.
// If MipMapSize specifies a texture width that is valid, a pointer to that mipmap will be returned (ie: MipMapSize=128)
// If the ReadOnly flag is set the texture is not pixel format converted and reuploaded to video memory once unlocked
//
// Note that GameOS returns a pointer to an 8888 version of every texture. When you unlock it, it will be format converted and reuploaded in the current pixel format (555/4444 etc...)
//
void __stdcall gos_LockTexture( DWORD Handle, DWORD MipMapSize, bool ReadOnly, TEXTUREPTR* TextureInfo );

//
// Unlocks and updates a texture (may have to build and upload mipmaps)
//
void __stdcall gos_UnLockTexture( DWORD Handle );

//
// Returns the underlying GL texture id for a gosTexture handle, or 0 if
// the handle is invalid. Used to bind atlases via raw GL calls rather than
// the gos texture-state machine.
//





















#pragma pack(pop)
