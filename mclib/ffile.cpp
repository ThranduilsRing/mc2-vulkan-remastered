#include "Platform/DataPath.hpp"
#include "Platform/NativeFile.hpp"
//---------------------------------------------------------------------------
//
// ffile.cpp - This file contains the class functions for FastFile
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

//---------------------------------------------------------------------------
// Include files
#ifndef FFILE_H
#include"ffile.h"
#include "gos_crashbundle.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <mutex>
// Format, print, and feed the crash-bundle ring in one call.
namespace {

template <class... Args>
void CB_PRINTF(std::format_string<Args...> fmt, Args&&... args)
{
    crashbundle_printf<512>("", fmt, std::forward<Args>(args)...);
}
}
#endif

#ifndef UTILITIES_H
#include"utilities.h"
#endif

#include "mc2_czstring.h"
#include"lz.h"
#include "fst_hash.h"

#include "platform_str.h"
#include "platform_windows.h"
#include <string.h>
#include <vector>
#include <zlib.h>
#include<gameos.hpp>
#include "mc2_dialog.h"
#include "Gates/gate.h"

// One FILE* per archive is shared by every FastFile reader: serialize the seek+read pair (Main vs the sim overlap worker).
static std::mutex s_fastFileIo;

// Per-thread scratch: Main and the sim overlap worker can both read packets/FST in the same window.
thread_local MemoryPtr 		LZPacketBuffer = nullptr;
thread_local unsigned int	LZPacketBufferSize = 512000;

extern char CDInstallPath[];
void EnterWindowMode();
void EnterFullScreenMode();
void __stdcall ExitGameOS();

char FileMissingString[512];
char CDMissingString[1024];
char MissingTitleString[256];
//---------------------------------------------------------------------------
//	class FastFile member functions
//---------------------------------------------------------------------------


//---------------------------------------------------------------------------


//---------------------------------------------------------------------------
FastFile::FastFile() = default;
			
//---------------------------------------------------------------------------
FastFile::~FastFile (void)
{
	close();

	if (LZPacketBuffer)
	{
		free(LZPacketBuffer);
		LZPacketBuffer = nullptr;
	}
}

