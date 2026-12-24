//===========================================================================//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#ifndef AFONT_H
#define AFONT_H

#include<gameos.hpp>

class aFont;



class aFont
{
public:
	aFont();
	~aFont();
	aFont( const aFont& src );
	aFont& operator=( const aFont& src );

	long init( long resourceID );
	void destroy();
	// alignment: 0 left, 1 right, 2 centre, 3 bottom. An area side below 1 takes the text's own size (right, bottom) or the screen's.
	void render( const char* text, int xPos, int yPos,
		int areaWidth, int areaHeight,
		DWORD foreground, bool boldText, int alignment );

	unsigned long height() const;
	unsigned long width( const char* st) const;
	unsigned long height( const char* st, int areaWidth ) const;
	// The size of the unwrapped text in this font.
	void getSize( DWORD& textWidth, DWORD& textHeight, const char* text );
	
	static HGOSFONT3D loadFont( long resourceID, long& size );
	long	getSize() { return size; }

	HGOSFONT3D getTempHandle() { return gosFont; } // don't you dare hang on to this
	int			getFontID() { return resID; }
private:
	HGOSFONT3D		gosFont;
	int				resID;
	long			size;
	void copyData( const aFont& src );
	
};

// Error codes, local to this file...
inline constexpr int FONT_NOT_LOADED = -3;

#endif
