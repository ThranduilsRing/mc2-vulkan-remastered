#include "Platform/DataPath.hpp"
#include "mc2_czstring.h"
#include "utils/Image.h"
#include "utils/image_limits.h"
#include <memory>

#include <stdio.h>
#include <cstring>
#include <stdlib.h>
#include <cassert>
#include <SDL3/SDL_stdinc.h>

//#include "math/vec.h"
//#include "system/types.h"
//#include "system/defines.h"




void Image::clear(){
	pixels = nullptr;
	width = height = 0;
	format = FORMAT_NONE;
}

// Pack header tightly
#pragma pack (push, 1)

struct TGAHeader {
	unsigned char  descLen;
	unsigned char  cmapType;
	unsigned char  imageType;
	unsigned short cmapStart;
	unsigned short cmapEntries;
	unsigned char  cmapBits;
	unsigned short xOffset;
	unsigned short yOffset;
	unsigned short width;
	unsigned short height;
	unsigned char  bpp;
	unsigned char  attrib;
};

struct BMPHeader {
	unsigned short bfType;
	unsigned int   bfSize;
	unsigned short bfReserved1;
	unsigned short bfReserved2;
	unsigned int   bfOffBits;
	unsigned int   biSize;
	unsigned int   biWidth;
	unsigned int   biHeight;
	unsigned short biPlanes;
	unsigned short biBitCount;
	unsigned int   biCompression;
	unsigned int   biSizeImage;
	unsigned int   biXPelsPerMeter;
	unsigned int   biYPelsPerMeter;
	unsigned int   biClrUsed;
	unsigned int   biClrImportant;
};
#pragma pack(pop)

enum class TGADataType {
	kNoImageData = 0,
	kUncompressedColorMapped = 1,
	kUncompressedRGB = 2,
	kUncompressedBlackAndWhite = 3,
	kRLEColorMapped = 9,
	kRLERGB = 10,
	kCompressedBlackAndWhite = 11,
	kCompressedColorMappedHuffman = 32,
	kCompressedColorMappedHuffman4PassQuadTree = 33,
};

template <typename DATA_TYPE>
inline void swapChannels(DATA_TYPE *pixels, int nPixels, const int channels, const int ch0, const int ch1){
	do {
		DATA_TYPE tmp = pixels[ch1];
		pixels[ch1] = pixels[ch0];
		pixels[ch0] = tmp;
		pixels += channels;
	} while (--nPixels);
}


static FORMAT getFormatFromBpp(const unsigned int bpp) {
	switch (bpp) {
	case 8:
		return FORMAT_I8;
		break;
	case 16:
		return FORMAT_RGBA8;
		break;
	case 24:
		return FORMAT_RGB8;
		break;
	case 32:
		return FORMAT_RGBA8;
		break;
    default:
        assert(0 && "bad bpp");
        return FORMAT_RGBA8;
	}
}

Image::Image(void)
{
	pixels = nullptr;
	width = height = 0;
	format = FORMAT_NONE;
}

Image::~Image(void)
{
}

unsigned char *Image::create(const FORMAT fmt, const int w, const int h){
	format = fmt;
	width  = w;
	height = h;

	const size_t size = static_cast<size_t>(w) * h * getBytesPerPixel(fmt);
	pixels = std::make_unique_for_overwrite<unsigned char[]>(size);

	return pixels.get();
}

bool Image::loadFromFile(mc2::czstring fileName){
	const char *ext = strrchr(fileName, '.');
	if (ext == nullptr) return false;

	ext++;
	if (SDL_strcasecmp(ext, "tga") == 0)
	{
		return loadTGA(fileName);
	}
	else if (SDL_strcasecmp(ext, "bmp") == 0)
	{
		return loadBMP(fileName);
	}
	else if (SDL_strcasecmp(ext, "jpg") == 0 || SDL_strcasecmp(ext, "jpeg") == 0)
	{
		return loadJPG(fileName);
	}
	else if (SDL_strcasecmp(ext, "png") == 0)
	{
		return loadPNG(fileName);
	}
	return false;
}

bool Image::loadJPG(mc2::czstring fileName)
{
	return loadWIC(fileName);
}

bool Image::loadPNG(mc2::czstring fileName)
{
	return loadWIC(fileName);
}

// Memory-based PNG decode.  The MC2 texture cache (mc2::textures::ready()) stores
// raw file bytes and creates GPU textures later via gos_NewTextureFromMemory;
// that path historically assumed TGA bytes.  The data/defs UI Editor pages
// reference .png art, so the from-memory path needs a PNG decoder too.
bool Image::loadPNG(const unsigned char* mem, size_t len)
{
	return loadWICFromMemory(mem, len);
}

