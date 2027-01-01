READ ME FIRST - this update is NOT the game
============================================

This zip (mc2-update-*.zip) only holds the files that changed since the
base game. On its own, mc2.exe will not start: Windows will say that a
DLL (for example SDL3.dll) is missing. Nothing is broken.

Do this first:

1) Extract the base game zips into a new, empty folder, all of them:
   mc2-base-pt1.zip and mc2-base-pt2.zip (see INSTALL.txt).
2) Only then extract this update into the SAME folder and let it
   replace the files that exist.
3) Start mc2.exe from that folder.

If you already extracted this update somewhere else, extract the base
zips into a new, empty folder, then extract this update into it again,
LAST: a base zip extracted over the update puts the old mc2.exe back.
INSTALL.txt next to this file has the full steps.

If the game was updated from its own UPDATE button and the new version does not start, run
.mc2-update\X.Y.Z\mc2_updater.exe --game "<game folder>" --version X.Y.Z --undo (X.Y.Z is the new version) to put the old files back; it works for updates made by version 0.2.5 or later, until the new version has reached its main menu once.
