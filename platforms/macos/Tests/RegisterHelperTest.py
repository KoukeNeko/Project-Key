"""Verify ProjectKeyRegister entitlements, confinement, and (with --live-tis) live TIS refresh."""
import plistlib
import secrets
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

root = Path(__file__).resolve().parents[1]
app = root / "build/ProjectKey.app"
settings_app = root / "build/Project Key 設定.app"
helper = app / "Contents/Helpers/ProjectKeyRegister"
main_bin = app / "Contents/MacOS/ProjectKey"


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def run(*args, check=True, **kwargs):
    return subprocess.run(args, check=check, timeout=30, text=True, **kwargs)


def read_entitlements(target: Path) -> dict:
    proc = run("codesign", "-d", "--entitlements", "-", "--xml", str(target),
               stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if not proc.stdout.strip():
        return {}
    return plistlib.loads(proc.stdout.encode())


def check_signatures_and_entitlements():
    for bundle in (app, settings_app):
        require(bundle.is_dir(), f"Missing built bundle: {bundle}; run platforms/macos/build.sh first")
        run("codesign", "--verify", "--deep", "--strict", str(bundle))
    require(helper.is_file(), f"Missing helper: {helper}")

    app_ent = read_entitlements(app)
    require(app_ent.get("com.apple.security.app-sandbox") is True, f"ProjectKey.app not sandboxed: {app_ent}")
    require("com.apple.security.temporary-exception.files.absolute-path.read-write" not in app_ent,
            "ProjectKey.app must not have absolute-path read-write exception")
    require("com.apple.security.temporary-exception.apple-events" not in app_ent,
            "ProjectKey.app must not have AppleEvents exception")

    settings_ent = read_entitlements(settings_app)
    require(settings_ent.get("com.apple.security.app-sandbox") is True, f"Settings app not sandboxed: {settings_ent}")
    require("com.apple.security.temporary-exception.files.absolute-path.read-write" not in settings_ent,
            "Settings app must not have absolute-path read-write exception")
    require("com.apple.security.temporary-exception.apple-events" not in settings_ent,
            "Settings app must not have AppleEvents exception")

    helper_ent = read_entitlements(helper)
    require(helper_ent.get("com.apple.security.app-sandbox") is not True,
            f"ProjectKeyRegister must not be sandboxed: {helper_ent}")


def check_argument_rejection():
    proc = run(str(helper), "unexpected-arg", check=False, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    require(proc.returncode == 2, f"Expected exit 2 for unexpected arg, got {proc.returncode}")
    require("takes no arguments" in proc.stderr, f"Expected argument error on stderr, got: {proc.stderr!r}")


def check_sandboxed_register_rejected():
    proc = run(str(main_bin), "--register", check=False, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    require(proc.returncode == 1, f"Expected exit 1 from sandboxed --register, got {proc.returncode}")
    require("ProjectKeyRegister" in proc.stderr, f"Expected sandbox error on stderr, got: {proc.stderr!r}")


def check_unsandboxed_registration_and_invalidation():
    cache_root = Path(run("getconf", "DARWIN_USER_CACHE_DIR", stdout=subprocess.PIPE).stdout.strip())
    require(cache_root.is_dir(), f"Missing DARWIN_USER_CACHE_DIR: {cache_root}")
    global_index = cache_root / "com.apple.IntlDataCache.le.kbdx"

    token = secrets.token_hex(6)
    stale_dir = cache_root / f"org.projectkey.test.stale.{token}"
    fresh_dir = cache_root / f"org.projectkey.test.fresh.{token}"
    installed_app = Path.home() / "Library/Input Methods/ProjectKey.app"
    installed_helper = installed_app / "Contents/Helpers/ProjectKeyRegister"

    info = plistlib.loads((app / "Contents/Info.plist").read_bytes())
    bundle_id = info["CFBundleIdentifier"]
    resolved_app = str(app.resolve())
    modes = info["ComponentInputModeDict"]["tsVisibleInputModeOrderedArrayKey"]
    fresh_payload = b"".join(s.encode() + b"\x00" for s in [bundle_id, resolved_app, *modes])

    try:
        stale_dir.mkdir(exist_ok=False)
        (stale_dir / "com.apple.IntlDataCache.le").write_bytes(b"stale-hdr")
        (stale_dir / "com.apple.IntlDataCache.le.kbdx").write_bytes(b"other.ime\x00")
        (stale_dir / "keep.dat").write_bytes(b"keep")

        fresh_dir.mkdir(exist_ok=False)
        (fresh_dir / "com.apple.IntlDataCache.le").write_bytes(b"fresh-hdr")
        (fresh_dir / "com.apple.IntlDataCache.le.kbdx").write_bytes(fresh_payload)

        before_mtime = global_index.stat().st_mtime if global_index.exists() else 0.0
        time.sleep(0.05)

        proc = run(str(helper), stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        require(proc.returncode == 0, f"ProjectKeyRegister failed: {proc.stderr!r}")

        # TISRegisterInputSource refreshes the top-level global cache when called unsandboxed
        # (HIToolbox only indexes bundles inside ~/Library/Input Methods or /Library/Input Methods,
        # so build/ProjectKey.app refreshes the global file's mtime without adding its build path).
        require(global_index.is_file(), f"Missing global IntlDataCache index: {global_index}")
        after_mtime = global_index.stat().st_mtime
        require(after_mtime > before_mtime,
                f"Global IntlDataCache index was not refreshed ({before_mtime} -> {after_mtime})")
        require(not (stale_dir / "com.apple.IntlDataCache.le").exists(), "Stale header was not removed")
        require(not (stale_dir / "com.apple.IntlDataCache.le.kbdx").exists(), "Stale index was not removed")
        require((stale_dir / "keep.dat").exists(), "Unrelated file in stale dir was removed")
        require((fresh_dir / "com.apple.IntlDataCache.le").exists(), "Fresh header was removed")
        require((fresh_dir / "com.apple.IntlDataCache.le.kbdx").exists(), "Fresh index was removed")
    finally:
        shutil.rmtree(stale_dir, ignore_errors=True)
        shutil.rmtree(fresh_dir, ignore_errors=True)
        if installed_helper.is_file():
            run(str(installed_helper), check=False, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        elif installed_app.is_dir():
            run("swift", "-e",
                f'import Carbon; import Foundation; _ = TISRegisterInputSource(URL(fileURLWithPath: "{installed_app}") as CFURL)',
                check=False, stdout=subprocess.PIPE, stderr=subprocess.PIPE)


def check_no_sandbox_escape():
    cache_root = Path(run("getconf", "DARWIN_USER_CACHE_DIR", stdout=subprocess.PIPE).stdout.strip())
    token = secrets.token_hex(6)
    probe_id = f"org.projectkey.test.sandboxparent.{token}"
    stale_dir = cache_root / f"org.projectkey.test.noescape.{token}"
    probe_cache = cache_root / probe_id

    with tempfile.TemporaryDirectory(prefix="pk-noescape-") as tmp:
        work = Path(tmp)
        src = work / "parent.m"
        src.write_text(
            '#import <Foundation/Foundation.h>\n'
            'int main(int argc, char **argv) {\n'
            '  @autoreleasepool {\n'
            '    NSTask *t = [[NSTask alloc] init];\n'
            '    t.executableURL = [NSURL fileURLWithPath:[NSString stringWithUTF8String:argv[1]]];\n'
            '    NSError *err = nil;\n'
            '    if (![t launchAndReturnError:&err]) return 0;\n'
            '    [t waitUntilExit];\n'
            '  }\n'
            '  return 0;\n'
            '}\n'
        )
        parent_app = work / "Parent.app"
        parent_bin = parent_app / "Contents/MacOS/parent"
        parent_bin.parent.mkdir(parents=True)
        (parent_app / "Contents/Info.plist").write_bytes(plistlib.dumps({
            "CFBundleIdentifier": probe_id,
            "CFBundleExecutable": "parent",
            "CFBundlePackageType": "APPL",
        }))
        ent = work / "sandbox.entitlements"
        ent.write_bytes(plistlib.dumps({"com.apple.security.app-sandbox": True}))
        run("clang", "-fobjc-arc", "-framework", "Foundation", str(src), "-o", str(parent_bin))
        run("codesign", "--force", "--sign", "-", "--entitlements", str(ent), str(parent_app),
            stdout=subprocess.PIPE, stderr=subprocess.PIPE)

        try:
            stale_dir.mkdir(exist_ok=False)
            (stale_dir / "com.apple.IntlDataCache.le").write_bytes(b"hdr")
            (stale_dir / "com.apple.IntlDataCache.le.kbdx").write_bytes(b"other\x00")
            run(str(parent_bin), str(helper), check=False, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            require((stale_dir / "com.apple.IntlDataCache.le").exists(),
                    "Sandboxed parent unexpectedly cleared peer cache via ProjectKeyRegister!")
            require((stale_dir / "com.apple.IntlDataCache.le.kbdx").exists(),
                    "Sandboxed parent unexpectedly cleared peer cache index via ProjectKeyRegister!")
        finally:
            shutil.rmtree(stale_dir, ignore_errors=True)
            shutil.rmtree(probe_cache, ignore_errors=True)


def check_shell_scripts():
    for script in (root / "pkg/postinstall", root / "install.sh", root / "build.sh"):
        run("sh", "-n", str(script))


def main():
    live_tis = "--live-tis" in sys.argv[1:]
    check_signatures_and_entitlements()
    check_argument_rejection()
    check_sandboxed_register_rejected()
    if live_tis:
        check_unsandboxed_registration_and_invalidation()
    check_no_sandbox_escape()
    check_shell_scripts()
    print(f"RegisterHelperTest passed (live_tis={live_tis})")


if __name__ == "__main__":
    try:
        main()
    except AssertionError as exc:
        print(f"RegisterHelperTest FAILED: {exc}", file=sys.stderr)
        sys.exit(1)
