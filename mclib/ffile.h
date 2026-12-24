//---------------------------------------------------------------------------
//
// ffile.h - This file contains the class declaration for FastFile
//
// This class will catch a fileOpen and try to find the file in the FastFiles
// open before allowing the call to go through to the system
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#ifndef FFILE_H
#define FFILE_H
//---------------------------------------------------------------------------
// Include files

#ifndef DSTD_H
#include<dstd.h>
#include<memory>
#endif

#ifndef FILE_H
#include<file.h>
#endif

#include "mc2_czstring.h"
#include "Platform/NativeFile.hpp"

#include<span>
//---------------------------------------------------------------------------
inline constexpr int MAX_FILENAME_SIZE = 250;

inline constexpr int FASTFILE_VERSION_BYTESIZE = 4; //sebi
inline constexpr unsigned int FASTFILE_VERSION = 0xCADDECAF;
inline constexpr unsigned int FASTFILE_VERSION_LZ = 0xFADDECAF;

inline constexpr int FASTFILE_ENTRY_TABLE_START = 8; //sebi
#pragma pack(push, 1)
struct FILEENTRY
{
	uint32_t offset;
	uint32_t size;
	uint32_t realSize;
	DWORD hash;
	char name[MAX_FILENAME_SIZE];
};
#pragma pack(pop)
static_assert(sizeof(FILEENTRY) == 266);

struct FILE_HANDLE
{
	bool inuse;
	uint32_t pos;
	FILEENTRY* pfe;
};

//---------------------------------------------------------------------------
// Class FastFile
class FastFile
{
protected:
	DWORD numFiles = 0;
	FILE_HANDLE* files = nullptr;
	std::unique_ptr<char[]> fileName;
	FILE* handle = nullptr;
	unsigned long length = 0;
	unsigned long logicalPosition = 0;
	bool useLZCompress = false;

	bool compressWrites = false;
	unsigned int writtenEntries = 0;
	long writeFileEntries(std::span<const FILE_HANDLE> entries, unsigned int first);

public:
		FastFile (void);
		~FastFile (void);


		long open (mc2::czstring fName);
		void close (void);

		bool isOpen (void)
		{
			return (handle != nullptr);
		}

		long fileSize (void)
		{
			if (isOpen() && (length == 0))
			{
				length = mc2::platform::LegacyLoosePathSize(fileName.get());
			}

			return length;			
		}

		long getNumFiles (void)
		{
			return numFiles;
		}

		// The in-memory entry table: getNumFiles() rows owned by this object, null while there is none (before open or reserve, after close).
		const FILE_HANDLE* getFilesInfo (void) const
		{
			return files;
		}

		const char* getFileName() { return fileName.get(); }

		long openFast (DWORD hash, mc2::czstring fName);

		void closeFast(DWORD index);
		long seekFast(DWORD index, DWORD offset, DWORD origin = SEEK_SET);
		long readFast(DWORD index, void* output, DWORD capacity);
		long readFastRAW(DWORD index, void* output, DWORD capacity);
		long tellFast(DWORD index);
		long sizeFast(DWORD index);
		long lzSizeFast(DWORD index);

		bool isLZCompressed (void)
		{
			return useLZCompress;
		}
		//-------------------------------------------
		// Writing an archive: create, reserve all rows, writeFast once per member, close
		long create(mc2::czstring fName, bool compressed);
		long reserve(int count);
		long writeFast (mc2::czstring fastFileName, void* buffer, int nbytes);
};

//---------------------------------------------------------------------------
extern FastFile 	**fastFiles;
extern long 		numFastFiles;
extern long			maxFastFiles;
//---------------------------------------------------------------------------
#endif

