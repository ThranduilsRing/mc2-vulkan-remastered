#pragma once

#if defined(LINUX_BUILD)

namespace Microsoft::Xna::Arm
{
enum AssetType { AssetType_Physical = 1, AssetType_Virtual };
enum ProviderType { ProviderType_Primary, ProviderType_Secondary };

struct IProviderRelationship
{
    void AddProperty(const char*, const char*) {}
};
using IProviderRelationshipPtr = IProviderRelationship*;

struct IProviderAsset
{
    void AddProperty(const char*, const char*) {}

    IProviderRelationshipPtr AddRelationship(const char*, const char*)
    {
        return &relationship;
    }

    void Close() {}

private:
    IProviderRelationship relationship;
};
using IProviderAssetPtr = IProviderAsset*;

struct IProviderEngine
{
    IProviderAssetPtr OpenAsset(const char*, AssetType, ProviderType) { return &asset; }

private:
    IProviderAsset asset;
};
using IProviderEnginePtr = IProviderEngine*;

// The editor uses the same metadata calls on hosts without the COM provider.
inline IProviderEnginePtr CreateProviderEngine(const char*, const char*)
{
    static IProviderEngine provider;
    return &provider;
}
} // namespace Microsoft::Xna::Arm

#else

#include <comdef.h>

namespace Microsoft
{
	namespace Xna
	{
		namespace Arm
		{
			#import "Microsoft.Xna.Arm.tlb" no_namespace

			inline IProviderEnginePtr CreateProviderEngine(const char *toolName, const char *toolVersion)
			{
				IComFactory *factory = NULL;

				HRESULT hr = CoCreateInstance(__uuidof(ComFactory),
										  NULL,
										  CLSCTX_INPROC_SERVER,
										  __uuidof(IComFactory),
										  reinterpret_cast<void **>(&factory));

				if (FAILED(hr))
					return NULL;

				IProviderEnginePtr provider = factory->Create(toolName, toolVersion);

				factory->Release();

				return provider;
			}
		}
	}
}


#endif // LINUX_BUILD
