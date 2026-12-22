//***************************************************************************
//
//	Debugging.cpp -- File contains the Game Debugging code
//
//	MechCommander 2
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#ifndef DEBUGGING_H
#include"debugging.h"
#endif

#ifndef HEAP_H
#include"heap.h"
#endif

#include "mc2_czstring.h"
#include<string.h>


HGOSFONT3D GameDebugWindow::font = nullptr;
long GameDebugWindow::fontHeight = 0;

//***************************************************************************
//	GAME DEBUG WINDOW class
//***************************************************************************



//---------------------------------------------------------------------------



//---------------------------------------------------------------------------

void GameDebugWindow::setFont (mc2::czstring fontFile) {

	if (font) {
		gos_DeleteFont(font);
		font = nullptr;
	}
	if (fontFile) {
		font = gos_LoadFont(fontFile);
		if (font)
			gos_TextSetAttributes(font, 0xffffffff, 1.0, true, true, false, false);
	}
	DWORD height, width;
	gos_TextStringLength(&width, &height, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ");
	fontHeight = height;
}

//---------------------------------------------------------------------------

void GameDebugWindow::print (mc2::czstring s) {
	
	// Lines longer than the row (e.g. a long ABL/log message) are truncated, never copied past it.
	if (!s)
		s = "";
	if (numLines < MAX_DEBUG_WINDOW_LINES) {
		strncpy(textBuffer[numLines], s, MAX_DEBUG_WINDOW_LINELEN - 1);
		textBuffer[numLines++][MAX_DEBUG_WINDOW_LINELEN - 1] = '\0';
	} else {
		numLines++;
		strncpy(textBuffer[linePos], s, MAX_DEBUG_WINDOW_LINELEN - 1);
		textBuffer[linePos++][MAX_DEBUG_WINDOW_LINELEN - 1] = '\0';
		if (linePos == MAX_DEBUG_WINDOW_LINES)
			linePos = 0;
	}
}

//---------------------------------------------------------------------------

void GameDebugWindow::render (void) {

	if (!display)
		return;

	gos_TextSetAttributes(font, 0xffffffff, 1.0, true, true, false, false);
	gos_TextSetRegion( 0, 0, Environment.screenWidth, Environment.screenHeight );
	long curY = pos[1] + 5;
	for (long i = linePos; i < MAX_DEBUG_WINDOW_LINES; i++) {
		gos_TextSetPosition(pos[0] + 5, curY);
		curY += fontHeight;
		gos_TextDraw(textBuffer[i]);
	}
	for (int i = 0; i < linePos; i++) {
		gos_TextSetPosition(pos[0] + 5, curY);
		curY += fontHeight;
		gos_TextDraw(textBuffer[i]);
	}
}

//***************************************************************************