//---------------------------------------------------------------------------
long FastFile::open (mc2::czstring fName)
{
	//-------------------------------------------------------------
	long fNameLength = static_cast<long>(strlen(fName));
	fileName = std::make_unique<char[]>(fNameLength+1);

	if (!fileName)
		return(NO_RAM_FOR_FILENAME);
		
	strncpy(fileName.get(),fName,fNameLength+1);

	handle = mc2::platform::OpenData(fileName.get(),"rb");
	if (handle != nullptr)
	{
		logicalPosition = 0;
		fileSize();				//Sets Length
	}
	else
	{
		//Check on CD.  They may not have been installed.
		char actualPath[2048];
		strcpy(actualPath,CDInstallPath);
		strcat(actualPath,fileName.get());
		handle = mc2::platform::OpenData(actualPath,"r");
		if (handle == nullptr)
		{
			if (!Environment.checkCDForFiles)
				return (2);  // disk install; FastFile not present anywhere, fail quietly
			//OPEN Error.  Maybe the CD is missing?
			bool openFailed = false;
			bool alreadyFullScreen = (Environment.fullScreen != 0);
			while (handle == nullptr)
			{
				openFailed = true;
				if (!gos_NoUserPresentRequested()) EnterWindowMode();

				char data[2048];
				sprintf(data,FileMissingString,fileName.get(),CDMissingString);
				DWORD result1 = mc2MessageBox(data,MissingTitleString,MB_OKCANCEL | MB_ICONWARNING,IDCANCEL);
				if (result1 == IDCANCEL)
				{
					ExitGameOS();
					return (2);		//File not found.  Never returns though!
				}

				handle = mc2::platform::OpenData(actualPath,"r");
			}

			if (openFailed && (Environment.fullScreen == 0) && alreadyFullScreen)
				EnterFullScreenMode();
		}
		else
		{
			logicalPosition = 0;
			// sebi
			// NB!: this is incorrect, because if we opened file fromCD we need to change its name(path), otherwise, size wil be incorrect!
			fileSize();				//Sets Length
		}
	}

	//---------------------------------------------
	//-- Read in ALL of the file names and offsets
	logicalPosition = fseek(handle,0,SEEK_SET);

	//---------------------------------------------
	//-- First Long is Version Number of FastFile
	unsigned long result = 0;
	unsigned long version = 0;

	result = static_cast<unsigned long>(fread((&version),1, FASTFILE_VERSION_BYTESIZE,handle));
    logicalPosition += FASTFILE_VERSION_BYTESIZE;

	if (result != FASTFILE_VERSION_BYTESIZE)
		return READ_PAST_EOF_ERR;	// a short read at EOF need not set errno

	if (version != FASTFILE_VERSION && version != FASTFILE_VERSION_LZ)
		return FASTFILE_VERSION;

	if (version == FASTFILE_VERSION_LZ)
		useLZCompress = true;

	//---------------------------------------------
	//-- Second Long is number of filenames present.
	// Read into a local: numFiles is published only with the table it counts, so close() never walks a missing table.
	DWORD count = 0;
	result = static_cast<unsigned long>(fread((&count),1, 4,handle));

	logicalPosition += 4;

	if (result != 4)
		return READ_PAST_EOF_ERR;	// a short read at EOF need not set errno

	// A damaged or hostile header can claim more entries than the archive holds;
	// the index must fit inside the file or the open fails before any allocation.
	if (count > (length > static_cast<DWORD>(FASTFILE_ENTRY_TABLE_START) ? (length - FASTFILE_ENTRY_TABLE_START) / sizeof(FILEENTRY) : 0))
		return READ_PAST_EOF_ERR;

	files = static_cast<FILE_HANDLE*>(malloc(sizeof(FILE_HANDLE) * count));
	if (!files && count)
		return NO_RAM_FOR_SEEK_TABLE;
	numFiles = count;

	for (DWORD i = 0; i != numFiles; ++i)
	{
		files[i].pfe = static_cast<FILEENTRY *>(malloc(sizeof(FILEENTRY)));
		if (!files[i].pfe)
		{
			numFiles = i;
			return NO_RAM_FOR_SEEK_TABLE;
		}
		memset(files[i].pfe,0,sizeof(FILEENTRY));

		unsigned long result = 0;
		result = static_cast<unsigned long>(fread(files[i].pfe,1,sizeof(FILEENTRY),handle));
		if (result != sizeof(FILEENTRY))
		{
			free(files[i].pfe);
			files[i].pfe = nullptr;
			numFiles = i;
			return READ_PAST_EOF_ERR;
		}

		// Legacy mods pack backslash and mixed-case names. The lookup side
		// uses canonical keys; normalize this in-memory index to match it.
		// Archive bytes, payload offsets and the loose-file precedence stay intact.
		files[i].pfe->name[MAX_FILENAME_SIZE - 1] = '\0';
		fst_normalize_loose_key_inplace(files[i].pfe->name);
		files[i].pfe->hash = elfHash(files[i].pfe->name);

		files[i].inuse = FALSE;
		files[i].pos = 0;

		// Retail-format FSTs (MCO art/tgl, REAP3, CVE-G) store member names
		// with backslashes (and sometimes mixed case); lookups are keyed on
		// lowercase forward-slash (FastFileFind). Canonicalize the in-memory
		// entry and rebuild its hash; the file on disk is never touched.
		// Already-canonical names (stock) are left byte-identical.
		{
			char* nm = files[i].pfe->name;
			nm[MAX_FILENAME_SIZE - 1] = '\0';
			const std::string_view sv(nm);
			const bool dirty = std::ranges::any_of(sv, [](char ch) { return ch == static_cast<char>(0x5C) || (ch >= 'A' && ch <= 'Z'); });
			if (dirty)
			{
				fst_normalize_loose_key_inplace(nm);
				files[i].pfe->hash = static_cast<DWORD>(elfHash(nm));
			}
		}
	}

	return NO_ERR;
}
		
