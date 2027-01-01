"""Exercise the built XPC service against signed local feeds without installing anything."""
import base64
import functools
import hashlib
import http.server
import os
from pathlib import Path
import plistlib
import secrets
import subprocess
import tempfile
import threading

root = Path(__file__).resolve().parents[1]
version = plistlib.loads((root / "Resources/Info.plist").read_bytes())["CFBundleShortVersionString"]


def run(*args, **kwargs):
    return subprocess.run(args, check=True, timeout=30, **kwargs)


with tempfile.TemporaryDirectory() as tmp:
    work = Path(tmp)
    www = work / "feed"
    www.mkdir()
    seed = base64.b64encode(secrets.token_bytes(32)).decode()
    public = run("/usr/bin/swift", root / "Sources/Updater/PublicKey.swift", input=seed,
                 text=True, stdout=subprocess.PIPE).stdout.strip()
    payload = b"test\n"
    (www / f"ProjectKey-{version}-macos.pkg").write_bytes(payload)
    run(root / "appcast.sh", cwd=www, env=dict(os.environ, SPARKLE_PRIVATE_KEY=seed))
    feed = www / "appcast.xml"
    original = feed.read_bytes()
    host = work / "Probe.app"
    binary = host / "Contents/MacOS/Probe"
    binary.parent.mkdir(parents=True)
    (host / "Contents/Info.plist").write_bytes(plistlib.dumps(dict(
        CFBundleIdentifier="org.projectkey.UpdateProbe", CFBundleExecutable="Probe",
        CFBundlePackageType="APPL", CFBundleVersion="1")))
    run("/usr/bin/clang", "-fobjc-arc", "-I", root / "Sources/Updater", root / "Tests/UpdateProbe.m",
        "-framework", "Foundation", "-o", binary)
    service = host / "Contents/XPCServices/ProjectKeyUpdater.xpc"
    service.parent.mkdir()
    run("/bin/cp", "-R", root / "build/ProjectKeyUpdater.xpc", service)
    info = service / "Contents/Info.plist"
    config = plistlib.loads(info.read_bytes())
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(www))
    with http.server.HTTPServer(("127.0.0.1", 0), handler) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        for local, expected in [("0.0.0", version), (version, ""), ("0.0.0", "reject")]:
            if expected == "reject":
                feed.write_bytes(original.replace(version.encode(), b"999.0.0"))
            config.update(CFBundleVersion=local, SUPublicEDKey=public,
                          SUFeedURL=f"http://127.0.0.1:{server.server_port}/appcast.xml?case={expected}")
            info.write_bytes(plistlib.dumps(config))
            run("/usr/bin/codesign", "-fs", "-", "--entitlements", root / "Sources/Updater/Updater.entitlements", service)
            run("/usr/bin/codesign", "-fs", "-", "--entitlements", root / "Resources/ProjectKey.entitlements", host)
            run(binary, expected, hashlib.sha256(payload).hexdigest())
        server.shutdown()
print("UpdateServiceTest passed")
