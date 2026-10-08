// lwe_bc7enc - BC7/BC4/BC5 encoder over ISPCTextureCompressor. --caps prints the encoder revision.
// stdin : [u32 width][u32 height][u32 fmt (7=BC7,4=BC4,5=BC5)][RGBA8 pixels = width*height*4 bytes]
// stdout: blocks in raster order, edge-padded to 4x4; BC4 encodes R and BC5 encodes R and G.
#include "ispc_texcomp.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static constexpr int kRevision = 2;

static uint32_t rd32 () {
    uint32_t v = 0;
    if (fread (&v, 4, 1, stdin) != 1) {
	fprintf (stderr, "lwe_bc7enc: short read\n");
	exit (2);
    }
    return v;
}

int main (int argc, char** argv) {
    if (argc > 1) {
	if (strcmp (argv[1], "--caps") == 0) {
	    printf ("lwe_bc7enc %d\n", kRevision);
	    return 0;
	}
	fprintf (stderr, "lwe_bc7enc: unknown argument %s\n", argv[1]);
	return 2;
    }
    const uint32_t w = rd32 (), h = rd32 (), fmt = rd32 ();
    if (w == 0 || h == 0 || w > 16384 || h > 16384) {
	fprintf (stderr, "lwe_bc7enc: bad dims %ux%u\n", w, h);
	return 2;
    }
    if (fmt != 7 && fmt != 4 && fmt != 5) {
	fprintf (stderr, "lwe_bc7enc: bad fmt %u\n", fmt);
	return 2;
    }
    std::vector<uint8_t> rgba ((size_t)w * h * 4);
    if (fread (rgba.data (), 1, rgba.size (), stdin) != rgba.size ()) {
	fprintf (stderr, "lwe_bc7enc: short pixel read\n");
	return 2;
    }
    // ISPC reads RGBA8 for BC7, packed R8 for BC4 and packed RG8 for BC5
    const uint32_t channels = (fmt == 7) ? 4u : (fmt == 5) ? 2u : 1u;
    const uint32_t pw = (w + 3u) & ~3u;
    const uint32_t ph = (h + 3u) & ~3u;
    std::vector<uint8_t> padded ((size_t)pw * ph * channels);
    for (uint32_t y = 0; y < ph; y++) {
	const uint32_t sy = (y < h) ? y : h - 1;
	for (uint32_t x = 0; x < pw; x++) {
	    const uint32_t sx = (x < w) ? x : w - 1;
	    memcpy (&padded[((size_t)y * pw + x) * channels], &rgba[((size_t)sy * w + sx) * 4], channels);
	}
    }
    rgba_surface surf;
    surf.ptr = padded.data ();
    surf.width = (int32_t)pw;
    surf.height = (int32_t)ph;
    surf.stride = (int32_t)(pw * channels);

    const uint32_t blocks = (pw / 4) * (ph / 4);
    const uint32_t bpb = (fmt == 4) ? 8u : 16u;
    std::vector<uint8_t> dst ((size_t)blocks * bpb);

    if (fmt == 7) {
	bc7_enc_settings s;
	GetProfile_alpha_slow (&s);
	CompressBlocksBC7 (&surf, dst.data (), &s);
    } else if (fmt == 4) {
	CompressBlocksBC4 (&surf, dst.data ());
    } else {
	CompressBlocksBC5 (&surf, dst.data ());
    }
    if (fwrite (dst.data (), 1, dst.size (), stdout) != dst.size ()) {
	fprintf (stderr, "lwe_bc7enc: short write\n");
	return 2;
    }
    return 0;
}
