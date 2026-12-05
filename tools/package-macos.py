#!/usr/bin/env python3
"""Build a standalone Cine Encoder .pkg installer or drag-to-install .dmg on macOS."""
import argparse
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile


def run(*args, capture=False):
    result = subprocess.run([str(arg) for arg in args], check=True, text=True,
                            stdout=subprocess.PIPE if capture else None)
    return result.stdout if capture else None


def system(path):
    return path.startswith(("/usr/lib/", "/System/Library/"))


def load_commands(binary):
    # Read Mach-O load commands, rather than treating the dylib's own
    # LC_ID_DYLIB (which otool -L also lists) as a dependency.
    loads, rpaths = set(), set()
    command = ""
    for line in run("otool", "-l", binary, capture=True).splitlines():
        line = line.strip()
        if line.startswith("cmd "):
            command = line[4:]
        match = re.fullmatch(r"(name|path) (.+) \(offset \d+\)", line)
        if not match:
            continue
        key, path = match.groups()
        if command == "LC_RPATH" and key == "path":
            rpaths.add(path)
        elif key == "name" and command in {
            "LC_LOAD_DYLIB", "LC_LOAD_WEAK_DYLIB", "LC_REEXPORT_DYLIB",
            "LC_LOAD_UPWARD_DYLIB", "LC_LAZY_LOAD_DYLIB",
        }:
            loads.add(path)
    return sorted(loads), sorted(rpaths)


def expand(path, source, executable):
    for token, base in (("@loader_path", source.parent),
                        ("@executable_path", executable.parent)):
        if path == token or path.startswith(token + "/"):
            return base / path[len(token):].lstrip("/")
    return Path(path) if path.startswith("/") else None


def resolve(name, source, executable, rpaths):
    if name.startswith("@rpath/"):
        candidates = [base / name[len("@rpath/"):] for base in rpaths]
    else:
        candidates = [expand(name, source, executable)]
    matches = {path.resolve() for path in candidates if path is not None and path.is_file()}
    if len(matches) != 1:
        raise RuntimeError(f"{source}: cannot resolve {name} uniquely ({sorted(map(str, matches))})")
    return matches.pop()


def bundle(executables, frameworks):
    libraries = {}
    changes = {}
    processed = set()

    def direct_libraries(executable):
        deps, raw_rpaths = load_commands(executable)
        rpaths = tuple(filter(None, (expand(p, executable, executable) for p in raw_rpaths)))
        return {resolve(dep, executable, executable, rpaths) for dep in deps if not system(dep)}

    app_libraries = direct_libraries(executables[0][0])
    probe_libraries = direct_libraries(executables[1][0])
    for component in ("libavcodec.", "libavutil."):
        app_component = {p for p in app_libraries if p.name.startswith(component)}
        probe_component = {p for p in probe_libraries if p.name.startswith(component)}
        if not app_component or app_component != probe_component:
            raise RuntimeError(f"The app and encoding probe must link to the same {component}dylib")

    def visit(source, target, executable, inherited=()):
        deps, raw_rpaths = load_commands(source)
        own = tuple(filter(None, (expand(p, source, executable) for p in raw_rpaths)))
        rpaths = tuple(dict.fromkeys((*own, *inherited)))
        key = (source, executable, rpaths)
        if key in processed:
            return
        processed.add(key)
        edits, removals = changes.setdefault(target, ({}, raw_rpaths))
        for name in deps:
            if system(name):
                continue
            library = resolve(name, source, executable, rpaths)
            if system(str(library)):
                edits[name] = str(library)
                continue
            if library.suffix != ".dylib":
                raise RuntimeError(f"Unsupported external dependency: {library}")
            dest = frameworks / library.name
            previous = libraries.setdefault(dest, library)
            if previous != library:
                raise RuntimeError(f"Conflicting libraries named {dest.name}: {previous}, {library}")
            if dest not in changes:
                shutil.copyfile(library, dest)
                dest.chmod(0o755)
            rewritten = ("@loader_path/" if target.parent == frameworks else
                         "@executable_path/../Frameworks/") + dest.name
            if name in edits and edits[name] != rewritten:
                raise RuntimeError(f"{target}: {name} resolves differently across load paths")
            edits[name] = rewritten
            visit(library, dest, executable, rpaths)

    for source, target in executables:
        visit(source, target, source)
    archs = set(run("lipo", "-archs", executables[0][1], capture=True).split())
    for target, (edits, removals) in changes.items():
        if not archs <= set(run("lipo", "-archs", target, capture=True).split()):
            raise RuntimeError(f"{target} does not contain all app architectures: {sorted(archs)}")
        options = []
        for old, new in edits.items():
            if old != new:
                options.extend(("-change", old, new))
        for path in removals:
            options.extend(("-delete_rpath", path))
        if target in libraries:
            options.extend(("-id", "@rpath/" + target.name))
        if options:
            run("install_name_tool", *options, target)
        deps, paths = load_commands(target)
        if paths:
            raise RuntimeError(f"Unexpected remaining RPATH in {target}: {paths}")
        for dep in deps:
            if not system(dep):
                if not dep.startswith(("@loader_path/", "@executable_path/")):
                    raise RuntimeError(f"External dependency remains in {target}: {dep}")
                path = resolve(dep, target, executables[0][1], ())
                if path not in libraries:
                    raise RuntimeError(f"Dependency is outside bundled libraries: {path}")
    return list(libraries)


