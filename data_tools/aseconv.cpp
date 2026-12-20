//===========================================================================//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

// aseconv: for every object .ini in a directory (or the one named with -file,
// or each line of a -list file) load the .ase meshes and animations it refers
// to, which makes the engine write the binary .tgl/.agl files into -dst-path.

#include "platform_windows.h"
#include "gameos.hpp"

static const char versionStamp[1024] = "00.05.10.2712";

#include "../3rdparty/ARM/Microsoft.Xna.Arm.h"
using namespace Microsoft::Xna::Arm;

#include "mclib.h"

#include "common.hpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

// NS3: gosResourceHandle defined in mclib/utilities.cpp (engine boundary).
// NS3: effectStream defined in mclib/txmmgr.cpp (engine boundary).
// NS3: justResaveAllMaps defined in mclib/terrain.cpp (engine boundary).
// NS3: BaseVertexColor defined in mclib/quad.cpp (engine boundary).
// NS3: systemHeap defined in mclib/heap.cpp (engine boundary).
// NS3: gosFontScale defined in mclib/floathelp.cpp (engine boundary).
// NS3: fastFiles/numFastFiles/maxFastFiles defined in mclib/fastfile.cpp (engine boundary).
// NS3: ObjectTextureSize, reloadBounds, theClipper defined in mclib/bdactor.cpp (engine boundary).
// NS3: gosFontHandle defined in mclib/floathelp.cpp (engine boundary).

extern char CDInstallPath[];
extern bool silentMode;
extern HGOSFONT3D FontHandle;

// Engine-linked globals the renderer and mclib objects expect from the host.
bool hasGuardBand = false;
Camera* eye = NULL;
float MaxMinUV = 8.0f;
static LPCTSTR lpszAppName = "MechCmdr2";
bool useLOSAngle = false;
IProviderEngine* armProvider = NULL;
HWND appWnd = NULL;
FloatHelpPtr globalFloatHelp = NULL;
unsigned long currentFloatHelp = 0;

// Command-line state.
char fileName[1024];
char listName[1024];
char prefixPath[1024];
char dstPath[1024];
static bool createARM = false;

