#pragma once
//===========================================================================//
// File:	 gameos/font.hpp
//
// 3D font API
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

#pragma pack(push,4)
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
// **************************	 3D FONT API	 ****************************** //
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////

//
// Init font - reads a .TGA file and decodes it as a font
//
// Return value is a handle that can be passed to the font routines
//
// Rules for FONT.TGA files:
//
//  Fonts must be drawn on a regular grid, ie: 6*8, 8*8, 8*12, 16*16
//
//  The grid must start at the top left of the .TGA file and go all the
//  way to the edge. The next letters must start directly below the top
//  line of letters.
//
//  The first character must be a single pixel thick box, the same size
//  as the grid - this is how GOS measures grid size.
//
//  The 2nd character must be character ascii code 33 (!) all the other
//  characters must be incrementing ascii characters up to character 127.
//
//  The remainder of any .TGA file is used. See Ariel8.tga for an example
//
//  A proportional font need not be centered in the grid squares. GameOS
//  will calculate the leading blank pixels and width of each character.
//  It is important the characters should be centered vertically properly
//  and if the font will be displayed as a fixed pich font then the letters
//  should be centered. Letters should not use the right or bottom row of
//  the grid as these rows do not render accuratly across all cards. So
//  and 8*8 font would have 7*7 sized letters aligned in the top left.
//
//  The StartLine parameter is the Y position for the top of the font. There
//  maybe multiple fonts in a single texture.
//
//  CharCount is the ASCII value of the last character in the font
//  texture plus one.
//
HGOSFONT3D __stdcall gos_LoadFont( mc2::czstring FontFile, DWORD StartLine = 0, int CharCount = 256, DWORD TextureHandle=0 );

//
// This routine should be called to release storage and textures used by fonts.
//
void __stdcall gos_DeleteFont( HGOSFONT3D Fonthandle );

//
// FontHandle	- This must be a previously loaded font
// Foreground	- Foreground color (Background color should be done by drawing a quad) - Alpha must be FF for solid text
// Size			- If > 0, the desired scale of the font (in multiples of the point size). If < 0, the absolute point size (-8 = 8 Point Font)
// WordWrap		- If true words will be wraped within region, otherwise clipped
// Proportional	- If false words are displayed fixed pitch
// Bold         - If true text is bolded (Displays the text twice, shifted a pixel so is half the speed as normal text) - To display a lot of text use a bold font.
// Italic		- If true text is italiced
// WrapType		- 0=Left aligned, 1=Right aligned, 2=Centered, 3=Centered in region (X and Y)
//
// This API just updates internal variables, it's very fast to change any of these parameters
//
void __stdcall gos_TextSetAttributes( HGOSFONT3D FontHandle, DWORD Foreground, float Size, bool WordWrap, bool Proportional, bool Bold, bool Italic, DWORD WrapType=0, bool DisableEmbeddedCodes=0 );

//
// Set the current position of the cursor. (Screen pixels)
//
// This API just updates internal variables, it's very fast to change any of these parameters
//
void __stdcall gos_TextSetPosition( int XPosition, int YPosition );
//
// Set the region that the cursor will be clipped to (in screen pixels)
// The text will be clipped or wrap when the right edge is reached
//
// This API just updates internal variables, it's very fast to change any of these parameters
//
void __stdcall gos_TextSetRegion( int Left, int Top, int Right, int Bottom );

//
// Draws a solid rectangle in the region specified (will be clipped to the TextSetRegion)
//  This can be used to draw the 'background' of any text.
//  Remember! - To set the alpha component of the color to FF if you want a solid background
//
void __stdcall gos_TextDrawBackground( int Left, int Top, int Right, int Bottom, DWORD Color );

//
// Returns pixel height and width of string (Height=Height of charcters * number of /n found)
//  Make sure you have setup the Text attributes before calling this.
//  Text APIs take literal text, including percent signs; format values before calling.
//
void __stdcall gos_TextStringLength( DWORD* Width, DWORD* Height, mc2::czstring Message );

//
// Returns the width of the widest line and the vertical bounds of the text in the current font.
// Top and Bottom are inclusive offsets relative to the y passed to gos_TextSetPosition; callers
// use them to centre labels in fixed frames. Today the bounds are derived from the line spacing.
//
void __stdcall gos_TextVisualBounds( DWORD* Width, int* Top, int* Bottom, mc2::czstring Message );

//
// FONT-IMGUI-SLICE-1: read-only bitmap-font atlas/glyph queries so the ImGui
// HUD panels (pause/info/obj) can draw legacy gos bitmap-font text through
// the ImGui draw list with the exact same glyph quads gosRenderer::drawText
// emits (see code/hud_imgui_font.cpp). No renderer state is mutated except
// gos_FontGetAtlasDesc pinning the atlas texture's sampling params to
// NEAREST/CLAMP — the same params every legacy text draw applies
// (gos_FilterNone + gos_TextureClamp), made explicit here because the
// ImGui path samples the texture without going through applyRenderStates.
//
struct gos_FontAtlasDesc
{
    uint64_t textureId;    // generation-tagged service identity of the font atlas
    int      texWidth;     // atlas dimensions in texels
    int      texHeight;
    int      lineSkip;     // line advance (gosFont::getMaxCharHeight)
    int      ascent;       // font ascent  (gosFont::getFontAscent)
    int      maxAdvance;   // fallback advance for out-of-range chars
};

struct gos_FontGlyphDesc
{
    int      offX;         // pen-relative quad offset  (gm.minx)
    int      offY;         // pen-relative quad offset  (ascent - gm.maxy)
    int      width;        // quad + atlas sample size  (gm.maxx - gm.minx)
    int      height;       //                           (gm.maxy - gm.miny)
    uint32_t u;            // atlas sample origin in texels
    uint32_t v;
    int      advance;      // pen advance after this glyph
};

bool __stdcall gos_FontGetAtlasDesc( HGOSFONT3D FontHandle, gos_FontAtlasDesc* Out );
bool __stdcall gos_FontGetGlyphDesc( HGOSFONT3D FontHandle, int Char, gos_FontGlyphDesc* Out );

//
// Draws string using current attributes and position
//
//  Special Codes -
//
//		\n					Return to left edge of current region, move down a line
//      /color=AARRGGBB		Sets the current color (AARRGGBB are in hex) - AA = FF for solid text
//		/proportional=?		? is 1 or 1
//		/bold=?				? is 1 or 1
//		/italic=?			? is 1 or 1
//		//					/ character (/ not followed by a special code will be displayed as - // is only required to display strings like "//color"
//
void __stdcall gos_TextDraw( mc2::czstring Message );
void gos_TextDrawSingleLine(mc2::czstring text);













#pragma pack(pop)
