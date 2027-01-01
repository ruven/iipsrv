# AGENTS.md

IIPImage/iipsrv is a C++ image server (tile streaming + IIIF/IIP/DeepZoom/Zoomify). Build is autotools; the server is configured entirely through **environment variables** at startup (no config file) — the only CLI args are `--bind <socket>` and `--backlog N`, for standalone FCGI listening. `--backlog` must come after `--bind` (argv is matched strictly in order), and both args are compiled out by `--enable-debug-mode`. GPLv3, single-maintainer project. Default branch is `master`.

## Build & verify

From a git clone you MUST run `./autogen.sh` first — `configure`, `Makefile.in`, etc. are gitignored generated files that only exist after autogen.

```sh
./autogen.sh && ./configure && make
```

- `autogen.sh` needs autoconf/automake/libtool. Configure also hard-fails if pkg-config's `pkg.m4` macros are missing (`PKG_PROG_PKG_CONFIG` is called unconditionally), even if you don't use OpenJPEG.
- After any change to `configure.ac` or `Makefile.am`, you must re-run `./autogen.sh && ./configure` — plain `make` won't pick up new modules.
- Binary: `src/iipsrv.fcgi` (gitignored `*.fcgi`, so never commit it).
- `make install` installs it as `iipsrv` (no `.fcgi`) into sbin (`--prefix` controls location), plus its own `iipsrv.8` man page.
- Optional features (PNG, WebP, AVIF, JPEG-XL via libjxl >= 0.7, OpenJPEG, memcached, Eigen, glob) are auto-enabled if configure finds them; disable with `--disable-<opt>`. Eigen enables PCA/decorrelation-stretch. OpenJPEG is auto-detected via pkg-config `libopenjp2`, or point configure at an OpenJPEG source tree with `--with-openjpeg=DIR`; `--disable-openjpeg` turns it off. Kakadu (`--with-kakadu=DIR`) is mutually exclusive with OpenJPEG and disables it automatically.
- If no system `libfcgi` is found (detected via `fcgiapp.h` plus a working `FCGI_Accept`), the bundled copy under `fcgi/` builds a private `libfcgi.a` linked directly into `src/iipsrv.fcgi`. `fcgi/` is build support only: it installs no headers, libraries, man pages, or other artifacts. With bundled FCGI, `make install` still installs only the `iipsrv` binary and its own man page.
- CI's Debian package set (useful to reproduce the full-featured build): `libfcgi-dev libtiff-dev libpng-dev libturbojpeg-dev libwebp-dev libavif-dev libjxl-dev libmemcached-dev libopenjp2-7-dev libeigen3-dev`.
- Windows builds are separate: Visual Studio solutions in `windows/` (2010, 2017, 2022, 2026) using vcpkg. Ignore for Linux/macOS work, but keep the 2022/2026 project/filter files in sync when adding or removing core source files.

### Testing

- `make check` builds and runs the Automake test suite in `tests/`: 24 doctest-based test programs plus the CGI smoke test `tests/check_smoke.sh` (25 tests with all optional features). Test programs link the existing object files built in `src/` directly (excluding `Main.o`), so run `make check` from the top-level build directory; `make -C tests check TESTS=<name>` selects an individual test. See `tests/README` for the per-test breakdown and how to add new tests.
- Always-built tests: `test_buffer` (RawTile ownership/copy/move and Compressor buffer growth), `test_cache` (LRU tile cache), `test_sha256`, `test_url` (decode/escape/sanitize), `test_view` (sizing/resolution/regions), `test_parameters` (Task parameter handlers incl. BPC), `test_transforms`, `test_resample`, `test_geometry` (flip/rotate), `test_channel_transforms` (flatten/greyscale/binary), `test_watermark`, `test_inject` (JPEG metadata injection), `test_iiif`, `test_deepzoom`, `test_zoomify` (protocol handlers served in-process against generated pyramid TIFF fixtures via the `test_protocol_utils.h` harness), `test_encoder_jpeg`, `test_encoder_tiff`, `test_reader_tiff`, `test_reader_jpeg`.
- Codec tests are feature-gated to mirror configure: `test_encoder_png` (`ENABLE_PNG`), `test_encoder_webp` (`ENABLE_WEBP`), `test_encoder_avif` (`ENABLE_AVIF`), `test_encoder_jxl` (`ENABLE_JXL`), and `test_reader_jp2` (`ENABLE_OPENJPEG`).
- Tests use the vendored `tests/doctest/doctest.h` and generate their own image fixtures at run time; no sample images are required. `tests/check_smoke.sh` runs `../src/iipsrv.fcgi` in CGI mode with a temporary `LOGFILE` and checks that startup logging works.
- The practical way to test changes manually: `./configure --enable-debug-mode` (this also defines `KAKADU_DEBUG`/`OPENJPEG_DEBUG`/`JPEG_DEBUG`), then rebuild. The resulting binary reads protocol requests from stdin (no FCGI/web server needed) and writes each response to `iipsrv.debug` in the cwd:

  ```sh
  ./src/iipsrv.fcgi < requests.txt   # each line like FIF=img.tif&WID=500&CVT=JPEG
  ```

