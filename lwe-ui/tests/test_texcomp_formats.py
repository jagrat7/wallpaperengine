"""texcomp's BC4 and BC5 cache contract. With the stub encoder in a scratch cache: an R8 texture
caches as BC4 at 8 bytes a block and an RG88 one as BC5, each meta carrying the encoding revision, the
key version and the blob's digest; a pair without the current revision or key version, with a boolean
or unknown one, whose blob no longer matches its digest, or that holds fewer levels than expected is
encoded again; a pair without the v2- prefix is neither read nor changed; two sources with the same
first level and different lower levels get a pair each; an embedded R8 or RG88 picture, an animated
texture and a video are not eligible; an encoder that does not report the current
revision raises ShimOutdated and writes nothing; an encoder whose output has the wrong length fails
the texture and leaves no pair. The color chain matches a plain 2x2 box chain when each side is even
or 1, halves odd sides to the floor down to 1x1, weighs an odd edge texel into its neighbor, and keeps
a constant image one color with its alpha. Raw-GL textures parse as the engine reads them, sides beyond
the engine's bound are not eligible, and keys match the engine's golden vectors. The RGTC decoder used below matches the published palettes. With
LWE_TEST_BC7ENC naming a built lwe_bc7enc, the real encoder keeps R for BC4 and R and G for BC5 from
a block whose four channels differ, round-trips gradients at odd and tiny sizes, and gives the same
bytes banded and whole.
Run: PYTHONPATH=src python3 tests/test_texcomp_formats.py
"""
import _sandbox  # noqa: F401  (pins the engine socket before any lwe_ui import)
import hashlib
import io
import json
import os
import struct
import sys
import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "src"))
from _scene_pkg import STUB_ENCODER, _pkg, _tex  # noqa: E402
from lwe_ui import texcomp  # noqa: E402

_TMP = tempfile.TemporaryDirectory(prefix="lwe-texcomp-formats-")
_ROOT = Path(_TMP.name)
STUB = _ROOT / "stub_bc7enc"
OLD = _ROOT / "old_bc7enc"
SHORT = _ROOT / "short_bc7enc"
REAL = os.environ.get("LWE_TEST_BC7ENC", "")
#: half the widest step of an 8-entry palette spanning 0..255, the most a block may miss by
HALF_STEP = 19


def _pixels(seed: int, n: int) -> bytes:
    return bytes((seed * 37 + i * 13) & 255 for i in range(n))


def _fif_tex(fmt: int, w: int, h: int) -> bytes:
    """One texture whose single mip is an embedded PNG."""
    from PIL import Image
    buf = io.BytesIO()
    Image.new("LA", (w, h), (40, 200)).save(buf, "PNG")
    png = buf.getvalue()
    out = b"TEXV0005" + b"\x00" * 10
    out += struct.pack("<7I", fmt, 0, w, h, 0, 0, 0)
    out += b"TEXB0003" + b"\x00"
    out += struct.pack("<I", 1)
    out += struct.pack("<I", 13)
    out += struct.pack("<I", 1)
    out += struct.pack("<II", w, h)
    out += struct.pack("<Ii", 0, 0)
    out += struct.pack("<i", len(png)) + png
    return out


def _tex_levels(fmt: int, levels: list[tuple[int, int, bytes]]) -> bytes:
    """One raw texture whose single image stores the given levels."""
    w, h = levels[0][0], levels[0][1]
    out = b"TEXV0005" + b"\x00" * 10
    out += struct.pack("<7I", fmt, 0, w, h, 0, 0, 0)
    out += b"TEXB0003" + b"\x00"
    out += struct.pack("<I", 1)
    out += struct.pack("<I", 0xFFFFFFFF)
    out += struct.pack("<I", len(levels))
    for (mw, mh, raw) in levels:
        out += struct.pack("<II", mw, mh) + struct.pack("<Ii", 0, 0) + struct.pack("<i", len(raw)) + raw
    return out


def _bc4_palette(r0: int, r1: int) -> list[int]:
    if r0 > r1:
        return [r0, r1] + [round(((7 - i) * r0 + i * r1) / 7) for i in range(1, 7)]
    return [r0, r1] + [round(((5 - i) * r0 + i * r1) / 5) for i in range(1, 5)] + [0, 255]


