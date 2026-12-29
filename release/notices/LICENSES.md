# Licenses of MechCommander 2 Remastered

The project combines work of several origins. Each part keeps its own license.

| Part | What | License |
|---|---|---|
<<<<<<< 13528055328bdc447a165094cd1ec5696ce8c9e6
| Our own code | every source file, script and shader outside `3rdparty/` that is not listed in [microsoft-files.txt](microsoft-files.txt) | MIT ([LICENSE](LICENSE)) |
| Microsoft's MechCommander 2 source release | the files in [microsoft-files.txt](microsoft-files.txt): they came from that release or contain lines of it, also when they were split or renamed | Microsoft Shared Source Limited Permissive License ([EULA.txt](EULA.txt)) |
| Artwork and data of the game | textures, models, sounds, missions, videos and everything made from them | Microsoft's terms, non-commercial only (section 3(A) of [EULA.txt](EULA.txt)) |
=======
| Our own code | the code written for this project: every source file, script and shader outside `3rdparty/` that is not listed in [microsoft-files.txt](microsoft-files.txt) and does not credit another author in its own header | MIT ([LICENSE](LICENSE)) |
| Microsoft's MechCommander 2 source release | the files in [microsoft-files.txt](microsoft-files.txt): they came from that release or contain lines of it, also when they were split or renamed | Microsoft Shared Source Limited Permissive License ([EULA.txt](EULA.txt)) |
| Artwork and data of the game | textures, models, sounds, missions, videos and everything made from them | Microsoft's terms, non-commercial only (section 3(A) of [EULA.txt](EULA.txt)) |
| Attributed ABL source | both `corebrain.abx` scripts: `tools/mc2_import/shims/corebrain.abx` (the MCO corebrain, credited to the MC2 dev team and Magic) and `mods/magic-brain-1.45/data/missions/corebrain.abx` (Magic's FixABL 1.45 Magic Brain Library) | they keep their credits and the rights of their authors; shipped with attribution and, for Magic's content, with permission ([THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt)) |
>>>>>>> e497f3cc572c16729dc31c59ff9d25190336817a
| Community content | campaigns, 'Mechs, models | belongs to its makers ([CREDITS.txt](CREDITS.txt)); used with credit, non-commercial |
| Libraries | `3rdparty/`, bundled DLLs | their own ([THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)) |

The project started from alariq's port of the game, which is under the GPLv3. Versions up to 0.2.1
contained code of that port and stay under those terms. Its code has since been replaced by our own.
Thank you, alariq: without that port there would be no Remaster.

New contributions are MIT. A change to a file listed in microsoft-files.txt is under that file's license.

## Maintainer guidance: public redistribution of the combined work

> This is maintainer guidance summarizing the license texts in this repo. It
> is **not legal advice**; when in doubt, read [EULA.txt](EULA.txt) and
> [LICENSE](LICENSE) directly.

What the Microsoft Shared Source Limited Permissive License (EULA.txt)
grants and requires, stated conservatively:

- **Code**: §2(A) grants a royalty-free license to reproduce the software,
  prepare derivative works, and distribute the software or derivative works.
  This is what permits this repo and its release builds to exist publicly.
- **Art Assets**: §3(A) is the key restriction — there are **no rights to
  commercially distribute any artwork from the game**; Art Assets may be
  used, reproduced, and distributed on a **non-commercial basis only**. The
  release gamedata/art/movies zips contain Art Assets, so all public releases
  of this project must remain non-commercial (no selling, no paywalling).
- **Trademarks**: §3(B) grants no rights to Microsoft's name, logo, or
  trademarks — do not brand distributions in a way that implies Microsoft
  endorsement.
- **Notices**: §3(D) requires retaining all copyright, patent, trademark,
  and attribution notices present in the software.
- **Source vs. binary**: §3(E) — source-form distribution of the covered code
  is permitted **only under this same license, with a complete copy of the
  license included** (this is why EULA.txt is in the repo and in every
  release zip); compiled/object-form distribution must be under a license
  that complies with this license.
- **Warranty**: §3(F) — as-is, no warranties.

In practice: give the source and the release packages away free of charge, with EULA.txt and LICENSE
inside and all notices intact. Selling them is ruled out by the terms of the artwork.

## Third-party: libplum

- **libplum 0.6.0** (tag `v0.6.0`, commit `e4be508aad4297b190498c7e26552e0f495a9aa1`, https://github.com/paullouisageneau/libplum),
  Copyright (c) Paul-Louis Ageneau. Licence: Mozilla Public License 2.0, full text in `3rdparty/libplum/LICENSE`.
- Use: asks the home router for a UDP port (UPnP, NAT-PMP, PCP) so two players behind routers can reach each other.
- The sources are unchanged in `3rdparty/libplum/` (only `src/`, `include/`, `cmake/`, `CMakeLists.txt`, `LICENSE`, `README.md`),
  built as a static library. MPL-2.0 file-level terms: those files stay under MPL-2.0 and their source stays available here;
  the rest of the game is not covered by it.
