#!/usr/bin/env python3
"""Make an installed engine directory self-contained, so it runs from any folder.

    python3 bundle.py <install-dir>

<install-dir> is what `cmake --install --component lwe` produced. This:

1. walks the NEEDED graph of every ELF file in it, resolving each entry with ldd,
   and copies every library that isn't on the exclude list below into
   <install-dir>/lib, without descending into excluded libraries;
2. strips every ELF file (--strip-unneeded);
3. sets RUNPATH to $ORIGIN on each bundled library, since DT_RUNPATH only covers an
   object's own NEEDED entries and bundled libraries need each other, and makes sure
   every installed ELF that needs a bundled library looks in $ORIGIN/lib;
4. keeps only the en-US CEF locale.

The exclude list holds what has to come from the running system (glibc, the GL
dispatch and drivers) and what every desktop able to run Electron already has.
Everything else is bundled.
"""

import os
import re
import shutil
import subprocess
import sys

EXCLUDE = [
    # glibc and the C++ runtime
    r"ld-linux.*", r"libc", r"libm", r"libmvec", r"libdl", r"libpthread", r"librt",
    r"libresolv", r"libutil", r"libstdc\+\+", r"libgcc_s",
    # GL dispatch and drivers; CEF's own unversioned libEGL.so/libGLESv2.so are in
    # the install root and never reach this list
    r"libGL", r"libGLX", r"libOpenGL", r"libGLdispatch", r"libEGL", r"libgbm", r"libdrm.*",
    # display, session and sound servers
    r"libX11", r"libX11-xcb", r"libXau", r"libXdmcp", r"libXext", r"libXfixes", r"libXrender",
    r"libXrandr", r"libXi", r"libXcursor", r"libXinerama", r"libXcomposite", r"libXdamage",
    r"libXtst", r"libxcb.*", r"libxkbcommon.*", r"libxshmfence", r"libwayland-.*",
    r"libdbus-1", r"libpulse.*", r"libasound", r"libsystemd", r"libudev",
    # what Chromium-based apps already need from the system
    r"libnss3", r"libnssutil3", r"libsmime3", r"libnspr4", r"libplc4", r"libplds4",
    r"libatk-1\.0", r"libatk-bridge-2\.0", r"libatspi", r"libcups",
    r"libglib-2\.0", r"libgobject-2\.0", r"libgio-2\.0", r"libgmodule-2\.0", r"libgthread-2\.0",
    r"libexpat", r"libfontconfig", r"libfreetype", r"libharfbuzz.*",
    # base libraries
    r"libz", r"libzstd", r"liblzma", r"libbz2", r"liblz4", r"libpcre2-.*", r"libffi",
    r"libselinux", r"libmount", r"libblkid", r"libuuid", r"libgcrypt", r"libgpg-error", r"libcap",
]
EXCLUDE_RE = re.compile(r"^(?:%s)\.so(?:\.[0-9.]+)?$" % "|".join(EXCLUDE))


def is_excluded(soname):
    return EXCLUDE_RE.match(soname) is not None


def is_elf(path):
    if os.path.islink(path) or not os.path.isfile(path):
        return False
    with open(path, "rb") as f:
        return f.read(4) == b"\x7fELF"


def run(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True).stdout


def needed(path):
    out = run("readelf", "-d", "-W", path)
    return re.findall(r"\(NEEDED\)\s+Shared library: \[([^\]]+)\]", out)


def runpath(path):
    out = run("readelf", "-d", "-W", path)
    m = re.search(r"\((?:RUNPATH|RPATH)\)\s+Library (?:runpath|rpath): \[([^\]]*)\]", out)
    return m.group(1).split(":") if m else []


def resolve(path):
    """Map each library ldd loads for `path` to the file it resolves to (None if not found)."""
    env = {k: v for k, v in os.environ.items() if k != "LD_LIBRARY_PATH"}
    out = subprocess.run(["ldd", path], capture_output=True, text=True, env=env).stdout
    found = {}
    for line in out.splitlines():
        m = re.match(r"\s*(\S+) => (?:(/\S+)|not found)", line)
        if m:
            found[m.group(1)] = m.group(2)
    return found


def main():
    root = os.path.realpath(sys.argv[1])
    libdir = os.path.join(root, "lib")
    os.makedirs(libdir, exist_ok=True)

    installed = sorted(
        os.path.join(d, f)
        for d, _, files in os.walk(root)
        if not os.path.realpath(d).startswith(libdir)
        for f in files
        if is_elf(os.path.join(d, f))
    )
    installed_names = {os.path.basename(p) for p in installed}

    # name -> source path on the build system, for each bundled library
    bundled = {}
    # (object, source path to read NEEDED and resolve from)
    queue = [(p, p) for p in installed]
    needs_lib = set()
    missing = []
    while queue:
        obj, source = queue.pop()
        names = needed(source)
        resolved = None
        for name in names:
            if is_excluded(name) or name in installed_names:
                continue
            if obj in installed:
                needs_lib.add(obj)
            if name in bundled:
                continue
            if resolved is None:
                resolved = resolve(source)
            where = resolved.get(name)
            if not where:
                missing.append(f"{name} (needed by {os.path.basename(obj)})")
                continue
            bundled[name] = os.path.realpath(where)
            queue.append((os.path.join(libdir, name), bundled[name]))

    if missing:
        sys.exit("cannot resolve: " + ", ".join(sorted(set(missing))))

    for name, source in sorted(bundled.items()):
        shutil.copyfile(source, os.path.join(libdir, name))
        os.chmod(os.path.join(libdir, name), 0o755)

    # strip before patchelf: strip can mangle a file patchelf has rewritten
    elves = installed + [os.path.join(libdir, n) for n in bundled]
    for path in elves:
        subprocess.run(["strip", "--strip-unneeded", path], check=True)

    for name in bundled:
        subprocess.run(["patchelf", "--set-rpath", "$ORIGIN", os.path.join(libdir, name)], check=True)
    for path in sorted(needs_lib):
        rp = runpath(path)
        if "$ORIGIN/lib" not in rp:
            rel = os.path.relpath(libdir, os.path.dirname(path))
            want = ["$ORIGIN", "$ORIGIN/" + rel] + [p for p in rp if p not in ("$ORIGIN",)]
            subprocess.run(["patchelf", "--set-rpath", ":".join(want), path], check=True)
            print(f"set RUNPATH of {os.path.relpath(path, root)} to {':'.join(want)}")

    locales = os.path.join(root, "locales")
    if os.path.isdir(locales):
        for f in os.listdir(locales):
            if f != "en-US.pak":
                os.remove(os.path.join(locales, f))

    print(f"bundled {len(bundled)} libraries into lib/:")
    for name in sorted(bundled):
        print(f"  {name}  ({os.path.getsize(os.path.join(libdir, name)) // 1024} KiB)")


if __name__ == "__main__":
    main()
