"""Manage Mac releases on AttendanceUpdateService using a local signing key."""
import argparse
import base64
import hashlib
import http.client
import json
from pathlib import Path
import re
import subprocess
from urllib.parse import urlsplit

KEY = Path.home() / "Library/Application Support/MyCompany/AttendancePublisher/publisher.key"
ADMIN = "/api/admin/macos"
RELEASE = "/api/client/release?target=macos-arm64"
FILES = (("zip", "downloadUrl", "sha256", "packages"),
         ("dmg", "installerUrl", "installerSha256", "installers"))


def digest(stream):
    sha = hashlib.sha256()
    for block in iter(lambda: stream.read(1024 * 1024), b""):
        sha.update(block)
    return sha.hexdigest()


class Publisher:
    def __init__(self, server, key=KEY):
        url = urlsplit(server)
        if (url.scheme not in ("http", "https") or not url.hostname or url.username
                or url.path.strip("/") or url.query or url.fragment):
            raise ValueError("请提供服务根地址")
        connection = http.client.HTTPSConnection if url.scheme == "https" else http.client.HTTPConnection
        self.connect = lambda: connection(url.hostname, url.port, timeout=60)
        self.key = key

    def request(self, path, body=None, signature="", read=digest):
        conn = self.connect()
        try:
            headers = {"X-Publisher-Signature": signature} if signature else {}
            conn.request("GET" if body is None else "POST", path, body, headers)
            response = conn.getresponse()
            if response.status != 200:
                raise RuntimeError(f"{path} HTTP {response.status}: {response.read(256)!r}")
            return read(response)
        finally:
            conn.close()

    def signed(self, action, version, data=b"", **kwargs):
        nonce = self.request(ADMIN + "/challenge", read=lambda r: r.read(65).decode())
        if not re.fullmatch("[0-9a-f]{64}", nonce):
            raise ValueError("无效的发布凭据请求")
        header = dict(action=action, version=version, nonce=nonce, **kwargs)
        body = json.dumps(header, ensure_ascii=False).encode() + b"\n" + data
        signature = subprocess.run(["openssl", "dgst", "-sha256", "-sign", str(self.key)],
                                   input=body, stdout=subprocess.PIPE, check=True).stdout
        return body, base64.b64encode(signature).decode()

    def send(self, *args, **kwargs):
        result = self.request(ADMIN, *self.signed(*args, **kwargs), read=lambda r: r.read(16))
        if result != b"ok":
            raise RuntimeError("服务端未确认请求")

    def current(self):
        return self.request(RELEASE, read=lambda r: json.loads(r.read(65536)))

    def publish(self, folder):
        manifest = json.loads((folder / "manifest-macos.json").read_text(encoding="utf-8"))
        version = manifest["version"]
        if not re.fullmatch(r"v\d{4}\.\d{2}\.\d{2}", version) or manifest["target"] != "macos-arm64":
            raise ValueError("无效的 Mac 版本")
        for kind, field, sha, directory in FILES:
            url = f"/{directory}/AttendanceApp-{version}-macos-arm64.{kind}"
            if manifest[field] != url:
                raise ValueError("无效的包路径")
            with (folder / url[1:]).open("rb") as stream:
                if digest(stream) != manifest[sha]:
                    raise ValueError(f"本地校验失败 {url}")
        if self.current() != manifest:
            for kind, field, _, _ in FILES:
                with (folder / manifest[field][1:]).open("rb") as stream:
                    while True:
                        offset = stream.tell()
                        chunk = stream.read(4 * 1024 * 1024)
                        if not chunk:
                            break
                        self.send("upload", version, chunk, kind=kind, offset=offset)
            self.send("publish", version, manifest=manifest)
        if self.current() != manifest:
            raise RuntimeError("线上清单与本地不一致")
        for _, field, sha, _ in FILES:
            if self.request(manifest[field]) != manifest[sha]:
                raise RuntimeError(f"下载校验失败 {field}")
            print("SHA-256 OK", manifest[field], manifest[sha])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("server")
    parser.add_argument("--key", type=Path, default=KEY)
    commands = parser.add_subparsers(dest="action", required=True)
    publish = commands.add_parser("publish")
    publish.add_argument("folder", type=Path, nargs="?", default=Path("build/distribution"))
    notes = commands.add_parser("notes")
    notes.add_argument("version")
    notes.add_argument("text")
    delete = commands.add_parser("delete")
    delete.add_argument("version")
    delete.add_argument("--confirm", required=True, action="store_true")
    args = parser.parse_args()
    client = Publisher(args.server, args.key)
    if args.action == "publish":
        client.publish(args.folder)
    elif args.action == "notes":
        client.send("notes", args.version, notes=args.text)
        if client.current().get("notes") != args.text:
            raise RuntimeError("说明回读失败")
    else:
        client.send("delete", args.version)
    print("OK", args.action)


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as error:
        raise SystemExit(str(error))
