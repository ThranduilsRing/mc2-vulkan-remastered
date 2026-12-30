//---------------------------------------------------------------------------
//
// Packet.cpp -- File contains the actual code for the Packet File class
//
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

//---------------------------------------------------------------------------
// Include Files
#ifndef PACKET_H
#include"packet.h"
#endif

#ifndef HEAP_H
#include"heap.h"
#endif

#ifndef LZ_H
#include"lz.h"
#endif

#include "mc2_czstring.h"
#include <algorithm>
#include <cstdlib>
#include <zlib.h>

#include <gameos.hpp>

#include "../GameOS/gameos/utils/mc2log.h"
#include "packet_exact.h"
//---------------------------------------------------------------------------
extern thread_local MemoryPtr 	LZPacketBuffer;
extern thread_local unsigned int LZPacketBufferSize;

namespace
{
	constexpr unsigned int kMaxUnpackedBytes = 64u * 1024u * 1024u;
	constexpr int kTableStart = 8;			// version word + first-offset word
	constexpr int kNoOffset = ~0;			// what readPacketOffset reports for an index outside the table

	// The shared inflate scratch buffer: allocated on first use and grown to hold
	// the largest packed packet seen so far.
	bool ensureInflateScratch(int neededBytes)
	{
		if (!LZPacketBuffer)
		{
			LZPacketBuffer = static_cast<MemoryPtr>(std::malloc(LZPacketBufferSize));
			gosASSERT(LZPacketBuffer);
		}
		if (static_cast<int>(LZPacketBufferSize) < neededBytes)
		{
			LZPacketBufferSize = neededBytes;
			std::free(LZPacketBuffer);
			LZPacketBuffer = static_cast<MemoryPtr>(std::malloc(LZPacketBufferSize));
			gosASSERT(LZPacketBuffer);
		}
		return LZPacketBuffer != nullptr;
	}

	bool isCompressedType(int type)
	{
		return type == STORAGE_TYPE_LZD || type == STORAGE_TYPE_ZLIB;
	}
}
//---------------------------------------------------------------------------
// class PacketFile
void PacketFile::clear()
{
	currentPacket = -1;
	packetSize = 0;
	packetBase = 0;
	numPackets = 0;
	m_seekTable.clear();
	m_ends.clear();
	m_endsBuilt = false;
}

//---------------------------------------------------------------------------
void PacketFile::atClose()
{
	if (isOpen() && fileMode != READ)
	{
		// Walk the table from the back: a null entry takes the start of the
		// entry after it as its own offset, so every entry has an end bound.
		unsigned int nextStart = static_cast<unsigned int>(getLength());
		const bool inMemory = !m_seekTable.empty();
		currentPacket = numPackets;

		while (--currentPacket >= 0)
		{
			unsigned int entry;
			if (inMemory)
			{
				entry = m_seekTable[currentPacket];
			}
			else
			{
				seek(TABLE_ENTRY(currentPacket));
				entry = static_cast<unsigned int>(readInt());
			}

			if (GetPacketType(entry) != STORAGE_TYPE_NUL)
			{
				nextStart = GetPacketOffset(entry);
				continue;
			}

			const int patched = SetPacketType(nextStart, STORAGE_TYPE_NUL);
			if (inMemory)
			{
				m_seekTable[currentPacket] = patched;
			}
			else
			{
				seek(TABLE_ENTRY(currentPacket));
				writeInt(patched);
			}
		}

		if (inMemory)
		{
			seek(2 * sizeof(int));
			write(MemoryPtr(m_seekTable.data()), numPackets * sizeof(int));
		}

		if (usesCheckSum)
		{
			const unsigned int sum = checkSumFile();
			seek(0);
			writeInt(sum);
		}
	}

	clear();
}

