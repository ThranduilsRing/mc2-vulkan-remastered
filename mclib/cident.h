//---------------------------------------------------------------------------
//
// cident.h - This file contains the class declarations for misc file stuff
//
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#ifndef CIDENT_H
#define CIDENT_H
//---------------------------------------------------------------------------
// Include files

#ifndef DSTD_H
#include"dstd.h"
#endif

#ifndef DIDENT_H
#include"dident.h"
#endif

#include "mc2_czstring.h"
# include "memfunc.h"
# include <string.h>
# include "platform_str.h"

//---------------------------------------------------------------------------
// Externs

//---------------------------------------------------------------------------

//--------------------------------------------------------------------------
class FullPathFileName
{
	//Data items...
	//-------------

	private:

	protected:

		char *fullName;

	public:

	//Member functions...
	//-------------------

	private:

	protected:

	public:

		void init (void)
		{
			fullName = nullptr;
		}

		void init (mc2::czstring dir_path, mc2::czstring name, mc2::czstring ext, bool do_not_make_lower = false);

		FullPathFileName (void)
		{
			init();
		}

		FullPathFileName(mc2::czstring folder, mc2::czstring leaf, mc2::czstring suffix, bool preserveCase = false)
			: FullPathFileName()
		{
			init(folder, leaf, suffix, preserveCase);
		}

		// Owns a malloc'ed buffer: a copy would free it twice.
		FullPathFileName(const FullPathFileName&) = delete;
		FullPathFileName& operator=(const FullPathFileName&) = delete;

		inline operator const char * (void) const 
		{
			return fullName;
		}

		void destroy (void);

		void changeExt (mc2::czstring from, mc2::czstring to);

		~FullPathFileName (void);
};

//---------------------------------------------------------------------------
#endif

//---------------------------------------------------------------------------
//
// Edit Log
//
// $Log$
//
//---------------------------------------------------------------------------
