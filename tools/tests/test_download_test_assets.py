#!/usr/bin/env python3
"""Self-test for tools/download_test_assets.py and the manifest tools/test_assets.json.

Points the downloader's manifest, lock, target directory and stamp at a temporary directory, replaces the
network transfer with fakes, and asserts the stamp, exit-code, lock and partial-file rules; then checks the real
manifest's entries and that the committed lock pins every one of them. Runs as the CTest entry
`test_assets.downloader_tool` and never touches the network; no third-party test framework is needed.
"""

from __future__ import annotations

import contextlib
import hashlib
import importlib.util
import io
import json
import pathlib
import re
import sys
import tempfile
import urllib.error
import urllib.parse

HERE = pathlib.Path(__file__).resolve().parent
DOWNLOADER = HERE.parent / "download_test_assets.py"
REAL_MANIFEST = HERE.parent / "test_assets.json"
REAL_LOCK = HERE.parent / "test_assets.lock"

REQUIRED_NAME = "models/required.glb"
OPTIONAL_NAME = "models/optional.glb"
REQUIRED_BYTES = b"required asset"


def load_downloader():
    specification = importlib.util.spec_from_file_location("download_test_assets", DOWNLOADER)
    module = importlib.util.module_from_spec(specification)
    assert specification.loader is not None
    specification.loader.exec_module(module)
    return module


def point_at(downloader, root: pathlib.Path) -> None:
    """Redirects every path the downloader writes to 'root' and writes a manifest with one required and one
    optional asset, the required one pinned in the lock."""
    downloader.ROOT = root
    downloader.MANIFEST = root / "tools" / "test_assets.json"
    downloader.LOCK = root / "tools" / "test_assets.lock"
    downloader.TARGET = root / "tests" / ".downloaded"
    downloader.STAMP = root / "tests" / ".assets_ready"
    downloader.MANIFEST.parent.mkdir(parents=True, exist_ok=True)
    downloader.MANIFEST.write_text(json.dumps({"assets": [
        {"name": REQUIRED_NAME, "url": "https://assets.invalid/required.glb"},
        {"name": OPTIONAL_NAME, "url": "https://assets.invalid/optional.glb", "optional": True},
    ]}), encoding="utf-8")
    downloader.LOCK.write_text(json.dumps({REQUIRED_NAME: hashlib.sha256(REQUIRED_BYTES).hexdigest()}),
                               encoding="utf-8")


def run_quietly(downloader, argv: list[str]) -> int:
    with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
        return downloader.main(argv)


def optional_failure_keeps_stamp(downloader, root: pathlib.Path) -> None:
    point_at(downloader, root)

    def fake_download(url: str, destination: pathlib.Path) -> None:
        if "optional" in url:
            raise OSError("optional host unreachable")
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_bytes(REQUIRED_BYTES)

    downloader.download = fake_download
    code = run_quietly(downloader, ["--include-optional"])
    assert code == 1, f"exit code {code}, expected 1 for the failed optional asset"
    assert downloader.STAMP.exists(), "the stamp of the complete required assets was withdrawn"
    assert not (downloader.TARGET / OPTIONAL_NAME).exists(), "the failed optional asset exists"


def required_failure_removes_stamp(downloader, root: pathlib.Path) -> None:
    point_at(downloader, root)
    downloader.STAMP.parent.mkdir(parents=True, exist_ok=True)
    downloader.STAMP.write_text("ready\n", encoding="utf-8")

    def failing_download(url: str, destination: pathlib.Path) -> None:
        raise OSError(f"{url} unreachable")

    downloader.download = failing_download
    code = run_quietly(downloader, [])
    assert code == 1, f"exit code {code}, expected 1"
    assert not downloader.STAMP.exists(), "the stamp survived a missing required asset"


def verify_with_missing_required_asset_fails(downloader, root: pathlib.Path) -> None:
    point_at(downloader, root)
    code = run_quietly(downloader, ["--verify"])
    assert code == 1, f"exit code {code}, expected 1 for a missing required asset"
    assert not downloader.STAMP.exists(), "the stamp was written without the required asset"


def refuse_download(url: str, destination: pathlib.Path) -> None:
    raise AssertionError(f"{url} was fetched although the asset is present")


def place_required_asset(downloader, contents: bytes) -> None:
    (downloader.TARGET / REQUIRED_NAME).parent.mkdir(parents=True, exist_ok=True)
    (downloader.TARGET / REQUIRED_NAME).write_bytes(contents)


