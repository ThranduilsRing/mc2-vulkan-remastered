//===========================================================================//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include"afont.h"
#include"mclib.h"
#include "mc2str.h"
#include "text_wrap.h"
#include "platform_mbstring.h"
#include "Gates/gate.h"

namespace {

struct TextExtent
{
	DWORD width = 0;
	DWORD height = 0;
};

// Measure using the attributes already selected by the caller.
TextExtent measureText( mc2::czstring text )
{
	TextExtent extent;
	gos_TextStringLength( &extent.width, &extent.height, text );
	return extent;
}

} // namespace

aFont::aFont()
{
	gosFont = 0;
	resID = 0;
	size = 1;
}

// MC2_HUD_READABILITY_V1 (default OFF): data-first HUD readability.
// The in-mission HUD resolves its fonts through string-table resource IDs
// (aFont::init(long) -> loadFont -> cLoadString -> "<basename>.d3f[,size]"),
// so text size is baked into the D3F atlas that gets loaded — text code
// always renders at scale 1.0 (gos_TextSetAttributes Size is ignored by the
// renderer). This shim substitutes the next-size-up retail D3F atlas for the
// worst-offender HUD fonts at the single resolve choke point. Gate OFF =>
// zero behavior change (helper not consulted). No layout or hit-test change:
// only the glyph atlas swaps.
static bool mc2HudReadabilityV1()
{
	static int cached = -1;
	if (cached < 0)
	{
		cached = mc2::gate::get<"MC2_HUD_READABILITY_V1">();
	}
	return cached == 1;
}

// Returns the replacement font file for a HUD font resource ID, or NULL to
// keep the stock string. IDs from resource.h; stock string values from the
// shipped string table (res/res_conv/strings.res.cpp). Only retail
// atlases that exist in assets/graphics are targeted (agencyfb 11/14/17/20,
// arialnarrow 6/8/9). Chat (IDS_CHAT_FONT = ArialNarrow9) has no larger
// same-family atlas — left alone, deferred to the ImGui port slices.
static const char* mc2HudReadabilityFontOverride(long resourceID)
{
	switch (resourceID)
	{
	case 40024: return "arialnarrow9.d3f"; // IDS_HELP_FONT_1024      (ArialNarrow8)
	case 40025: return "arialnarrow9.d3f"; // IDS_OBJECTIVE_FONT_1024 (ArialNarrow8)
	case 40026: return "agencyfb17.d3f";   // IDS_INFONAME_FONT_1024  (AgencyFB14)
	case 40044: return "agencyfb17.d3f";   // IDS_COMPONENTS1024      (AgencyFB14)
	case 40035: return "agencyfb14.d3f";   // IDS_VEHICLEFONT1024     (AgencyFB11)
	case 40031: return "agencyfb14.d3f";   // IDS_PAUSEBUTTON800      (AgencyFB11)
	case 40017: return "agencyfb17.d3f";   // IDS_PAUSEDFONT_800      (AgencyFB14)
	case 43227: return "arialnarrow9.d3f"; // IDS_HOT_KEY_FONT        (ArialNarrow8)
	case 43232: return "agencyfb14.d3f";   // IDS_HOT_KEY_HEADER_FONT (AgencyFB11)
	default:    return 0;
	}
}

long aFont::init( long resourceID )
{
	destroy();
	gosFont = 0;
	gosFont = loadFont( resourceID, size );
	resID = resourceID;

	if ( gosFont )
		return 0;

	return FONT_NOT_LOADED;
}


aFont::~aFont()
{
	destroy();
}



unsigned long aFont::height( ) const
{
	gos_TextSetAttributes(gosFont, 0, size, false, true, false, false);
	return measureText( "ABCDE" ).height;
}

unsigned long aFont::width( const char* st ) const
{
	gos_TextSetAttributes(gosFont, 0, size, false, true, false, false);
	return measureText( st ).width;
}

void aFont::getSize( DWORD& textWidth, DWORD& textHeight, const char* text )
{
	gos_TextSetAttributes(gosFont, 0, size, false, true, false, false);
	const TextExtent extent = measureText( text );
	textWidth = extent.width;
	textHeight = extent.height;
}

unsigned long aFont::height( const char* st, int areaWidth ) const
{
	gos_TextSetAttributes(gosFont, 0, size, false, true, false, false);
	const auto widthOf = []( std::string_view piece ) {
		return measureText( std::string( piece ).c_str() ).width;
	};
	gos_TextSetRegion( 0, 0, areaWidth, Environment.screenHeight );
	const auto step = [st](std::size_t at) {
        const auto* byte = reinterpret_cast<const unsigned char*>(st) + at;
        return at + static_cast<std::size_t>(_mbsinc(byte) - byte);
    };
    const auto lead = [](unsigned char byte) { return isleadbyte(byte) != 0; };
    const auto lines = mc2::gui::wrappedLineCount(mc2::str::from_c(st), areaWidth, widthOf, step, lead);
    return lines * measureText("A").height;
}

void aFont::destroy()
{
	if ( gosFont )
		gos_DeleteFont( gosFont );

	gosFont = 0;
	resID = 0;
}

void aFont::render( const char* text, int xPos, int yPos,
	int areaWidth, int areaHeight,
	DWORD foreground, bool boldText, int alignment )
{
	gos_TextSetAttributes( gosFont, foreground, size, true, true, boldText, false, alignment );
	if ( areaWidth < 1 )
	{
		if ( alignment == 1 ) // right: xPos is the right edge
		{
			const auto textWidth = measureText( text ).width;
			xPos -= textWidth;
			areaWidth = textWidth + 1;
		}
		else
			areaWidth = Environment.screenWidth;
	}

	if ( areaHeight < 1 )
	{
		if ( alignment == 3 ) // bottom: yPos is the bottom edge
		{
			const auto textHeight = measureText( text ).height;
			yPos -= textHeight;
			areaHeight = textHeight + 1;
		}
		else
			areaHeight = Environment.screenHeight;
	}

	gos_TextSetRegion( xPos, yPos, xPos + areaWidth, yPos + areaHeight );
	
	gos_TextSetPosition( xPos, yPos );
	gos_TextDraw( text );	

}

HGOSFONT3D aFont::loadFont( long resourceID, long& size )
{
	size = 1;
	char buffer[256];
	cLoadString( resourceID, buffer, 255 );

	char* pStr = strstr( buffer, "," );
	if ( pStr )
	{
		size = -atoi( pStr + 1 );
		*pStr = '\0';
	}

	// MC2_HUD_READABILITY_V1: swap in the larger retail atlas for HUD fonts.
	if ( mc2HudReadabilityV1() )
	{
		const char* repl = mc2HudReadabilityFontOverride( resourceID );
		if ( repl )
			strcpy( buffer, repl );
	}

	// The font cache is keyed by this text, so its spelling is fixed: lower case throughout.
	const std::string path = mc2::str::ascii_lower( std::string( "assets" PATH_SEPARATOR "graphics" PATH_SEPARATOR ) + buffer );
	return gos_LoadFont( path.c_str() );
}

aFont::aFont( const aFont& src )
{
	copyData(src);
}

aFont& aFont::operator=( const aFont& src )
{
	copyData(src);
	return *this;
}

void aFont::copyData( const aFont& src )
{
	if ( &src != this )
	{
		if (src.resID )
		{
			init( src.resID );
		}

		size = src.size;
	}
}
