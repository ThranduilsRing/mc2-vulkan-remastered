#pragma once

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

// The mesh loader and the editor describe each asset they write to a provider. This one, the only one on
// every host, takes the calls and records nothing.
inline IProviderEnginePtr CreateProviderEngine(const char*, const char*)
{
    static IProviderEngine provider;
    return &provider;
}
} // namespace Microsoft::Xna::Arm