//---------------------------------------------------------------------------
int PacketFile::checkSumFile()
{
	// Sum of every byte after the leading checksum word, as an unsigned wrap.
	const uint32_t savedPosition = logicalPosition;
	const unsigned int total = fileSize();
	seek(4);

	MemoryPtr bytes = static_cast<MemoryPtr>(std::malloc(total));
	read(bytes, total);

	unsigned int sum = 0;
	for (unsigned int i = 4; i < total; ++i)
		sum += bytes[i - 4];

	std::free(bytes);
	seek(savedPosition);
	return static_cast<int>(sum);
}

//---------------------------------------------------------------------------
long PacketFile::afterOpen (void)
{
	m_ends.clear();
	m_endsBuilt = false;
	if (fileMode == READ && getLength() < 8)
		return PACKET_OUT_OF_RANGE;

	if (!numPackets && getLength() >= 8)
	{
		const unsigned int firstWord = static_cast<unsigned int>(readInt());

		// A leading version word means no checksum; anything else must be one.
		const bool plainVersion = (firstWord == PACKET_FILE_VERSION) && !usesCheckSum;
		if (!plainVersion && static_cast<unsigned int>(checkSumFile()) != firstWord)
			return PACKET_OUT_OF_RANGE;

		const int tableEnd = readInt();
		numPackets = static_cast<int>(tableEnd / sizeof(unsigned int)) - 2;

		// The count comes from the file and sizes the seek table: it must describe a table that fits in the file (a mod packet file with a bad
		// header used to overrun the table or fail an assert).
		const bool tableFits = tableEnd >= kTableStart && (tableEnd % 4) == 0 && numPackets >= 0 &&
			kTableStart + 4LL * numPackets <= static_cast<long long>(getLength());
		if (!tableFits)
		{
			// One line per process: a mod with many bad packet files must not flood the log, and a malformed file never stops the game.
			MC2_LOG_ONCE(Io, Error, "[PACKET_HEADER_BAD] file={} packets={} bytes={} (the header claims more packets than the file holds; rejected)",
				m_fileName.c_str(), numPackets, static_cast<int>(getLength()));
			numPackets = 0;
			return PACKET_OUT_OF_RANGE;
		}
	}

	currentPacket = -1;

	if ((fileMode == READ || fileMode == RDWRITE) && numPackets > 0 && m_seekTable.empty())
	{
		const size_t tableBytes = numPackets * sizeof(int);
		m_seekTable.resize(numPackets);
		seek(2 * sizeof(int));
		if (static_cast<size_t>(read(MemoryPtr(m_seekTable.data()), static_cast<long>(tableBytes))) != tableBytes)
			return PACKET_OUT_OF_RANGE;

		for (const auto entry : m_seekTable)
		{
			// Editors leave unused entries at zero and may write packets
			// out of order. Validate the selected interval in seekPacket.
			const int where = GetPacketOffset(entry);
			const bool bad = where && (where < kTableStart + 4 * numPackets || static_cast<unsigned long>(where) > getLength());
			if (bad)
			{
				numPackets = 0;
				m_seekTable.clear();
				return PACKET_OUT_OF_RANGE;
			}
		}
	}

	return NO_ERR;
}

//---------------------------------------------------------------------------
PacketFile::PacketFile (void)
{
	usesCheckSum = FALSE;
	clear();
}

//---------------------------------------------------------------------------
PacketFile::~PacketFile (void)
{
	close();
}

//---------------------------------------------------------------------------
long PacketFile::open (mc2::czstring fName, FileMode _mode, long numChild, bool doNotLower)
{
	const long rc = File::open(fName, _mode, numChild, doNotLower);
	return (rc != NO_ERR) ? rc : afterOpen();
}

//---------------------------------------------------------------------------
long PacketFile::open (FilePtr _parent, unsigned long fileSize, long numChild)
{
	const long rc = File::open(_parent, fileSize, numChild);
	return (rc != NO_ERR) ? rc : afterOpen();
}

//---------------------------------------------------------------------------
long PacketFile::create (mc2::czstring fName)
{
	const long rc = File::create(fName);
	return (rc != NO_ERR) ? rc : afterOpen();
}

