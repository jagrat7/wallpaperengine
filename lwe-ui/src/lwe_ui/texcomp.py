"""Texture compression for the Workshop wizard.

This is the ingest pipeline from the parity campaign's `lwe-texcache` tool, ported into
the panel so the wizard's Compression phase can run it natively - no external tool, no
engine involvement. The CACHE CONTRACT IS THE ENGINE'S and must not drift:

  * key   = "v2-" + sha256 hex over the source's format, image type and every STORED
    (post-LZ4, pre-image-decode) level with its size (`_key_of`; the engine's
    Render/TexcacheMeta.cpp::TexcacheKey builds the same bytes);
  * blob  = `<key>.bc` - the per-mip encoded blocks, concatenated in mip order;
  * meta  = `<key>.meta` - json {src, wallpaper, fif, gl, fmt_src, tw, th, mips, enc, key,
    bc_sha256} with mips = [[w, h, blockBytes], ...], enc the encoding revision, key the
    key version and bc_sha256 the blob's digest;
  * a valid pair is never rewritten, which is also what makes re-benching a compressed
    scene instant. Pairs without the v2- prefix are neither read nor written. Each file lands by tmp + rename under a cache lock; the meta lands last and
    names the blob's digest, so a reader that finds a mismatched pair falls back to raw.

ELIGIBILITY: ARGB8888/R8/RG88 only (DXT ships compressed already; BC7 cannot beat it),
R8/RG88 only as raw pixels (an embedded picture uploads as RGBA), one still image (no
animation or video, which the engine never takes from the cache), >=128px, data-texture names exempt (lut/ramp/noise/mask/
displace/distort/flow/gradientmap - shaders read those as math and block quantization
corrupts them), plus the wallpaper's own exempt.txt.

ALL-CORE comes from band splitting: BC7/BC4/BC5 encode independent 4x4 blocks in
row-major order, so a level cut into 4-row-aligned bands and concatenated re-forms the
byte-identical whole-surface encoding. The shim (`lwe_bc7enc`, ISPC alpha_slow - the
A24-gated profile) stays the single encoder; parallelism is N shim processes.

FIF textures (embedded PNG/JPEG) are real - one shipped scene carries two 8K backgrounds - and are
decoded with PIL exactly as the tool did; the parity guard (decoded dims must equal the
header's) skips a lying mip rather than caching it.
"""
from __future__ import annotations

from .storage import paths
import ctypes
import fcntl
import glob
import hashlib
import json
import logging
import os
import re
import struct
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from io import BytesIO
from typing import Any, Callable

CACHE = str(paths.engine_state_dir() / "texcache")
SHIM = os.path.expanduser("~/.local/bin/lwe_bc7enc")

#: source format -> (shim fmt code, source channels, GL name)
FMTMAP = {0: (7, 4, "BC7"), 9: (4, 1, "BC4"), 8: (5, 2, "BC5")}
FMTNAME = {0: "ARGB8888", 9: "R8", 8: "RG88", 1: "RGB888", 2: "RGB565",
           4: "DXT5", 6: "DXT3", 7: "DXT1", 12: "BC7"}
#: compressed bytes/texel by shim fmt: BC7 1.0, BC4 0.5, BC5 1.0
_BC_BPT = {7: 1.0, 4: 0.5, 5: 1.0}
#: bytes per 4x4 block by GL name
_BLOCK_BYTES = {"BC7": 16, "BC4": 8, "BC5": 16}
#: the encoding revision this producer writes and the engine requires of every entry
ENC_REVISION = 2
#: the key version of the pairs this producer reads and writes
KEY_VERSION = 2
#: the largest side and the most levels the engine takes from the cache
MAX_DIMENSION = 16384
MAX_LEVELS = 16
_KEY_DOMAIN = b"lwe-texcache-key\x00"
#: TextureFlags_IsGif and TextureFlags_Video
_ANIMATED_FLAGS = 4 | 32
#: bytes/texel the engine uploads for an uncached texture, by source format
_UPLOAD_BPT = {0: 4, 9: 1, 8: 2}
EXEMPT_RE = re.compile(r"lut|ramp|gradientmap|noise|displace|distort|flow|mask", re.I)
UNKNOWN = 0xFFFFFFFF