//---------------------------------------------------------------------------
void FastFile::close (void)
{
	//------------------------------------------------------------------------
	// The actual stored filename is also in the parent.  Everyone else just has
	// pointer and, as such, only the parent frees the memory.
	fileName.reset();
	length = 0;

	if (isOpen())
	{
		fclose(handle);
		handle = nullptr;
	}

	//---------------------------------------------
	//-- First Long is number of filenames present.
	for (DWORD i = 0; files && i != numFiles; ++i)
	{
		free(files[i].pfe);
	}

	free(files);

	files = nullptr;
	numFiles = 0;
	writtenEntries = 0;
	useLZCompress = false;
}

//---------------------------------------------------------------------------
long FastFile::openFast (DWORD hash, mc2::czstring fName)
{
	//------------------------------------------------------------------
	//-- In order to use this, the file name must be part of the index.
	for (DWORD i = 0; i < numFiles; ++i)
	{
		if (files[i].pfe && files[i].pfe->hash == hash && S_stricmp(fName, files[i].pfe->name) == 0)
		{
			files[i].inuse = TRUE;
			files[i].pos = 0;
			return i;
		}
	}

	return -1;
}

//---------------------------------------------------------------------------
auto FastFile::closeFast(DWORD fastFileHandle) -> void
{
	if ((fastFileHandle >= 0) && (fastFileHandle < numFiles) && files[fastFileHandle].inuse)
	{
		files[fastFileHandle].inuse = FALSE;
		files[fastFileHandle].pos = 0;
	}
}

//---------------------------------------------------------------------------
auto FastFile::seekFast(DWORD fastFileHandle, DWORD off, DWORD how) -> long
{
	const std::lock_guard<std::mutex> ioLock(s_fastFileIo);
	if ((fastFileHandle >= 0) && (fastFileHandle < numFiles) && files[fastFileHandle].inuse)
	{
		switch (how)
		{
			case SEEK_SET:
				if (off > files[fastFileHandle].pfe->size)
				{
					return READ_PAST_EOF_ERR;
				}
				break;
	
			case SEEK_END:
				if ((static_cast<DWORD>(abs(static_cast<long>(off))) > files[fastFileHandle].pfe->size) || (off > 0))
				{
					return READ_PAST_EOF_ERR;
				}
				break;
	
			case SEEK_CUR:
				if (off+files[fastFileHandle].pos > files[fastFileHandle].pfe->size)
				{
					return READ_PAST_EOF_ERR;
				}
				break;
		}

		long newPosition = 0;
		switch (how)
		{
			case SEEK_SET:
				newPosition = off;
			break;

			case SEEK_END:
				newPosition = files[fastFileHandle].pfe->size;
				newPosition += off;
			break;

			case SEEK_CUR:
				newPosition = off+files[fastFileHandle].pos;
			break;
		}
			
		if (newPosition == -1)
		{
			return (INVALID_SEEK_ERR);
		}

		files[fastFileHandle].pos = newPosition;

		//-----------------------------------
		//-- Now macro seek the entire file.
		if (fseek(handle,files[fastFileHandle].pos + files[fastFileHandle].pfe->offset,SEEK_SET) == 0)
			logicalPosition = ftell(handle);

		return (files[fastFileHandle].pos);
	}

	return (FILE_NOT_OPEN);
}