def locked_fails_on_unpinned_asset(downloader, root: pathlib.Path) -> None:
    point_at(downloader, root)
    downloader.LOCK.write_text("{}", encoding="utf-8")
    place_required_asset(downloader, REQUIRED_BYTES)
    downloader.download = refuse_download
    code = run_quietly(downloader, ["--locked"])
    assert code == 1, f"exit code {code}, expected 1 for an asset the lock does not pin"
    assert not downloader.STAMP.exists(), "the stamp was written for an unpinned asset"
    assert json.loads(downloader.LOCK.read_text(encoding="utf-8")) == {}, "--locked pinned the asset"


def hash_mismatch_fails(downloader, root: pathlib.Path) -> None:
    point_at(downloader, root)
    place_required_asset(downloader, b"a changed upstream file")
    downloader.download = refuse_download
    for argv in ([], ["--locked"]):
        downloader.STAMP.parent.mkdir(parents=True, exist_ok=True)
        downloader.STAMP.write_text("ready\n", encoding="utf-8")
        code = run_quietly(downloader, argv)
        assert code == 1, f"exit code {code} with {argv}, expected 1 for a sha256 the lock does not match"
        assert not downloader.STAMP.exists(), f"the stamp survived a sha256 mismatch with {argv}"


def force_with_verify_is_usage_error(downloader) -> None:
    try:
        run_quietly(downloader, ["--force", "--verify"])
    except SystemExit as exit_request:
        assert exit_request.code == 2, f"exit code {exit_request.code}, expected 2"
        return
    raise AssertionError("--force --verify was accepted")


class failing_response:
    """A urlopen() result whose first read succeeds and whose second read fails mid-transfer."""

    def __init__(self) -> None:
        self.reads = 0

    def __enter__(self) -> "failing_response":
        return self

    def __exit__(self, *exception) -> None:
        return None

    def read(self, size: int) -> bytes:
        self.reads += 1
        if self.reads > 1:
            raise OSError("connection reset")
        return b"partial"


class whole_response(failing_response):
    """A urlopen() result that hands over REQUIRED_BYTES."""

    def read(self, size: int) -> bytes:
        self.reads += 1
        return REQUIRED_BYTES if self.reads == 1 else b""


def tries_of(downloader, real_download, root: pathlib.Path, answers: list) -> tuple[list[int], OSError | None]:
    """Downloads while the host gives 'answers' in turn (the last one for good), without waiting. Returns the waits
    and the final failure."""
    waits: list[int] = []
    given = list(answers)

    def answer(request, timeout: int):
        reply = given.pop(0) if len(given) > 1 else given[0]
        if isinstance(reply, OSError):
            raise reply
        return reply

    original_urlopen, original_sleep = downloader.urllib.request.urlopen, downloader.time.sleep
    downloader.urllib.request.urlopen, downloader.time.sleep = answer, waits.append
    try:
        with contextlib.redirect_stdout(io.StringIO()):
            real_download("https://assets.invalid/asset.glb", root / "asset.glb")
    except OSError as error:
        return waits, error
    finally:
        downloader.urllib.request.urlopen, downloader.time.sleep = original_urlopen, original_sleep
    return waits, None


def http_error(code: int) -> urllib.error.HTTPError:
    return urllib.error.HTTPError("https://assets.invalid/asset.glb", code, "refused", None, None)


def busy_host_is_asked_again(downloader, real_download, root: pathlib.Path) -> None:
    for number, first in enumerate((http_error(503), http_error(429), urllib.error.URLError("no route"),
                                    TimeoutError("timed out"), failing_response())):
        folder = root / str(number)
        waits, error = tries_of(downloader, real_download, folder, [first, whole_response()])
        assert error is None, f"{first!r} was final: {error}"
        assert waits == [downloader.RETRY_WAITS[0]], f"waits {waits} after one {first!r}"
        assert (folder / "asset.glb").read_bytes() == REQUIRED_BYTES
        assert [path.name for path in folder.iterdir()] == ["asset.glb"], "a partial file was left behind"


def host_that_stays_busy_fails(downloader, real_download, root: pathlib.Path) -> None:
    waits, error = tries_of(downloader, real_download, root, [http_error(503)])
    assert waits == list(downloader.RETRY_WAITS), f"waits {waits}"
    assert getattr(error, "code", None) == 503, f"ended with {error!r}"
    assert list(root.iterdir()) == [], "a partial file was left behind"


def refused_download_is_final(downloader, real_download, root: pathlib.Path) -> None:
    for code in (403, 404):
        waits, error = tries_of(downloader, real_download, root / str(code), [http_error(code), whole_response()])
        assert waits == [] and getattr(error, "code", None) == code, f"{code}: waits {waits}, ended with {error!r}"


