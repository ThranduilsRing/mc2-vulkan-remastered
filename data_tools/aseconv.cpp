// aseconv: converts the .ase meshes and animations named by object .ini files.
// Input is every .ini in -prefix-path, the single file given with -file, or each
// line of a -list file (each line is a search pattern). Loading a mesh makes the
// engine write the binary .tgl/.agl output below -dst-path.

#include "platform_windows.h"
#include "gameos.hpp"
#include "../3rdparty/ARM/Microsoft.Xna.Arm.h"
#include "mclib.h"
#include "common.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace Microsoft::Xna::Arm;

static const char versionStamp[] = "00.05.10.2712";

// Host-side globals the linked engine objects expect to find.
extern bool silentMode;
bool hasGuardBand{};
Camera* eye = NULL;
float MaxMinUV = 8.0f;
static LPCTSTR lpszAppName{"MechCmdr2"};
bool useLOSAngle{};
IProviderEngine* armProvider = NULL;
HWND appWnd = NULL;
FloatHelpPtr globalFloatHelp{};
unsigned long currentFloatHelp{};

// What the command line selected.
constexpr size_t kPathBuf = 1024;
char fileName[kPathBuf];
char listName[kPathBuf];
char prefixPath[kPathBuf];
char dstPath[kPathBuf];