//---------------------------------------------------------------------------
auto FastFile::readFast(DWORD fastFileHandle, void* bfr, DWORD size) -> long
{
	const std::lock_guard<std::mutex> ioLock(s_fastFileIo);

	long result = 0;

	if ((fastFileHandle >= 0) && (fastFileHandle < numFiles) && files[fastFileHandle].inuse)
	{
		// The whole member is always decoded into bfr: a destination smaller than it is refused before any byte is written.
		if (size < files[fastFileHandle].pfe->realSize)
			return 0;

		logicalPosition = fseek(handle,files[fastFileHandle].pos + files[fastFileHandle].pfe->offset,SEEK_SET);

		//ALL files in the fast file are now zLib compressed. NO EXCEPTIONS!!
		// This fixes a bug where the zLib Compressed version is the same length
		// as the raw version.  Yikes but this is rare.  Finally happened though!
		// -fs
		/*
		if (files[fastFileHandle].pfe->size == files[fastFileHandle].pfe->realSize)
		{
			result = fread(bfr,1,size,handle);
			logicalPosition += size;

			if (result != size)
			{
				long lastError = errno;
				return lastError;
			}
		}
		else			//File is NOW zLib Compressed.  Read In Appropriately
		*/
		{
			if (!LZPacketBuffer)
			{
				LZPacketBuffer = static_cast<MemoryPtr>(malloc(LZPacketBufferSize));
				if (!LZPacketBuffer)
					return 0;
			}
				
			if (static_cast<DWORD>(LZPacketBufferSize) < files[fastFileHandle].pfe->size)
			{
				LZPacketBufferSize = files[fastFileHandle].pfe->size;
				
				free(LZPacketBuffer);
				LZPacketBuffer = static_cast<MemoryPtr>(malloc(LZPacketBufferSize));
				if (!LZPacketBuffer)
					return 0;
			}
			
			if (LZPacketBuffer)
			{
				result = static_cast<long>(fread(LZPacketBuffer,1,files[fastFileHandle].pfe->size,handle));
				logicalPosition += files[fastFileHandle].pfe->size;

				// second condition to handle zero-length files
				if (result != files[fastFileHandle].pfe->size)
				{
					if (!Environment.checkCDForFiles)
						return 0;  // disk install; short read, fail quietly
					//READ Error.  Maybe the CD is missing?
					bool openFailed = false;
					bool alreadyFullScreen = (Environment.fullScreen != 0);
					while (result != files[fastFileHandle].pfe->size)
					{
						openFailed = true;
						if (!gos_NoUserPresentRequested()) EnterWindowMode();

						char data[2048];
						sprintf(data,FileMissingString,fileName.get(),CDMissingString);
						DWORD result1 = mc2MessageBox(data,MissingTitleString,MB_OKCANCEL | MB_ICONWARNING,IDCANCEL);
						if (result1 == IDCANCEL)
						{
							ExitGameOS();
							return (2);		//File not found.  Never returns though!
						}

						logicalPosition = fseek(handle,files[fastFileHandle].pos + files[fastFileHandle].pfe->offset,SEEK_SET);
						result = static_cast<long>(fread(LZPacketBuffer,1,files[fastFileHandle].pfe->size,handle));
						logicalPosition += files[fastFileHandle].pfe->size;
					}
		
					if (openFailed && (Environment.fullScreen == 0) && alreadyFullScreen)
						EnterFullScreenMode();
				}

				//--------------------------------------------------------
				// sebi 2026-04-21: per-entry raw/compressed split.
				// Stock MC2 tools always wrote zlib (FASTFILE_VERSION) or LZSS (FASTFILE_VERSION_LZ).
				// Wolfman's FST tool writes entries raw when compression saves nothing — detectable
				// by pfe->size == pfe->realSize. Previous code force-decompressed raw entries,
				// producing silent zero-filled output when zlib rejected the stream.
				unsigned long decompLength = 0;
				static const bool s_ffTrace = mc2::gate::get<"MC2_FF_TRACE">();
				if (files[fastFileHandle].pfe->size == files[fastFileHandle].pfe->realSize)
				{
					// size == realSize is AMBIGUOUS: either a raw-stored entry
					// (wolfman's FST tool) OR the rare stock case where the zlib
					// stream is exactly as long as the raw data (the original -fs
					// comment above; live example: misc.fst
					// data/objects/badpilots.csv, 44 == 44, bytes 78 9c ...).
					// EDITOR-PILOT-CATALOG-FST-1: sniff the zlib header and try to
					// inflate; fall back to verbatim copy when it is not a valid
					// zlib stream of exactly realSize.
					bool copiedVerbatim = true;
					const unsigned char zb0 = LZPacketBuffer[0];
					const unsigned char zb1 = (files[fastFileHandle].pfe->size > 1) ? LZPacketBuffer[1] : 0;
					if (files[fastFileHandle].pfe->size > 2 && zb0 == 0x78 && ((zb0 * 256 + zb1) % 31) == 0)
					{
						unsigned long tryLength = files[fastFileHandle].pfe->realSize;
						if (Z_OK == uncompress(reinterpret_cast<MemoryPtr>(bfr), &tryLength, LZPacketBuffer, files[fastFileHandle].pfe->size)
							&& tryLength == static_cast<unsigned long>(files[fastFileHandle].pfe->realSize))
						{
							if (s_ffTrace) { CB_PRINTF("[FF] RAW-ZLIB {} size={:d} real={:d} (size==realSize but valid zlib; inflated)", files[fastFileHandle].pfe->name, files[fastFileHandle].pfe->size, files[fastFileHandle].pfe->realSize); }
							copiedVerbatim = false;
						}
					}
					if (copiedVerbatim)
					{
						// Raw-stored entry: copy verbatim.
						if (s_ffTrace) { CB_PRINTF("[FF] RAW {} size={:d} real={:d}", files[fastFileHandle].pfe->name, files[fastFileHandle].pfe->size, files[fastFileHandle].pfe->realSize); }
						memcpy(bfr, LZPacketBuffer, files[fastFileHandle].pfe->size);
					}
					decompLength = files[fastFileHandle].pfe->realSize;
				}
				else if (useLZCompress)
				{
					if (s_ffTrace) { CB_PRINTF("[FF] LZSS {} size={:d} real={:d}", files[fastFileHandle].pfe->name, files[fastFileHandle].pfe->size, files[fastFileHandle].pfe->realSize); }
					decompLength = static_cast<unsigned long>(LZDecomp(reinterpret_cast<MemoryPtr>(bfr),LZPacketBuffer,files[fastFileHandle].pfe->size,files[fastFileHandle].pfe->realSize));
				}
				else
				{
					if (s_ffTrace) { CB_PRINTF("[FF] ZLIB {} size={:d} real={:d} firstbytes={:02x}{:02x}{:02x}{:02x}", files[fastFileHandle].pfe->name, files[fastFileHandle].pfe->size, files[fastFileHandle].pfe->realSize, LZPacketBuffer[0], LZPacketBuffer[1], LZPacketBuffer[2], LZPacketBuffer[3]); }
					decompLength = files[fastFileHandle].pfe->realSize;
					long error = uncompress(reinterpret_cast<MemoryPtr>(bfr),&decompLength,LZPacketBuffer,files[fastFileHandle].pfe->size);
					if (error != Z_OK) {
						if (s_ffTrace) { CB_PRINTF("[FF] ZLIB FAILED error={:d} {}", error, files[fastFileHandle].pfe->name); }
						STOP(("Error %d UnCompressing File %s from FastFile %s",error,files[fastFileHandle].pfe->name,fileName.get()));
					}
				}

				if (static_cast<long>(decompLength) != files[fastFileHandle].pfe->realSize)
					result = 0;
				else
					result = decompLength;
			}
		}

		return result;
	}

	return FILE_NOT_OPEN;
}

