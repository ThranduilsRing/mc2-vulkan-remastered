# Change a menu screen

Every menu screen of the game is a FIT text file in the game folder. This page changes the text of one main-menu button, **SOLO MISSION**, to **QUICK BATTLE**, with a plain text editor, and shows where the graphical UI Editor fits in.

![The main menu with the button renamed to QUICK BATTLE](../images/ui-editor-menu-after.jpg)

## Requirements

| What | Detail |
|---|---|
| The game | Release 0.1.2 or later. |
| A text editor | One that keeps line endings, such as Notepad++ or VS Code. Not a word processor. |
| A backup | A copy of the file you edit. |

## Concepts

- **One screen, one FIT file.** The game reads the main menu from `data/defs/ui/packages/default/game/mcl_mm.fit`. Each button is a block with its position, size, art and `visibleText`.
- **The version gate.** `data/defs/ui/PACKAGE.fit` holds the UI package version the game expects. If it does not match, the game falls back to the old screens. Leave it alone.
- **Loose files only.** The game reads these screen files straight from the game folder's `data/defs/`, not through the mod system, so a mod's copy of `mcl_mm.fit` is not used.
- **The UI Editor** (by Methuselas, see `CREDITS.txt`) is a graphical editor for the same files. It is source-only: build it with `ninja ui_editor` from a source checkout. Its **Save Copy** button never overwrites the file it loaded, so you copy the result over the original yourself. This page uses a text editor instead.

## Using the tool

### 1. Back up the file

Copy `data/defs/ui/packages/default/game/mcl_mm.fit` to `mcl_mm.fit.bak` in the same folder.

### 2. Find the button

Open `mcl_mm.fit` and find the line (it is the ninth `visibleText` in the file):

```
    visibleText = "SOLO MISSION"
```

The other main-menu buttons are the lines with `"NEW CAMPAIGN"`, `"LOAD GAME"`, `"MULTIPLAYER"`, `"OPTIONS"`, `"ENCYCLOPEDIA"`, `"EXIT"` and so on.

### 3. Change the text

```
    visibleText = "QUICK BATTLE"
```

Keep the four leading spaces and the quotes. Save the file.

![The main menu before the change, button reading SOLO MISSION](../images/ui-editor-menu-before.jpg)

## How it works

When a screen loads, the game looks for `data/defs/ui/packages/default/game/<screen>.fit` next to `mc2.exe` and draws that file's blocks. The file is read each time the screen loads, so nothing needs rebuilding.

## Check it worked

Start the game. The button on the main menu reads **QUICK BATTLE**.

## Best practices

**Do**
- Keep `mcl_mm.fit.bak`. To undo the change, copy it back over `mcl_mm.fit`.
- Keep your own copy of an edited file: a later game update can replace it.

**Don't**
- Remove a quote or a closing brace. The screen then fails to load; restore the backup.
- Edit a copy under another folder. Only `packages/default/game/` is read for the main menu.
- Edit `PACKAGE.fit`.
- Move buttons without checking other resolutions: layout files such as `buttonlayout1024.fit` sit in the same folder.

**Debugging**
- Start with `set MC2_LOG=1` and `mc2.exe >stderr.log 2>&1`. A screen that fails to load is reported in `stderr.log` with a `[UI-DEFS] page load FAILED` line, and the old screen is drawn instead.

## Limits

- Button text is shown as typed; it is not translated.
- A UI change cannot be shipped as a mod: the screen files are read from the game folder only. Share the edited file and tell people where it goes.

## Verification

- Run on a release install: the backup, the edit and the in-game result (both pictures).
- Read in code, not run: the UI Editor and its **Save Copy**, the loose-files-only rule and the `page load FAILED` line.

## Related

- [package-a-mod.md](../package-a-mod.md): what a mod can carry
- [Editors and tools index](README.md)
