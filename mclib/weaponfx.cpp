//---------------------------------------------------------------------
// Weapon FX equivalency Table for Mechs/Vehicles/Whatever
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

//---------------------------------------------------------------------------------
// Include Files
#ifndef MCLIB_H
#include"mclib.h"
#endif

#include "mc2_czstring.h"
#include "mc2fmt.h"
#include <algorithm>
#include <cstring>
#include <string>
#include"weaponfx.h"
//---------------------------------------------------------------------------------
// weapon FX Equivalancy.  Stores names now for GOS FX
WeaponEffects *weaponEffects = nullptr;
char mc2_word_none[5] = "NONE";

//---------------------------------------------------------------------------------
void WeaponEffects::destroy (void)
{
	std::free(effects);
	effects = nullptr;
	numEffects = 0;
}
		
//---------------------------------------------------------------------------------
void WeaponEffects::init (mc2::czstring effectCSVFileName)
{
	FullPathFileName effectsName;
	effectsName.init(objectPath,effectCSVFileName,".csv");
	
	CSVFile effectFile;
	long result = effectFile.open(effectsName);
	if (result != NO_ERR)
		STOP(("Unable to open Effects File %s", static_cast<const char*>(effectsName)));
		
	const long numStock = std::max(0L, static_cast<long>(effectFile.getNumLines()) - 1);	//Always subtract one for the column headers

	// A mod adds weapon-effect rows with data/objects/<name>_add.csv (same columns, own header line).
	// Its rows take the ids after the stock rows, so no stock id moves and the stock file is not copied.
	FullPathFileName addName;
	addName.init(objectPath,(std::string(effectCSVFileName) + "_add").c_str(),".csv");
	CSVFile addFile;
	long numAdd = 0;
	if (fileExists(addName) && addFile.open(addName) == NO_ERR)
		numAdd = std::max(0L, static_cast<long>(addFile.getNumLines()) - 1);

	numEffects = numStock + numAdd;
	effects = static_cast<EffectData *>(std::malloc(sizeof(EffectData) * numEffects));
	gosASSERT(effects != nullptr);
	if (numEffects > 0)
		std::memset(effects, 0, sizeof(EffectData) * numEffects);

	auto readRow = [](CSVFile &file, long line, EffectData &row)
	{
		file.readString(line,2,row.effectName,49);
		file.readString(line,3,row.muzzleFlashName,49);
		file.readString(line,4,row.hitEffectName,49);
		file.readString(line,6,row.missEffectName,49);
		file.readLong(line,5,row.effectObjNum);
	};
	for (long i=0;i<numStock;i++)
		readRow(effectFile,i+2,effects[i]);
	for (long i=0;i<numAdd;i++)
	{
		EffectData &row = effects[numStock+i];
		readRow(addFile,i+2,row);
		if (row.effectName[0] == 0)
		{
			// Keep the row (later ids must not shift) but make it inert, and say so.
			std::strcpy(row.effectName,"NONE");
			std::strcpy(row.muzzleFlashName,"NONE");
			std::strcpy(row.hitEffectName,"NONE");
			std::strcpy(row.missEffectName,"NONE");
			row.effectObjNum = 0;
			mc2::fmt::print_err("[MOD] {} line {}: empty effect name, row {} left as NONE\n",
				static_cast<const char*>(addName), i+2, numStock+i);
		}
		else
			mc2::fmt::print_err("[MOD] {} line {}: added weapon effect row {} '{}'\n",
				static_cast<const char*>(addName), i+2, numStock+i, row.effectName);
	}
}

//---------------------------------------------------------------------------------