namespace {

constexpr size_t kPathBuf = 1024;

// Splits a command line on spaces; a run of spaces is one separator.
std::vector<std::string> splitOnSpaces(const std::string& text)
{
	std::vector<std::string> tokens;
	size_t pos = 0;
	while (pos < text.size()) {
		const size_t end = text.find(' ', pos);
		if (end == std::string::npos) {
			tokens.push_back(text.substr(pos));
			break;
		}
		tokens.push_back(text.substr(pos, end - pos));
		pos = text.find_first_not_of(' ', end);
		if (pos == std::string::npos)
			break;
	}
	return tokens;
}

// Reads the value after the option at tokens[at] into dest. A value opened
// with a double quote runs over following tokens up to the one holding the
// closing quote. Returns the index of the last token consumed.
size_t takeOptionValue(const std::vector<std::string>& tokens, size_t at, char* dest)
{
	size_t last = at + 1;
	if (last >= tokens.size())
		return at + 1;

	const std::string& first = tokens[last];
	if (first.empty() || first[0] != '"') {
		std::strcpy(dest, first.c_str());
		return last;
	}

	std::string value = first.substr(1);
	bool closed = !value.empty() && value.back() == '"';
	while (!closed && last + 1 < tokens.size()) {
		++last;
		value += ' ';
		value += tokens[last];
		closed = tokens[last].find('"') != std::string::npos;
	}
	if (!value.empty())
		value.pop_back(); // the closing quote
	std::strcpy(dest, value.c_str());
	return last;
}

void applyCommandLine(const std::string& commandLine)
{
	const std::vector<std::string> tokens = splitOnSpaces(commandLine.substr(0, 4095));
	size_t i = 0;
	while (i < tokens.size()) {
		const char* word = tokens[i].c_str();
		if (S_stricmp(word, "-file") == 0)
			i = takeOptionValue(tokens, i, fileName);
		else if (S_stricmp(word, "-list") == 0)
			i = takeOptionValue(tokens, i, listName);
		else if (S_stricmp(word, "-prefix-path") == 0)
			i = takeOptionValue(tokens, i, prefixPath);
		else if (S_stricmp(word, "-dst-path") == 0)
			i = takeOptionValue(tokens, i, dstPath);
		else if (S_stricmp(word, "-arm") == 0)
			createARM = true;
		++i;
	}
}

// <prefixPath><name>.ase in lower case.
std::string asePathFor(const char* name)
{
	char path[kPathBuf];
	std::snprintf(path, sizeof(path), "%s%s%s", prefixPath, name, ".ase");
	S_strlwr(path);
	return path;
}

std::string mechAnimPath(const char* baseName, long index)
{
	char path[kPathBuf];
	std::snprintf(path, sizeof(path), "%s%s%s.ase", prefixPath, baseName, MechAnimationNames[index]);
	S_strlwr(path);
	return path;
}

// Loads one mesh and records it on the ini asset under the given relationship.
// The caller owns the returned shape.
TG_TypeMultiShape* loadMesh(IProviderAssetPtr& asset, const char* label, const char* relation,
	const std::string& asePath, const char* lodTag)
{
	TG_TypeMultiShape* mesh = new TG_TypeMultiShape;
	gosASSERT(mesh != NULL);

	printf("Processing %s %s\n", label, asePath.c_str());

	IProviderRelationshipPtr link = asset->AddRelationship(relation, asePath.c_str());
	if (lodTag)
		link->AddProperty("LOD", lodTag);

	mesh->LoadTGMultiShapeFromASE(asePath.c_str(), true, armProvider);
	return mesh;
}

void loadAndDiscardMesh(IProviderAssetPtr& asset, const char* label, const char* relation,
	const std::string& asePath)
{
	delete loadMesh(asset, label, relation, asePath, nullptr);
}

void loadAnimation(IProviderAssetPtr& asset, const char* asePath, TG_TypeMultiShape* owner)
{
	TG_AnimateShape* anim = new TG_AnimateShape;
	gosASSERT(anim != NULL);

	printf("Processing Animation %s\n", asePath);

	asset->AddRelationship("Animation", asePath);
	anim->LoadTGMultiShapeAnimationFromASE(asePath, owner, true);
	delete anim;
}

// Handles everything one object .ini asks for. Returns the ini open error, if any.
long convertObjectIni(const WIN32_FIND_DATA& found)
{
	FullPathFileName iniName;
	iniName.init(prefixPath, found.cFileName, "");

	FitIniFile ini;
	long status = ini.open(iniName);
	if (status != NO_ERR)
		return status;

	IProviderAssetPtr asset = armProvider->OpenAsset(iniName, AssetType_Physical, ProviderType_Primary);
	asset->AddProperty("Type", "Object Definition");
	asset->AddProperty("Version", "1.0");

	TG_TypeMultiShape* shape = NULL;

	if (ini.seekBlock("TGLData") == NO_ERR) {
		char name[kPathBuf] = {};
		status = ini.readIdString("FileName", name, kPathBuf - 1);
		if (status != NO_ERR) {
			// Level-of-detail form: FileName0, FileName1, ... The last one
			// read stays in `name` and is also the main shape below.
			long lod = 0;
			char key[kPathBuf];
			std::snprintf(key, sizeof(key), "FileName%ld", lod);
			status = ini.readIdString(key, name, kPathBuf - 1);
			while (status == NO_ERR) {
				delete shape;
				// The LOD tag is always "00": the engine's file naming ignores the index.
				shape = loadMesh(asset, "Main Shape", "LOD Shape", asePathFor(name), "00");
				++lod;
				std::snprintf(key, sizeof(key), "FileName%ld", lod);
				status = ini.readIdString(key, name, kPathBuf - 1);
			}
		}

		delete shape;
		shape = loadMesh(asset, "Main Shape", "Main Shape", asePathFor(name), nullptr);

		// The shadow mesh gets its own object so animation never touches it.
		if (ini.readIdString("ShadowName", name, kPathBuf - 1) == NO_ERR)
			loadAndDiscardMesh(asset, "Shadow Shape", "Shadow Shape", asePathFor(name));

		// Explicit animation blocks: Animation:0, Animation:1, ...
		long animCount = 0;
		char block[kPathBuf];
		std::snprintf(block, sizeof(block), "Animation:%ld", animCount);
		status = ini.seekBlock(block);
		while (status == NO_ERR) {
			char animName[kPathBuf];
			status = ini.readIdString("AnimationName", animName, kPathBuf - 1);
			if (status == NO_ERR) {
				FullPathFileName animPath;
				animPath.init(prefixPath, animName, ".ase");
				loadAnimation(asset, animPath, shape);
			}
			++animCount;
			std::snprintf(block, sizeof(block), "Animation:%ld", animCount);
			status = ini.seekBlock(block);
		}

		// No animation blocks but a Gestures0 block: this is a mech, whose
		// animations and destroyed shapes follow the naming table.
		if (animCount == 0 && ini.seekBlock("Gestures0") == NO_ERR) {
			char base[MAX_PATH];
			_splitpath(found.cFileName, NULL, NULL, base, NULL);

			for (long g = 0; g < MaxGestures; ++g)
				loadAnimation(asset, mechAnimPath(base, g).c_str(), shape);

			for (long g = MaxGestures; g < MaxGestures + 2; ++g) {
				delete shape;
				shape = NULL;
				loadAndDiscardMesh(asset, "Animation", "Destroyed Shape", mechAnimPath(base, g));
			}
		}

		if (ini.seekBlock("TGLDamage") == NO_ERR) {
			char damageName[kPathBuf];
			status = ini.readIdString("FileName", damageName, kPathBuf - 1);
			if (status == NO_ERR) {
				delete shape;
				shape = loadMesh(asset, "Damage Shape", "Damage Shape", asePathFor(damageName), nullptr);
			}
			if (ini.readIdString("ShadowName", damageName, kPathBuf - 1) == NO_ERR)
				loadAndDiscardMesh(asset, "Damage Shadow Shape", "Damage Shadow Shape", asePathFor(damageName));
		}
	}

	delete shape;
	asset->Close();
	return NO_ERR;
}

// Converts every .ini matched by `pattern` (the prefix directory's *.ini when empty).
long convertAll(const char* pattern)
{
	char search[kPathBuf];
	if (pattern[0] == '\0')
		std::snprintf(search, sizeof(search), "%s*.ini", prefixPath);
	else
		std::strcpy(search, pattern);

	WIN32_FIND_DATA found;
	HANDLE handle = FindFirstFile(search, &found);
	if (handle == INVALID_HANDLE_VALUE)
		return 0;

	do {
		if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
			continue;
		const long status = convertObjectIni(found);
		if (status != NO_ERR) {
			FindClose(handle);
			return status;
		}
	} while (FindNextFile(handle, &found) != 0);

	FindClose(handle);
	return 0;
}

void printUsage(const char* program)
{
	printf("%s <-file file.ase | -prefix-path /path/to/ase/files/> [-dst-path /path/to/output/converted/files/]\n", program);
}

} // namespace

