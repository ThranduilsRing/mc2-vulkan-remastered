//---------------------------------------------------------------------------
//
// file.h - This file contains the class declaration for File
//
//				The File class simply calls the Windows 32bit file functions.
//				It is purely a wrapper.
//
//				The mmFile Class is a wrapper for the Win32 Memory Mapped
//				file functionality.  It is used exactly the same as above class.
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#ifndef FILE_H
#define FILE_H
//---------------------------------------------------------------------------
// Include files

#ifndef DSTD_H
#include"dstd.h"
#endif

#ifndef DFILE_H
#include"dfile.h"
#endif

#ifndef DFFILE_H
#include"dffile.h"
#endif

#ifndef HEAP_H
#include"heap.h"
#endif

#include<stdlib.h>
#include<stdio.h>
#include <memory>
#include <string>
#include <optional>
#include <span>
#include <string_view>
#include "error_code.h"
#include "mc2_czstring.h"
#include <vector>

//---------------------------------------------------------------------------
// Enums
enum class FileMode
{
	NOMODE = 0,
	READ,
	CREATE,
	MC2_APPEND,
	WRITE,
	RDWRITE
};
using enum FileMode;

enum class FileClass
{
	BASEFILE = 0,
	INIFILE,
	PACKETFILE,
	CSVFILE
};
using enum FileClass;

//---------------------------------------------------------------------------
//Returns 1 if file is on HardDrive and 2 if file is in FastFile
inline constexpr int FILE_NOT_FOUND = 0;
inline constexpr int FILE_ON_DISK = 1;
inline constexpr int FILE_ON_FST = 2;
//---------------------------------------------------------------------------
// Function Declarations
long fileExists(mc2::czstring fName, long destination_mask = FILE_ON_DISK|FILE_ON_FST);
long fileExistsOnCD(mc2::czstring fName);
bool file1OlderThan2(mc2::czstring file1, mc2::czstring file2);
void InitModSearchPaths(mc2::czstring modsRoot);
// No-ops — mod is selected at launcher time. Kept for call-site compat.
void ActivateCampaignMod(mc2::czstring campaignFitName);
void ActivateModForMission(mc2::czstring missionFitKey);
void DeactivateMod();
// Diagnostic: returns owning mod id for a data path, or nullptr if not in mod index.
const char* LookupModOwner(mc2::czstring dataPath);
std::string ModDisplayName(std::string_view modId);
// Root archive supplying this normalized member; empty when absent.
std::string LookupArchivePath(std::string_view dataPath);
// Winning loose provider for metadata/editing. Base fallback is not editable
// while a mod is active; dependency files are never the active editable override.
struct ModFileSource {
    std::optional<std::string> path;
    bool editable = false;
};
ModFileSource ResolveModFileSource(std::string_view dataPath);
// Lower values win; follows the same active/dependency order as File::open.
int LookupModPriority(mc2::czstring dataPath);
// Absolute disk path of the mounted mod file that serves dataPath, or nullptr when no mod owns it.
// For readers that bypass File::open (Assimp, sidecar fopen); see the P2 boundary note in mclib/msl_load.cpp.
const char* LookupModAbsolutePath(std::string_view dataPath);
// Package capabilities: mod.json "capabilities" of the mounted mods (active + dependencies).
bool ModHasCapability(std::string_view modId, std::string_view capability);
bool ModCapabilityMounted(std::string_view capability);
bool ModOwnerHasCapability(std::string_view dataPath, std::string_view capability);
// Archive metadata for a loose override; the normal File::open precedence stays authoritative.
std::vector<unsigned char> ReadArchiveBytes(mc2::czstring dataPath, size_t maxBytes);
// Enumerate mod-indexed .fit files whose key starts with keyPrefix (e.g. "data/defs/text/en_us/").
// Appends absolute paths to out, sorted by filename. Used by MC2Strings to pick up mod text FITs.
using ModFitCallback = void(*)(mc2::czstring absPath, void* userData);
void EnumerateModFitFiles(mc2::czstring keyPrefix, ModFitCallback cb, void* userData);
// Winning VFS keys, including non-FIT icon images; File::open remains authoritative.
void EnumerateModFiles(std::string_view keyPrefix, ModFitCallback cb, void* userData);