//---------------------------------------------------------------------------
// This function pulls the raw compressed data out of the file and sticks it in the buffer
// passed in.  This way, we can load the textures directly from file to RAM and not
// have to decompress them!!
auto FastFile::readFastRAW(DWORD fastFileHandle, void* bfr, DWORD size) -> long
{
	size;

	long result = 0;

	if ((fastFileHandle >= 0) && (fastFileHandle < numFiles) && files[fastFileHandle].inuse)
	{
		logicalPosition = fseek(handle,files[fastFileHandle].pos + files[fastFileHandle].pfe->offset,SEEK_SET);

		if (size >= files[fastFileHandle].pfe->size)
		{
			result = static_cast<long>(fread(bfr,1,files[fastFileHandle].pfe->size,handle));
			logicalPosition += files[fastFileHandle].pfe->size;
		}

		if (result != files[fastFileHandle].pfe->size)
		{
			if (!Environment.checkCDForFiles)
				return 0;  // disk install; short read, fail quietly
			//READ Error.  Maybe the CD is missing?
			bool openFailed = false;
			bool alreadyFullScreen = (Environment.fullScreen != 0);
			while (result != files[fastFileHandle].pfe->size)
			{
				openFailed = true;
				if (!gos_NoUserPresentRequested()) EnterWindowMode();

				char data[2048];
				sprintf(data,FileMissingString,fileName.get(),CDMissingString);
				DWORD result1 = mc2MessageBox(data,MissingTitleString,MB_OKCANCEL | MB_ICONWARNING,IDCANCEL);
				if (result1 == IDCANCEL)
				{
					ExitGameOS();
					return (2);		//File not found.  Never returns though!
				}

				logicalPosition = fseek(handle,files[fastFileHandle].pos + files[fastFileHandle].pfe->offset,SEEK_SET);
				result = static_cast<long>(fread(bfr,1,files[fastFileHandle].pfe->size,handle));
				logicalPosition += files[fastFileHandle].pfe->size;
			}

			if (openFailed && (Environment.fullScreen == 0) && alreadyFullScreen)
				EnterFullScreenMode();
		}

		return result;
	}

	return FILE_NOT_OPEN;
}

