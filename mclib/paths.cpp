//---------------------------------------------------------------------------
//
// Paths.cpp -- File contains the file path string definitions with defaults
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

//---------------------------------------------------------------------------
// Include Files
#ifndef PATHS_H
#include"paths.h"
#endif

//---------------------------------------------------------------------------
// Macro Definitions
#include "dstd.h"  // NO_ERR

//---------------------------------------------------------------------------
// static Globals

#define DATA_PATH(folder) "data" PATH_SEPARATOR folder PATH_SEPARATOR

char terrainPath[80] = DATA_PATH("terrain");
char objectPath[80] = DATA_PATH("objects");
char missionPath[80] = DATA_PATH("missions");
char cameraPath[80] = DATA_PATH("cameras");
char tilePath[80] = DATA_PATH("tiles");
char tile90Path[80] = DATA_PATH("tiles");
char moviePath[80] = DATA_PATH("movies");
char shapesPath[80] = DATA_PATH("sprites");
char spritePath[80] = DATA_PATH("sprites");
char artPath[80] = DATA_PATH("art");
char soundPath[80] = DATA_PATH("sound");
char interfacePath[80] = DATA_PATH("interface");
char fontPath[80] = DATA_PATH("fonts");
char texturePath[80] = DATA_PATH("textures");
char tglPath[80] = DATA_PATH("tgl");
char effectsPath[80] = DATA_PATH("effects");
char campaignPath[80] = DATA_PATH("campaign");
char CDobjectPath[80] = DATA_PATH("objects");
char CDmissionPath[80] = DATA_PATH("missions");
char CDcameraPath[80] = DATA_PATH("cameras");
char CDtilePath[80] = DATA_PATH("tiles");
char CDmoviePath[80] = DATA_PATH("movies");
char CDspritePath[80] = DATA_PATH("sprites");
char CDsoundPath[80] = DATA_PATH("sound");
char saveTempPath[80] = DATA_PATH("save" PATH_SEPARATOR "temp");
char profilePath[80] = DATA_PATH("missions" PATH_SEPARATOR "profiles");
char warriorPath[80] = DATA_PATH("missions" PATH_SEPARATOR "profiles");
char savePath[1280];

#undef DATA_PATH
							
char transcriptsPath[sizeof(savePath)]	= "data" PATH_SEPARATOR "multiplayer" PATH_SEPARATOR "transcripts";

//---------------------------------------------------------------------------
// Free Functions

//---------------------------------------------------------------------------
//
// Edit Log
//
//---------------------------------------------------------------------------



	
