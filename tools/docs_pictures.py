"""MkDocs hook: pictures kept as JPEG XL, served with PNG copies.

The repository keeps its pictures as lossless JPEG XL files (.jxl), the engine's image standard; the Create with
Conjure pages show screenshots of the editor taken by tools/docs_screenshots.py. Many browsers cannot show JPEG XL
yet, so the site build adds a PNG copy of every .jxl file and each page offers both:

    ![The editor](images/editor-tour/overview.jxl)
    -> <picture><source srcset="images/editor-tour/overview.jxl" type="image/jxl">
       <img alt="The editor" src="images/editor-tour/overview.png" /></picture>

The copies are decoded by libjxl's own djxl, in the folder that the environment variable CONJURE_JXL_TOOLS names
(built once outside the engine; tools/docs_screenshots.py says how). djxl writes a PAM file, and this hook turns it
into the PNG copy with tools/docs_window.py. A build whose site holds .jxl pictures fails without djxl, so no site
goes out with pictures many browsers cannot show, unless CONJURE_DOCS_CHECK_ONLY=1 says that the build is only
checked and never published: CI's documentation job, which has no djxl and whose strict build checks the pages, not
the pictures. Such a build keeps the plain .jxl pictures and says that the copies were left out. A build for the live
site sets CONJURE_DOCS_DEPLOY=1 (never with CONJURE_DOCS_CHECK_ONLY); it stops when djxl is missing, even before the
site has a picture, and when a conversion fails.

The hook also leaves the screenshot command files (docs/api/images/<page>/commands.json) out of the site.

Registered in mkdocs.yml after tools/docs_site.py. Only the hook entry points (on_*) reach MkDocs, so
tools/tests/test_docs_pictures.py tests the rest with the standard library alone.
"""

from __future__ import annotations

import concurrent.futures
import logging
import os
import pathlib
import posixpath
import re
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import docs_window  # noqa: E402

TOOL_VARIABLE = "CONJURE_JXL_TOOLS"
DEPLOY_VARIABLE = "CONJURE_DOCS_DEPLOY"
CHECK_VARIABLE = "CONJURE_DOCS_CHECK_ONLY"
COMMAND_FILE_NAME = "commands.json"
PICTURE_FOLDER = "api/images/"
TOOL_TIMEOUT_SECONDS = 120

LOG = logging.getLogger("mkdocs.hooks.docs_pictures")

# A <picture> or </picture> tag, or an <img> whose src names a .jxl file (no query or fragment), as Python-Markdown
# writes it from ![alt](path.jxl).
PICTURE_OR_IMAGE = re.compile(
    r'(?P<picture><(?P<closing>/?)picture\b)'
    r'|<(?P<tag>img)\b(?P<before>[^>]*?)\ssrc="(?P<src>[^"?#]+\.jxl)"(?P<after>[^>]*)>',
    re.IGNORECASE)

# The state of the build in progress: djxl, or None when the PNG copies are left out.
BUILD = {"tool": None}


def deploying(environment: dict[str, str]) -> bool:
    """True when the build is for the live site (CONJURE_DOCS_DEPLOY set to anything but empty or 0)."""
    return environment.get(DEPLOY_VARIABLE, "") not in ("", "0")


def checking_only(environment: dict[str, str]) -> bool:
    """True when the build is only checked, never published (CONJURE_DOCS_CHECK_ONLY set to anything but empty or
    0)."""
    return environment.get(CHECK_VARIABLE, "") not in ("", "0")


def missing_copies(environment: dict[str, str], count: int) -> str | None:
    """Why a build whose site holds 'count' .jxl pictures and no djxl must fail; None when it has no picture or is
    only checked."""
    if not count or checking_only(environment):
        return None
    return (f"the site holds {count} .jxl picture(s) and no djxl to make their PNG copies, which many browsers need: "
            f"set {TOOL_VARIABLE} to the folder of libjxl's djxl, or {CHECK_VARIABLE}=1 for a build that is only "
            f"checked and never published")


def resolve_tool(environment: dict[str, str]) -> pathlib.Path | None:
    """djxl in the folder CONJURE_JXL_TOOLS names, or None when it names none.

    Raises ValueError when the folder holds no djxl, when a deploy build has no djxl at all, and when a build says it
    is both for the live site and only checked.
    """
    if deploying(environment) and checking_only(environment):
        raise ValueError(f"{DEPLOY_VARIABLE} and {CHECK_VARIABLE} are both set: a build is for the live site or only "
                         "checked, not both")
    named = environment.get(TOOL_VARIABLE, "").strip()
    if not named:
        if deploying(environment):
            raise ValueError(f"{DEPLOY_VARIABLE} is set but {TOOL_VARIABLE} is not: a build for the live site needs "
                             "libjxl's djxl to make the PNG copies of the .jxl pictures")
        return None
    tool = pathlib.Path(named) / ("djxl.exe" if os.name == "nt" else "djxl")
    if not tool.is_file():
        raise ValueError(f"{TOOL_VARIABLE} names {named}, which holds no {tool.name}")
    return tool


