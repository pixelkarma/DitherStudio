"""Stage a Developer ID release using existing Keychain references."""
import argparse
import json
import os
from pathlib import Path
import plistlib
import subprocess
import tempfile
import shutil
import zipfile

root = Path(__file__).resolve().parent
build = root / "build"
source = build / "release/DitherStudio.app"


def run(*args):
    result = subprocess.run(args, capture_output=True, text=True)
    if result.returncode:
        message = (result.stderr or result.stdout).strip()
        for value in (identity, profile):
            if value:
                message = message.replace(value, "[local reference]")
        raise SystemExit(f"{args[0]} failed. {message}")
    return result.stdout


def archive(app, output):
    # AppleDouble files beside framework symlinks can invalidate the seal
    # when an extractor materializes them as regular files.
    run("ditto", "-c", "-k", "--norsrc", "--noextattr", "--noacl",
        "--keepParent", app, output)
    with zipfile.ZipFile(output) as archive:
        if any(part.startswith("._") or part == "__MACOSX"
               for name in archive.namelist() for part in Path(name).parts):
            raise SystemExit("Unexpected AppleDouble metadata in release archive.")


def verify_archive(output, notarized):
    with tempfile.TemporaryDirectory(dir=build) as check:
        run("ditto", "-x", "-k", output, check)
        extracted = Path(check) / "DitherStudio.app"
        run("codesign", "--verify", "--deep", "--strict", extracted)
        run(extracted / "Contents/MacOS/DitherStudio", "-platform", "offscreen", "--test")
        if notarized:
            run("xcrun", "stapler", "validate", extracted)
            run("spctl", "--assess", "--type", "execute", extracted)


def sign(path):
    keychain = os.getenv("DITHER_KEYCHAIN")
    options = ["--keychain", keychain] if keychain else []
    if path.suffix == ".appex":
        options.extend(["--entitlements", str(root / "previews/sandbox.entitlements")])
    run("codesign", *options, "--force", "--options", "runtime", "--timestamp",
        "--sign", identity, path)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--notarize", action="store_true",
                        help="Submit signed build to Apple and staple the accepted ticket")
    parser.add_argument("--app", type=Path, default=source)
    parser.add_argument("--output", type=Path, default=build)
    args = parser.parse_args()
    source = args.app.resolve()
    args.output.mkdir(parents=True, exist_ok=True)
    prefs = Path.home() / "Library/Preferences/com.visuallua.Visual Lua.plist"
    defaults = plistlib.loads(prefs.read_bytes()) if prefs.exists() else {}
    identity = os.getenv("DITHER_SIGN_ID") or defaults.get("signing.default.identity")
    profile = os.getenv("DITHER_NOTARY_PROFILE") or defaults.get("signing.default.notaryProfile")
    if not identity or (args.notarize and not profile):
        raise SystemExit("Missing Developer ID or notary profile reference.")
    contents = source / "Contents"
    info = plistlib.loads((contents / "Info.plist").read_bytes())
    if info["CFBundleIdentifier"] != "com.pixelkarma.ditherstudio":
        raise SystemExit("Unexpected bundle identifier.")
    for item in ["LICENSE", "PRIVACY.txt", "notices/NOTICES.txt"]:
        if not (contents / "Resources" / item).is_file():
            raise SystemExit(f"Missing {item}")
    with tempfile.TemporaryDirectory(dir=build) as temp:
        app = Path(temp) / source.name
        shutil.copytree(source, app, symlinks=True, ignore=shutil.ignore_patterns(".DS_Store"))
        contents = app / "Contents"
        for lib in sorted(contents.rglob("*.dylib")):
            if not lib.is_symlink():
                sign(lib)
        for framework in sorted(contents.rglob("*.framework"),
                                key=lambda p: -len(p.parts)):
            sign(framework)
        for extension in (contents / "PlugIns").glob("*.appex"):
            sign(extension)
        sign(app)
        run("codesign", "--verify", "--deep", "--strict", app)
        if "Authority=Developer ID Application:" not in subprocess.check_output(
            ["codesign", "-dv", "--verbose=4", app], stderr=subprocess.STDOUT, text=True
        ):
            raise SystemExit("Developer ID Application signature required.")
        run(contents / "MacOS/DitherStudio", "-platform", "offscreen", "--test")
        if args.notarize:
            submission = Path(temp) / "submission.zip"
            archive(app, submission)
            response = json.loads(run("xcrun", "notarytool", "submit", submission,
                                      "--keychain-profile", profile, "--wait",
                                      "--output-format", "json"))
            if response.get("status") != "Accepted":
                raise SystemExit(f"Notarization unsuccessful: {response.get('id')}")
            run("xcrun", "stapler", "staple", app)
            run("xcrun", "stapler", "validate", app)
            run("spctl", "--assess", "--type", "execute", app)
        label = "notarized" if args.notarize else "signed"
        release = args.output / f"DitherStudio-{info['CFBundleShortVersionString']}-{label}.zip"
        archive(app, Path(temp) / release.name)
        verify_archive(Path(temp) / release.name, args.notarize)
        (Path(temp) / release.name).replace(release)
        print(release)