def build_installer(app, root, stage, pkg, identity):
    with (app / "Contents/Info.plist").open("rb") as file:
        info = plistlib.load(file)
    components = stage / "components.plist"
    with components.open("wb") as file:
        plistlib.dump([{
            "RootRelativeBundlePath": app.relative_to(root).as_posix(),
            "BundleIsRelocatable": False,
            "BundleOverwriteAction": "upgrade",
        }], file)
    parts = stage / "components"
    parts.mkdir()
    component = parts / "CineEncoder-component.pkg"
    run("pkgbuild", "--root", root, "--component-plist", components,
        "--identifier", info["CFBundleIdentifier"], "--version", info["CFBundleVersion"],
        "--install-location", "/Applications", component)
    distribution = stage / "Distribution.xml"
    run("productbuild", "--synthesize", "--package", component, distribution)
    run("productbuild", "--distribution", distribution, "--package-path", parts,
        *(("--sign", identity) if identity else ()), pkg)


def normalize_payload_modes(app):
    # Installer changes ownership to root:wheel. Preserve execute permission
    # on code, but make bundle resources readable by the eventual user.
    for directory, subdirs, files in os.walk(app):
        directory = Path(directory)
        directory.chmod(0o755)
        for name in files:
            path = directory / name
            if not path.is_symlink():
                path.chmod(0o755 if path.stat().st_mode & 0o111 else 0o644)


def build_disk_image(root, image, identity):
    (root / "Applications").symlink_to("/Applications")
    run("hdiutil", "create", "-srcfolder", root, "-volname", "Cine Encoder",
        "-fs", "HFS+", "-format", "UDZO", image)
    run("hdiutil", "verify", image)
    if identity != "-":
        run("codesign", "--sign", identity, "--timestamp", image)
        run("codesign", "--verify", "--strict", image)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--probe", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if sys.platform != "darwin":
        parser.error("packaging requires macOS")
    output = args.output.resolve()
    if output.suffix not in (".pkg", ".dmg"):
        parser.error("--output must end in .pkg or .dmg")
    is_pkg = output.suffix == ".pkg"
    app_id = os.environ.get("CINE_MACOS_APP_IDENTITY") or "-"
    pkg_id = os.environ.get("CINE_MACOS_INSTALLER_IDENTITY")
    notary = os.environ.get("CINE_MACOS_NOTARY_PROFILE")
    if is_pkg and bool(pkg_id) != (app_id != "-"):
        parser.error("provide both signing identities for .pkg distribution")
    if notary and app_id == "-":
        parser.error("provide a Developer ID Application identity before notarization")
    os.umask(0o022)
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="cine-package-", dir=output.parent) as temp:
        stage = Path(temp)
        root = stage / "root"
        root.mkdir()
        app = root / "CineEncoder.app"
        run("ditto", args.app.resolve(), app)
        contents = app / "Contents"
        frameworks = contents / "Frameworks"
        frameworks.mkdir()
        exe = Path("Contents/MacOS/cine_encoder")
        test = contents / "MacOS/cine-x265-probe"
        shutil.copyfile(args.probe, test)
        test.chmod(0o755)
        libs = bundle([(args.app.resolve() / exe, app / exe),
                       (args.probe.resolve(), test)], frameworks)
        # Mach-O edits invalidate any existing signatures. The staged probe
        # must run without falling back to MacPorts or the build directory.
        for binary in [*libs, test]:
            run("codesign", "--force", "--sign", "-", binary)
        clean_env = {k: v for k, v in os.environ.items() if not k.startswith("DYLD_")}
        for arch in run("lipo", "-archs", app / exe, capture=True).split():
            subprocess.run(["arch", "-" + arch, str(test)], env=clean_env, check=True)
        test.unlink()
        sign = ["codesign", "--force", "--sign", app_id]
        if app_id != "-":
            sign.extend(("--timestamp", "--options", "runtime"))
        for path in [*libs, app]:
            run(*sign, path)
        normalize_payload_modes(app)
        run("codesign", "--verify", "--deep", "--strict", app)
        artifact = stage / output.name
        if is_pkg:
            build_installer(app, root, stage, artifact, pkg_id)
        else:
            build_disk_image(root, artifact, app_id)
        if notary:
            run("xcrun", "notarytool", "submit", artifact, "--keychain-profile", notary, "--wait")
            run("xcrun", "stapler", "staple", artifact)
            run("xcrun", "stapler", "validate", artifact)
        artifact.replace(output)
    print(output)


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        sys.exit(f"Packaging failed: {error}")
