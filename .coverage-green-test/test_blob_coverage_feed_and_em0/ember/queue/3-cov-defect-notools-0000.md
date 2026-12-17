<!-- coverage {"files": ["a.h@fb29e5cdf085d75d66d78372dfa972812157cab0", "new.cpp@fb29e5cdf085d75d66d78372dfa972812157cab0", "a.cpp@7acee4e33901966362c6cb46e21e521cefb34247"], "pass": "defect-notools", "required": {"a.cpp": ["3-cov-defect-notools-0000"], "a.h": ["3-cov-defect-notools-0000"], "new.cpp": ["3-cov-defect-notools-0000"]}} -->
You are doing a READ-ONLY defect sweep of one shard of the C++23 / Vulkan remaster of MechCommander 2 (code, tools, scripts, tests, docs, mods).
The text below is the exact content of git origin/main at cf732706d2f8bd9a1c66eb57e150a8493de226e2; every line is prefixed `N|` with its true line number in that file. You have no tools and see only this shard.

RULES
1. OUTPUT FORMAT, one finding per bullet, nothing else except the header line:
   - FILE:LINE-LINE | CLASS | one-line claim | EVIDENCE: "<verbatim quote of the cited line(s)>" | TAG: DEFECT or TAG: QUESTION
   FILE is a path from FILES IN THIS SHARD. LINE-LINE (or a single LINE) is copied ONLY from the `N|` prefixes shown. Never compute or guess a line number.
   EVIDENCE must be a verbatim substring of the cited lines (without the `N|` prefix); a finding whose quote does not appear in the shard is invalid and discarded by a script.
   CLASS is one of: BUG-LOGIC, CRASH-NULL-OOB, LEAK-LIFETIME, RACE, DESYNC-DETERMINISM, ERROR-UNHANDLED, LP64-PORTABILITY, SHADER-UB, SECURITY-INPUT, SCRIPT-BUG (py/sh/cmake: wrong path, unquoted var, wrong exit code, shell injection, data loss), DOC-WRONG (docs/md stating something the code or a command shown contradicts), TEST-VACUOUS.
2. TAG: DEFECT needs a concrete failing trigger and result written in the claim (input or condition -> crash/wrong result/data loss). A DEFECT must be provable from THIS shard plus the CONTEXT-ONLY block alone.
   Anything that depends on code outside the shard (a type, a callee, a caller, a data file) is TAG: QUESTION, carries NO severity, and the claim names the symbol and file to check.
3. No severity words anywhere (no HIGH/MED/LOW). Only DEFECT or QUESTION. A prior audit found about 14% of this model's earlier no-tools findings real (64% false): every HIGH it ever gave was wrong, almost always because a type outside the shard was assumed.
4. Known facts (a claim contradicting these is false): DWORD is 32-bit everywhere; `long` is 32-bit on Win64, 64-bit only on Linux/Mac; File::readLong/writeLong move 4 bytes; GameObjectWatchID is int32_t; gos_srand takes unsigned int;
   many MultiPlayer::add*Chunk senders are stubs returning 0; save structs are size-pinned by static_asserts on Win64; in Vulkan a derivative quad is one primitive so branching on a `flat` input is quad-uniform;
   Apple arm64 `char` is signed; Vulkan is the only renderer; behaviour matching stock MC2 is not a regression; gosASSERT/Assert vanish in release; debug/log/tag-gated/env-gated code and one-off tools are never serious.
5. Before keeping a DEFECT, name to yourself the one fact that would make it false and confirm the shard shows that fact is not so; otherwise make it a QUESTION.
6. Zero findings is a good answer. Do not report naming, formatting, comments, TODOs, dead code or "consider adding a check" without a concrete failure. Docs: only claims that are checkably wrong inside the shard.
7. A file may appear in several chunks (lines a-b); judge only what is shown. Lines ending in [cut] were truncated for size.
8. CONTEXT-ONLY: after the files you may find project-header definitions, line-numbered. They are for understanding types. Never report findings in them; never cite them.

First line exactly: `BULK 3-cov-defect-notools-0000: DEFECT=<n> QUESTION=<n>`. Then the bullets (DEFECTs first), then no prose.

FILES IN THIS SHARD: a.h:1-1, new.cpp:1-1, a.cpp:1-1

===== FILE a.h (lines 1-1) =====
1|int value;

===== FILE new.cpp (lines 1-1) =====
1|int value;

===== FILE a.cpp (lines 1-1) =====
1|int changed;

CONTEXT-ONLY DECLARATIONS: none available.

REVIEW PASS: defect-notools