namespace {

// Space separated words; repeated spaces collapse into one separator.
std::vector<std::string> words(const std::string& line) {
    std::vector<std::string> out;
    size_t from = 0;
    while (from < line.size()) {
        size_t stop = line.find(' ', from);
        if (stop == std::string::npos) {
            out.push_back(line.substr(from));
            break;
        }
        out.push_back(line.substr(from, stop - from));
        from = line.find_first_not_of(' ', stop);
        if (from == std::string::npos)
            break;
    }
    return out;
}

// Copies the value that follows the option at args[opt] into out. A value that
// starts with a double quote continues over later words until one contains the
// closing quote. Gives back the index of the last word used.
size_t readValue(const std::vector<std::string>& args, size_t opt, char* out) {
    size_t used = opt + 1;
    if (used >= args.size())
        return opt + 1;
    const std::string& head = args[used];
    if (head.empty() || head[0] != '"') {
        std::strcpy(out, head.c_str());
        return used;
    }
    std::string text = head.substr(1);
    bool done = !text.empty() && text.back() == '"';
    while (!done && used + 1 < args.size()) {
        ++used;
        text += ' ' + args[used];
        done = args[used].find('"') != std::string::npos;
    }
    if (!text.empty())
        text.pop_back(); // drop the closing quote
    std::strcpy(out, text.c_str());
    return used;
}

void parseArguments(const std::string& joined) {
    const std::vector<std::string> args = words(joined.substr(0, 4095));
    for (size_t i = 0; i < args.size(); ++i) {
        const char* opt = args[i].c_str();
        if (S_stricmp(opt, "-file") == 0)
            i = readValue(args, i, fileName);
        else if (S_stricmp(opt, "-list") == 0)
            i = readValue(args, i, listName);
        else if (S_stricmp(opt, "-prefix-path") == 0)
            i = readValue(args, i, prefixPath);
        else if (S_stricmp(opt, "-dst-path") == 0)
            i = readValue(args, i, dstPath);
        // "-arm" is accepted for compatibility and changes nothing.
    }
}

// Lower-cased <prefixPath><stem><suffix>.
std::string inputPath(const char* stem, const char* suffix) {
    char buf[kPathBuf];
    std::snprintf(buf, sizeof(buf), "%s%s%s", prefixPath, stem, suffix);
    S_strlwr(buf);
    return buf;
}

std::string gesturePath(const char* stem, long gesture) {
    return inputPath(stem, MechAnimationNames[gesture]) + ".ase";
}

// Loads one mesh, registering it on the asset as `relation` (with an LOD
// property when lodTag is given). The caller owns the result.
TG_TypeMultiShape* loadShape(IProviderAssetPtr& asset, const char* what, const char* relation,
                             const std::string& path, const char* lodTag) {
    TG_TypeMultiShape* shape = new TG_TypeMultiShape;
    gosASSERT(shape != NULL);
    printf("Processing %s %s\n", what, path.c_str());
    IProviderRelationshipPtr rel = asset->AddRelationship(relation, path.c_str());
    if (lodTag)
        rel->AddProperty("LOD", lodTag);
    shape->LoadTGMultiShapeFromASE(path.c_str(), true, armProvider);
    return shape;
}

// For meshes that exist only to be converted and then dropped.
void convertShapeOnly(IProviderAssetPtr& asset, const char* what, const char* relation,
                      const std::string& path) {
    delete loadShape(asset, what, relation, path, nullptr);
}

void convertAnimation(IProviderAssetPtr& asset, const char* path, TG_TypeMultiShape* target) {
    auto anim = std::make_unique<TG_AnimateShape>();
    printf("Processing Animation %s\n", path);
    asset->AddRelationship("Animation", path);
    anim->LoadTGMultiShapeAnimationFromASE(path, target, true);
}

// Everything one object .ini asks for; returns the ini open error, or NO_ERR.
long convertIni(const WIN32_FIND_DATA& entry) {
    FullPathFileName iniPath;
    iniPath.init(prefixPath, entry.cFileName, "");
    FitIniFile ini;
    long rc = ini.open(iniPath);
    if (rc != NO_ERR)
        return rc;
    IProviderAssetPtr asset = armProvider->OpenAsset(iniPath, AssetType_Physical, ProviderType_Primary);
    asset->AddProperty("Type", "Object Definition");
    asset->AddProperty("Version", "1.0");
    TG_TypeMultiShape* shape = nullptr;
    if (ini.seekBlock("TGLData") == NO_ERR) {
        char name[kPathBuf] = {};
        rc = ini.readIdString("FileName", name, kPathBuf - 1);
        if (rc != NO_ERR) {
            // LOD form: FileName0, FileName1, ... The final name read is also
            // the main shape. The LOD tag stays "00" whatever the index is.
            char key[kPathBuf];
            for (long lod = 0;; ++lod) {
                std::snprintf(key, sizeof(key), "FileName%ld", lod);
                if (ini.readIdString(key, name, kPathBuf - 1) != NO_ERR)
                    break;
                delete shape;
                shape = loadShape(asset, "Main Shape", "LOD Shape", inputPath(name, ".ase"), "00");
            }
        }
        delete shape;
        shape = loadShape(asset, "Main Shape", "Main Shape", inputPath(name, ".ase"), nullptr);
        // The shadow is a separate object so animations never see it.
        if (ini.readIdString("ShadowName", name, kPathBuf - 1) == NO_ERR)
            convertShapeOnly(asset, "Shadow Shape", "Shadow Shape", inputPath(name, ".ase"));
        // Animation:0, Animation:1, ... blocks name the animations explicitly.
        long blocks = 0;
        for (;; ++blocks) {
            char block[kPathBuf];
            std::snprintf(block, sizeof(block), "Animation:%ld", blocks);
            if (ini.seekBlock(block) != NO_ERR)
                break;
            char animName[kPathBuf];
            if (ini.readIdString("AnimationName", animName, kPathBuf - 1) == NO_ERR) {
                FullPathFileName animPath;
                animPath.init(prefixPath, animName, ".ase");
                convertAnimation(asset, animPath, shape);
            }
        }
        // A Gestures0 block without explicit animations marks a mech: its
        // animations and destroyed shapes come from the naming table.
        if (blocks == 0 && ini.seekBlock("Gestures0") == NO_ERR) {
            char stem[MAX_PATH];
            _splitpath(entry.cFileName, NULL, NULL, stem, NULL);
            for (long g = 0; g < MaxGestures; ++g)
                convertAnimation(asset, gesturePath(stem, g).c_str(), shape);
            for (long g = MaxGestures; g < MaxGestures + 2; ++g) {
                delete shape;
                shape = nullptr;
                convertShapeOnly(asset, "Animation", "Destroyed Shape", gesturePath(stem, g));
            }
        }
        if (ini.seekBlock("TGLDamage") == NO_ERR) {
            char damage[kPathBuf];
            if (ini.readIdString("FileName", damage, kPathBuf - 1) == NO_ERR) {
                delete shape;
                shape = loadShape(asset, "Damage Shape", "Damage Shape", inputPath(damage, ".ase"), nullptr);
            }
            if (ini.readIdString("ShadowName", damage, kPathBuf - 1) == NO_ERR)
                convertShapeOnly(asset, "Damage Shadow Shape", "Damage Shadow Shape",
                                 inputPath(damage, ".ase"));
        }
    }
    delete shape;
    asset->Close();
    return NO_ERR;
}

// Runs convertIni over each file matching pattern (every .ini under the prefix
// directory when the pattern is empty). Stops at the first ini that fails to open.
long convertMatching(const char* pattern) {
    char query[kPathBuf];
    if (pattern[0] == '\0')
        std::snprintf(query, sizeof(query), "%s*.ini", prefixPath);
    else
        std::strcpy(query, pattern);
    WIN32_FIND_DATA entry;
    HANDLE search = FindFirstFile(query, &entry);
    if (search == INVALID_HANDLE_VALUE)
        return 0;
    long rc = 0;
    bool more = true;
    while (more && rc == 0) {
        if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            const long one = convertIni(entry);
            if (one != NO_ERR)
                rc = one;
        }
        more = rc == 0 && FindNextFile(search, &entry) != 0;
    }
    FindClose(search);
    return rc;
}

} // namespace

