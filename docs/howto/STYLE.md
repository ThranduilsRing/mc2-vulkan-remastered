# How-to and modding page style

The how-to pages (`docs/howto/`) and the modding pages (`docs/modding*`, `docs/modding/`, `examples/mods/README.md`) follow the house style of the Khronos [Vulkan-Samples](https://github.com/KhronosGroup/Vulkan-Samples) READMEs. One page is one sample. It says what the sample shows and why, shows the result, walks through the real files, and explains how the engine uses them.

## What we take from Khronos

1. **One page, one sample.** Each how-to page is one job with one finished example in `docs/howto/examples/<page>/`, as each Khronos sample is one folder with its own README.
2. **Overview first, result in view.** The page opens with what you will make and why. A screenshot of the result follows, from `images/`, with alt text that says what it shows.
3. **Snippets come from the real files.** Every code, config or csv snippet is copied from a file in the repository or the shipped game, 5 to 20 lines, introduced by a sentence that names the file. `...` marks lines left out. Nothing is made up.
4. **Explain, then show.** Each step says what it does and why, then shows the snippet or the command, then what you should see.
5. **Names in backticks.** Files, folders, csv columns, `mod.json` fields, environment variables, options and log lines are written exactly as the code spells them.
6. **A best-practice summary.** As the Khronos performance samples end with Do / Don't / Debugging, each page ends with the mistakes to avoid and how to find them.
7. **Links stay working.** Pages link to each other relatively. The modkit ships only `docs/howto/`, so a how-to page links to any other document by its full GitHub URL.

## Task page template (every how-to page and every worked example)

```
# <Verb> a <thing>                      title in the imperative: "Add a tree"

<Overview: 2-4 sentences. What you make, what it changes in the game, why you would want it.>

![<what the picture shows>](images/<page>.jpg)

## Requirements                         table: the game (release), Python, extra tools, where you run the commands
## Concepts                             2-5 bullets: the ideas the page introduces, linked to the page that owns each
## Walkthrough                          ### 1. <step>, ### 2. <step> ... each with a lead-in, a real snippet, the expected result
## How it works                         what the engine does with the files; the log lines it prints
## Check it worked                      the exact commands and the log lines or picture that prove it
## Best practices                       **Do**, **Don't**, **Debugging** bullet lists
## Limits                               what is not possible yet, stated plainly
## Verification                         which release and which steps were run and looked at, and which were not
## Related                              other pages and tools
```

A section with nothing to say is left out; the order of the rest does not change. A page may add one reference table (for example the list of rules) right after Concepts. Editor and tool pages use the same template with "Using the tool" in place of "Walkthrough".

## Reference page template (formats, maps, lists)

```
# <Thing> reference
<Overview: what this page is the reference for and who needs it.>
## Concepts
## <Reference sections: tables of fields, columns, variables, with their defaults>
## Examples                             real snippets, as above
## Related
```

## Rules for every page

- **Commands** run in a Windows Command Prompt. Say which folder they run from (the `modkit` folder or the game folder) and write paths that work from there.
- **Prerequisites** name versions: Python 3.14 or newer, Pillow, NumPy, Blender 5.1, as the page needs.
- **Images** live in `docs/howto/images/` (pages in `docs/`: `docs/images/`; an example under `docs/modding/examples/`: its own folder), JPEG or PNG under about 300 KB. A missing picture is a visible `TODO(screenshot): <what it must show>` line, never a broken link.
- **Status is honest.** "Verified" means the steps were run on a release install and the result was looked at. Anything only read in code says so.
- **No machine paths** (`A:/`, `G:/`, user folders) and no lane or agent names: the release guard rejects machine paths in shipped files.
- **Plain words.** Second person, short sentences, no history of how the feature was built.
