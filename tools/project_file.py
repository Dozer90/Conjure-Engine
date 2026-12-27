"""Resolve a source project's manifest without guessing among multiple files."""

import pathlib


def find(folder: pathlib.Path) -> pathlib.Path | None:
    """Return the only regular .cnjr in this folder, or None if the choice is unsafe."""
    try:
        matches = [path for path in folder.iterdir() if path.name.lower().endswith(".cnjr")]
        if len(matches) == 1:
            path = matches[0]
            if len(path.name) > len(".cnjr") and not path.is_symlink() and path.is_file():
                return path
    except OSError:
        pass
    return None


def require(folder: pathlib.Path) -> pathlib.Path:
    """Fail before staging or editing a missing or ambiguous project."""
    path = find(folder)
    if path is None:
        raise ValueError(f"{folder} must hold one regular .cnjr project file")
    return path