int main(int argc, char** argv) {
    silentMode = true;
    std::memset(fileName, 0, sizeof(fileName));
    std::memset(listName, 0, sizeof(listName));
    std::memset(prefixPath, 0, sizeof(prefixPath));
    std::strcpy(dstPath, "." PATH_SEPARATOR);
    std::string joined;
    for (int i = 0; i < argc; ++i)
        joined += std::string(argv[i]) + ' ';
    parseArguments(joined);
    if (fileName[0] != '\0') {
        // A single input file: its directory is the prefix.
        _splitpath(fileName, nullptr, prefixPath, nullptr, nullptr);
    } else if (prefixPath[0] == '\0') {
        printf("%s <-file file.ase | -prefix-path /path/to/ase/files/> [-dst-path /path/to/output/converted/files/]\n",
               argv[0]);
        return 1;
    }
    // Engine loaders build their output names from tglPath.
    std::strcpy(tglPath, dstPath);
    create_path(dstPath);
    armProvider = CreateProviderEngine("AseConv", versionStamp);
    assert(armProvider);
    if (listName[0] == '\0') {
        convertMatching(fileName);
        return 0;
    }
    File list;
    if (list.open(listName) == NO_ERR) {
        while (!list.eof()) {
            char pattern[kPathBuf];
            list.readLine((MemoryPtr)pattern, kPathBuf);
            if (pattern[0] != 0)
                convertMatching(pattern);
        }
        list.close();
    }
    return 0;
}

void __stdcall UpdateRenderers() {}
void __stdcall DoGameLogic() {}

// The GameOS environment the engine reads while starting up.
void __stdcall GetGameOSEnvironment(const char* CommandLine) {
    (void)CommandLine;
    Environment.applicationName = "MechCmdr2";
    Environment.screenWidth = 640;
    Environment.screenHeight = 480;
    Environment.bitDepth = 16;
    Environment.DoGameLogic = DoGameLogic;
    Environment.UpdateRenderers = UpdateRenderers;
    Environment.version = versionStamp;
    Environment.checkCDForFiles = false;
}
