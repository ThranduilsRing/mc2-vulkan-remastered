#define OPTIONSSCREENWRAPPER_CPP
/*************************************************************************************************\
OptionsScreenWrapper.cpp			: Implementation of the OptionsScreenWrapper component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"optionsscreenwrapper.h"
#include"mclib.h"
#include"optionsarea.h"
#include "mc2fmt.h"


OptionsScreenWrapper::OptionsScreenWrapper()
{
	isActive = false;
}

OptionsScreenWrapper::~OptionsScreenWrapper()
{
	if (pOptionsScreen && isActive)
	{
		end();
	}
}

void OptionsScreenWrapper::begin()
{
	if (!pOptionsScreen)
	{
		auto screen = std::make_unique<OptionsXScreen>();
		char path[256];
		strcpy( path, artPath );
		strcat( path, "mcl_options.fit" );
		
		FitIniFile file;
		if ( NO_ERR != file.open( path ) )
		{
			char error[256];
			mc2::fmt::to_buf(error, "couldn't open file {}", mc2::fmt::safe(path));
			Assert( 0, 0, error );
			isActive = false;
			return;
		}
		if (!screen->init( &file ))
		{
			isActive = false;
			return;
		}
		pOptionsScreen = std::move( screen );
	}
	isActive = true;
}

void OptionsScreenWrapper::init()
{

}

void OptionsScreenWrapper::destroy()
{
}

void OptionsScreenWrapper::end()
{
	pOptionsScreen.reset();
	isActive = false;
}

void OptionsScreenWrapper::closeForQuestion()
{
	if ( pOptionsScreen && isActive )
		pOptionsScreen->closeForQuestion();
}

OptionsScreenWrapper::status_type OptionsScreenWrapper::update()
{
	if ( pOptionsScreen && isActive)

	{
		userInput->setMouseCursor( mState_NORMAL );
		if ( !pOptionsScreen->isDone() )
			pOptionsScreen->update();
		if ( pOptionsScreen->isDone() )
		{
			pOptionsScreen->updateOptions();
			isActive = 0;
			return opt_DONE;
		}
		else
		{
			return opt_ACTIVE;
		}
	}
	else
	{
		return opt_INACTIVE;
	}
}

void OptionsScreenWrapper::render()
{
	if ( pOptionsScreen && isActive )
		pOptionsScreen->render();
}

