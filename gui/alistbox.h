//===========================================================================//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#ifndef ALISTBOX_H
#define ALISTBOX_H
#include "error_code.h"

inline constexpr int MAX_LIST_ITEMS = 128;
inline constexpr int TOO_MANY_ITEMS = errorCode(0xEEEE0001);
inline constexpr int ITEM_OUT_OF_RANGE = errorCode(0xEEEE0002);
static_assert(static_cast<long long>(TOO_MANY_ITEMS) < 0 && static_cast<long long>(ITEM_OUT_OF_RANGE) < 0, "list-box codes must stay negative on a 64-bit long");

#ifndef ASCROLL_H
#include"ascroll.h"
#endif

#ifndef AEDIT_H
#include"aedit.h"
#endif

#ifndef AFONT_H
#include"afont.h"
#endif

#include "mc2str.h"
#include <string_view>

#include <string>
#include <memory>
#include <utility>
#include <vector>

class aListItem : public aObject
{
public:

	enum State
	{
		ENABLED = 0,
		SELECTED,
		HIGHLITE,
		PRESSED_HIGHLITE,
		DISABLED,

	};

	virtual void update(){ aObject::update(); }
	virtual void render(){ aObject::render(); }

	void setState( int newState ){ state = (State)newState; }
	State getState( ) { return state; }

	void select(){ state = SELECTED; }
	void disable(){ state = DISABLED; }
	void highlite(){ state = HIGHLITE; }
	void deselect(){ state = state == DISABLED ? DISABLED : ENABLED; }

	virtual bool isChecked() { return false; }
	virtual void setCheck( bool ){}

	

protected:
	
	State		state;
};

class aTextListItem  : public aListItem
 {
public:

	aTextListItem(HGOSFONT3D newFont); // need the font, so we can determine the size
	aTextListItem( const aFont& newFont );
	aTextListItem( long fontResID );

	virtual ~aTextListItem();

	void		setText( std::string_view text );
	void		setText( const char* text ) { setText( text ? std::string_view(text) : std::string_view() ); }
	void		setText( long resID );
	const char* getText() const;
	void		sizeToText();

	void init( FitIniFile& file, const char* blockName = "Text0" );

	virtual void render();
	void		setAlignment( long newA ){ alignment = newA; }

	void		forceToTop( bool bForce ) { bForceToTop = bForce; }

protected:
	aTextListItem() {}
	void init( long fontResID );


	aFont		font;
	std::string		text;
	long		alignment;

	bool		bForceToTop;


 };

class aAnimTextListItem : public aTextListItem
{

public:

	aAnimTextListItem(HGOSFONT3D newFont) : aTextListItem( newFont ) {}
	aAnimTextListItem( const aFont& newFont ) : aTextListItem( newFont ){}
	aAnimTextListItem( long fontResID ) : aTextListItem( fontResID ){}

	aAnimTextListItem( const aAnimTextListItem& src ); 
	aAnimTextListItem& operator=( const aAnimTextListItem& src ); 

	void init( FitIniFile& file, const char* blockName = "Text0" );
	virtual void render();
	virtual void update();

protected:

	aAnimGroup	animInfo;
	void CopyData( const aAnimTextListItem& src );

};

class aLocalizedListItem : public aAnimTextListItem
{
public:
	aLocalizedListItem();
	virtual long	init( FitIniFile* file, const char* blockName );
	virtual void		render();

	void			setHiddenText( const char* pText ){ hiddenText = mc2::str::from_c(pText); }
	const char*		getHiddenText( ) const { return hiddenText.c_str();}

protected:

	std::string				hiddenText;

};




class aListBox : public aObject
{
public:

	aListBox();

	virtual long		init(long xPos, long yPos, long w, long h);
	void				init( FitIniFile* file, const char* blockName );

	virtual void		destroy();
	virtual void		render();
	virtual void		update();
	virtual int			handleMessage( unsigned long message, unsigned long who );
	virtual void	resize(long w, long h);

	// Transfers ownership, including when insertion is rejected.
	virtual long AddItem(std::unique_ptr<aListItem> itemString)
	{
		return aListBox::AddItem(itemString.release());
	}
	// Legacy callers also add borrowed rows and detach them without deletion.
	virtual long		AddItem(aListItem* itemString);
	virtual long		InsertItem(aListItem* itemString, long where);
	virtual long		RemoveItem( aListItem* itemString, bool bDelete );
	long 				ChangeItemString(short itemNumber, char* newString);
	long				GetSelectedItem(void) {return itemSelected;};
	long				GetCheckedItem() const;
	long				SelectItem(long itemNumber);
	bool				IsScrollActive(void) {return scrollActive;};
	long				ActivateScrollbar(void);


	aListItem*			GetItem(long itemNumber);
	long				GetItemCount(){ return itemCount; }

	void				removeAllItems( bool bDelete );