long PacketFile::createWithCase(mc2::czstring fName )
{
	const long rc = File::open(fName, CREATE, 50, true);
	return (rc != NO_ERR) ? rc : afterOpen();
}

//---------------------------------------------------------------------------
void PacketFile::close()
{
	atClose();
	File::close();
}

//---------------------------------------------------------------------------
auto PacketFile::readPacketOffset(int packet, int* lastType) -> int
{
	// A negative index must not reach the seek table.
	if (packet < 0 || packet >= numPackets)
		return kNoOffset;

	unsigned int entry = static_cast<unsigned int>(kNoOffset);
	if (static_cast<size_t>(packet) < m_seekTable.size())
		entry = m_seekTable[packet];

	if (lastType)
		*lastType = GetPacketType(entry);
	return GetPacketOffset(entry);
}

//---------------------------------------------------------------------------
auto PacketFile::readPacket(int packet, unsigned char* buffer) -> int
{
	if (packet == -1)
		packet = currentPacket;
	if (seekPacket(packet) != NO_ERR)
		return 0;

	const int type = getStorageType();
	if (type == STORAGE_TYPE_RAW || type == STORAGE_TYPE_FWF)
	{
		seek(packetBase);
		return read(buffer, packetSize);
	}

	if (type == STORAGE_TYPE_HF)
		STOP(("Tried to read a Huffman Compressed Packet.  No Longer Supported!!"));

	if (!isCompressedType(type))
		return 0;

	// Both compressed kinds store a length word, then the packed bytes.
	const int packedBytes = packetSize - static_cast<int>(sizeof(unsigned int));
	seek(packetBase + static_cast<long>(sizeof(unsigned int)));
	if (!ensureInflateScratch(packetSize))
		return 0;
	read(LZPacketBuffer, packedBytes);

	if (type == STORAGE_TYPE_LZD)
	{
		const long got = static_cast<long>(LZDecomp(buffer, LZPacketBuffer, packedBytes, packetUnpackedSize));
		if (got != packetUnpackedSize)
		{
			SPEW(("PACKET", "LZDecomp size mismatch: expected %d, got %ld", packetUnpackedSize, got));
			return 0;
		}
		return got;
	}

	// zlib: the output length passed in is the expected size, so a short or long stream both fail.
	unsigned long outLength = packetUnpackedSize;
	const int zrc = uncompress(buffer, &outLength, LZPacketBuffer, packedBytes);
	if (zrc != Z_OK || outLength != packetUnpackedSize)
		return 0;
	return static_cast<int>(outLength);
}

