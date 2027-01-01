#ifndef LOGISTICSDIALOG_H
#define LOGISTICSDIALOG_H
#include "../GuiRuntime/PlayerFrontEnd.h"
#include <memory>
#include <optional>
#include "mc2_czstring.h"
#include <span>
#include <string_view>
#include "mc2_czstring.h"

namespace mc2::campaign_preview { struct Plan; }

// The menu's read-only campaign version preflight, also exercised by legacy fixtures.
bool isCorrectVersionCampaignSave(std::string_view path);
// Full pre-teardown check for loading a save by path (header, FITend terminator, parse): false leaves everything untouched.
bool validateSaveFileForLoad(std::string_view path);
/*************************************************************************************************\
LogisticsDialog.h			: Interface for the LogisticsDialog component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#ifndef LOGISTICSSCREEN_H
#include <string>
#include"logisticsscreen.h"
#endif

#ifndef AANIM_H
#include"aanim.h"
#endif

#ifndef ALISTBOX_H
#include"alistbox.h"
#endif

//*************************************************************************************************

/**************************************************************************************************
CLASS DESCRIPTION
LogisticsDialog:
**************************************************************************************************/
class LogisticsDialog: public LogisticsScreen
{
public:

		virtual void		render();
		virtual void		update();
		void				update(bool dismissOnOutsideClick);

		void begin();
		void end();

		bool				isDone() { return bDone; }
		bool				enterCancels = false;

		// PAUSE-IMGUI-SLICE-3: the ImGui confirm-dialog port drives the dialog
		// state machine without the legacy rect hit-test. updateAnimsOnly()
		// advances the enter/exit anims + the bDone latch only (the input half
		// of update() is replaced by ImGui buttons / a keyboard mirror); the
		// anim accessors let the port replay the legacy slide + fade exactly.
		// Legacy callers keep using update()/render() — behavior unchanged.
		void		updateAnimsOnly();
		aAnimation&	getEnterAnim() { return enterAnim; }
		aAnimation&	getExitAnim() { return exitAnim; }

		void	setFont( int newFontResID );

		LogisticsDialog();




protected:

		aAnimation	enterAnim;
		aAnimation	exitAnim;
		bool		bDone;
		bool		escapeFromField;	// the Escape press began in a focused text field: it ends that edit first (order 1575)
		int								oldFont;

};

class LogisticsOKDialog : public LogisticsDialog
{
	public:

		static LogisticsOKDialog* instance(){ return s_instance.get(); }


		LogisticsOKDialog();
		

		virtual int			handleMessage( unsigned long, unsigned long );

		static int init( FitIniFile& file );

		void				setText( int textID, int CancelButton, int OKButton );
		void				setText( mc2::czstring mainText );
		// A prompt with its own two button labels (the two-player Leave question, 227).
		void				setText( mc2::czstring mainText, mc2::czstring cancelLabel, mc2::czstring okLabel );



	private:

		LogisticsOKDialog( const LogisticsOKDialog& src );
		virtual ~LogisticsOKDialog();
		LogisticsOKDialog& operator=( const LogisticsOKDialog& ogisticsDialog );


		friend struct std::default_delete<LogisticsOKDialog>;
		static std::unique_ptr<LogisticsOKDialog>		s_instance;

	 friend void endDialogs();
};

class LogisticsOneButtonDialog : public LogisticsDialog
{
	public:

		static LogisticsOneButtonDialog* instance(){ return s_instance.get(); }


		LogisticsOneButtonDialog();
		void setPlayerLeftText( mc2::czstring playerName );
		

		virtual int			handleMessage( unsigned long, unsigned long );

		static int init( FitIniFile& file );

		void				setText( int textID, int CancelButton, int OKButton );
		void				setText( mc2::czstring mainText );
		void				begin();



	protected:

		bool				buttonLabelSet = false;
		LogisticsOneButtonDialog( const LogisticsOneButtonDialog& src );
		virtual ~LogisticsOneButtonDialog();
		LogisticsOneButtonDialog& operator=( const LogisticsOneButtonDialog& ogisticsDialog );


		friend struct std::default_delete<LogisticsOneButtonDialog>;
		static std::unique_ptr<LogisticsOneButtonDialog>		s_instance;

	 friend void endDialogs();
};

class LogisticsLegalDialog : public LogisticsOneButtonDialog
{
public:
	 
	static LogisticsLegalDialog* instance(){ return s_instance.get(); }
	static int init( FitIniFile& file );

	LogisticsLegalDialog(){}

private:

	LogisticsLegalDialog( const LogisticsLegalDialog& src );
	virtual ~LogisticsLegalDialog(){}
	LogisticsLegalDialog& operator=( const LogisticsLegalDialog& ogisticsDialog );

	friend struct std::default_delete<LogisticsLegalDialog>;
		static std::unique_ptr<LogisticsLegalDialog>		s_instance;

