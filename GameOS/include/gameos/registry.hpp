#pragma once
//===========================================================================//
// File:	 gameos/registry.hpp
//
// Registry API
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

#pragma pack(push,4)

//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////
// ****************************	   REGISTRY API	   **************************** //
//////////////////////////////////////////////////////////////////////////////////
//////////////////////////////////////////////////////////////////////////////////

//
// Loads *szData bytes into *pData from the registry key specified.
//
// The data can be a DWORD, Binary value or string
//
// If the key does not exist szData will be set to 0 and pData will not be altered
//
// If the *szData will be set to the actual number of bytes read
//
// Normally all registry data is saved and read from HKEY_CURRENT_USER\Software\Microsoft\Microsoft Games\App Name
//
// Data can be read from HKEY_LOCAL_MACHINE\Software\Microsoft\Microsoft Games\App Name, but not written (this would require a machine administrator)
//
// When 'bool HKLM' on the read function is true it will read from LOCAL_MACHINE, otherwise CURRENT_USER. The write functions ONLY work to CURRENT_USER
//
void __stdcall gos_LoadDataFromRegistry( mc2::czstring keyName, void* pData, DWORD* szData, bool HKLM=false );

//
// Saves szData bytes starting at pData into the registry key specified.
//
// If szData is 4 the data will be saved as a DWORD, otherwise just binary data
//
void __stdcall gos_SaveDataToRegistry( mc2::czstring keyName,  void* pData,  DWORD szData );



// Port addition.
bool __stdcall gos_GetUserDataDirectory(std::span<char> user_dir);






















#pragma pack(pop)