//---------------------------------------------------------------------------
auto FastFile::tellFast(DWORD fastFileHandle) -> long
{
	if ((fastFileHandle >= 0) && (fastFileHandle < numFiles) && files[fastFileHandle].inuse)
		return files[fastFileHandle].pos;

	return -1;
}

//---------------------------------------------------------------------------
auto FastFile::sizeFast(DWORD fastFileHandle) -> long
{
	if ((fastFileHandle >= 0) && (fastFileHandle < numFiles) && files[fastFileHandle].inuse)
		return files[fastFileHandle].pfe->realSize;

	return -1;
}

//---------------------------------------------------------------------------
auto FastFile::lzSizeFast(DWORD fastFileHandle) -> long
{
	if ((fastFileHandle >= 0) && (fastFileHandle < numFiles) && files[fastFileHandle].inuse)
		return files[fastFileHandle].pfe->size;

	return -1;
}

//---------------------------------------------------------------------------
// The archive writer: create, reserve every row, writeFast once per member, close.

// Writes the records of these rows one after the other, from the place of row `first` in the file's entry table.
long FastFile::writeFileEntries (std::span<const FILE_HANDLE> rows, unsigned int first)
{
	const long place = static_cast<long>(FASTFILE_ENTRY_TABLE_START + first * sizeof(FILEENTRY));
	const auto writeRecord = [this](const FILE_HANDLE& row) { return fwrite(row.pfe, sizeof(FILEENTRY), 1, handle) == 1; };
	const bool written = fseek(handle, place, SEEK_SET) == 0 && std::ranges::all_of(rows, writeRecord);
	return written ? NO_ERR : BAD_WRITE_ERR;
}

// Starts an empty archive: the version word, then a member count of 0 that reserve() replaces.
long FastFile::create (mc2::czstring fName, bool compressed)
{
	if (handle) return FILE_ALREADY_OPEN;	// that archive stays usable, and nothing is created or truncated

	auto path = std::make_unique<char[]>(strlen(fName) + 1);
	strcpy(path.get(), fName);
	handle = fopen(path.get(), "wb");
	if (!isOpen())
		return errno;
	const uint32_t header[] = {FASTFILE_VERSION, 0};
	const bool started = fwrite(header, sizeof(header), 1, handle) == 1;
	if (started)
	{
		fileName = std::move(path);
		compressWrites = compressed;
		logicalPosition = sizeof(header);
		return static_cast<long>(NO_ERR);
	}
	close();
	return static_cast<long>(BAD_WRITE_ERR);
}