//---------------------------------------------------------------------------
auto PacketFile::seekPacket(int packet) -> int
{
	// A negative index is a plain range error (no STOP): it used to fall through to
	// seekTable[packet], an out-of-bounds read.
	if (packet < 0)
		return PACKET_OUT_OF_RANGE;
	if (packet >= numPackets)
	{
		static int s_oobCount = 0;
		++s_oobCount;
		if (s_oobCount == 1 || s_oobCount % 100 == 0)
			STOP(("[PACKET_OOB] packet=%d maxPackets=%d count=%d file=%s\n", packet, numPackets, s_oobCount, getFilename() ? getFilename() : "?"));
		return PACKET_OUT_OF_RANGE;
	}

	const int start = readPacketOffset(packet, &packetType);

	currentPacket = -1;
	packetUnpackedSize = 0;

	// A null entry has no payload. Editors may leave it at zero.
	if (getStorageType() == STORAGE_TYPE_NUL)
	{
		packetSize = 0;
		packetBase = 0;
		currentPacket = packet;
		return NO_ERR;
	}

	// Physical order need not equal packet number order. The nearest greater
	// non-null start bounds this payload, including out-of-order editor writes.
	int end = getLength();
	if (fileMode == READ)
	{
		// The table cannot change while the file is read: sort its offsets once instead of scanning the whole directory per seek.
		if (!m_endsBuilt)
		{
			m_ends.clear();
			for (const auto entry : m_seekTable)
			{
				const int other = GetPacketOffset(entry);
				if (GetPacketType(entry) != STORAGE_TYPE_NUL && other < end)
					m_ends.push_back(other);
			}
			std::sort(m_ends.begin(), m_ends.end());
			m_ends.erase(std::unique(m_ends.begin(), m_ends.end()), m_ends.end());
			m_endsBuilt = true;
		}
		const auto next = std::upper_bound(m_ends.begin(), m_ends.end(), start);
		if (next != m_ends.end())
			end = *next;
	}
	else
	{
		for (const auto entry : m_seekTable)
		{
			const int other = GetPacketOffset(entry);
			if (GetPacketType(entry) != STORAGE_TYPE_NUL && other > start && other < end)
				end = other;
		}
	}

	if (start < kTableStart + 4 * numPackets || end < start || static_cast<unsigned long>(end) > getLength())
		return PACKET_OUT_OF_RANGE;

	packetSize = end - start;
	packetBase = start;
	seek(packetBase);

	switch (getStorageType())
	{
		case STORAGE_TYPE_LZD:
		case STORAGE_TYPE_ZLIB:
		{
			// The first word of a compressed packet is its unpacked length.
			if (packetSize < 4)
				return PACKET_OUT_OF_RANGE;
			packetUnpackedSize = static_cast<unsigned int>(readInt());
			if (static_cast<unsigned int>(packetUnpackedSize) > kMaxUnpackedBytes)
			{
				packetUnpackedSize = 0;
				return PACKET_OUT_OF_RANGE;
			}
			break;
		}

		case STORAGE_TYPE_RAW:
			packetUnpackedSize = packetSize;
			break;

		case STORAGE_TYPE_NUL:
			packetUnpackedSize = 0;
			break;

		default:
			return BAD_PACKET_VERSION;
	}

	if (start <= 0)
		return PACKET_OUT_OF_RANGE;
	currentPacket = packet;
	return NO_ERR;
}

//---------------------------------------------------------------------------
void PacketFile::operator ++ (void)
{
	currentPacket = std::min(currentPacket + 1, numPackets - 1);
	seekPacket(currentPacket);
}

//---------------------------------------------------------------------------
void PacketFile::operator -- (void)
{
	currentPacket = std::max(currentPacket - 1, 0);
	seekPacket(currentPacket);
}

//---------------------------------------------------------------------------
auto PacketFile::reserve(unsigned int count, bool useCheckSum) -> void
{
	// Only a fresh file is set up; a file that already has packets is left alone.
	// Call before the first write to a newly created file.
	if (numPackets)
		return;

	usesCheckSum = useCheckSum;
	numPackets = count;

	const int tableEnd = TABLE_ENTRY(numPackets);
	writeInt(static_cast<int>(PACKET_FILE_VERSION));
	writeInt(tableEnd);

	// A writer fills the file front to back, so keep the table in memory and
	// flush it once at close; that is much faster than patching the file.
	// The directory goes to the file in one write now; close writes it again with the null entries repaired.
	if (m_seekTable.empty() && numPackets > 0)
	{
		m_seekTable.assign(numPackets, SetPacketType(tableEnd, STORAGE_TYPE_NUL));
		write(MemoryPtr(m_seekTable.data()), numPackets * sizeof(int));
	}
	else
	{
		for (unsigned int i = 0; i < count; ++i)
			writeInt(SetPacketType(tableEnd, STORAGE_TYPE_NUL));
	}
}

