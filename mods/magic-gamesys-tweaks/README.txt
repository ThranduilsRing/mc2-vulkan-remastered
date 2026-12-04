2. Game tweakable stuff

It is all in one file: Gamesys.FIT - change this file at your own risk.
	Max visual range is 300 (MaxVisualRange);
	Max weapons range is 250 (MaxWeaponRange);
	Weapon ranges ([WeaponRanges]):
		0 - 80 short,
		 50 -160 medium,
		 80 - 250 long;
	Basic sensor now has range (it was zero in MC2);
	New difficulty settings:
	 Weapons are always at 100% for both player and the AI.
	Player pilots are always at 100%
	AI pilots are:
		Green - 50%,
		Regular - 75%,
		Veteran - 100%,
		 Elite - 125%.

UNPACK TO mc2\data\missions FOLDER

In this repository the file is packaged as the add-on mod folder `mods/magic-gamesys-tweaks/`
(`data/missions/gamesys.fit`). To use it, copy the folder into the `mods/` directory of the install and
enable it in the mod rows of the Game Rules screen (New Campaign), or start the game with
MC2_ACTIVE_MOD=magic-gamesys-tweaks (MC2_MOD_DEPS=<abs path> also works).