//---------------------------------------------------------------------------
// Macro Definitions

inline constexpr int DISK_FULL_ERR = errorCode(0xBADF0001);
inline constexpr int SHARE_ERR = errorCode(0xBADF0002);
inline constexpr int FILE_NOT_FOUND_ERR = errorCode(0xBADF0003);
inline constexpr int PACKET_OUT_OF_RANGE = errorCode(0xBADF0004);
inline constexpr int PACKET_WRONG_SIZE = errorCode(0xBADF0005);
inline constexpr int READ_ONLY_ERR = errorCode(0xBADF0006);
inline constexpr int TOO_MANY_FILES_ERR = errorCode(0xBADF0007);
inline constexpr int READ_PAST_EOF_ERR = errorCode(0xBADF0008);
inline constexpr int INVALID_SEEK_ERR = errorCode(0xBADF0009);
inline constexpr int BAD_WRITE_ERR = errorCode(0xBADF000A);
inline constexpr int BAD_PACKET_VERSION = errorCode(0xBADF000B);
inline constexpr int NO_RAM_FOR_SEEK_TABLE = errorCode(0xBADF000C);
inline constexpr int NO_RAM_FOR_FILENAME = errorCode(0xBADF000D);
inline constexpr int PARENT_NULL = errorCode(0xBADF000E);
inline constexpr int TOO_MANY_CHILDREN = errorCode(0xBADF000F);
inline constexpr int FILE_NOT_OPEN = errorCode(0xBADF0010);
inline constexpr int CANT_WRITE_TO_CHILD = errorCode(0xBADF0011);
inline constexpr int NO_RAM_FOR_CHILD_LIST = errorCode(0xBADF0012);
inline constexpr int MAPPED_WRITE_NOT_SUPPORTED = errorCode(0xBADF0013);
inline constexpr int COULD_NOT_MAP_FILE = errorCode(0xBADF0014);
inline constexpr int FILE_ALREADY_OPEN = errorCode(0xBADF0015); //sebi

//---------------------------------------------------------------------------
//									File
//---------------------------------------------------------------------------
// A File reads from one of three places: a RAM image, a member of an archive, or a loose file on disk (a child is a window into its parent).
// Every read function has one body per place: a fix in one needs the same look at the other two, and tests/unit/test_broken_mod_files.cpp
// runs one script over all three. seekPacket, seekBlock and read report failure ONLY by their return value; on failure the old position stays selected.
class File
{
	// Data Members
	//--------------
	protected:
	
		// The name this file was opened with (lower-cased and slash-folded by open). Empty while closed. A child holds its OWN copy of its
		// parent's name: the parent closing first must not leave a child with a name that no longer exists.
		std::string				m_fileName;
		FileMode				fileMode;
	
		int                     handle;

		FastFilePtr				fastFile;
		long					fastFileHandle;

		unsigned long 			length;
		unsigned long 			logicalPosition;

		unsigned long			bufferResult;

		// The files opened on this one's handle (open(parent, size)). NON-owning: each child closes itself and clears its slot, and the parent's
		// close() closes the children still open, in slot order. The parent must outlive any read made through a child (a child is a view of its
		// parent's handle and RAM image; it keeps its own copy of the name only). One slot per allowed child (open's numChildren), nullptr = free; empty = none allowed.
		std::vector<FilePtr>	m_children;
				
		FilePtr					parent;
		unsigned long			parentOffset;
		unsigned long			physicalLength;

		bool					inRAM;
		// The bytes a RAM file reads (read-only view: writing through it does not compile). It points into m_ownedImage when this file loaded
		// the bytes itself (a FastFile member, or a child read into RAM) and at the caller's buffer after openReadOnly / openWritable;
		// closing never frees a caller's buffer.
		const unsigned char*	fileImage;
		// The same bytes when they may be written: the owned image, or a buffer handed over with openWritable. Null for a read-only borrow,
		// so File::write on it fails with BAD_WRITE_ERR instead of scribbling on the caller's const memory.
		unsigned char*			m_writableImage;
		std::vector<unsigned char>	m_ownedImage;
		bool					m_packedLoose = false;
		// Sticky: set by any write that failed or came up short, or a close the OS refused; cleared by open/create. A save reads it after close().
		bool					m_writeFailed = false;

