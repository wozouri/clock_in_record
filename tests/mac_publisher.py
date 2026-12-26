"""Run with service executable and signed distribution directory as arguments."""
import json
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from publish_macos import ADMIN, Publisher


def rejected(code, func, *args, **kwargs):
    try:
        func(*args, **kwargs)
    except RuntimeError as error:
        assert f"HTTP {code}:" in str(error), error
    else:
        raise AssertionError(f"Expected HTTP {code}")


def exercise(client, folder, root):
    manifest = json.loads((folder / "manifest-macos.json").read_text(encoding="utf8"))
    version = manifest["version"]
    windows = root / "updates/manifest.json"
    windows.write_bytes(b'{"available":false}')
    body, sig = client.signed("notes", version, notes="test")
    rejected(403, client.request, ADMIN, body)
    rejected(403, client.request, ADMIN, body + b"!", sig)
    rejected(409, client.request, ADMIN, body, sig)
    rejected(403, client.request, ADMIN, body, sig)
    rejected(400, client.send, "delete", "../../manifest")
    rejected(409, client.send, "publish", version, manifest=manifest)
    rejected(409, client.send, "upload", version, b"x", kind="zip", offset=2)
    assert not client.current()["available"]
    client.publish(folder)
    rejected(409, client.send, "publish", version, manifest=dict(manifest, sha256="0"*64))
    assert client.current() == manifest
    client.send("notes", version, notes="新说明")
    assert client.current() == dict(manifest, notes="新说明")
    client.send("delete", version)
    assert not client.current()["available"]
    for field in ("installerUrl", "downloadUrl"):
        rejected(404, client.request, manifest[field])
    assert windows.read_bytes() == b'{"available":false}'


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    exe = shutil.copy2(Path(sys.argv[1]).resolve(), root)
    (root / "updateservice.ini").write_text(f"[service]\nhost=127.0.0.1\nport={port}\n")
    key = root / "test.key"
    subprocess.run(["openssl", "ecparam", "-name", "prime256v1", "-genkey", "-noout",
                    "-out", str(key)], check=True)
    client = Publisher(f"http://127.0.0.1:{port}", key)
    for enabled in (False, True):
        if enabled:
            subprocess.run(["openssl", "pkey", "-in", str(key), "-pubout",
                            "-out", str(root / "publisher.pem")], check=True)
        with subprocess.Popen([exe, "--console"], cwd=root) as server:
            try:
                for _ in range(100):
                    try:
                        client.request("/health")
                        break
                    except OSError:
                        time.sleep(.1)
                if enabled:
                    exercise(client, Path(sys.argv[2]), root)
                else:
                    rejected(403, client.request, ADMIN + "/challenge")
            finally:
                server.terminate()
                server.wait(timeout=10)
print("Mac publisher tests passed")