def failed_transfer_leaves_no_part_file(downloader, real_download, root: pathlib.Path) -> None:
    destination = root / "transfer" / "asset.glb"
    original_urlopen = downloader.urllib.request.urlopen
    original_sleep = downloader.time.sleep
    downloader.urllib.request.urlopen = lambda request, timeout: failing_response()
    downloader.time.sleep = lambda seconds: None
    try:
        with contextlib.redirect_stdout(io.StringIO()):
            real_download("https://assets.invalid/asset.glb", destination)
    except OSError:
        pass
    else:
        raise AssertionError("the failed transfer did not raise")
    finally:
        downloader.urllib.request.urlopen = original_urlopen
        downloader.time.sleep = original_sleep
    leftovers = sorted(path.name for path in destination.parent.iterdir())
    assert leftovers == [], f"files left behind: {leftovers}"


def manifest_names_match_urls() -> None:
    manifest = json.loads(REAL_MANIFEST.read_text(encoding="utf-8"))
    for asset in manifest["assets"]:
        if asset.get("disabled"):
            continue
        url_suffix = pathlib.PurePosixPath(urllib.parse.urlsplit(asset["url"]).path).suffix.lower()
        name_suffix = pathlib.PurePosixPath(asset["name"]).suffix.lower()
        assert url_suffix == name_suffix, f"{asset['name']} is saved from a {url_suffix or 'suffix-less'} URL"


def manifest_has_no_placeholder() -> None:
    manifest = json.loads(REAL_MANIFEST.read_text(encoding="utf-8"))
    disabled = [asset["name"] for asset in manifest["assets"] if asset.get("disabled")]
    assert not disabled, f"disabled placeholder entries: {disabled} (add a real asset or remove the entry)"


def committed_lock_pins_every_asset() -> None:
    manifest = json.loads(REAL_MANIFEST.read_text(encoding="utf-8"))
    lock = json.loads(REAL_LOCK.read_text(encoding="utf-8"))
    enabled = {asset["name"] for asset in manifest["assets"] if not asset.get("disabled")}
    assert set(lock) == enabled, f"unpinned: {sorted(enabled - set(lock))}, stale pins: {sorted(set(lock) - enabled)}"
    malformed = sorted(name for name, digest in lock.items() if not re.fullmatch(r"[0-9a-f]{64}", digest))
    assert not malformed, f"pins that are not a lower-case sha256: {malformed}"


def main() -> int:
    downloader = load_downloader()
    real_download = downloader.download
    failures: list[str] = []
    with tempfile.TemporaryDirectory(prefix="download_test_assets_") as directory:
        temporary = pathlib.Path(directory)
        cases = [
            ("download_test_assets - an optional download failure keeps the stamp of complete required assets",
             lambda: optional_failure_keeps_stamp(downloader, temporary / "optional")),
            ("download_test_assets - a missing required asset removes the stamp",
             lambda: required_failure_removes_stamp(downloader, temporary / "required")),
            ("download_test_assets - --verify with a missing required asset fails without a stamp",
             lambda: verify_with_missing_required_asset_fails(downloader, temporary / "verify")),
            ("download_test_assets - --locked fails on an asset the lock does not pin",
             lambda: locked_fails_on_unpinned_asset(downloader, temporary / "locked")),
            ("download_test_assets - a file whose sha256 differs from the lock fails",
             lambda: hash_mismatch_fails(downloader, temporary / "mismatch")),
            ("download_test_assets - --force with --verify is a usage error",
             lambda: force_with_verify_is_usage_error(downloader)),
            ("download_test_assets - a failed transfer leaves no .part file",
             lambda: failed_transfer_leaves_no_part_file(downloader, real_download, temporary)),
            ("download_test_assets - a busy or unreachable host is asked again",
             lambda: busy_host_is_asked_again(downloader, real_download, temporary / "busy")),
            ("download_test_assets - a host that stays busy fails after the last wait",
             lambda: host_that_stays_busy_fails(downloader, real_download, temporary / "down")),
            ("download_test_assets - a refused download is not asked for again",
             lambda: refused_download_is_final(downloader, real_download, temporary / "refused")),
            ("test_assets - every enabled entry is saved under the extension of its URL", manifest_names_match_urls),
            ("test_assets - no entry is a disabled placeholder", manifest_has_no_placeholder),
            ("test_assets - the committed lock pins every enabled manifest asset", committed_lock_pins_every_asset),
        ]
        for title, case in cases:
            try:
                case()
            except Exception as failure:
                failures.append(f"{title}: {type(failure).__name__}: {failure}")
                continue
            print(f"ok: {title}")

    if failures:
        print("\n".join(f"FAIL: {failure}" for failure in failures))
        return 1
    print(f"test_assets.downloader_tool: {len(cases)} case(s) passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