	void				setSpaceBetweenItems( long newSpace ){ skipAmount = newSpace; }
	long				getSpaceBetweenItems(){ return skipAmount; }

	void				setSingleCheck(bool checkOnlyOne){ singleCheck = checkOnlyOne; }

	virtual void		move( float offsetX, float offsetY );
	void				setScrollPos( int pos );

	long				getScrollBarWidth();

	void				setOrange( bool bOrange );
	void				enableAllItems();

	void setPressFX( int newFX ){ clickSFX = newFX; }
	void setHighlightFX( int newFX ){ highlightSFX = newFX; }
	void setDisabledFX( int newFX ){ disabledSFX = newFX; }

	void setTopSkip( long newSkip ){ topSkip = newSkip; }

	bool				pointInScrollBar( long mouseX, long mouseY );
	float				getScrollPos() {return  scrollBar ?  scrollBar->GetScrollPos() : 0; }

	// The scroll bar and its frame are drawn only while the rows do not fit (a page that has no use for an idle frame).
	void				hideIdleScrollBar( bool hide ){ idleScrollBarHidden = hide; }
	// True when the last drawn frame had a row outside the box.
	bool				rowsScroll() const { return rowsOutOfRange; }

protected:
	long		itemCount;
	long		itemSelected;
	long		skipAmount;

	std::vector<aListItem*> items;
	mcScrollBar*	scrollBar;
	long		itemHeight;
	bool		scrollActive;
	bool		idleScrollBarHidden = false;
	bool		rowsOutOfRange = false;
	bool		singleCheck;

	int			clickSFX;
	int			highlightSFX;
	int			disabledSFX;
	int			topSkip;


	void		scroll( int amount );
};


/* Note that items in an aDropList items do not have to be aTextListItems, whereas in an
aComboBox they do (well, selectable items do).*/
class aDropList : public aObject
{
public:

	aDropList();

	virtual long	init( FitIniFile* file, const char* blockName );
	virtual void	destroy();
	void specialDestroy();
	virtual void		render();
	virtual void		update();
	virtual int			handleMessage( unsigned long message, void* who );
	virtual bool		pointInside(long xPos, long yPos) const;
	//virtual void	resize(long w, long h);

	virtual long		AddItem(std::unique_ptr<aListItem> itemString);
	virtual long AddItem(aListItem* itemString) { return AddItem(std::unique_ptr<aListItem>(itemString)); }
	long				SelectItem(long item);

	aListBox &ListBox() { return listBox; }
	bool IsExpanded() { return listBox.isShowing(); }
	void IsExpanded(bool isExpanded);
	void disable( bool bDisable ){ 
		if ( bDisable )
			IsExpanded( 0 );
		expandButton.showGUIWindow( !bDisable ); 
		rects[0].showGUIWindow( !bDisable );  rects[1].showGUIWindow( !bDisable );
	}

	long				AddItem( unsigned long textID, unsigned long color );
	long				AddItem( const char* text, unsigned long color );
	long				GetSelectedItem() const { return selectionIndex; }

	aDropList& operator=( const aDropList& );


protected:
	aRect*			rects;
	long			rectCount;
	aAnimButton		expandButton;
	aListBox		listBox;
	float			listBoxMaxHeight;
	int				selectionIndex;
	aAnimTextListItem	templateItem;
	aDropList( const aDropList& );

	long			textLeft;
	long			textTop;

};


class aComboBox : public aObject
{
public:

	aComboBox();
	~aComboBox() {};

	virtual long	init( FitIniFile* file, const char* blockName );
	virtual void	destroy();
	virtual void		render();
	virtual void		update();
	virtual int			handleMessage( unsigned long message, const void* who );
	virtual bool		pointInside(long xPos, long yPos) const;
	//virtual void	resize(long w, long h);

	virtual long		AddItem(std::unique_ptr<aListItem> itemString);
	virtual long AddItem(aListItem* itemString) { return AddItem(std::unique_ptr<aListItem>(itemString)); }
	long				SelectItem(long item);

	void				setReadOnly( bool bReadOnly ){ entry.setReadOnly( bReadOnly ); }
	long				AddItem( unsigned long textID, unsigned long color );
	long				AddItem( const char* text, unsigned long color );
	long				GetSelectedItem() const { return selectionIndex; }


	aComboBox& operator=( const aComboBox& );

	aEdit &EditBox() { return entry; }
	aListBox &ListBox() { return listBox; }

	void				setFocus( bool bFocus ) { EditBox().setFocus( bFocus ); }
	bool				collapse();		// closes an open list; true if it was open

protected:
	aEdit		entry;
	aRect*		rects;
	long		rectCount;
	aAnimButton		expandButton;
	aListBox		listBox;
	float		listBoxMaxHeight;
	int				selectionIndex;


	aComboBox( const aComboBox& );
	aAnimTextListItem	templateItem;
};



#endif // ALISTBOX_H