- The repo ships **no sample images**. Real protocol testing needs your own tiled pyramid TIFF/JPEG2000/JPEG reachable via `FILESYSTEM_PREFIX`.

## Architecture

Entry point is `src/Main.cc` (query parsing, cache/signal handling, request dispatch). Everything lives in `src/`; there is no library separation. For the full request pipeline, data model and per-file reference, read `DEVELOPMENT.md`.

- Protocol handlers: `FIF.cc`, `JTL.cc`, `TIL.cc`, `CVT.cc`, `OBJ.cc` (IIP), plus `IIIF.cc`, `DeepZoom.cc`, `Zoomify.cc`, `SPECTRA.cc`, `PFL.cc`.
- Image decoders: `TPTImage.cc` (TIFF), `JPEGImage.cc`, `KakaduImage.cc`/`OpenJPEGImage.cc` (JPEG2000, only one compiled via `HAVE_KAKADU`/`HAVE_OPENJPEG`), `DSOImage.cc` (dlopen modules, only with `--enable-modules` and configured via `DECODER_MODULES`).
- Encoders: `JPEGCompressor`, `PNGCompressor`, `WebPCompressor`, `AVIFCompressor`, `JXLCompressor`, `TIFFCompressor`. All derive from `Compressor`, which defines `supportsBitDepth()`/`supportsChannels()`, `closestSupportedBitDepth()`, `setBitDepth()`, and the compressor-owned output buffer helper `resizeBuffer()`.
- Metadata/processing: `EXIF.cc` (EXIF/GPS), `ICC.cc` (ICC command stub; ICC/XMP embedding lives in the compressors), `Watermark.cc`, `SHA256.h`.
- Core infrastructure: `TileManager`, `Task` (thread pool), `Cache`, `View` (resolution/tile math), `Transforms` (image processing), `RawTile` (in-memory tile type), `IIPResponse` (output), `Environment` (config getters from env vars), `Writer` (FCGI/file output).
- Image statistics: `Statistics.h` defines the image-level `Histogram` struct (12-bit uint16 counts, `total` = sum of stored counts, `saturated` flag, histogram bit depth). It is stored on `IIPImage`, not `RawTile`. The CDF is recomputed on demand and is not cached.

Input images must be tiled pyramid TIFF, JPEG2000, or JPEG.

### High bit-depth support

- `BPC=8|16|32|16F|32F` is opt-in and must appear **before** `CVT`/`PTL`/`JTL`; values are case-insensitive. `View::bpc` stores the requested encoded depth (`16` for `16F`, `32` for `32F`) and `View::sample_type` records fixed vs floating point. There is no `View::output_bpc`.
- Floating-point processing always works in 32-bit float buffers: for `16F`/`32F`, `RawTile::bpc` is `32` with `SampleType::FLOATINGPOINT`, and the encoder writes the requested codestream depth. `CVT`/`JTL` call `Transform::contrast_and_quantize()` / `scale_to_bpc()` with a 32-bit float target, then pass the clamped requested encoded depth to the compressor via `Compressor::setBitDepth()` (stored in `Compressor::bpc`). `16F` therefore differs from `32F` only at the encoder: TIFF converts float32 to binary16 in place; JXL leaves the input as float32 and sets 16-bit half-float metadata (`exponent_bits_per_sample = 5`) so libjxl converts internally.
- IIIF also accepts an output-depth suffix when `IIIF::extensions` is enabled, e.g. `/color.png:16`, `/color.tif:32F`, `/color.jxl:16F`; supported suffixes are `8`, `16`, `32`, `16F`, `32F` (case-insensitive). `info.json` does not advertise these suffixes. Unsupported formats or depths are rejected early with `invalid_argument`.
- Most transforms in `Transforms.cc` and `Transforms_Resample.cc` dispatch on `RawTile::bpc` and `sampleType`: 8/16/32-bit fixed and 32-bit float. `normalize()` maps `NaN` to 0, `+Inf` to 1 and `-Inf` to 0; `scale_to_bpc()`, `contrast_and_quantize()`, resampling, flip, rotate, flatten, greyscale, binary, histogram/equalize and watermark all support high bit depth.
- `Transform::threshold()` returns a **normalized float** in `[0,1]`; `binary()` scales it to the target type (rounding fixed-point thresholds).
- Histograms use 12-bit bins and `equalize()` interpolates the CDF so 16-bit/float output is not limited to 4096 levels. **Binning caveat:** fixed-point samples are binned on the raw full-range scale `[0, 2^bpc - 1]`, while floating-point samples are normalized through per-channel min/max. A fixed-point source with non-full-range metadata (e.g. TIFF `SMin`/`SMax`) that goes through `normalize()` on a float-processing path still reads the CDF in raw fixed space; normalized sample positions can read past the last deposited bin and collapse highlights toward white. Details are in `DEVELOPMENT.md`.
- Encoder capability is guarded by `supportsBitDepth()`:
  - TIFF: 8/16/32 fixed and 16F/32F float for normal compressions (any channel count >= 1); JPEG- or WebP-compressed TIFF only 8-bit fixed (JPEG 1/3 channels, WebP 3/4 channels).
  - JXL: 8/16 fixed and 16F/32F float (1–4 channels).
  - PNG: 8/16 fixed (1–4 channels).
  - AVIF: 8/16 fixed (16-bit is encoded as 12-bit AV1; 1/3/4 channels).
  - JPEG and WebP: 8-bit fixed only (JPEG 1/3 channels, WebP 1/3/4 channels).