	public:

		static thread_local unsigned long	lastError;

	// Member Functions
	//------------------
		protected:

			void setup (void);

		public:

			
			File (void);
			~File (void);

			// A copy would close the same descriptor twice and alias the in-RAM image.
			File (const File&) = delete;
			File& operator= (const File&) = delete;

			bool eof (void);

			virtual long open ( mc2::czstring fName, FileMode _mode = READ, long numChildren = 50, bool doNotLower = false);
			// Streaming from a caller's memory. Three byte-view kinds, three types: an owned image (the opens above), a borrowed read-only view
			// (ReadOnlyBytes; open(buffer, length) is that borrow) and a borrowed writable view (WritableBytes, written in place, never grown).
			using ReadOnlyBytes = std::span<const unsigned char>;
			using WritableBytes = std::span<unsigned char>;
			long openReadOnly (ReadOnlyBytes bytes);
			long openWritable (WritableBytes bytes);
			virtual long open( const char* buffer, int bufferLength ); // = openReadOnly

			virtual long create (mc2::czstring fName);
			virtual long createWithCase(mc2::czstring fName ); // don't strlwr for me please!

			virtual void close (void);

			virtual long open (File *_parent, unsigned long fileSize, long numChildren = 50);
			
			// A loose or mod pack (paks/loose.mc2pak, mods/<id>/mod.mc2pak) stands in for the loose tree, so its members read as disk files.
			bool isLoadedFromDisk(void) const { return ((handle != -1) && (fastFile == nullptr)) || m_packedLoose; }

			void deleteFile (void);

			long seek (long pos, long from = SEEK_SET);
			void seekEnd (void);
			void skip (long bytesToSkip);

			long read (unsigned long pos, MemoryPtr buffer, long length);
			long read (MemoryPtr buffer, long length);

			//Used to dig the LZ data directly out of the fastfiles.
			// For textures.
			//long readRAW (unsigned long * &buffer);
			long readRAW (DWORD* &buffer);

			unsigned char readByte (void);
			short readWord (void);
			short readShort (void);
			long readLong (void);
			float readFloat( void );
			// Always 4 bytes in machine order, the width in every shape, animation, packet and save file; 0 when fewer are left.
			int readInt();

			long readString (MemoryPtr buffer);
			long readLine (MemoryPtr buffer, long maxLength);
			long readLineEx (MemoryPtr buffer, long maxLength);

			long write (unsigned long pos, MemoryPtr buffer, long bytes);
			long write (MemoryPtr buffer, size_t bytes);

			long writeByte (unsigned char value);
			long writeWord (short value);
			long writeShort (short value);
			// readInt's counterpart: NO_ERR when all 4 bytes were written, not a byte count.
			auto writeInt(int value) -> long;
			long writeLong (long value);
			long writeFloat (float value);

			long writeString (mc2::czstring buffer);
			long writeLine (char *buffer);

			bool isOpen (void);
			bool writeFailed (void) const { return m_writeFailed; }

			virtual FileClass getFileClass (void)
			{
				return BASEFILE;
			}

			// nullptr while the file is closed. Otherwise a pointer into this object's name: valid until its next open or close, so copy it at once.
			const char* getFilename (void) const;

			unsigned long getLength (void);
			unsigned long fileSize (void);
			unsigned long getNumLines (void);

			unsigned long getLastError (void) {
				return(lastError);
			}

			unsigned long getLogicalPosition (void)
			{
				return logicalPosition;
			}
			
			FilePtr getParent (void)
			{
				return parent;
			}

			FileMode getFileMode (void)
			{
				return(fileMode);
			}
			
			int getFileHandle (void)
			{
				return(handle);
			}

			time_t getFileMTime (void);
			
			long addChild (FilePtr child);
			void removeChild (FilePtr child);

};

//---------------------------------------------------------------------------



//---------------------------------------------------------------------------
#endif

//---------------------------------------------------------------------------
//
// Edit Log
//
//
//---------------------------------------------------------------------------
