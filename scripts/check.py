#!/usr/bin/env python3
"""Check build inputs or the Git index without displaying sensitive values."""
from pathlib import Path
import argparse
import os
import re
import subprocess
import sys

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--staged", action="store_true", help="check the Git index instead of the working files")
staged = parser.parse_args().staged
os.chdir(Path(__file__).resolve().parent.parent)
rules = Path(".gitignore").read_text()
if staged and subprocess.check_output(["git", "ls-files", "--", ".gitignore"]):
    rules = subprocess.check_output(["git", "show", ":.gitignore"]).decode()
allowed = {line[2:] for line in rules.splitlines()
           if line.startswith("!/") and not line.endswith("/")}
blocked = re.compile(r"(?i)(?:^|/)(?:\.env(?:\..*)?|id_(?:ed25519|rsa)|credentials.*|secrets?.*|models?|keys?)(?:/|$)|"
                     r"\.(?:pem|key|p12|p8|pfx|jks|keystore|gguf|ggml|safetensors|ckpt|bin|onnx|pt|pth|mlmodel|tflite)$")
secret = re.compile(rb"-----BEGIN [A-Z0-9 ]*PRIVATE KEY-----|(?:gh[pousr]_|sk-|github_pat_)[a-zA-Z0-9_-]{24,}|AKIA[A-Z0-9]{16}|(?i:(?:password|api_key|access_token|client_secret)\s*[:=]\s*['\"][^'\"\n]{8,}['\"])")
icons = {"assets/com.pixelkarma.ditherstudio.png": b"\x89PNG", "assets/DitherStudio.png": b"\x89PNG", "assets/DitherStudio.icns": b"icns"}

def reject(name):
    sys.exit(f"Review unapproved path, binary or possible credential in {name}")

def git(*args):
    return subprocess.check_output(["git", *args])

for name in allowed:
    if blocked.search(name) or Path(name).is_absolute() or ".." in Path(name).parts:
        reject(name)

files = allowed
if staged:
    files = set()
    for entry in git("ls-files", "--stage", "-z").split(b"\0"):
        if not entry:
            continue
        info, name = entry.split(b"\t", 1)
        name = name.decode()
        files.add(name)
        if name not in allowed or info.split()[0] not in (b"100644", b"100755"):
            reject(name)
        if int(git("cat-file", "-s", ":"+name)) > 2**21:
            reject(name)
else:
    for name in allowed:
        path = Path(name)
        if not path.is_file() or path.resolve() != Path.cwd()/name or path.stat().st_size > 2**21:
            reject(name)
for name in files:
    data = git("show", ":"+name) if staged else Path(name).read_bytes()
    if secret.search(data) or data.startswith((b"GGUF",b"PK\x03\x04")):
        reject(name)
    if name in icons:
        if not data.startswith(icons[name]):
            reject(name)
    elif b"\0" in data:
        reject(name)
    if name == "scripts/linux-files.txt":
        for item in data.decode().splitlines():
            if item not in allowed or item.startswith("-") or ".." in Path(item).parts:
                reject(item)
print(f"Checked {len(files)} approved project files.")
