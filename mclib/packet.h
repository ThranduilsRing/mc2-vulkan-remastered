//---------------------------------------------------------------------------
//
// Packet.h -- File contains the header for the Packet File class
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#ifndef PACKET_H
#define PACKET_H
#include "mc2_czstring.h"
#include <type_traits>
//---------------------------------------------------------------------------
// Include Files

#ifndef DPACKET_H
#include"dpacket.h"
#endif

#ifndef FILE_H
#include"file.h"
#endif

#ifndef LZ_H
#include"lz.h"
#endif

//---------------------------------------------------------------------------
// Macro Definitions

inline constexpr unsigned int PACKET_FILE_VERSION = 0xFEEDFACE;
inline constexpr unsigned int NEW_PACKET_FLAG = 0xFEEDFACE;

// 3 bits of type info

inline constexpr long STORAGE_TYPE_RAW = 0x00L;
inline constexpr long STORAGE_TYPE_FWF = 0x01L; // file within file
inline constexpr long STORAGE_TYPE_LZD = 0x02L; // LZ Compressed Packet
inline constexpr long STORAGE_TYPE_HF = 0x03L; // Huffman Compressed Packet
inline constexpr long STORAGE_TYPE_ZLIB = 0x04L; // zLib Compressed Packet
inline constexpr long STORAGE_TYPE_NUL = 0x07L; // NULL packet.

inline constexpr int TYPE_SHIFT = 29; // Bit position of masked type
#define DEFAULT_PACKET_TYPE			STORAGE_TYPE_RAW
inline constexpr int ANY_PACKET_TYPE = 0x07;
inline constexpr long OFFSET_MASK = ((1L << TYPE_SHIFT) - 1L);

#define GetPacketType(offset) 		((static_cast<unsigned int>(offset))>>TYPE_SHIFT)
#define GetPacketOffset(offset)		(offset&OFFSET_MASK)
#define SetPacketType(offset,type)	((offset)+(static_cast<int>((type))<<TYPE_SHIFT))

#define TABLE_ENTRY(p) ((2+p)<<2)	// ((1+p)*sizeof(long))

//---------------------------------------------------------------------------
// Structure and Class Definitions

//---------------------------------------------------------------------------
class PacketFile : public File
{
	//Data Members
	//-------------
	protected:
		int numPackets = 0;
		// The packet selected last, by seekPacket, readPacket or writePacket.
		int currentPacket = -1;						// -1: none
		int packetBase = 0;							// file offset
		int packetSize = 0;							// stored bytes; on reading, with the 4-byte length word of a compressed packet
		int packetUnpackedSize = 0;
		int packetType = STORAGE_TYPE_NUL;			// one of the STORAGE_TYPE_ values

		// Packet offsets and storage types, one int per packet, kept in memory while the file is open for reading or being written start to finish.
		// Empty means each entry is read from and written to the file directly.
		std::vector<int> m_seekTable;

		// Read-only files: the sorted distinct physical offsets of the non-null entries, built on the first seek (a payload ends where the next starts).
		// Dropped on clear, open and close; a file that is written never uses it.
		std::vector<int> m_ends;
		bool m_endsBuilt = false;

		// Compression output kept between writePacket calls.
		std::vector<unsigned char> m_packScratch;

		bool usesCheckSum;

	//Member Functions
	//-----------------
	protected:
		void clear (void);
		void atClose (void);
		long afterOpen (void);

	public:

		PacketFile (void);
		~PacketFile (void);
		
		virtual long open (mc2::czstring fName, FileMode _mode = READ, long numChildren = 50, bool doNotLower = false);
		virtual long open (FilePtr _parent, unsigned long fileSize, long numChildren = 50);
		
		virtual long create (mc2::czstring fName);
		virtual long createWithCase(mc2::czstring fName ); // don't strlwr for me please!
		virtual void close (void);

		void forceUseCheckSum (void)
		{
			usesCheckSum = TRUE;
		}

		int readPacketOffset (int packet, int *lastType = nullptr);

		// Selects a packet and loads its sizes and type: NO_ERR, PACKET_OUT_OF_RANGE or BAD_PACKET_VERSION.
		auto seekPacket(int packet) -> int;
		// Selects a packet (-1: keep the selected one) and unpacks it into dest, which needs getPacketSize() bytes.
		// Returns the bytes delivered, 0 for a missing, null or undecodable packet.
		int readPacket(int packet, unsigned char* dest);

		void operator ++ (void);
		void operator -- (void);
		
		int getNumPackets() const { return numPackets; }
		int getCurrentPacket() const { return currentPacket; }
		int getStorageType() const { return packetType; }
		int getPacketSize() const { return packetUnpackedSize; }
		int getPackedPacketSize() const { return packetSize; }

		virtual FileClass getFileClass (void)
		{
			return PACKETFILE;
		}

		// The sum of every byte after the leading checksum word, modulo 2^32. The file position is kept.
		int checkSumFile();

		//-------------------------------------------
		// Functions to Write Packet Files

		// Call once on a newly created file, before the first write. A file that already has packets is left alone.
		void reserve(unsigned int count, bool useCheckSum = false);

		// Appends a packet and records it in the table. ANY_PACKET_TYPE compresses when that is shorter. Returns the payload
		// bytes stored, without a compressed packet's length word. The bytes must be writable: they are unpacked into again as a check.
		int writePacket(int packet, MemoryPtr buffer, unsigned int nbytes, unsigned char pType = ANY_PACKET_TYPE);
		// Overwrites a raw packet in place with exactly its old size: NO_ERR, PACKET_WRONG_SIZE for a compressed packet,
		// BAD_WRITE_ERR for a short write, 0 for an index outside the file.
		auto writePacket(int packet, MemoryPtr buffer) -> int;
		// Appends one value's own bytes. By value, because the version above writes into the memory it is given.
		template <typename Value>
		int writePacket(int packet, Value value, unsigned char pType = ANY_PACKET_TYPE)
		{
			static_assert(std::is_trivially_copyable_v<Value> && !std::is_pointer_v<Value>, "a value packet holds the value's own bytes");
			return writePacket(packet, reinterpret_cast<MemoryPtr>(&value), sizeof(value), pType);
		}
};


//---------------------------------------------------------------------------
#endif

//---------------------------------------------------------------------------
//
// Edit Log
//
// $Log: packetfile.h $
// Revision 1.1  1995/08/09 17:38:22  fsavage
// Initial revision
//
//
//---------------------------------------------------------------------------

