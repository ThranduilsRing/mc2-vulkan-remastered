#ifndef AEDIT_H
#define AEDIT_H
/*************************************************************************************************\
aEdit.h			: Interface for the aEdit component of the GUI library.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#ifndef ASYSTEM_H
#include"asystem.h"
#endif

#include <string_view>

#include <string>

//*************************************************************************************************
//Entry field styles
inline constexpr int ES_EDITALPHA = 0x00020000;  //Entry field alpha only
inline constexpr int ES_EDITNUM = 0x00040000;  //Entry field numeric only
inline constexpr int ES_EDITALPHANUM = 0x00080000;  //Entry field alpha or numeric
inline constexpr int ES_EDITUPPER = 0x00100000;  //Entry field convert to uppercase
inline constexpr int ES_EDITREADONLY = 0x00200000;  //Read only
inline constexpr int ES_EDITNOBLANK = 0x00400000;	//Ignore ' '

namespace mc2::gui
{
	// Counts focused legacy edit fields so the screen keyboard starts on the first and stops after the last.
	inline int editTextInputFocusNext( int focused, bool gained )
	{
		return gained ? focused + 1 : ( focused > 0 ? focused - 1 : 0 );
	}
	inline int& editTextInputFocusCount()
	{
		static int count = 0;
		return count;
	}
	// One edit field's hold on the screen text input: counted while focused and released when it
	// loses focus or is destroyed, so the next page starts without a keyboard.
	class EditTextInputFocus
	{
	public:
		EditTextInputFocus() = default;
		EditTextInputFocus( const EditTextInputFocus& ) = delete;
		EditTextInputFocus& operator=( const EditTextInputFocus& ) = delete;
		~EditTextInputFocus() { set( false ); }
		// True when this field just released the last focused field.
		bool set( bool focused )
		{
			if ( focused == focused_ )
				return false;
			focused_ = focused;
			editTextInputFocusCount() = editTextInputFocusNext( editTextInputFocusCount(), focused );
			return !focused && editTextInputFocusCount() == 0;
		}
	private:
		bool focused_ = false;
	};
}

/**************************************************************************************************
CLASS DESCRIPTION
aEdit:
**************************************************************************************************/
class aEdit: public aObject
{
	public:

		aEdit( long fontID );
		virtual ~aEdit();
		aEdit(); // really need a font for this to work
		aEdit& operator=( const aEdit& );

		virtual void update();
		virtual void render();

		void	renderWithDropShadow();

	
		std::string entry() const;
		void setEntry(std::string_view str, BYTE byHighlight = 0);
		void setEntry(const char* str, BYTE byHighlight = 0) { setEntry(str ? std::string_view(str) : std::string_view(), byHighlight); }
		void limitEntry(int nNewLimit) { nLimit = nNewLimit; }
		void setFocus(bool bHasFocus);
		void setFont( long fontID );
		void setTextColor( long color ){ textColor = color; }
		void setSelectedColor( long color ){ selectedColor = color; }
		bool hasFocus()const { return bFocus; }


		void init( FitIniFile* file, const char* header );
		long getHighlightColor( ) const { return highlightColor; }
		long getColor() const { return textColor; }
		long getCursorColor() const { return cursorColor; }
		long getSelectedColor() const { return selectedColor; }

		void allowWierdChars( bool bAllow ){ bWierdChars = bAllow; }

		aFont* getFontObject() { return &font; }

		void setReadOnly( bool bReadOnly )
		{ 
			if ( bReadOnly )
				dwStyleFlags |= ES_EDITREADONLY; 
			else 
				dwStyleFlags &= ~ES_EDITREADONLY;
		};

		void setNoBlank( bool bNoBlank )
		{
			if ( bNoBlank )
				dwStyleFlags |= ES_EDITNOBLANK; 
			else 
				dwStyleFlags ^= ES_EDITNOBLANK;
		}

		void setNumeric( bool bNoAlpha )
		{
			if ( bNoAlpha )
				dwStyleFlags |= ES_EDITNUM; 
			else 
				dwStyleFlags ^= ES_EDITNUM;
		}

		int getFont() { return font.getFontID(); }

		void initBufferSize( unsigned long newSize );
		void setBufferSize( int newSize ) { text.clear(); text.reserve( newSize ); }

		void	allowIME( bool bAllow ){ bAllowIME = bAllow; }


	private:

		aEdit( const aEdit& );

		// HELPER FUNCTIONS
		bool	clearSelection();
		void	backSpace(int nPosition);
		void	drawCursor();
		void	hideCursor();
		bool	handleFormattingKeys(int key);
		int		charXPos(int nOffset);
		void	makeCursorVisible();
		void	flushCursorRight();
		int		findChar(int nXPos);

		void	handleMouse();
		void	handleKeyboard();

		int charLength( int index );
		

		long cursorColor;
		long highlightColor; // backdrop
		long textColor;
		long selectedColor; // selected text
		long outlineColor;
		int		nLimit;
		int		nInsertion1,nInsertion2; // beginning and ending highlight positions (when equal there is no highlight)
		bool	bCursorVisible;
		int		nLeftOffset;
		float	cursorTime;
		bool	bMouseDown;
		std::string	text;
		aFont	font;
		bool	bFocus;
		unsigned long dwStyleFlags;
		bool	bAllowIME;
		bool	bWierdChars;

		bool bIMEInitialized;
		mc2::gui::EditTextInputFocus	textInputFocus;

};


//*************************************************************************************************
#endif  // end of file ( aEdit.h )