_lz4 = None


def _lz4_dec(src: bytes, dsz: int) -> bytes:
    global _lz4
    if _lz4 is None:
        lib = ctypes.CDLL("liblz4.so.1")
        lib.LZ4_decompress_safe.argtypes = [ctypes.c_char_p, ctypes.c_char_p,
                                            ctypes.c_int, ctypes.c_int]
        lib.LZ4_decompress_safe.restype = ctypes.c_int
        _lz4 = lib
    dst = ctypes.create_string_buffer(dsz)
    n = _lz4.LZ4_decompress_safe(src, dst, len(src), dsz)
    if n < 0:
        raise ValueError("lz4 decompress failed")
    return dst.raw[:n]


def shim_path() -> str:
    return str(os.environ.get("LWE_BC7ENC") or SHIM)


def shim_available() -> bool:
    p = shim_path()
    return os.path.isfile(p) and os.access(p, os.X_OK)


def shim_revision(path: str | None = None) -> int:
    """The encoding revision the shim at path reports for --caps, 0 when it reports none."""
    p = path or shim_path()
    try:
        out = subprocess.run([p, "--caps"], stdin=subprocess.DEVNULL, capture_output=True,
                             timeout=10)
    except (OSError, subprocess.SubprocessError):
        return 0
    words = out.stdout.decode("ascii", "replace").split()
    if out.returncode != 0 or len(words) != 2 or words[0] != "lwe_bc7enc" or not words[1].isdigit():
        return 0
    return int(words[1])


def shim_current(path: str | None = None) -> bool:
    """True when the shim exists and encodes at this producer's revision."""
    p = path or shim_path()
    return os.path.isfile(p) and os.access(p, os.X_OK) and shim_revision(p) == ENC_REVISION


class ShimOutdated(Exception):
    """The selected encoder does not report the current encoding revision."""


class PackageError(Exception):
    """A wallpaper's package could not be read: an OS error, or a truncated or corrupt file."""


def read_pkg(path: str) -> dict[str, bytes]:
    b = open(path, "rb").read()
    o = [0]

    def u32() -> int:
        v = struct.unpack_from("<I", b, o[0])[0]
        o[0] += 4
        return v

    def s() -> bytes:
        n = u32()
        v = b[o[0]:o[0] + n]
        o[0] += n
        return v

    s()
    count = u32()
    entries = {}
    for _ in range(count):
        name = s().decode("utf8", "replace")
        off = u32()
        ln = u32()
        entries[name] = (off, ln)
    base = o[0]
    return {name: b[base + off:base + off + ln] for name, (off, ln) in entries.items()}


def parse_tex(data: bytes):
    """-> (fmt, fif, tw, th, images) with images = [[(mw, mh, storedBytes), ...], ...].

    storedBytes are post-LZ4 - for raw formats the pixel payload, for FIF the embedded
    PNG/JPEG file bytes. The engine's cache key hashes exactly these.
    """
    fmt, fif, tw, th, images, _still = parse_tex_full(data)
    return fmt, fif, tw, th, images