// Makes the entry table, zeroed, in memory and in the file; writeFast fills its rows in call order.
long FastFile::reserve (int count)
{
	if (!handle) return FILE_NOT_OPEN;
	if (count < 0 || files)
		return static_cast<long>(BAD_WRITE_ERR);
	// calloc: close() releases the rows and the table with free. numFiles counts the rows close() has to release.
	files = static_cast<FILE_HANDLE*>(calloc(count, sizeof(FILE_HANDLE)));
	if (count && !files)
		return static_cast<long>(BAD_WRITE_ERR);
	for (numFiles = 0; numFiles < static_cast<DWORD>(count); ++numFiles)
	{
		auto* record = static_cast<FILEENTRY*>(calloc(1, sizeof(FILEENTRY)));
		if (!record)
		{
			close();
			return static_cast<long>(BAD_WRITE_ERR);
		}
		files[numFiles].pfe = record;
	}

	const uint32_t storedCount = numFiles;
	const bool counted = fseek(handle, FASTFILE_VERSION_BYTESIZE, SEEK_SET) == 0 && fwrite(&storedCount, sizeof(storedCount), 1, handle) == 1;
	return counted ? writeFileEntries({files, numFiles}, 0) : BAD_WRITE_ERR;
}

// Appends one member and writes the next free row for it. A member that fails leaves the row free.
long FastFile::writeFast (mc2::czstring member, void* buffer, int nbytes)
{
	if (!handle) return FILE_NOT_OPEN;	// before the name or the bytes are looked at
	// Reject state and length before inspecting a possibly absent member name.
	if (nbytes < 0 || writtenEntries >= numFiles) return BAD_WRITE_ERR;
	const std::string_view name(member);
	if (name.size() >= MAX_FILENAME_SIZE)
		return static_cast<long>(BAD_WRITE_ERR);

	FILEENTRY entry{};
	name.copy(entry.name, name.size());
	fst_normalize_loose_key_inplace(entry.name);
	entry.hash = elfHash(entry.name);
	entry.realSize = static_cast<uint32_t>(nbytes);

	// The stored bytes: the caller's own, or their zlib stream, also when that is the longer one.
	const auto* stored = static_cast<const Bytef*>(buffer);
	uLongf storedSize = entry.realSize;
	std::vector<Bytef> packed;
	if (compressWrites)
	{
		storedSize = compressBound(entry.realSize);
		packed.resize(storedSize);
		if (compress(packed.data(), &storedSize, stored, entry.realSize) != Z_OK)
			return static_cast<long>(BAD_WRITE_ERR);
		stored = packed.data();
	}

	// The table keeps offsets and sizes in 32 bits; ftell reports a failure as -1, which does not fit either.
	const long offset = fseek(handle, 0, SEEK_END) == 0 ? ftell(handle) : -1;
	if (!std::in_range<uint32_t>(offset) || !std::in_range<uint32_t>(storedSize))
		return static_cast<long>(BAD_WRITE_ERR);
	if (storedSize && fwrite(stored, storedSize, 1, handle) != 1)
		return static_cast<long>(BAD_WRITE_ERR);
	entry.offset = static_cast<uint32_t>(offset);
	entry.size = static_cast<uint32_t>(storedSize);

	const FILE_HANDLE row{false, 0, &entry};
	const long status = writeFileEntries({&row, 1}, writtenEntries);
	if (status == NO_ERR)
	{
		*files[writtenEntries].pfe = entry;
		++writtenEntries;
	}
	return status;
}

//---------------------------------------------------------------------------
//
// Edit Log
//
//
//---------------------------------------------------------------------------