- Requested depths a format cannot encode fall back to the highest supported depth not exceeding the request: `Compressor::closestSupportedBitDepth()` keeps the requested sample type when possible, tries the alternate sample type at 32 bits before lowering depth, falls back to fixed point at 16/8 bits, and deliberately never upgrades. `CVT::send()`/`JTL::send()` clamp before any output header is written and log the change; `JTL` forces a raw decode/re-encode for floating output at `bpc != 32` (i.e. `16F`) because direct compression of a float32 source tile would emit `32F`. IIIF instead rejects unsupported depths early with `supportsBitDepth()` and `invalid_argument`. Compressor-level guards remain as a final defence.

## Adding an optional dependency

Follow the existing pattern in all affected files:
1. `configure.ac`: add an `AC_ARG_ENABLE` + header/lib check that sets `AM_CONDITIONAL([ENABLE_X], ...)` and defines `HAVE_X`.
2. `src/Makefile.am`: add the new source to `EXTRA_iipsrv_fcgi_SOURCES` AND a conditional `iipsrv_fcgi_LDADD += X.o` line (see `ENABLE_PNG`/`ENABLE_WEBP` blocks).
3. `tests/Makefile.am`: add conditional `check_PROGRAMS` and `LDADD` entries for any codec-specific tests, mirroring the same `ENABLE_X` conditionals so `make check` works with features disabled.
4. If core source files are added/removed, update the Visual Studio project and filter files under `windows/Visual Studio 2022/` and `2026/` as appropriate.

## Conventions & gotchas

- C++11 is required (enforced by `AX_CXX_COMPILE_STDCXX(11)`); OpenMP is auto-enabled if available. Do not use C++14/17/20 syntax.
- When adding a pixel transform, dispatch on both `RawTile::bpc` and `RawTile::sampleType`. Do not assume 8-bit samples, 32-bit buffers for float output, or 256-entry histograms; `threshold()` is normalized float and `equalize()` uses 12-bit bins. Never add a separate output-depth field to `RawTile`; encoded-depth overrides belong in `Compressor::bpc` via `setBitDepth()`.
- `Cache::TileKey` identifies source/passthrough tiles only; `bpc`/`sampleType` are carried on `RawTile` and are not part of the key. Output-depth variants belong in the response cache.
- Output compressors own their reusable strip buffers and hand back `unsigned char**` from `CompressStrip()`/`Finish()`; callers must not allocate or free them. Most grow their buffer via the shared `Compressor::resizeBuffer()` (preserves only the initialized prefix, returns `false` on overflow/allocation failure); `TIFFCompressor` instead uses its private `tiff_mem dest` buffer.
- On metadata reload (e.g. source file timestamp changes in `FIF`), invalidate derived image statistics: clear `histogram`, `mean`, `covariance`, and `eigenvectors`.
- Harden decoder/input paths: validate tile sizes, component counts, codestream info, and passthrough byte counts before allocation/indexing; never throw across C library callbacks (e.g. OpenJPEG error callback); guard oversized allocations and empty/negative writer calls; keep RawTile copy/move ownership semantics intact.
- Runtime config is via env vars only: `VERBOSITY` (negative clamps to 0, no upper cap; higher = more logging), `LOGFILE` (a path, or the literal `syslog` — only honored when compiled with syslog support, otherwise treated as a file name; if the file cannot be opened, logging is disabled), `FILESYSTEM_PREFIX`, `JPEG_QUALITY`, `MAX_CVT`, `IIIF_EXTENSIONS`, `DECODER_MODULES`, etc. Defaults, ranges and clamps live in `src/Environment.h`; the full list is in `README` "CONFIGURATION".
- Image paths from clients are absolute server paths, not web-root-relative.
- Commit style: single descriptive line, frequently referencing upstream issues, e.g. `Fixes https://github.com/ruven/iipsrv/issues/294`. CI (GitHub Actions `c-cpp.yml`, Azure, CodeQL) runs on push to `master`.
