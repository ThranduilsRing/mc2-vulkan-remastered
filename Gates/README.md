# Gates

The typed gate table: every `MC2_*` environment variable the engine reads is a row in `gate_table.cpp`, and code reads it by registered name.

- Read: `gate::get<"MC2_X">()` (`gate.h`); a name that is not in the table does not compile.
- Regenerate the derived files and check the table: `py -3 tools/gate_gen.py --write`, then `py -3 tools/gate_gen.py --check --rebuild` (maintainers' tool; not in this repository).

## Adding a gate

1. Add the row to `gate_rows_*.inc` and `Gates/gate_table.json`, and read it with `gate::get<"MC2_X">()`.
2. Maintainers: `py -3 tools/gate_gen.py --write`, then `--check --rebuild`; commit the generated files (`Gates/own/MC2_X.h`, `docs/flags.auto.yaml`) with the row, the JSON and the readers.
3. Without the maintainers' tools (the generator is not in this repository): send the row and the read, and say in the pull request that the generated files are missing; a maintainer generates them.

A switch is a temporary off-button for a risky change: features ship ON.

Only `gate_table.cpp` and the readers recompile. A read without the include does not compile, and the message names the header.

`gate_index.gen.h`, the shared index, is part of nearly half of all objects, so new gates stay out of it and nothing is folded back into it. It changes only when a gate it lists is removed or changes kind, rule or tokens. A branch made before `Gates/own/` existed still merges: its gate goes in the shared index.

## Setting a gate from a test driver or tool

Do not set a gate with a string literal (`_putenv("MC2_X=1")`, `setenv("MC2_X", ...)`): no registry check sees the name, so a rename or a retired row leaves the driver silently setting nothing.
Use `gate::ScopedOverride` (`gate_cold.h`):

```cpp
{
    gate::ScopedOverride<"MC2_SSAO"> ssao("1");   // name checked against the table at compile time
    spawnChild();                                  // the child inherits MC2_SSAO=1
}                                                  // previous value (or "unset") restored, gate cache cleared
```

- The change is made in the process environment, so child processes started inside the scope inherit it.
- The constructor and the destructor both drop the gate's cached value, so `gate::get<>()` in the same process sees the new text at once.
- `nullptr` or `""` clears the variable for the scope (the Windows CRT cannot hold an empty value).
- Scopes nest and unwind in reverse order. Single-threaded phases only, the same contract as `gate::invalidate()`.
- `ScopedEnv(name, value)` is the untyped base; use it only where the name is a runtime string.
