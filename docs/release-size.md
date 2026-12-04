# Vulkan 0.1 test2 download size

The 26 test2 downloads total **27,673,920,855 bytes (27.674 GB)**. GB below means
one billion bytes. The after column requires a rebuilt release.

| Download category | Archives | Test2 GB | Rebuilt GB |
|---|---:|---:|---:|
| Campaigns | 12 | 17.577 | — |
| Base packs | 4 | 5.423 | — |
| 4× terrain burn-ins | 2 | 2.540 | — |
| Game data | 4 | 1.800 | — |
| Movies | 1 | 0.169 | — |
| Art | 1 | 0.103 | — |
| Engine | 1 | 0.061 | — |
| TGL overlay | 1 | 0.000139 | — |
| **Total** | **26** | **27.674** | **—** |

## Content duplication

Stream SHA-256 over decoded entries of every release ZIP and recursively over
each nested mc2pak. Test2 ships 43 mc2paks and no standalone FST archives.
A mc2pak uses the ZIP central directory for names and record offsets. The game
also resolves names from the stored mc2pak.aliases table. The audit counted
150,237 physical payloads and 16,327 alias rows. ZIP wrappers, pack manifests
and alias tables were excluded from payload duplication statistics. The full
outer ZIP sizes above still include those costs.

The rows below overlap. Same path compares case-folded logical names with
the mod directory prefix stripped. Stored GB is the sum of ZIP member compressed
sizes at the level where each file was hashed. A nested member's stored size
is measured in its mc2pak. Outer ZIP compression, metadata, dependency rules,
and direct filesystem reads affect achievable cuts.

| Comparison | Matching rule | Repeated members | Decoded GB | Stored GB |
|---|---|---:|---:|---:|
| Extra copies anywhere | SHA-256 | 92,363 | 18.104 | 12.214 |
| Extra copies anywhere | Same path + SHA-256 | 61,563 | 16.967 | 11.376 |
| Mod payloads already present in base | SHA-256 | 25,063 | 8.654 | 5.813 |
| Mod payloads already present in base | Same path + SHA-256 | 20,174 | 8.414 | 5.725 |
| Extra copies among mods where at least two mod owners share a digest | SHA-256 | 66,663 | 13.172 | 8.720 |
| Extra copies among mods where at least two mod owners share a digest | Same path + SHA-256 | 53,680 | 12.772 | 8.505 |
| Magic Expansion entries already present in Exodus | SHA-256 | 12,507 | 6.740 | 3.914 |
| Magic Expansion entries already present in Exodus | Same path + SHA-256 | 12,483 | 6.740 | 3.914 |
| Loose payloads also present in the same owner's pack | SHA-256 | 875 | 0.003834 | 0.000759 |
| Loose payloads also present in the same owner's pack | Same path + SHA-256 | 716 | 0.001179 | 0.000328 |

All mc2pak containers account for 17.724 GB of outer ZIP member data. Loose
data/textures alone accounts for 3.157 GB across the ZIPs, including the 4×
overlay. Converted textures can differ at the byte level. The low exact
pack/loose overlap gives no basis for removing a whole loose texture tree.

Same-path, byte-identical loose duplicates include 1.925 GB of WAV, 1.341 GB
of legacy PAK and 0.289 GB of BIK data. The VFS layers the active mod and its
declared dependencies over base content. Exodus and Magic Expansion both
declare mco-compat. Moving their shared members requires preserving each
campaign's lookup winner, provider-specific paths and native filesystem
access. Test2 also has 1.478 GB of BC KTX2 payloads with supercompression
scheme zero before container compression. A lossless KTX2 repack would
compress existing mip payloads with Zstandard and compare decoded block
bytes. The existing pack-level ZIP Zstandard means the 1.478 GB is an
inventory figure.

## Owner options

| Option | Estimated download reduction |
|---|---:|
| Skip the two optional 4× burn-in archives | 2.540 GB |
| Download the campaign archive group separately | 17.577 GB off the initial download |
| Lossy encoding of the test2 loose WAV set | Approximately 1.831 GB before deduplication |

The audio estimate uses all 1,779 loose WAV files, their RIFF byte rates and
data lengths, 48 kb/s for mono, 96 kb/s for multichannel, and 1 KiB per file
for overhead. It excludes codec integration and playback validation. Savings
overlap with identical-file deduplication. The measured burn-in saving
removes the high-resolution overlay and changes the visuals.

## Release source and verification

Test2 was produced from commit 4dba5ddd3. The assigned 12eec0e49 baseline
precedes the campaign bundle, split-pack mounting, and the extended release
ZIP verifier. At audit hand-back the authorized upstream ref still pointed
at that baseline. The baseline asset guard rejected test2 nested packs.
The audited release, its loader, and its packaging must move together for
a rebuilt size, fresh-install validation and mission asset hash comparison.
