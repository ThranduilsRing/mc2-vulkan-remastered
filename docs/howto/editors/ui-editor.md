# How do I change a menu screen or button?

Goal: change the text on one main-menu button and see it in game.

Status: the file edit and the in-game result are **verified by doing**. The graphical UI Editor is **not shipped** in the release, so it is **from code reading, not performed**.

## You need

- The released game, 0.1.2 or later.
- A plain text editor that keeps line endings (Notepad++, VS Code). Do not use a word processor.
- A backup of the file you edit.

## What it edits

Every menu and in-mission screen is a FIT text file. The game reads these files first:

```
data/defs/ui/packages/default/game/<screen>.fit
```

The main menu is `mcl_mm.fit`. Each button is a block with its position, size, art and `visibleText`. The file `data/defs/ui/PACKAGE.fit` holds the UI version gate. Leave it alone.

The UI Editor (by Methuselas, see CREDITS.txt) is a graphical editor for these same files. It is built from source with `ninja ui_editor`. Its **Save Copy** never overwrites the source file, so you copy the result in yourself. This page uses a text editor instead.

## Worked example: rename "SOLO MISSION"

1. Copy `data/defs/ui/packages/default/game/mcl_mm.fit` to `mcl_mm.fit.bak` in the same folder.
2. Open `mcl_mm.fit`. Find the line:

   ```
       visibleText = "SOLO MISSION"
   ```

3. Change it to:

   ```
       visibleText = "QUICK BATTLE"
   ```

4. Save the file. Keep the four leading spaces and the quotes.
5. Start the game and look at the main menu.

Before:

![Main menu button reading SOLO MISSION](../images/ui-editor-menu-before.jpg)

## Check it worked

The button now reads QUICK BATTLE.

![Main menu button reading QUICK BATTLE](../images/ui-editor-menu-after.jpg)

The game picks the change up on the next start. It reads the file when the screen loads, so you do not need to rebuild anything.

## Revert

Copy `mcl_mm.fit.bak` back over `mcl_mm.fit`.

## Common mistakes

- Removing a quote or a closing brace. The screen then fails to load. Restore the backup.
- Editing a copy in the wrong folder. Only the `packages/default/game` path is read first.
- Changing positions without checking the other resolutions. Layout files such as `buttonlayout1024.fit` also exist per resolution.
- Editing the version gate in `PACKAGE.fit`.

## Limits

- Button text is not translated. The text you type is shown as is.
- Packaging a UI change as a mod is not covered here. See [package-a-mod.md](../package-a-mod.md).
- A game update can overwrite your edited file. Keep your copy.

Back to the [editors index](README.md).