def parse_tex_full(data: bytes):
    """parse_tex's fields and whether the texture is one still image: no animation flag, no
    video flag or mp4 container, and no TEXS animation section after the images."""
    o = [0]

    def u32() -> int:
        v = struct.unpack_from("<I", data, o[0])[0]
        o[0] += 4
        return v

    def i32() -> int:
        v = struct.unpack_from("<i", data, o[0])[0]
        o[0] += 4
        return v

    def nstr() -> bytes:
        st = o[0]
        while data[o[0]] != 0:
            o[0] += 1
        o[0] += 1
        return data[st:o[0] - 1]

    if data[:8] != b"TEXV0005":
        raise ValueError("bad TEXV")
    o[0] = 18
    fmt = u32()
    flags = u32()
    tw = u32()
    th = u32()
    u32(); u32(); u32()
    cm = data[o[0]:o[0] + 8]
    o[0] += 9
    ic = u32()
    cv = int(cm[4:8])
    fif = UNKNOWN
    isvid = 0
    rawgl = 0
    if cm.startswith(b"TEXB0004"):
        fif = u32()
        isvid = u32()
        # the engine's TextureParser: raw pixels (no image type, not an mp4) use the raw-GL
        # layout, an mp4 keeps the 0004 per-mip header, an embedded image parses as 0003
        if fif == UNKNOWN and isvid != 1:
            rawgl = u32()
            u32(); u32()
            if rawgl == 0 or rawgl > 16:
                raise ValueError("raw-GL level count")
        elif fif != UNKNOWN:
            cv = 3
    elif cm.startswith(b"TEXB0003"):
        fif = u32()
    images = []
    for ii in range(ic):
        mc = u32()
        mips = []
        if rawgl:
            for mi in range(rawgl):
                mw, mh = tw, th
                if ii > 0 or mi > 0:
                    mw = u32()
                    mh = u32()
                    u32()
                unc = i32()
                csz = i32()
                if unc <= 0 or csz <= 0:
                    raise ValueError("raw-GL level size")
                if unc != csz:
                    raw = _lz4_dec(data[o[0]:o[0] + csz], unc)
                    if len(raw) != unc:
                        raise ValueError("raw-GL level decompressed to the wrong length")
                    o[0] += csz
                else:
                    raw = data[o[0]:o[0] + unc]
                    o[0] += unc
                mips.append((mw, mh, raw))
            images.append(mips)
            continue
        for _ in range(mc):
            if cv == 4:
                u32(); u32(); nstr(); u32()
            mw = u32()
            mh = u32()
            comp = 0
            unc = 0
            if cv in (2, 3, 4):
                comp = u32()
                unc = i32()
            csz = i32()
            if comp == 0:
                unc = csz
            blob = data[o[0]:o[0] + csz]
            o[0] += csz
            raw = _lz4_dec(blob, unc) if comp == 1 else blob
            mips.append((mw, mh, raw))
        images.append(mips)
    still = (not flags & _ANIMATED_FLAGS and isvid != 1 and ic == 1
             and not data[o[0]:o[0] + 4] == b"TEXS")
    return fmt, fif, tw, th, images, still


def _to_rgba(raw: bytes, w: int, h: int, ch: int) -> bytes:
    n = w * h
    if ch == 4:
        return raw[:n * 4]
    import numpy as np
    a = np.frombuffer(raw[:n * ch], dtype=np.uint8).reshape(h, w, ch)
    out = np.zeros((h, w, 4), np.uint8)
    out[..., 3] = 255
    out[..., :ch] = a
    return out.tobytes()


def _area_half(c, axis: int):
    """Halve one axis by area: an even length averages pairs, an odd length 2n+1 gives n
    texels that each weigh three source texels by their overlap."""
    import numpy as np
    s = c.shape[axis]
    if s == 1:
        return c
    n = s // 2
    take = lambda i: np.take(c, i, axis=axis)  # noqa: E731
    j = np.arange(n)
    if s % 2 == 0:
        return take(2 * j) * 0.5 + take(2 * j + 1) * 0.5
    shape = [1] * c.ndim
    shape[axis] = n
    w0 = ((n - j) / s).reshape(shape)
    w2 = ((j + 1) / s).reshape(shape)
    # written around the middle tap so equal taps cancel and a constant stays exact
    mid = take(2 * j + 1)
    return mid + w0 * (take(2 * j) - mid) + w2 * (take(2 * j + 2) - mid)


