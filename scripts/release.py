#!/usr/bin/env python3
"""Build and publish a patch release from the approved project files."""
import argparse
import hashlib
import platform
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
REPO = "pixelkarma/DitherStudio"
VERSION = re.compile(r"(project\(DitherStudio VERSION 0\.1\.)(\d+)(?= LANGUAGES CXX\))")


def read(*cmd):
    return subprocess.check_output(cmd, cwd=ROOT, text=True).strip()


def run(*cmd, cwd=ROOT):
    subprocess.run(cmd, cwd=cwd, check=True)


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def packages(version):
    prefix = f"DitherStudio-{version}"
    return {
        f"{prefix}-notarized.zip": f"{prefix}-macos-{platform.machine()}.zip",
        **{f"DitherStudio-linux-{arch}{suffix}": f"{prefix}-linux-{arch}{suffix}"
           for arch in ("x86_64", "aarch64")
           for suffix in ("", ".tar.gz", ".AppImage")}
    }


def publish(version, folder):
    tag = "v" + version
    sha = read("git", "rev-parse", "HEAD")
    require(read("git", "log", "-1", "--format=%s") == "Release " + tag,
            "HEAD must be the matching release commit.")
    assets = [folder / name for name in packages(version).values()]
    sums = folder / "SHA256SUMS"
    require(sums.read_text() == checksums(assets), "Release checksum mismatch.")
    existing = read("git", "tag", "--list", tag)
    if existing:
        require(read("git", "rev-list", "-1", tag) == sha, "Tag points to another commit.")
    else:
        run("git", "tag", tag, sha)
    run("git", "push", "--atomic", "origin", "HEAD:refs/heads/main", "refs/tags/" + tag)
    gh = ["gh", "release"]
    drafts = read("gh", "api", "--paginate", f"repos/{REPO}/releases",
                  "--jq", '.[] | select(.draft) | .tag_name').splitlines()
    if tag in drafts:
        run(*gh, "upload", tag, *assets, sums, "--repo", REPO, "--clobber")
    else:
        run(*gh, "create", tag, *assets, sums, "--repo", REPO, "--verify-tag",
            "--draft", "--title", "DitherStudio " + version, "--generate-notes")
    run(*gh, "edit", tag, "--repo", REPO, "--draft=false")
    print(f"https://github.com/{REPO}/releases/tag/{tag}")


def checksums(paths):
    return "".join(f"{digest(path)}  {path.name}\n" for path in paths)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--dry-run", action="store_true")
    mode.add_argument("--resume", action="store_true")
    args = parser.parse_args()
    run("bash", "build_all.sh", "--doctor")
    require(platform.system() == "Darwin", "Run releases on the Mac build host.")
    require(read("git", "branch", "--show-current") == "main", "Switch to main first.")
    remote = read("git", "remote", "get-url", "--push", "--all", "origin")
    require(remote.removesuffix(".git") in ("git@github.com:" + REPO, "https://github.com/" + REPO),
            "Unexpected push destination for origin.")
    require(read("gh", "api", f"repos/{REPO}", "--jq", ".permissions.push") == "true",
            "GitHub push access required.")
    cmake = ROOT / "CMakeLists.txt"
    match = VERSION.search(cmake.read_text())
    require(match, "Expected a 0.1.x project version.")
    patch = int(match[2])
    if args.resume:
        version = f"0.1.{patch}"
        publish(version, ROOT / "dist" / ("v" + version))
        return

    tags = read("gh", "api", "--paginate", f"repos/{REPO}/tags", "--jq", ".[].name")
    numbers = [int(t.split(".")[-1]) for t in tags.splitlines() if re.fullmatch(r"v?0\.1\.\d+", t)]
    patch = max([patch, *numbers]) + 1
    version = f"0.1.{patch}"
    tag = "v" + version
    names = sorted(line[2:] for line in (ROOT / ".gitignore").read_text().splitlines()
                   if line.startswith("!/") and not line.endswith("/"))
    head = read("git", "rev-parse", "HEAD")
    remote_head = read("gh", "api", f"repos/{REPO}/commits/main", "--jq", ".sha")
    require(head == remote_head, "Sync main with GitHub before releasing.")
    require(not set(read("git", "ls-files").splitlines()).difference(names),
            "Unexpected files in the Git index. Review before releasing.")
    print(f"{tag} • {len(names)} approved source files • {REPO}")
    print(*packages(version).values(), "SHA256SUMS", sep="\n")
    if args.dry_run:
        return

    folder = ROOT / "dist" / tag
    require(not folder.exists(), f"Review existing {folder} before retrying.")
    original = {name: digest(ROOT / name) for name in names}
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=ROOT / "build") as tmp:
        snapshot = Path(tmp)
        for name in names:
            dest = snapshot / name
            dest.parent.mkdir(exist_ok=True, parents=True)
            shutil.copy2(ROOT / name, dest)
            require(digest(dest) == original[name], "Source changed while staging.")
        bumped = VERSION.sub(lambda m: m[1] + str(patch), cmake.read_text(), count=1)
        (snapshot / cmake.name).write_text(bumped)
        run("bash", "build_all.sh", "--notarize", cwd=snapshot)
        require(head == read("git", "rev-parse", "HEAD") and
                all(digest(ROOT / name) == original[name] for name in names),
                "Source changed during build. No release published.")
        out = snapshot / "publish"
        out.mkdir()
        assets = []
        for source, name in packages(version).items():
            target = out / name
            shutil.copy2(snapshot / "dist" / source, target)
            assets.append(target)
        (out / "SHA256SUMS").write_text(checksums(assets))
        folder.parent.mkdir(exist_ok=True)
        cmake.write_text(bumped)
        run("git", "add", "--", *names)
        run(sys.executable, "scripts/check.py", "--staged")
        require(set(read("git", "ls-files").splitlines()) == set(names), "Unexpected index contents.")
        run("git", "commit", "-m", "Release " + tag)
        out.rename(folder)
    publish(version, folder)


if __name__ == "__main__":
    main()