int main(int argc, char** argv)
{
	silentMode = true;

	std::memset(fileName, 0, sizeof(fileName));
	std::memset(listName, 0, sizeof(listName));
	std::memset(prefixPath, 0, sizeof(prefixPath));
	std::strcpy(dstPath, "." PATH_SEPARATOR);

	std::string commandLine;
	for (int i = 0; i < argc; ++i) {
		commandLine += argv[i];
		commandLine += ' ';
	}
	applyCommandLine(commandLine);

	// -file names one input; its directory becomes the prefix.
	if (fileName[0] != '\0') {
		_splitpath(fileName, nullptr, prefixPath, nullptr, nullptr);
	} else if (prefixPath[0] == '\0') {
		printUsage(argv[0]);
		return 1;
	}

	// The engine loaders compose their output file names from tglPath.
	std::strcpy(tglPath, dstPath);
	create_path(dstPath);

	armProvider = CreateProviderEngine("AseConv", versionStamp);
	assert(armProvider);

	if (listName[0] == '\0') {
		convertAll(fileName);
		return 0;
	}

	File list;
	if (list.open(listName) == NO_ERR) {
		while (!list.eof()) {
			char line[kPathBuf];
			list.readLine((MemoryPtr)line, kPathBuf);
			if (line[0] != 0)
				convertAll(line);
		}
		list.close();
	}
	return 0;
}

void __stdcall UpdateRenderers() { }
void __stdcall DoGameLogic() { }

// Fills the GameOS environment the engine reads at start-up.
void __stdcall GetGameOSEnvironment(const char* CommandLine)
{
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