def _gen_mips(rgba: bytes, w: int, h: int):
    """sRGB-correct box chain for level-0-only color textures (tool-verbatim math). A level
    whose sides are each even or 1 is reduced 2x2; a level
    with an odd side above 1 is reduced by area (_area_half)."""
    import numpy as np

    def s2l(c):
        return np.where(c <= 10.31475, (c / 255.0) / 12.92,
                        (((c / 255.0) + 0.055) / 1.055) ** 2.4)

    def l2s(l):
        return np.where(l <= 0.0031308, l * 12.92 * 255.0,
                        (1.055 * (l ** (1 / 2.4)) - 0.055) * 255.0)

    cur = np.frombuffer(rgba, dtype=np.uint8).reshape(h, w, 4).astype(np.float64)
    cur = np.concatenate([s2l(cur[..., :3]), cur[..., 3:4] / 255.0], axis=2)
    mw, mh = w, h
    yield (mw, mh, rgba)
    while mw > 1 or mh > 1:
        nw, nh = max(1, mw // 2), max(1, mh // 2)
        if (mw % 2 == 0 or mw == 1) and (mh % 2 == 0 or mh == 1):
            c = cur
            pw, ph = nw * 2, nh * 2
            if c.shape[1] < pw or c.shape[0] < ph:
                c = np.pad(c, ((0, ph - c.shape[0]), (0, pw - c.shape[1]), (0, 0)),
                           mode="edge")
            cur = c.reshape(nh, 2, nw, 2, 4).mean(axis=(1, 3))
        else:
            cur = _area_half(_area_half(cur, 1), 0)
        mw, mh = nw, nh
        rgb = np.clip(l2s(cur[..., :3]), 0, 255)
        a = np.clip(cur[..., 3:4] * 255.0, 0, 255)
        yield (mw, mh, np.concatenate([rgb, a], axis=2).astype(np.uint8).tobytes())


def _decode_levels(fmt: int, fif: int, images) -> list[tuple[int, int, bytes]] | None:
    """The tool's per-texture pipeline up to encode input; None = parity/size skip."""
    from PIL import Image
    shimfmt, ch, _gl = FMTMAP[fmt]
    levels: list[tuple[int, int, bytes]] = []
    if fif not in (None, UNKNOWN):
        for (mw, mh, blob) in images[0]:
            im = Image.open(BytesIO(blob)).convert("RGBA")
            if im.width != mw or im.height != mh:
                return None            # parity guard: never cache a lying mip
            levels.append((mw, mh, im.tobytes()))
    else:
        for (mw, mh, raw) in images[0]:
            if len(raw) < mw * mh * ch:
                return None
            levels.append((mw, mh, _to_rgba(raw, mw, mh, ch)))
    if len(levels) == 1 and shimfmt == 7:
        levels = list(_gen_mips(levels[0][2], levels[0][0], levels[0][1]))
    return levels


def _iter_eligible(d: str):
    """Yield (pkgKey, baseName, fmt, fif, tw, th, images) for each eligible texture."""
    for k, base, fmt, fif, tw, th, images in _iter_scene_all(d):
        if fmt is not None:
            yield k, base, fmt, fif, tw, th, images


def _key_of(fmt: int, fif: int, images) -> str:
    """The pair name for this source: "v2-" and the sha256 of the key domain, the key version,
    format, image type, image count and level count, then each stored level's width, height
    and byte length followed by its bytes, all integers little-endian (Render/TexcacheMeta.cpp::TexcacheKey)."""
    sha = hashlib.sha256(_KEY_DOMAIN)
    sha.update(struct.pack("<IIIII", KEY_VERSION, fmt, fif, 1, len(images[0])))
    for (mw, mh, raw) in images[0]:
        sha.update(struct.pack("<IIQ", mw, mh, len(raw)))
        sha.update(raw)
    return "v2-" + sha.hexdigest()


def _expected_levels(gl: str, images) -> list[tuple[int, int]]:
    """The levels an entry holds: the source's own chain, one level for BC4 and BC5, else
    the generated chain to 1x1 (Render/TexcacheMeta.cpp::texcacheExpectedLevels)."""
    levels = [(mw, mh) for (mw, mh, _raw) in images[0]]
    if len(levels) != 1 or gl != "BC7":
        return levels
    w, h = levels[0]
    while w > 1 or h > 1:
        w, h = max(1, w // 2), max(1, h // 2)
        levels.append((w, h))
    return levels


def _int(v) -> bool:
    return isinstance(v, int) and not isinstance(v, bool)


def _layout_ok(levels: list[tuple[int, int]]) -> bool:
    """The engine's bounds on an entry: 1 to MAX_LEVELS levels, each side 1 to MAX_DIMENSION."""
    return (0 < len(levels) <= MAX_LEVELS
            and all(1 <= w <= MAX_DIMENSION and 1 <= h <= MAX_DIMENSION for w, h in levels))


def _cached(key: str, fmt: int, images) -> bool:
    """True when key's pair is a complete, current encoding of this source; the engine
    applies the same rule (Render/TexcacheMeta.cpp::acceptTexcacheMeta)."""
    gl = FMTMAP[fmt][2]
    bcp = os.path.join(CACHE, key + ".bc")
    try:
        with open(os.path.join(CACHE, key + ".meta")) as f:
            meta = json.load(f)
        size = os.path.getsize(bcp)
    except (OSError, ValueError):
        return False
    if not isinstance(meta, dict) or meta.get("gl") != gl:
        return False
    for field, want in (("enc", ENC_REVISION), ("key", KEY_VERSION)):
        if not _int(meta.get(field)) or meta[field] != want:
            return False
    digest = meta.get("bc_sha256")
    if not isinstance(digest, str) or not re.fullmatch(r"[0-9a-f]{64}", digest):
        return False
    mips = meta.get("mips")
    expected = _expected_levels(gl, images)
    if not _layout_ok(expected) or not isinstance(mips, list) or len(mips) != len(expected):
        return False
    total = 0
    for m, (w, h) in zip(mips, expected):
        if (not isinstance(m, list) or len(m) < 3 or not all(_int(v) for v in m[:3])
                or m[0] != w or m[1] != h
                or m[2] != ((w + 3) // 4) * ((h + 3) // 4) * _BLOCK_BYTES[gl]):
            return False
        total += m[2]
    if total != size:
        return False
    sha = hashlib.sha256()
    try:
        with open(bcp, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                sha.update(chunk)
    except OSError:
        return False
    return sha.hexdigest() == digest


def purge_wallpaper(wid: str) -> int:
    """Delete every cache row whose meta belongs to this wallpaper (trash cleanup).

    Ownership comes from the meta's `wallpaper` field, so shared keys are never an
    issue: a key is written by exactly one wallpaper's encode pass. Unreadable meta
    rows are skipped, not guessed at. Returns the number of rows removed; POSIX
    unlink is safe even if the engine still maps a .bc."""
    wid = str(wid)
    removed = 0
    try:
        names = os.listdir(CACHE)
    except OSError:
        return 0
    for name in names:
        if not name.endswith(".meta"):
            continue
        try:
            with open(os.path.join(CACHE, name)) as f:
                owner = json.load(f).get("wallpaper")
        except Exception:
            continue
        if str(owner) != wid:
            continue
        base = name[: -len(".meta")]
        for suffix in (".bc", ".meta"):
            try:
                os.remove(os.path.join(CACHE, base + suffix))
            except OSError:
                pass
        removed += 1
    return removed


def scan(d: str) -> dict[str, Any]:
    """Read-only eligibility inspection of one wallpaper directory.

    -> {total, eligible, cached, todo, raw_mb, bc_mb, shim} where raw/bc cover only
    the TODO set (what Start Compression would actually process), full mip chains
    included, bc estimated at the target format's bytes/texel.
    """
    total = eligible = cached = 0
    raw = bc = 0.0
    for _k, _base, fmt, fif, _tw, _th, images in _iter_scene_all(d):
        total += 1
        if fmt is None:
            continue
        eligible += 1
        if _cached(_key_of(fmt, fif, images), fmt, images):
            cached += 1
            continue
        shimfmt, _ch, _gl = FMTMAP[fmt]
        for (mw, mh, _raw) in images[0]:
            raw += mw * mh * 4
            bc += mw * mh * _BC_BPT[shimfmt]
    return {"total": total, "eligible": eligible, "cached": cached,
            "todo": eligible - cached,
            "raw_mb": int(raw / 1048576), "bc_mb": int(bc / 1048576),
            "shim": shim_current()}


def printable(name: str) -> str:
    """name for one line of text: every character str.isprintable refuses (controls, format and
    unassigned characters, and separators but the space, U+2028 and U+2029 among them) as "?", the rule
    importer._clean_title keeps titles by."""
    return "".join(ch if ch.isprintable() else "?" for ch in name)


def links(d: str) -> list[str]:
    """The names of d's packages and exempt.txt that are symbolic links (lstat), sorted: the scan
    and the encoder read none of them."""
    names = {os.path.basename(p) for p in glob.glob(os.path.join(d, "*.pkg"))} | {"exempt.txt"}
    return sorted(name for name in names if os.path.islink(os.path.join(d, name)))


def _iter_scene_all(d: str):
    """Like _iter_eligible but ALSO yields ineligible textures (fmt=None) so the scan
    can report an honest total for the card. A package or exempt.txt that is a link is not read."""
    skipped = links(d)
    for name in skipped:
        logging.getLogger(__name__).info("compress %s: link not read: %s", d, printable(name))
    pk = [p for p in glob.glob(os.path.join(d, "*.pkg")) if os.path.basename(p) not in skipped]
    if not pk:
        return
    try:
        files = read_pkg(pk[0])
    except (OSError, struct.error) as exc:
        raise PackageError(pk[0]) from exc
    exempt_extra: set[str] = set()
    ex_path = os.path.join(d, "exempt.txt")
    if "exempt.txt" not in skipped and os.path.exists(ex_path):
        exempt_extra = {ln.strip() for ln in open(ex_path) if ln.strip()}
    for k in sorted(files):
        if not k.endswith(".tex"):
            continue
        base = os.path.basename(k)
        try:
            fmt, fif, tw, th, images, still = parse_tex_full(files[k])
        except Exception:
            continue
        if not images or not images[0]:
            continue
        ok = (fmt in FMTMAP and still and tw >= 128 and th >= 128
              and _layout_ok(_expected_levels(FMTMAP[fmt][2], images))
              and (fmt == 0 or fif in (None, UNKNOWN))
              and not EXEMPT_RE.search(base) and base not in exempt_extra)
        yield k, base, (fmt if ok else None), fif, tw, th, images


def _encode_surface(w: int, h: int, rgba: bytes, shimfmt: int,
                    pool: ThreadPoolExecutor, shim: str | None = None) -> bytes:
    """One level through the shim, band-split across the pool for big surfaces.

    Bands are 4-row aligned; blocks are independent and row-major, so the concat is
    byte-identical to a whole-surface encode.
    """
    exe = shim or shim_path()
    block = 8 if shimfmt == 4 else 16

    def run(bw: int, bh: int, data: bytes) -> bytes:
        p = subprocess.run([exe],
                           input=struct.pack("<III", bw, bh, shimfmt) + data,
                           capture_output=True)
        if p.returncode != 0:
            raise RuntimeError("encoder: " + p.stderr.decode("utf8", "replace"))
        if len(p.stdout) != ((bw + 3) // 4) * ((bh + 3) // 4) * block:
            raise RuntimeError(f"encoder: {len(p.stdout)} bytes for a {bw}x{bh} surface")
        return p.stdout

    if h < 128:
        return run(w, h, rgba)
    bh = max(4, ((h + 31) // 32 + 3) // 4 * 4)
    futures = []
    y = 0
    while y < h:
        bandh = min(bh, h - y)
        futures.append(pool.submit(run, w, bandh, rgba[y * w * 4:(y + bandh) * w * 4]))
        y += bandh
    return b"".join(f.result() for f in futures)


def _publish(key: str, blob: bytes, meta: bytes) -> int:
    """Land key's blob, then its meta, each by tmp + rename, under the cache lock so two
    writers never interleave a pair. Returns the bytes on disk."""
    bcp = os.path.join(CACHE, key + ".bc")
    mp = os.path.join(CACHE, key + ".meta")
    tmps: list[str] = []
    try:
        for data in (blob, meta):
            fd, tmp = tempfile.mkstemp(dir=CACHE, prefix=key + ".", suffix=".tmp")
            tmps.append(tmp)
            with os.fdopen(fd, "wb") as f:
                f.write(data)
            os.chmod(tmp, 0o644)
        with open(CACHE.rstrip("/") + ".lock", "a") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX)
            os.replace(tmps[0], bcp)
            os.replace(tmps[1], mp)
        tmps = []
    finally:
        for tmp in tmps:
            try:
                os.remove(tmp)
            except OSError:
                pass
    return os.path.getsize(bcp) + os.path.getsize(mp)


def encode_scene(d: str, wid: str,
                 progress: Callable[[int, int], None] | None = None,
                 cancelled: Callable[[], bool] | None = None,
                 workers: int | None = None,
                 measure: dict[str, int] | None = None) -> dict[str, int]:
    """Encode every eligible-and-uncached texture of one wallpaper into the cache. Raises
    ShimOutdated, writing nothing, when there is work and the encoder is not current.

    progress(done, total) fires per finished texture; cancelled() is polled between
    textures (a started texture always completes - a torn cache entry must never
    exist, and atomic rename guarantees it doesn't).

    A measure dict receives "eligible" (eligible textures, cached or not) and, over the
    textures encoded in this run, "bytes_before" (their stored levels at the engine's
    upload size), "bytes_after" (the block bytes written) and "disk_bytes" (the .bc and
    .meta files written, each key's pair once). A failed texture adds to none of them.
    """
    jobs = []
    eligible = 0
    for k, _base, fmt, fif, tw, th, images in _iter_eligible(d):
        eligible += 1
        if not _cached(_key_of(fmt, fif, images), fmt, images):
            jobs.append((k, fmt, fif, tw, th, images))
    total = len(jobs)
    shim = shim_path()
    if jobs and shim_revision(shim) != ENC_REVISION:
        raise ShimOutdated(shim)
    done = encoded = failed = 0
    before = after = disk = 0
    on_disk: set[str] = set()
    if progress:
        progress(0, total)
    os.makedirs(CACHE, exist_ok=True)
    nworkers = workers or os.cpu_count() or 8
    with ThreadPoolExecutor(max_workers=nworkers) as pool:
        for (k, fmt, fif, tw, th, images) in jobs:
            if cancelled and cancelled():
                break
            shimfmt, _ch, glname = FMTMAP[fmt]
            try:
                levels = _decode_levels(fmt, fif, images)
                if levels is None:
                    failed += 1
                    continue
                blocks = []
                meta_mips = []
                for (mw, mh, rgba) in levels:
                    blk = _encode_surface(mw, mh, rgba, shimfmt, pool, shim)
                    blocks.append(blk)
                    meta_mips.append([mw, mh, len(blk)])
                key = _key_of(fmt, fif, images)
                blob = b"".join(blocks)
                # meta carries the HEADER dims, exactly as the tool wrote (mip0 can be
                # smaller than the padded header - e.g. an 8192x4096 header over an
                # 8192x3240 mip0)
                meta = {"src": k, "wallpaper": wid, "fif": int(fif),
                        "gl": glname, "fmt_src": FMTNAME.get(fmt, fmt),
                        "tw": tw, "th": th, "mips": meta_mips,
                        "enc": ENC_REVISION, "key": KEY_VERSION,
                        "bc_sha256": hashlib.sha256(blob).hexdigest()}
                written = _publish(key, blob, json.dumps(meta).encode())
                encoded += 1
                before += sum(mw * mh for (mw, mh, _raw) in images[0]) * _UPLOAD_BPT[fmt]
                after += sum(len(blk) for blk in blocks)
                if key not in on_disk:
                    disk += written
                on_disk.add(key)
            except Exception:
                failed += 1
            finally:
                done += 1
                if progress:
                    progress(done, total)
    if measure is not None:
        measure.update(eligible=eligible, bytes_before=before, bytes_after=after, disk_bytes=disk)
    return {"encoded": encoded, "failed": failed, "total": total}