// RLE: type 10 at any supported depth, type 11 (grayscale) only at 8 bpp.
static bool isRleTga(const TGAHeader& header)
{
	if (header.imageType == static_cast<unsigned char>(TGADataType::kRLERGB)) return true;
	return header.imageType == static_cast<unsigned char>(TGADataType::kCompressedBlackAndWhite) && header.bpp == 8;
}

// Pixel bytes a TGA header claims; false for a header the loaders cannot decode safely
// (zero dimension, unsupported depth, or a decoded image over the 1 GiB allocation cap).
static bool tgaPixelBytes(const TGAHeader& header, size_t& bytes)
{
	if (header.width == 0 || header.height == 0) return false;
	if (header.bpp != 8 && header.bpp != 16 && header.bpp != 24 && header.bpp != 32) return false;
	return mc2::image::tgaDecodedBytes(header.width, header.height, header.bpp, bytes);
}

bool Image::loadTGA(mc2::czstring fileName){
	clear();

	FILE *file;

	if ((file = mc2::platform::OpenData(fileName, "rb")) == nullptr) return false;
	return loadTGA(file);
}

bool Image::loadTGA(FILE* file)
{
	TGAHeader header;

	size_t claimedBytes = 0;
	if (fread(&header, sizeof(header), 1, file) != 1 || !tgaPixelBytes(header, claimedBytes)) {
		fclose(file);
		return false;
	}
	// Skip past the description if there's any
	if (header.descLen && fseek(file, header.descLen, SEEK_CUR) != 0) {
		fclose(file);
		return false;
	}

	bool rv = false;
	std::unique_ptr<unsigned char[]> readPixelsOwner;
	unsigned char *readPixels = nullptr;

	if (header.imageType == static_cast<unsigned char>(TGADataType::kUncompressedRGB)) {

		const size_t encodedBytes = static_cast<size_t>(header.width) * header.height * (header.bpp / 8);
		readPixelsOwner = std::make_unique_for_overwrite<unsigned char[]>(encodedBytes);
		readPixels = readPixelsOwner.get();
		if (fread(readPixels, encodedBytes, 1, file) == 1)
			rv = loadTGA(&header, readPixels);
	}
	else if(isRleTga(header)) {

		// A description length past EOF leaves no payload: refuse before the size subtraction can wrap.
		const long fpos = ftell(file);
		long fend = -1;
		if (fpos >= 0 && fseek(file, 0, SEEK_END) == 0) fend = ftell(file);
		if (fend < fpos || fseek(file, fpos, SEEK_SET) != 0) {
			fclose(file);
			return false;
		}
		const size_t fsize = static_cast<size_t>(fend - fpos);

		readPixelsOwner = std::make_unique_for_overwrite<unsigned char[]>(fsize);
		readPixels = readPixelsOwner.get();
		if (fread(readPixels, fsize, 1, file) == 1)
			rv = loadCompressedTGA(&header, readPixels, fsize);
	}

	fclose(file);
	readPixelsOwner.reset();

    return rv;
}

bool Image::loadTGA(const unsigned char* mem, size_t len)
{
    if (!mem || len <= sizeof(TGAHeader)) return false;

	TGAHeader header;

	memcpy(&header, mem, sizeof(header));
    mem += sizeof(header);
    len -= sizeof(header);

	// Skip past the description if there's any
	if (header.descLen) {
        if (len < header.descLen) return false;
        mem += header.descLen;
        len -= header.descLen;
    }

	size_t size = 0;
	if (!tgaPixelBytes(header, size)) return false;

	std::unique_ptr<unsigned char[]> readPixelsOwner;
	unsigned char *readPixels = nullptr;
	bool rv = false;


	if (header.imageType == static_cast<unsigned char>(TGADataType::kUncompressedRGB)) {
		const size_t encodedBytes = static_cast<size_t>(header.width) * header.height * (header.bpp / 8);
		if (len < encodedBytes) return false;
		readPixelsOwner = std::make_unique_for_overwrite<unsigned char[]>(encodedBytes);
		readPixels = readPixelsOwner.get();
		memcpy(readPixels, mem, encodedBytes);
		rv = loadTGA(&header, readPixels);
		readPixelsOwner.reset();
	}
	else if(isRleTga(header)) {
		rv = loadCompressedTGA(&header, mem, len);
	}

    return rv;
}