	 friend void endDialogs();

};



class LogisticsSaveDialog : public LogisticsDialog
{
	public:

		static LogisticsSaveDialog* instance(){ return s_instance.get(); }


		LogisticsSaveDialog();

		virtual void begin();
		virtual void beginLoad(bool bSkipSaveScan = false);
		void		 beginCampaign();
		void		 choose( bool load, const std::string& name );

		virtual void end();
		virtual void update();
		virtual void render();
		
		static int init( FitIniFile& file );
		virtual int			handleMessage( unsigned long, unsigned long );

		const std::string& getFileName( ){ return selectedName; }
		std::string savePathFor( const std::string& name ) const;
		// Non-empty when the player picked a save with LOAD FROM FILE: load this path in place, not savePath + getFileName().
		const std::string& getExternalPath() const { return externalPath; }
		const std::string& saveTarget() const { return targetPath; }
		bool overwriteConfirmed() const { return confirmed; }



	private:

		LogisticsSaveDialog( const LogisticsSaveDialog& src );
		virtual ~LogisticsSaveDialog();
		LogisticsSaveDialog& operator=( const LogisticsSaveDialog& ogisticsDialog );

		friend struct std::default_delete<LogisticsSaveDialog>;
		static std::unique_ptr<LogisticsSaveDialog>		s_instance;

		aListBox	gameListBox;
        std::vector<PlayerFrontEnd::CampaignMenuEntry> campaignEntries;
        std::vector<std::string> openCampaignGroups;   // group headers expanded in the list, like the mech bay source headers
        std::string campaignAuthor;
        void rebuildCampaignList();
        bool toggleClickedGroup( long row );   // the row is a group header: toggle it, rebuild, true

		std::string	selectedName;
		std::vector<std::string> saveLeaves;
		std::string	deleteTargetName;	// the save the confirmed Delete removes; set when the prompt opens
		std::string	externalPath;
		std::string	loadFileError;
		struct ButtonRect { float x, y, w, h; };
		std::string	exportSource;	// the save the EXPORT click started for; the system dialog answers later
		bool		loadFileNoticeOk = false;	// loadFileError holds the "Exported to" line
		// 0 LOAD FROM FILE, 1 SAVES FOLDER, 2 EXPORT: one line each, the last two share the second line.
		std::optional<ButtonRect>	loadFileButtonRect( int which = 0 );
		void	clickSavesFolder();
		void	clickExport();
		void	updateLoadFromFile();
		void	renderLoadFromFile();

		void	initDialog(mc2::czstring path, bool bCampaign);
		void	updateCampaignMissionInfo();
		void	setMission( mc2::czstring path, const mc2::campaign_preview::Plan* plan = nullptr );
		void	readCampaignNameFromFile(mc2::czstring fileName, std::span<char> resultName );
		void	requestSave( std::string name );
		std::string targetPath;
		bool confirmed = false;



		bool	bPromptOverwrite;
		bool	bDeletePrompt;
		bool	bLoad;
		bool	bCampaign;

		void updateMissionInfo();
		aLocalizedListItem templateItem;
		

	 friend void endDialogs();

};

class LogisticsVariantDialog : public LogisticsDialog
{
public:

		LogisticsVariantDialog();
		~LogisticsVariantDialog();
		static LogisticsVariantDialog* instance(){ return s_instance; }

		virtual void begin();
		void	beginTranscript();
		virtual void end();
		virtual void update();
		virtual void render();
		
		int init( FitIniFile& file );
		virtual int			handleMessage( unsigned long, unsigned long );

		const std::string& getFileName( ){ return selectedName; }



protected:

		static LogisticsVariantDialog*		s_instance;
		aListBox	gameListBox;
		std::string	selectedName;

		bool	bPromptOverwrite;
		bool	bDeletePrompt;
		bool	bTranscript;


		void	initVariantList();
		void	initTranscript();
		std::string entryText();
		void	setEntryText( std::string text );


		aAnimTextListItem templateItem;

	 friend void endDialogs();
};

class LogisticsAcceptVariantDialog : public LogisticsVariantDialog
{
public:
		LogisticsAcceptVariantDialog();
		~LogisticsAcceptVariantDialog();
		virtual void begin();
		virtual void end();
		virtual void update();
		virtual void render();
		
		int init( FitIniFile& file );
		virtual int			handleMessage( unsigned long, unsigned long );
 
private:

	std::string	selectedName;
	bool		bNameUsedPrompt;

};

class LogisticsMapInfoDialog : public LogisticsDialog
{
public:
		LogisticsMapInfoDialog();
		~LogisticsMapInfoDialog();
		virtual void end();

		void setMap( mc2::czstring pFileName );
		
		int init( );
		virtual int			handleMessage( unsigned long, unsigned long );
 
private:

		

};





//*************************************************************************************************
#endif  // end of file ( LogisticsDialog.h )
