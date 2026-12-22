"""Directory input identities shared by the audit hook and pass-cache lookup."""

import hashlib
from importlib.machinery import all_suffixes
import os

_SKIP_NAMES = ("__pycache__", ".pytest_cache")


def listing_ident(directory, view=None, *, names=None):
    try:
        if view is not None and view.startswith("import:"):
            module = view.removeprefix("import:")
            package = os.path.join(directory, module)
            has_package = (names is None or os.path.normcase(module) in names) and os.path.isdir(package)
            hits = ["package"] if has_package else []
            for suffix in all_suffixes():
                leaf = module + suffix
                if (names is None or os.path.normcase(leaf) in names) and os.path.isfile(os.path.join(directory, leaf)):
                    hits.append("module" + suffix)
                if has_package and os.path.isfile(os.path.join(package, "__init__" + suffix)):
                    hits.append("__init__" + suffix)
            return _digest(hits)
        entries = [name for name in os.listdir(directory) if name not in _SKIP_NAMES and not name.endswith(".pyc")]
        if view == "metadata":
            entries = [name for name in entries if name.lower().endswith((".dist-info", ".egg-info"))
                     or name.lower() == "egg-info" and os.path.basename(os.path.normpath(directory)).lower().endswith(".egg")]
        elif view is not None and view.startswith("pytest:"):
            candidates = set(view.removeprefix("pytest:").split("/")) | {"__init__.py", "conftest.py"}
            candidates = {os.path.normcase(name) for name in candidates}
            entries = [name for name in entries if os.path.normcase(name) in candidates]
            # pytest distinguishes a missing entry, a directory, and a regular file.
            entries = [name + "/" if os.path.isdir(os.path.join(directory, name)) else name for name in entries]
    except OSError:
        return "ABSENT"
    return _digest(entries)


def _digest(names):
    return hashlib.sha1("\n".join(sorted(names)).encode("utf-8", "replace")).hexdigest()