bool Image::loadTGA(const TGAHeader* header, unsigned char* readPixels)
{
	width  = header->width;
	height = header->height;

	format = getFormatFromBpp(header->bpp);

	const size_t w = static_cast<size_t>(width), h = static_cast<size_t>(height);
	const size_t pixelSize = header->bpp / 8;

	unsigned char *dest, *src = readPixels + w * (h - 1) * pixelSize;

	int x, y;
	switch (header->bpp) {
		case 8:
			pixels = std::make_unique_for_overwrite<unsigned char[]>(w * h);
			dest = pixels.get();
			for (y = 0; y < height; y++){
				memcpy(dest, src, width);
				dest += width;
				src -= width;
			}
			break;
		case 16:
			pixels = std::make_unique_for_overwrite<unsigned char[]>(w * h * 4);
			dest = pixels.get();
			for (y = 0; y < height; y++){
				for (x = 0; x < width; x++){
					unsigned short tempPixel = *(reinterpret_cast<unsigned short *>(src));

					dest[0] = ((tempPixel >> 10) & 0x1F) << 3;
					dest[1] = ((tempPixel >>  5) & 0x1F) << 3;
					dest[2] = ((tempPixel      ) & 0x1F) << 3;
					dest[3] = ((tempPixel >> 15) ? 0xFF : 0);
					dest += 4;
					src += 2;
				}
				src -= 4 * width;
			}
			break;
		case 24:
			pixels = std::make_unique_for_overwrite<unsigned char[]>(w * h * 3);
			dest = pixels.get();
			for (y = 0; y < height; y++){
				for (x = 0; x < width; x++){
					*dest++ = src[2];
					*dest++ = src[1];
					*dest++ = src[0];
					src += 3;
				}
				src -= 6 * width;
			}
			break;
		case 32:
			pixels = std::make_unique_for_overwrite<unsigned char[]>(w * h * 4);
			dest = pixels.get();
			for (y = 0; y < height; y++){
				for (x = 0; x < width; x++){
					*dest++ = src[2];
					*dest++ = src[1];
					*dest++ = src[0];
					*dest++ = src[3];
					src += 4;
				}
				src -= 8 * width;
			}
			break;
	}

	if (header->attrib & 0x20) flip();

	return true;
}


static void mergeBytes(unsigned char *dest, unsigned char *src, int pixelSize)
{
	if (pixelSize == 4) {
		*dest++ = src[2];
		*dest++ = src[1];
		*dest++ = src[0];
		*dest++ = src[3];
	}
	else if (pixelSize == 3) {
		*dest++ = src[2];
		*dest++ = src[1];
		*dest++ = src[0];
	}
	else if (pixelSize == 1) {
		dest[0] = src[0];
	}
	else if (pixelSize == 2) {
		unsigned short tempPixel = *(reinterpret_cast<unsigned short *>(src));
		dest[0] = ((tempPixel >> 10) & 0x1F) << 3;
		dest[1] = ((tempPixel >> 5) & 0x1F) << 3;
		dest[2] = ((tempPixel) & 0x1F) << 3;
		dest[3] = ((tempPixel >> 15) ? 0xFF : 0);
	}
	else {
		assert(0 && "Unsupported pixelSize");
	}
}

bool Image::loadCompressedTGA(const TGAHeader* header, const unsigned char* mem, size_t len) {

	width  = header->width;
	height = header->height;

	format = getFormatFromBpp(header->bpp);

	// pixelSize is the FILE's bytes per pixel (packet stride); outSize is the decoded format's (buffer stride).
	// They differ for 16-bit files, which expand to RGBA8.
	const int pixelSize = header->bpp / 8;
	const size_t outSize = getBytesPerPixel(format);
	unsigned char p[5];
	size_t num_read_pixels = 0;
	size_t offset = 0;
	const size_t num_pixels = static_cast<size_t>(width) * height;

	if (pixelSize < 1 || pixelSize > 4 || num_pixels == 0 || num_pixels * outSize > (size_t{1} << 30)) {
		clear();
		return false;
	}
	pixels = std::make_unique_for_overwrite<unsigned char[]>(num_pixels * outSize);

	while (num_read_pixels < num_pixels) {

		if (len < pixelSize + 1) {
			clear();
			return false;
		}

		memcpy(p, mem + offset, pixelSize + 1);

		len -= pixelSize + 1;
		offset += pixelSize + 1;

		mergeBytes(&(pixels[num_read_pixels * outSize]), &(p[1]), pixelSize);
		num_read_pixels++;

		unsigned int  j = p[0] & 0x7f;
		bool is_rle = p[0] & 0x80;
		if (is_rle) {
			for (unsigned int i = 0; i < j && num_read_pixels < num_pixels; i++) {
				mergeBytes(&(pixels[num_read_pixels * outSize]), &(p[1]), pixelSize);
				num_read_pixels++;
			}
		}
		else {
			for (unsigned int i = 0; i < j && num_read_pixels < num_pixels; i++) {

				if (len < pixelSize) {
					clear();
					return false;
				}
				memcpy(p, mem + offset, pixelSize);
				len -= pixelSize;
				offset += pixelSize;

				mergeBytes(&(pixels[num_read_pixels * outSize]), p, pixelSize);
				num_read_pixels++;
			}
		}
	}

	// RLE packets are decoded in file order; normalize bottom-origin files to top-down.
	if (!(header->attrib & 0x20)) flip();

	return true;
}

