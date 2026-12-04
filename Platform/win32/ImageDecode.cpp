#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include "utils/Image.h"
#include <cstring>
#include <memory>

bool Image::loadWICFromMemory(const unsigned char* mem, size_t len)
{
	clear();

	if (!mem || len == 0)
		return false;

	HRESULT comInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	const bool shouldUninitializeCom = SUCCEEDED(comInit);
	if (comInit == RPC_E_CHANGED_MODE)
		comInit = S_OK;

	if (FAILED(comInit))
		return false;

	IWICImagingFactory* factory = nullptr;
	IWICStream* stream = nullptr;
	IWICBitmapDecoder* decoder = nullptr;
	IWICBitmapFrameDecode* frame = nullptr;
	IWICFormatConverter* converter = nullptr;

	bool ok = false;

	HRESULT hr = CoCreateInstance(
		CLSID_WICImagingFactory,
		nullptr,
		CLSCTX_INPROC_SERVER,
		IID_PPV_ARGS(&factory));

	if (SUCCEEDED(hr))
		hr = factory->CreateStream(&stream);

	if (SUCCEEDED(hr))
		hr = stream->InitializeFromMemory(
			const_cast<BYTE*>(reinterpret_cast<const BYTE*>(mem)),
			static_cast<DWORD>(len));

	if (SUCCEEDED(hr))
		hr = factory->CreateDecoderFromStream(
			stream,
			nullptr,
			WICDecodeMetadataCacheOnLoad,
			&decoder);

	if (SUCCEEDED(hr))
		hr = decoder->GetFrame(0, &frame);

	UINT decodedWidth = 0;
	UINT decodedHeight = 0;
	if (SUCCEEDED(hr))
		hr = frame->GetSize(&decodedWidth, &decodedHeight);

	if (SUCCEEDED(hr))
		hr = factory->CreateFormatConverter(&converter);

	if (SUCCEEDED(hr))
		hr = converter->Initialize(
		frame,
		GUID_WICPixelFormat32bppRGBA,
		WICBitmapDitherTypeNone,
		nullptr,
		0.0,
		WICBitmapPaletteTypeCustom);

	if (SUCCEEDED(hr) && decodedWidth > 0 && decodedHeight > 0)
	{
		const UINT stride = decodedWidth * 4;
		const UINT imageBytes = stride * decodedHeight;
		auto decodedPixelsOwner = std::make_unique_for_overwrite<unsigned char[]>(imageBytes);
		unsigned char* decodedPixels = decodedPixelsOwner.get();

		hr = converter->CopyPixels(nullptr, stride, imageBytes, decodedPixels);
		if (SUCCEEDED(hr))
		{
			pixels = std::move(decodedPixelsOwner);
			width = decodedWidth;
			height = decodedHeight;
			format = FORMAT_RGBA8;
			ok = true;
		}
		else
		{
			decodedPixelsOwner.reset();
		}
	}

	if (converter) converter->Release();
	if (frame) frame->Release();
	if (decoder) decoder->Release();
	if (stream) stream->Release();
	if (factory) factory->Release();

	if (shouldUninitializeCom)
		CoUninitialize();

	return ok;
}

bool Image::loadWIC(mc2::czstring fileName)
{
	clear();

	if (!fileName || !fileName[0])
		return false;

	int wideLength = MultiByteToWideChar(CP_UTF8, 0, fileName, -1, nullptr, 0);
	UINT codePage = CP_UTF8;
	if (wideLength <= 0)
	{
		codePage = CP_ACP;
		wideLength = MultiByteToWideChar(codePage, 0, fileName, -1, nullptr, 0);
	}

	if (wideLength <= 0)
		return false;

	auto wideFileNameOwner = std::make_unique_for_overwrite<wchar_t[]>(wideLength);
	wchar_t* wideFileName = wideFileNameOwner.get();
	if (MultiByteToWideChar(codePage, 0, fileName, -1, wideFileName, wideLength) <= 0)
	{
		wideFileNameOwner.reset();
		return false;
	}

	HRESULT comInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	const bool shouldUninitializeCom = SUCCEEDED(comInit);
	if (comInit == RPC_E_CHANGED_MODE)
		comInit = S_OK;

	if (FAILED(comInit))
	{
		wideFileNameOwner.reset();
		return false;
	}

	IWICImagingFactory* factory = nullptr;
	IWICBitmapDecoder* decoder = nullptr;
	IWICBitmapFrameDecode* frame = nullptr;
	IWICFormatConverter* converter = nullptr;

	bool ok = false;

	HRESULT hr = CoCreateInstance(
		CLSID_WICImagingFactory,
		nullptr,
		CLSCTX_INPROC_SERVER,
		IID_PPV_ARGS(&factory));

	if (SUCCEEDED(hr))
		hr = factory->CreateDecoderFromFilename(
		wideFileName,
		nullptr,
		GENERIC_READ,
		WICDecodeMetadataCacheOnLoad,
		&decoder);

	if (SUCCEEDED(hr))
		hr = decoder->GetFrame(0, &frame);

	UINT decodedWidth = 0;
	UINT decodedHeight = 0;
	if (SUCCEEDED(hr))
		hr = frame->GetSize(&decodedWidth, &decodedHeight);

	if (SUCCEEDED(hr))
		hr = factory->CreateFormatConverter(&converter);

	if (SUCCEEDED(hr))
		hr = converter->Initialize(
		frame,
		GUID_WICPixelFormat32bppRGBA,
		WICBitmapDitherTypeNone,
		nullptr,
		0.0,
		WICBitmapPaletteTypeCustom);

	if (SUCCEEDED(hr) && decodedWidth > 0 && decodedHeight > 0)
	{
		const UINT stride = decodedWidth * 4;
		const UINT imageBytes = stride * decodedHeight;
		auto decodedPixelsOwner = std::make_unique_for_overwrite<unsigned char[]>(imageBytes);
		unsigned char* decodedPixels = decodedPixelsOwner.get();

		hr = converter->CopyPixels(nullptr, stride, imageBytes, decodedPixels);
		if (SUCCEEDED(hr))
		{
			pixels = std::move(decodedPixelsOwner);
			width = decodedWidth;
			height = decodedHeight;
			format = FORMAT_RGBA8;
			ok = true;
		}
		else
		{
			decodedPixelsOwner.reset();
		}
	}

	if (converter) converter->Release();
	if (frame) frame->Release();
	if (decoder) decoder->Release();
	if (factory) factory->Release();

	if (shouldUninitializeCom)
		CoUninitialize();

	wideFileNameOwner.reset();
	return ok;
}
