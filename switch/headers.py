"""Extract Switch headers and target libraries only from the official arm64 SDK layer.

Run explicitly in a new directory. No Docker daemon, system installation or game
files are involved. A verified SDK is marked ready only after the stream ends.
"""
import hashlib
import json
from pathlib import Path
import re
import shutil
import sys
import tarfile
from urllib.request import Request, urlopen

REPOSITORY = "devkitpro/devkita64"
LAYER = "sha256:b2f3045807c45c9d139a20198447fec2b501ccf05f057ff97561d56a80621b8d"


def wanted(name):
    if name.startswith(("libnx/include/", "devkitA64/aarch64-none-elf/include/")):
        return True
    if name in {"libnx/lib/libnx.a", "libnx/switch.specs", "libnx/switch.ld"}:
        return True
    return bool(re.fullmatch(
        r"devkitA64/(?:aarch64-none-elf/lib|lib/gcc/aarch64-none-elf/[^/]+)/(?:pic/)?"
        r"(?:lib(?:stdc\+\+|supc\+\+|gcc|gcc_eh|c|m|sysbase|pthread)\.a|sysbase\.specs|crt(?:begin|end|i|n)\.o)", name))


class LayerStream:
    def __init__(self, response):
        self.response = response
        self.digest = hashlib.sha256()

    def read(self, size):
        chunk = self.response.read(size)
        self.digest.update(chunk)
        return chunk


def extract(dest):
    dest.mkdir(exist_ok=False)
    auth = "https://auth.docker.io/token?service=registry.docker.io&scope=repository:" + REPOSITORY + ":pull"
    with urlopen(auth, timeout=15) as response:
        token = json.load(response)["token"]
    request = Request("https://registry-1.docker.io/v2/" + REPOSITORY + "/blobs/" + LAYER)
    request.add_unredirected_header("Authorization", "Bearer " + token)
    total = 0
    with urlopen(request, timeout=45) as response:
        stream = LayerStream(response)
        with tarfile.open(fileobj=stream, mode="r|gz", bufsize=262144) as archive:
            for entry in archive:
                path = entry.name.removeprefix("./")
                if not entry.isfile() or not path.startswith("opt/devkitpro/"):
                    continue
                name = path.removeprefix("opt/devkitpro/")
                if not wanted(name) or ".." in Path(name).parts or Path(name).is_absolute():
                    continue
                total += entry.size
                if total > 180 * 1024**2:
                    raise ValueError("Unexpected SDK size")
                target = dest / name
                target.parent.mkdir(parents=True, exist_ok=True)
                with target.open("xb") as output:
                    shutil.copyfileobj(archive.extractfile(entry), output)
        while stream.read(262144):
            pass
        if "sha256:" + stream.digest.hexdigest() != LAYER:
            raise ValueError("SDK layer digest mismatch")
    (dest / ".verified-layer").write_text(LAYER + "\n")
    print("SDK layer verified,", total, "bytes extracted")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: headers.py NEW_DIRECTORY")
    extract(Path(sys.argv[1]))