bool Image::loadBMP(mc2::czstring fileName){
	clear();

	FILE *file = mc2::platform::OpenData(fileName, "rb");
	if (file == nullptr) return false;

	return loadBMP(file);
}

bool Image::loadBMP(FILE* file)
{
	// Read the header
	BMPHeader header;
	if (fread(&header, sizeof(header), 1, file) != 1 || header.bfType != 0x4D42){
		fclose(file);
		return false;
	}

	// Degenerate dimensions make the row loops run off the buffer (swapChannels
	// and the palette expand are do/while on a zero count). The fields are
	// unsigned, so a negative (top-down) height also lands in the reject range.
	if (header.biWidth == 0 || header.biHeight == 0 || header.biWidth > 65536 || header.biHeight > 65536){
		fclose(file);
		return false;
	}

	// width * height * channels must stay inside the 1 GiB cap (and out of int overflow).
	if (static_cast<unsigned long long>(header.biWidth) * header.biHeight * 4 > (1ull << 30)){
		fclose(file);
		return false;
	}

	width    = header.biWidth;
	height   = header.biHeight;
	const size_t w = static_cast<size_t>(header.biWidth);
	const size_t h = static_cast<size_t>(header.biHeight);

	switch (header.biBitCount){
		case 8: {
			// No support for RLE compressed bitmaps
			if (header.biCompression){
				fclose(file);
				return false;
			}
			format = FORMAT_RGB8;

			// The palette sits between the DIB header and the pixel data, biSize bytes after the file header.
			size_t entries = header.biClrUsed ? header.biClrUsed : 256;
			if (header.biSize < 40 || entries > 256 ||
				fseek(file, 14 + static_cast<long>(header.biSize), SEEK_SET) != 0){
				clear();
				fclose(file);
				return false;
			}
			unsigned char palette[1024] = {};
			if (fread(palette, 4, entries, file) != entries){
				clear();
				fclose(file);
				return false;
			}
			pixels = std::make_unique_for_overwrite<unsigned char[]>(w * h * 3);

			// 8-bit paletted bitmap; rows are padded to four bytes
			const size_t stride = (w + 3) & ~size_t{3};
			if (fseek(file, static_cast<long>(header.bfOffBits), SEEK_SET) != 0){
				clear();
				fclose(file);
				return false;
			}
			auto tmpOwner = std::make_unique_for_overwrite<unsigned char[]>(w);
			unsigned char *tmp = tmpOwner.get();
			for (size_t i = h; i-- > 0;){
				unsigned char *dest = pixels.get() + i * w * 3;
				// the last row may omit its padding
				if (fread(tmp, w, 1, file) != 1 || (i != 0 && stride != w && fseek(file, static_cast<long>(stride - w), SEEK_CUR) != 0)){
					clear();
					fclose(file);
					return false;
				}
				for (size_t x = 0; x < w; x++){
					if (tmp[x] >= entries){
						clear();
						fclose(file);
						return false;
					}
					const unsigned char *src = palette + (static_cast<size_t>(tmp[x]) << 2);
					*dest++ = src[2];
					*dest++ = src[1];
					*dest++ = src[0];
				}
			}
			tmpOwner.reset();
			break;
		}
		case 24:
		case 32: {
			const size_t nChannels = header.biBitCount == 24 ? 3 : 4;
			format = header.biBitCount == 24 ? FORMAT_RGB8 : FORMAT_RGBA8;
			if (fseek(file, static_cast<long>(header.bfOffBits), SEEK_SET) != 0){
				clear();
				fclose(file);
				return false;
			}
			pixels = std::make_unique_for_overwrite<unsigned char[]>(w * h * nChannels);
			const size_t rowBytes = w * nChannels;
			const size_t pad = ((rowBytes + 3) & ~size_t{3}) - rowBytes;
			for (size_t i = h; i-- > 0;){
				unsigned char *dest = pixels.get() + i * rowBytes;
				if (fread(dest, rowBytes, 1, file) != 1){
					clear();
					fclose(file);
					return false;
				}
				swapChannels(dest, static_cast<int>(w), static_cast<int>(nChannels), 0, 2);
				// the last row may omit its padding
				if (pad && i != 0 && fseek(file, static_cast<long>(pad), SEEK_CUR) != 0){
					clear();
					fclose(file);
					return false;
				}
			}
			break;
		}
		default:
			fclose(file);
			return false;
	}

	fclose(file);

	return true;
}


bool Image::flip(){

	int lineWidth = getBytesPerPixel(format) * width;
	auto newPixels = std::make_unique_for_overwrite<unsigned char[]>(lineWidth * height);

	for (int i = 0; i < height; i++){
		memcpy(newPixels.get() + i * lineWidth, pixels.get() + (height - 1 - i) * lineWidth, lineWidth);
	}

	pixels = std::move(newPixels);

	return true;
}