def _bc4_decode(data: bytes, w: int, h: int) -> list[list[int]]:
    bw, bh = (w + 3) // 4, (h + 3) // 4
    out = [[0] * (bw * 4) for _ in range(bh * 4)]
    for by in range(bh):
        for bx in range(bw):
            blk = data[(by * bw + bx) * 8:(by * bw + bx) * 8 + 8]
            pal = _bc4_palette(blk[0], blk[1])
            bits = int.from_bytes(blk[2:8], "little")
            for i in range(16):
                out[by * 4 + i // 4][bx * 4 + i % 4] = pal[(bits >> (3 * i)) & 7]
    return [row[:w] for row in out[:h]]


def _bc5_decode(data: bytes, w: int, h: int) -> tuple[list[list[int]], list[list[int]]]:
    r = b"".join(data[i:i + 8] for i in range(0, len(data), 16))
    g = b"".join(data[i + 8:i + 16] for i in range(0, len(data), 16))
    return _bc4_decode(r, w, h), _bc4_decode(g, w, h)


def _encode(w: int, h: int, rgba: bytes, shimfmt: int) -> bytes:
    with ThreadPoolExecutor(4) as pool:
        return texcomp._encode_surface(w, h, rgba, shimfmt, pool, REAL)


def _gradient(w: int, h: int) -> bytes:
    return bytes(v for y in range(h) for x in range(w)
                 for v in (x * 255 // max(1, w - 1), y * 255 // max(1, h - 1), 7, 250))


def setUpModule() -> None:
    STUB.write_text(STUB_ENCODER, encoding="utf-8")
    OLD.write_text(STUB_ENCODER.replace("if sys.argv[1:] == ['--caps']:", "if False:"), encoding="utf-8")
    SHORT.write_text(STUB_ENCODER.replace("(8 if fmt == 4 else 16)", "(8 if fmt == 4 else 16) - 1"),
                     encoding="utf-8")
    for exe in (STUB, OLD, SHORT):
        exe.chmod(0o755)


class StubContractTest(unittest.TestCase):
    def setUp(self) -> None:
        self.cache = Path(tempfile.mkdtemp(dir=_ROOT, prefix="cache-"))
        self.scene = Path(tempfile.mkdtemp(dir=_ROOT, prefix="scene-"))
        self.r8 = _pixels(1, 128 * 128)
        self.rg = _pixels(2, 128 * 128 * 2)
        self.argb = _pixels(3, 128 * 128 * 4)
        (self.scene / "scene.pkg").write_bytes(_pkg({
            "materials/depth.tex": _tex(9, 128, 128, self.r8),
            "materials/normal.tex": _tex(8, 128, 128, self.rg),
            "materials/albedo.tex": _tex(0, 128, 128, self.argb)}))
        patches = (mock.patch.object(texcomp, "CACHE", str(self.cache)),
                   mock.patch.dict(os.environ, {"LWE_BC7ENC": str(STUB)}))
        for p in patches:
            p.start()
            self.addCleanup(p.stop)

    def name(self, raw: bytes) -> str:
        fmt = {len(self.r8): 9, len(self.rg): 8, len(self.argb): 0}[len(raw)]
        w = 128
        return texcomp._key_of(fmt, texcomp.UNKNOWN, [[(w, w, raw)]])

    def meta(self, raw: bytes) -> dict:
        return json.loads((self.cache / (self.name(raw) + ".meta")).read_text())

    def rewrite(self, raw: bytes, **fields) -> None:
        mp = self.cache / (self.name(raw) + ".meta")
        meta = json.loads(mp.read_text())
        for k, v in fields.items():
            if v is None:
                meta.pop(k, None)
            else:
                meta[k] = v
        mp.write_text(json.dumps(meta))

    def test_r8_and_rg88_cache_as_bc4_and_bc5_with_revision_and_digest(self) -> None:
        self.assertEqual(texcomp.encode_scene(str(self.scene), "1"), {"encoded": 3, "failed": 0, "total": 3})
        for raw, gl, block in ((self.r8, "BC4", 8), (self.rg, "BC5", 16)):
            meta = self.meta(raw)
            blob = (self.cache / (self.name(raw) + ".bc")).read_bytes()
            self.assertEqual(meta["gl"], gl)
            self.assertEqual((meta["enc"], meta["key"]), (texcomp.ENC_REVISION, texcomp.KEY_VERSION))
            self.assertEqual(meta["mips"], [[128, 128, 32 * 32 * block]])
            self.assertEqual(meta["bc_sha256"], hashlib.sha256(blob).hexdigest())
        self.assertEqual(texcomp.scan(str(self.scene))["todo"], 0)
        self.assertFalse(list(self.cache.glob("*.tmp")))

    def test_a_pair_without_the_current_revision_or_key_version_is_encoded_again(self) -> None:
        texcomp.encode_scene(str(self.scene), "1")
        self.rewrite(self.r8, enc=None)
        self.rewrite(self.rg, enc=True)
        self.rewrite(self.argb, key=1)
        self.assertEqual(texcomp.scan(str(self.scene))["todo"], 3)
        self.assertEqual(texcomp.encode_scene(str(self.scene), "1")["total"], 3)
        self.assertEqual(texcomp.scan(str(self.scene))["todo"], 0)
        self.rewrite(self.rg, enc=3)
        self.assertEqual(texcomp.scan(str(self.scene))["todo"], 1)

    def test_a_pair_under_the_mip0_key_is_neither_read_nor_touched(self) -> None:
        texcomp.encode_scene(str(self.scene), "1")
        legacy = hashlib.sha256(self.argb).hexdigest()
        for suffix in (".bc", ".meta"):
            (self.cache / (self.name(self.argb) + suffix)).rename(self.cache / (legacy + suffix))
        before = {p.name: p.read_bytes() for p in self.cache.iterdir()}
        self.assertEqual(texcomp.scan(str(self.scene))["todo"], 1)
        self.assertEqual(texcomp.encode_scene(str(self.scene), "1")["total"], 1)
        for name, data in before.items():
            self.assertEqual((self.cache / name).read_bytes(), data, name)
        self.assertTrue((self.cache / (self.name(self.argb) + ".meta")).exists())

    def test_an_entry_shorter_than_the_expected_chain_is_encoded_again(self) -> None:
        texcomp.encode_scene(str(self.scene), "1")
        meta = self.meta(self.argb)
        bc = self.cache / (self.name(self.argb) + ".bc")
        last = meta["mips"].pop()
        bc.write_bytes(bc.read_bytes()[:-last[2]])
        self.rewrite(self.argb, mips=meta["mips"], bc_sha256=hashlib.sha256(bc.read_bytes()).hexdigest())
        self.assertEqual(texcomp.scan(str(self.scene))["todo"], 1)

    def test_sources_with_the_same_first_level_and_different_lower_levels_get_their_own_pairs(self) -> None:
        top = _pixels(9, 128 * 128 * 2)
        a = _tex_levels(8, [(128, 128, top), (64, 64, b"\x14\xe6" * 4096)])
        b = _tex_levels(8, [(128, 128, top), (64, 64, b"\xdc\x0a" * 4096)])
        (self.scene / "scene.pkg").write_bytes(_pkg({"materials/a.tex": a, "materials/b.tex": b}))
        self.assertEqual(texcomp.encode_scene(str(self.scene), "1"), {"encoded": 2, "failed": 0, "total": 2})
        self.assertEqual(len(list(self.cache.glob("v2-*.meta"))), 2)
        self.assertEqual(texcomp.scan(str(self.scene))["todo"], 0)

    def test_a_side_beyond_the_engine_bound_is_not_eligible(self) -> None:
        tall = _tex(9, 128, 16384, bytes(128 * 16384))
        taller = _tex(9, 128, 16385, bytes(128 * 16385))
        (self.scene / "scene.pkg").write_bytes(_pkg({"materials/tall.tex": tall, "materials/taller.tex": taller}))
        facts = texcomp.scan(str(self.scene))
        self.assertEqual((facts["total"], facts["eligible"]), (2, 1))
        self.assertTrue(texcomp._layout_ok([(16384, 16384)]))
        self.assertFalse(texcomp._layout_ok([(16385, 1)]))
        self.assertFalse(texcomp._layout_ok([(1, 16385)]))
        self.assertFalse(texcomp._layout_ok([]))
        self.assertFalse(texcomp._layout_ok([(1, 1)] * 17))

    def test_animated_and_video_textures_are_not_eligible(self) -> None:
        still = _tex(0, 128, 128, self.argb)
        gif = bytearray(still)
        gif[22:26] = struct.pack("<I", 4)
        video = bytearray(still)
        video[22:26] = struct.pack("<I", 32)
        (self.scene / "scene.pkg").write_bytes(_pkg({"materials/gif.tex": bytes(gif),
                                                     "materials/video.tex": bytes(video),
                                                     "materials/sheet.tex": still + b"TEXS0003" + b"\x00" * 8,
                                                     "materials/still.tex": still}))
        facts = texcomp.scan(str(self.scene))
        self.assertEqual((facts["total"], facts["eligible"]), (4, 1))

    def test_a_blob_that_does_not_match_its_digest_is_encoded_again(self) -> None:
        texcomp.encode_scene(str(self.scene), "1")
        bc = self.cache / (self.name(self.rg) + ".bc")
        data = bytearray(bc.read_bytes())
        data[0] ^= 0xFF
        bc.write_bytes(bytes(data))
        self.assertEqual(texcomp.scan(str(self.scene))["todo"], 1)
        self.assertEqual(texcomp.encode_scene(str(self.scene), "1")["total"], 1)
        self.assertEqual(texcomp.scan(str(self.scene))["todo"], 0)

    def test_an_embedded_r8_or_rg88_picture_is_not_eligible(self) -> None:
        (self.scene / "scene.pkg").write_bytes(_pkg({"materials/a.tex": _fif_tex(8, 128, 128),
                                                     "materials/b.tex": _fif_tex(9, 128, 128)}))
        facts = texcomp.scan(str(self.scene))
        self.assertEqual((facts["total"], facts["eligible"]), (2, 0))

    def test_an_encoder_without_the_current_revision_writes_nothing(self) -> None:
        with mock.patch.dict(os.environ, {"LWE_BC7ENC": str(OLD)}):
            self.assertFalse(texcomp.shim_current())
            self.assertFalse(texcomp.scan(str(self.scene))["shim"])
            with self.assertRaises(texcomp.ShimOutdated):
                texcomp.encode_scene(str(self.scene), "1")
        self.assertEqual(list(self.cache.iterdir()), [])

    def test_output_of_the_wrong_length_fails_the_texture(self) -> None:
        with mock.patch.dict(os.environ, {"LWE_BC7ENC": str(SHORT)}):
            self.assertEqual(texcomp.encode_scene(str(self.scene), "1"), {"encoded": 0, "failed": 3, "total": 3})
        self.assertEqual(list(self.cache.iterdir()), [])


def _box_gen_mips(rgba: bytes, w: int, h: int):
    """A plain 2x2 box chain in linear light, for sizes whose sides are each even or 1."""
    import numpy as np

    def s2l(c):
        return np.where(c <= 10.31475, (c / 255.0) / 12.92, (((c / 255.0) + 0.055) / 1.055) ** 2.4)

    def l2s(v):
        return np.where(v <= 0.0031308, v * 12.92 * 255.0, (1.055 * (v ** (1 / 2.4)) - 0.055) * 255.0)

    cur = np.frombuffer(rgba, dtype=np.uint8).reshape(h, w, 4).astype(np.float64)
    cur = np.concatenate([s2l(cur[..., :3]), cur[..., 3:4] / 255.0], axis=2)
    mw, mh = w, h
    yield (mw, mh, rgba)
    while mw > 1 or mh > 1:
        nw, nh = max(1, mw // 2), max(1, mh // 2)
        c = cur
        pw, ph = nw * 2, nh * 2
        if c.shape[1] < pw or c.shape[0] < ph:
            c = np.pad(c, ((0, ph - c.shape[0]), (0, pw - c.shape[1]), (0, 0)), mode="edge")
        cur = c.reshape(nh, 2, nw, 2, 4).mean(axis=(1, 3))
        mw, mh = nw, nh
        rgb = np.clip(l2s(cur[..., :3]), 0, 255)
        a = np.clip(cur[..., 3:4] * 255.0, 0, 255)
        yield (mw, mh, np.concatenate([rgb, a], axis=2).astype(np.uint8).tobytes())


class MipChainTest(unittest.TestCase):
    def test_even_sides_match_a_plain_box_chain(self) -> None:
        for w, h in ((128, 128), (256, 64), (64, 256), (1, 16), (16, 1), (8, 2), (1, 1)):
            rgba = _pixels(w * 7 + h, w * h * 4)
            self.assertEqual(list(texcomp._gen_mips(rgba, w, h)), list(_box_gen_mips(rgba, w, h)), (w, h))

    def test_odd_sides_halve_to_the_floor_down_to_1x1(self) -> None:
        for w, h in ((129, 128), (128, 129), (130, 128), (1, 3), (3, 1), (257, 231), (737, 835), (152, 225)):
            rgba = _pixels(w + h, w * h * 4)
            levels = list(texcomp._gen_mips(rgba, w, h))
            self.assertEqual([(a, b) for a, b, _ in levels], texcomp._expected_levels("BC7", [[(w, h, b"")]]))
            for a, b, data in levels:
                self.assertEqual(len(data), a * b * 4, (w, h, a, b))

    def test_an_odd_edge_texel_counts_toward_its_neighbor(self) -> None:
        black, white = bytes([0, 0, 0, 255]), bytes([255, 255, 255, 255])
        levels = list(texcomp._gen_mips(black + black + white, 3, 1))
        self.assertEqual(levels[-1], (1, 1, bytes([156, 156, 156, 255])))
        levels = list(texcomp._gen_mips(black + black + white, 1, 3))
        self.assertEqual(levels[-1], (1, 1, bytes([156, 156, 156, 255])))

    def test_a_constant_image_stays_one_color_with_its_alpha(self) -> None:
        for px in (bytes([200, 100, 50, 255]), bytes([200, 100, 50, 0]), bytes([12, 240, 7, 128])):
            for w, h in ((257, 231), (129, 128), (737, 835), (256, 256)):
                levels = list(texcomp._gen_mips(px * (w * h), w, h))
                first = levels[1][2][:4]
                self.assertEqual(first[3], px[3], (px, w, h))
                for _w, _h, data in levels[1:]:
                    self.assertEqual(data, first * (_w * _h), (px, w, h, _w, _h))


def _rawgl(fmt: int, tw: int, th: int, levels: list[tuple[int, int, bytes, bool]], words=(0, 0),
           placeholder: int = 1) -> bytes:
    """One TEXB0004 raw-GL texture: levels of (w, h, pixels, lz4); the first level's size comes from
    the header, later levels carry width, height and a flag word."""
    out = b"TEXV0005" + b"\x00" * 10
    out += struct.pack("<7I", fmt, 0, tw, th, 0, 0, 0)
    out += b"TEXB0004" + b"\x00"
    out += struct.pack("<I", 1)
    out += struct.pack("<III", 0xFFFFFFFF, 0, len(levels)) + struct.pack("<II", *words)
    out += struct.pack("<I", placeholder)
    for i, (w, h, pixels, lz4) in enumerate(levels):
        if i > 0:
            out += struct.pack("<III", w, h, 0)
        body = _lz4(pixels) if lz4 else pixels
        out += struct.pack("<ii", len(pixels), len(body)) + body
    return out


def _lz4(data: bytes) -> bytes:
    import ctypes
    lib = ctypes.CDLL("liblz4.so.1")
    bound = lib.LZ4_compressBound(len(data))
    dst = ctypes.create_string_buffer(bound)
    n = lib.LZ4_compress_default(data, dst, len(data), bound)
    return dst.raw[:n]


class ParserTest(unittest.TestCase):
    def test_raw_gl_levels_take_the_first_size_from_the_header(self) -> None:
        top, low = _pixels(1, 128 * 128 * 2), _pixels(2, 64 * 64 * 2)
        for words, placeholder in (((0, 0), 1), ((256, 64), 0)):
            for lz4 in (False, True):
                fmt, fif, tw, th, images, still = texcomp.parse_tex_full(
                    _rawgl(8, 128, 128, [(128, 128, top, lz4), (64, 64, low, lz4)], words, placeholder))
                self.assertEqual((fmt, fif, still), (8, texcomp.UNKNOWN, True))
                self.assertEqual(images, [[(128, 128, top), (64, 64, low)]], (words, lz4))

    def test_raw_gl_with_a_bad_level_count_does_not_parse(self) -> None:
        data = bytearray(_rawgl(8, 128, 128, [(128, 128, bytes(128 * 128 * 2), False)]))
        data[67:71] = struct.pack("<I", 17)
        with self.assertRaises(ValueError):
            texcomp.parse_tex_full(bytes(data))


class KeyTest(unittest.TestCase):
    def test_keys_match_the_engine_golden_vectors(self) -> None:
        u = texcomp.UNKNOWN
        cases = (
            (0, u, [(2, 1, bytes([1, 2, 3, 4, 5, 6, 7, 8]))],
             "v2-f5a3090517709de97c15f942eb1061cd24ff99c8995036755221aa4e1c4dfab1"),
            (8, u, [(4, 4, bytes(range(32))), (2, 2, bytes(8))],
             "v2-df6780f11c876cda1c83c85e56138d547e1cdbda5957853b7825656a17c5299c"),
            (8, u, [(4, 4, bytes(range(32))), (2, 2, b"\x01" + bytes(7))],
             "v2-078496c5122a7a9f6bc484bdbb6032731870661f2e77678ae0587ac70f57d597"),
            (9, u, [(4, 8, bytes(range(32)))],
             "v2-9a012fe0fb8b1ff5564a005a2431899e4f758757a8dac618802713b80fac376e"),
            (0, 13, [(1, 1, b"PNGDATA")],
             "v2-a5e45355527c03cc0130991f50af34abedb05d82a278d4ad32d22ad541983122"),
        )
        for fmt, fif, levels, want in cases:
            self.assertEqual(texcomp._key_of(fmt, fif, [levels]), want)


class DecoderTest(unittest.TestCase):
    def test_palettes_match_the_rgtc_formulas(self) -> None:
        self.assertEqual(_bc4_palette(210, 0), [210, 0, 180, 150, 120, 90, 60, 30])
        self.assertEqual(_bc4_palette(0, 200), [0, 200, 40, 80, 120, 160, 0, 255])


@unittest.skipUnless(REAL, "set LWE_TEST_BC7ENC to a built lwe_bc7enc")
class RealEncoderTest(unittest.TestCase):
    def test_it_reports_the_current_revision(self) -> None:
        self.assertEqual(texcomp.shim_revision(REAL), texcomp.ENC_REVISION)

    def test_a_block_whose_channels_differ_keeps_r_for_bc4_and_rg_for_bc5(self) -> None:
        rgba = bytes([31, 211, 73, 139]) * 16
        self.assertEqual(_bc4_decode(_encode(4, 4, rgba, 4), 4, 4), [[31] * 4] * 4)
        r, g = _bc5_decode(_encode(4, 4, rgba, 5), 4, 4)
        self.assertEqual((r, g), ([[31] * 4] * 4, [[211] * 4] * 4))

    def test_gradients_round_trip_at_odd_and_tiny_sizes(self) -> None:
        for w, h in ((1, 1), (3, 2), (5, 7), (129, 131), (410, 266)):
            rgba = _gradient(w, h)
            src_r = [[rgba[(y * w + x) * 4] for x in range(w)] for y in range(h)]
            src_g = [[rgba[(y * w + x) * 4 + 1] for x in range(w)] for y in range(h)]
            r, g = _bc5_decode(_encode(w, h, rgba, 5), w, h)
            r4 = _bc4_decode(_encode(w, h, rgba, 4), w, h)
            for got, want in ((r, src_r), (g, src_g), (r4, src_r)):
                errs = [abs(a - b) for gr, wr in zip(got, want) for a, b in zip(gr, wr)]
                self.assertLessEqual(max(errs), HALF_STEP, (w, h))
                if w * h >= 1024:
                    self.assertLess(sum(errs) / len(errs), 3.0, (w, h))

    def test_banded_and_whole_output_are_the_same_bytes(self) -> None:
        import subprocess
        w, h = 300, 517
        rgba = _gradient(w, h)
        for shimfmt in (4, 5, 7):
            whole = subprocess.run([REAL], input=struct.pack("<III", w, h, shimfmt) + rgba,
                                   capture_output=True, check=True).stdout
            self.assertEqual(_encode(w, h, rgba, shimfmt), whole, shimfmt)


if __name__ == "__main__":
    unittest.main(verbosity=2)