//---------------------------------------------------------------------------
auto PacketFile::writePacket(int packet, MemoryPtr buffer, unsigned int nbytes, unsigned char pType) -> int
{
	// Appends the packet at the end of the file and records its start in the
	// table. It cannot replace an existing packet; the two-argument overload
	// does that, for a payload of identical size.
	const bool wantsPacking = (pType == ANY_PACKET_TYPE) || isCompressedType(pType);
	MemoryPtr scratch = nullptr;
	if (wantsPacking)
	{
		const size_t room = std::max<size_t>(size_t{nbytes} * 2, 4096);
		if (m_packScratch.size() < room)
			m_packScratch.resize(room);
		scratch = m_packScratch.data();
	}

	gosASSERT((packet >= 0) && (packet < numPackets));

	packetBase = getLength();
	currentPacket = packet;
	packetSize = packetUnpackedSize = nbytes;

	if (wantsPacking)
	{
		if (pType == ANY_PACKET_TYPE)
			pType = STORAGE_TYPE_RAW;

		// zlib only; older LZ packets stay readable but are never written.
		unsigned long packedLength = std::max<unsigned int>(nbytes << 1, 4096u);
		const unsigned int zrc = compress2(scratch, &packedLength, buffer, nbytes, Z_DEFAULT_COMPRESSION);
		if (zrc != Z_OK)
			STOP(("Unable to write packet %d to file %s.  Error %d", packet, m_fileName.c_str(), zrc));
		// The round trip (decode and compare) is checked by the packet tests, not on every save.

		if (isCompressedType(pType) || packedLength < nbytes)
		{
			pType = STORAGE_TYPE_ZLIB;
			packetSize = packedLength;
		}
	}

	packetType = pType;
	seek(packetBase);

	int result;
	if (packetType == STORAGE_TYPE_ZLIB)
	{
		writeInt(static_cast<int>(packetUnpackedSize));
		result = write(scratch, packetSize);
	}
	else
	{
		result = write(buffer, packetSize);
	}

	const bool inMemory = !m_seekTable.empty();
	const int mine = SetPacketType(packetBase, packetType);
	if (inMemory)
	{
		m_seekTable[packet] = mine;
	}
	else
	{
		seek(TABLE_ENTRY(packet));
		writeInt(mine);
	}

	// The entries after this one are marked null at the new end of file, so a
	// reader can bound this packet until the next one is written. The in-memory
	// table stops one entry short of the last (long-standing; atClose repairs
	// the null entries when the file is closed).
	// The in-memory table needs no markers: only the entries written so far bound a payload, and atClose
	// gives every remaining null entry its end then.
	if (!inMemory)
	{
		const int endMarker = SetPacketType(getLength(), STORAGE_TYPE_NUL);
		for (int next = packet + 1; next < numPackets; ++next)
			writeInt(endMarker);
	}

	return result;
}

//---------------------------------------------------------------------------
auto PacketFile::writePacket(int packet, MemoryPtr buffer) -> int
{
	// Overwrites the packet in place. The new payload must be exactly the old
	// size and the packet must be stored uncompressed.
	if (packet < 0 || packet >= numPackets)
		return 0;

	seekPacket(packet);

	if (packetType == STORAGE_TYPE_LZD || packetType == STORAGE_TYPE_HF || packetType == STORAGE_TYPE_ZLIB)
		return PACKET_WRONG_SIZE;

	const int written = write(buffer, packetSize);
	return (written == packetUnpackedSize) ? NO_ERR : BAD_WRITE_ERR;
}

//---------------------------------------------------------------------------
bool mc2::pak::readExact (PacketFile& file, long index, void* dst, std::size_t bytes, std::string_view what)
{
	// A missing packet is malformed content too, so it is checked here instead of reaching seekPacket's out-of-range STOP.
	const bool present = (index >= 0) && (index < file.getNumPackets());
	const int size = (present && file.seekPacket(index) == NO_ERR) ? file.getPacketSize() : -1;
	if (size < 0 || static_cast<std::size_t>(size) != bytes)
	{
		MC2_LOG(Io, Error, "pak: {} packet {} is {} bytes, expected {}; it is not loaded", what, index, size, bytes);
		return false;
	}
	if (file.readPacket(index, static_cast<unsigned char*>(dst)) != size)
	{
		MC2_LOG(Io, Error, "pak: {} packet {} did not decode to {} bytes; it is not loaded", what, index, bytes);
		return false;
	}
	return true;
}