def is_command_file(src_uri: str) -> bool:
    """True for a screenshot command file: docs/api/images/<page>/commands.json, at any depth of <page>."""
    return src_uri.startswith(PICTURE_FOLDER) and posixpath.basename(src_uri) == COMMAND_FILE_NAME


def png_copy(path: str) -> str:
    """The PNG copy's name of a .jxl path or URL: the same name with .png in place of the extension."""
    return path[:-len(".jxl")] + ".png"


def offer_png_copies(html: str) -> str:
    """Wraps every <img> of a .jxl picture in a <picture> that offers the .jxl first and its PNG copy as the image.

    An <img> already inside a <picture> is left as its author wrote it.
    """
    pieces = []
    depth = 0
    copied = 0
    for match in PICTURE_OR_IMAGE.finditer(html):
        if match.group("picture"):
            depth = max(0, depth - 1) if match.group("closing") else depth + 1
            continue
        if depth > 0:
            continue
        source = match.group("src")
        image = f'<{match.group("tag")}{match.group("before")} src="{png_copy(source)}"{match.group("after")}>'
        pieces.append(html[copied:match.start()])
        pieces.append(f'<picture><source srcset="{source}" type="image/jxl">{image}</picture>')
        copied = match.end()
    pieces.append(html[copied:])
    return "".join(pieces)


def jpeg_xl_files(site: pathlib.Path) -> list[pathlib.Path]:
    """Every .jxl file of the built site, in a stable order."""
    return sorted(path for path in site.rglob("*") if path.is_file() and path.suffix.lower() == ".jxl")


def convert(tool: pathlib.Path, source: pathlib.Path) -> str | None:
    """Writes the PNG copy beside 'source', through djxl's PAM, which is removed after; None when it worked, else why
    it did not."""
    target = source.with_name(png_copy(source.name))
    decoded = source.with_suffix(".pam")
    try:
        result = subprocess.run([str(tool), str(source), str(decoded)], capture_output=True, text=True,
                                timeout=TOOL_TIMEOUT_SECONDS, check=False)
        if result.returncode != 0:
            return f"{source}: djxl exited with {result.returncode}: {result.stderr.strip()}"
        docs_window.write_png(target, docs_window.read_pnm(decoded))
    except (OSError, subprocess.TimeoutExpired, ValueError) as error:
        return f"{source}: no PNG copy: {error}"
    finally:
        decoded.unlink(missing_ok=True)
    return None


def write_png_copies(tool: pathlib.Path, site: pathlib.Path) -> tuple[int, list[str]]:
    """Converts every .jxl file of the site; the number converted and the failures, sorted."""
    sources = jpeg_xl_files(site)
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, min(8, os.cpu_count() or 1))) as pool:
        failures = [problem for problem in pool.map(lambda source: convert(tool, source), sources) if problem]
    return len(sources) - len(failures), sorted(failures)


def plugin_error(message: str) -> Exception:
    """MkDocs' build error; imported here so that the functions above need nothing beyond the standard library."""
    from mkdocs.exceptions import PluginError
    return PluginError(message)


def on_config(config):
    try:
        BUILD["tool"] = resolve_tool(dict(os.environ))
    except ValueError as error:
        raise plugin_error(str(error)) from error
    return config


def on_files(files, *, config):
    for file in list(files):
        if is_command_file(file.src_uri):
            files.remove(file)
    return files


def on_post_page(output, *, page, config):
    if BUILD["tool"] is None:
        return output
    return offer_png_copies(output)


def on_post_build(*, config):
    site = pathlib.Path(config.site_dir)
    tool = BUILD["tool"]
    if tool is None:
        count = len(jpeg_xl_files(site))
        problem = missing_copies(dict(os.environ), count)
        if problem:
            raise plugin_error(problem)
        if count:
            LOG.info("PNG copies of %d .jxl picture(s) left out, as %s asks: this site is not for publishing",
                     count, CHECK_VARIABLE)
        return
    converted, failures = write_png_copies(tool, site)
    if failures:
        raise plugin_error("PNG copies failed:\n" + "\n".join(failures))
    LOG.info("PNG copies of %d .jxl picture(s) written", converted)
