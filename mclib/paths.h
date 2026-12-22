// Copyright (C) Microsoft Corporation. All rights reserved.

#ifndef PATHS_H
#define PATHS_H

extern char savePath[1280];
extern char saveTempPath[];
extern char missionPath[];
extern char campaignPath[];
extern char profilePath[];
extern char warriorPath[];
extern char transcriptsPath[sizeof(savePath)];

extern char artPath[];
extern char interfacePath[];
extern char fontPath[];
extern char palettePath[];
extern char texturePath[];

extern char terrainPath[];
extern char tilePath[];
extern char tile90Path[];
extern char objectPath[];
extern char shapesPath[];
extern char spritePath[];
extern char cameraPath[];
extern char tglPath[];
extern char effectsPath[];

extern char soundPath[];
extern char moviePath[];
extern char CDsoundPath[];
extern char CDspritePath[];
extern char CDmoviePath[];
extern char directXPath[];

// The string form can be concatenated with adjacent string literals.
#if defined(LINUX_BUILD)
#define PATH_SEPARATOR "/"
#else
#define PATH_SEPARATOR "\\"
#endif

inline constexpr char PATH_SEPARATOR_AS_CHAR = PATH_SEPARATOR[0];

#endif // PATHS_H
