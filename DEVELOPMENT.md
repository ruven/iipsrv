# IIPImage Server (`iipsrv`) - Project Context & Developer Guide

## 1. Project Overview

`iipsrv` is an advanced, high-performance, streaming FastCGI (FCGI) image server designed for web-based zooming and viewing of ultra-high-resolution images (multi-gigapixel and terapixel datasets). It is engineered for low memory overhead, high throughput, and minimal CPU utilization.

### Key Capabilities
- **Multi-protocol Support**: Native IIP Protocol, International Image Interoperability Framework (IIIF Image API v2 & v3), Zoomify, and DeepZoom (DZI).
- **Format Decoders**: Tiled Multi-Resolution Pyramidal TIFF (BigTIFF / SubIFD pyramids / libtiff), JPEG2000 (OpenJPEG / Kakadu SDK), baseline JPEG, and dynamic loadable modules (DSO).
- **Output Encoders**: JPEG (libjpeg / libjpeg-turbo), PNG (libpng), WebP (libwebp), AVIF (libavif / libaom), JPEG-XL (libjxl), and TIFF (libtiff) — at 8, 16 or 32-bit fixed point and 16F/32F floating point where the codec allows (see §3).
- **Advanced Processing**: High bit-depth aware transforms, CIELAB to sRGB color conversion, dynamic hillshading (3D surface topologies / digital elevation models), 3D color lookup tables (`CTW`), convolution filtering (`CNV`), on-the-fly PCA and decorrelation stretch (`TFM`, requires Eigen), contrast/gamma adjustment with optional percentile clipping, histogram equalization, dynamic watermarking, and nearest-neighbour / bilinear / bicubic / Lanczos-2 / Lanczos-3 interpolation.
- **Multispectral & Hyperspectral Imagery**: Multi-channel extraction, band recombination, spectral curve extraction (`SPECTRA`), and cross-section profiles (`PFL`).

### Optional Features
Optional dependencies (PNG, WebP, AVIF, JPEG-XL via libjxl >= 0.7, OpenJPEG, memcached, Eigen, OpenMP, glob) are auto-detected by `configure` and can be disabled with `--disable-<feature>`. There are no `--enable-<feature>` flags for auto-detected libraries (see §5).

---

## 2. Directory Tree & Codebase Layout

```
iipsrv/
├── configure.ac           # GNU Autoconf template defining compiler checks, dependencies, flags
├── Makefile.am            # Top-level GNU Automake template
├── autogen.sh             # Autotools bootstrap script (runs autoreconf/libtoolize)
├── README                 # Main documentation; README.md is a symlink to this file
├── AGENTS.md              # Concise agent-oriented quick reference
├── doc/                   # Doxygen configuration (doc/doxygen-html.conf) + generated HTML
├── docker/                # Container definitions
│   ├── Dockerfile         # Production Alpine-based container
│   ├── Dockerfile.debian  # Debian-slim development container
│   ├── Dockerfile.release / Dockerfile.debian-release
│   └── README             # Docker build and run instructions (README.md is a symlink)
├── fcgi/                  # Bundled FastCGI development kit (fallback if system libfcgi missing).
│   ├── include/           # FastCGI headers (fcgiapp.h, fcgio.h, ...) - not installed
│   └── libfcgi/           # FastCGI C sources - builds a private, non-installed libfcgi.a
├── m4/                    # Autotools M4 macros
│   ├── ax_check_compile_flag.m4
│   ├── ax_cxx_compile_stdcxx.m4  # C++11 standard support check
│   ├── ax_cxx_have_isfinite.m4   # C99 isfinite check
│   ├── ax_openmp.m4              # OpenMP compilation flags
│   ├── ax_pthread.m4             # POSIX threads flags
│   ├── fcgi.m4                   # FastCGI library detection (FCGI_COMMON_CHECKS)
│   ├── jpeg.m4                   # Libjpeg detection
│   ├── tiff.m4                   # Libtiff detection
│   └── libtool.m4 / ltoptions.m4 / ltsugar.m4 / ltversion.m4 / lt~obsolete.m4
├── man/                   # UNIX manual pages (iipsrv.8)
├── scripts/               # Service unit definitions only
│   ├── openrc/            # Gentoo/Alpine OpenRC init and config scripts
│   └── systemd/           # Systemd unit file (iipsrv.service) and environment config
├── src/                   # C++ Core Server Source Code (see breakdown below)
├── tests/                 # Automake test suite run by 'make check'
│   ├── README             # Test suite overview and how to add new tests
│   ├── Makefile.am        # check_PROGRAMS/TESTS; links against existing src/*.o objects
│   ├── check_smoke.sh     # CGI smoke test (runs iipsrv.fcgi in CGI mode, checks startup log)
│   ├── doctest/doctest.h  # Vendored doctest single-header framework
│   ├── test_encoder_utils.h / test_reader_utils.h / test_protocol_utils.h   # Shared test helpers
│   └── test_*.cc          # 24 doctest-based unit/functional test programs
└── windows/               # Microsoft Windows MSVC build solutions
    ├── Visual Studio 2010/ 2017/ 2022/ 2026/
    │                        # VS solution (.sln) and vcxproj files with vcpkg integration
    ├── Time.cc / Time.h     # Windows gettimeofday/timer compatibility wrappers
    └── README.txt           # Windows build documentation
```

`fcgi/` is build support only: when no system `libfcgi` is found, `fcgi/libfcgi/libfcgi.a` is built as a `noinst` archive and linked directly into `src/iipsrv.fcgi`. Nothing from `fcgi/` is ever installed — `make install` installs only the `iipsrv` binary and its man page.

### Source Code Map (`src/`)

| File(s) | Category | Description |
| :--- | :--- | :--- |
| `Main.cc` | Server Core | Entry point `main()`: environment wiring, signal handling, FCGI request loop (`FCGX_Accept_r`), URI router, request parsing and response/error dispatch. `SIGHUP` empties the internal caches; `SIGUSR1`, `SIGTERM` and `SIGINT` log statistics and terminate (`SIGUSR1`/`SIGHUP` are not registered on Windows). |
| `Environment.h` | Configuration | Reads environment variables at startup and supplies server-wide defaults, ranges and clamps. This is the authoritative reference for runtime configuration parsing. |
| `Logger.h` | Diagnostics | Timestamped logging stream backed by a file or syslog. `LOGFILE=syslog` is only honored when compiled with syslog support (`HAVE_SYSLOG_H`); otherwise the string is treated as a file name. |
| `Timer.h` | Diagnostics | High-precision microsecond execution timer using `std::chrono` or `gettimeofday`. |
| `Writer.h` | I/O Abstraction | Output abstraction: a pure virtual `Writer` base class with `FCGIWriter` (FastCGI stream with a response buffer — 1MB by default, capped to the memcached max item size when connected; `malloc`/`free`, no `realloc`; sets an error flag and stops buffering if the response exceeds the buffer) and `FileWriter` (debug/file output) implementations. `Session::out` is a plain `Writer*` — the protocol handlers only use the virtual interface — so tests can inject their own sink (see `tests/test_protocol_utils.h`). |
| `Tokenizer.h` | Utilities | String tokenizer utility for query parsing and delimited strings. |
| `URL.h` | Utilities | URL decoder/sanitizer: strips `../`, `./` and duplicate slashes, bounds input paths to 512 characters, and prevents path traversal. |
| `SHA256.h` | Utilities | Public-domain SHA-256 implementation used to build memcached keys. |
| `RawTile.h` | Image Data | Fundamental image tile data container (`void* data`, width, height, channels, `bpc`, `sampleType`, compression, quality). `capacity`/`dataLength` are `uint32_t`; `memoryManaged` is a `bool` indicating whether the tile owns its buffer. `allocate()` validates geometry and guards against overflow and oversized allocations. |
| `IIPImage.h`, `IIPImage.cc` | Image Base | Abstract image decoder base class. Holds image geometry, resolutions, image statistics (histogram, mean, covariance, eigenvectors) and metadata. |
| `Statistics.h` | Image Statistics | Defines the image-level `Histogram` struct: 12-bit resolution, `uint16_t` counts per bin, `total` (sum of stored counts, used by CDF/percentiles), `bits` and a `saturated` flag set when any bin reaches 65535. The CDF is recomputed on demand and is not cached. |
| `TPTImage.h`, `TPTImage.cc` | Image Loader | Tiled Pyramidal TIFF decoder using `libtiff`. Handles SubIFD pyramids, 8/16/32-bit fixed, float32 and float16 (converted to float32) samples, multispectral bands and BigTIFF. |
| `JPEGImage.h`, `JPEGImage.cc` | Image Loader | Baseline JPEG image reader. |
| `OpenJPEGImage.h`, `OpenJPEGImage.cc` | Image Loader | JPEG2000 reader using open-source `libopenjp2`. Validates codestream info and component counts; never throws from the OpenJPEG error callback. |
| `KakaduImage.h`, `KakaduImage.cc` | Image Loader | High-performance JPEG2000 reader using the proprietary Kakadu SDK. |
| `DSOImage.h`, `DSOImage.cc` | Image Loader | Dynamically loaded external image format plugin loader via `dlopen` (`--enable-modules` builds only). |
| `TileManager.h`, `TileManager.cc` | Pipeline | Coordinates tile caching, pyramid resolution navigation, layer composition, passthrough of pre-encoded tiles and arbitrary ROI assembly (`getRegion`). |
| `Cache.h` | Caching | In-memory LRU cache of raw decoded and passthrough source tiles. The compact `TileKey` holds the (non-owning) filename, resolution, tile number, horizontal/vertical sequence, compression type and quality. `bpc`/`sampleType` are carried on the cached `RawTile` and are not part of the key. Memory accounting uses `capacity`. |
| `Memcached.h` | Caching | Distributed response caching via `libmemcached`. Keys are `"iipsrv::" + VERSION + "::" + sha256(request)`; writes are fire-and-forget (`MEMCACHED_BEHAVIOR_NOREPLY`); the smallest server `item_size_max` is queried to size the writer buffer and skip oversized writes. |
| `View.h`, `View.cc` | View Model | Request parameters state machine (viewport coordinates, scaling, rotation, flip, gamma, contrast, colorspace, `pca`, `decorrelation`), plus the requested output depth (`bpc`) and sample type (`sample_type`). Helpers: `floatProcessing()`, `requireHistogram()`, `requireEigenvectors()`, `maxICC()`, `getLayers()`. |
| `Transforms.h`, `Transforms.cc`, `Transforms_Resample.cc` | Image Processing | Bit-depth-aware pixel transformation kernels: normalize/scale/quantize, separable resampling (nearest/bilinear/bicubic/Lanczos), flip, rotate, flatten, greyscale, binary, 12-bit histogram/equalization, color conversion, hillshading, 3D LUTs, convolutions, `mean()`, `covariance()`, `eigenvectors()`, `pca()` and `decorrelation()`. All kernels dispatch on `RawTile::bpc` and `sampleType`. |
| `Watermark.h`, `Watermark.cc` | Image Processing | Alpha-blended dynamic watermarking module. |
| `Compressor.h` | Encoders Base | Abstract base class for output tile compressors: capability queries (`supportsBitDepth()`, `supportsChannels()`), fallback (`closestSupportedBitDepth()`), the encoded-depth override (`setBitDepth()` stored in `Compressor::bpc`), and the shared compressor-owned buffer helper `resizeBuffer()`. |
| `JPEGCompressor.h`, `JPEGCompressor.cc` | Encoder | Baseline JPEG encoder with quality control and ICC/EXIF/XMP embedding. 8-bit fixed, 1 or 3 channels. |
| `PNGCompressor.h`, `PNGCompressor.cc` | Encoder | PNG encoder with zlib compression levels. 8/16-bit fixed, 1–4 channels. |
| `WebPCompressor.h`, `WebPCompressor.cc` | Encoder | WebP encoder supporting lossy and lossless modes. 8-bit fixed, 1/3/4 channels. |
| `AVIFCompressor.h`, `AVIFCompressor.cc` | Encoder | AVIF encoder via `libavif`. 8/16-bit fixed (16-bit encoded as 12-bit AV1), 1/3/4 channels. |
| `JXLCompressor.h`, `JXLCompressor.cc` | Encoder | JPEG-XL encoder via `libjxl`. 8/16-bit fixed and 16F/32F float, 1–4 channels. |
| `TIFFCompressor.h`, `TIFFCompressor.cc` | Encoder | TIFF output encoder (None/LZW/Deflate/JPEG/WebP/ZSTD). Writes to a private memory-backed `tiff_mem dest` buffer. |
| `IIPResponse.h`, `IIPResponse.cc` | Response | Formatting of protocol metadata headers, XML, JSON and error responses. |
| `Task.h`, `Task.cc` | Task Framework | Command pattern base `Task`, `Session` struct, factory `Task::factory()` (case-insensitive command names) and parameter command handlers. `BPC` sets the requested output depth/sample type. `parseFloat()`/`parseInt()` provide strict numerical input validation used by all commands. |
| `FIF.cc` | Task Command | `FIF` (Full Image File): resolves and sanitises the file path, initializes and caches the image instance in the metadata cache, and invalidates derived statistics (histogram, mean, covariance, eigenvectors) when the source file timestamp changes. |
| `JTL.cc` | Task Command | `JTL` (JPEG Tile): extracts, transforms, compresses and streams individual pyramid tiles. Base for `PTL`, `WTL`, `ATL`, `TTL`, `JXTL`. |
| `CVT.cc` | Task Command | `CVT` (Convert): dynamic whole-image or arbitrary region crop/resample export in the requested image format. |
| `OBJ.cc` | Task Command | `OBJ` (Object metadata): returns image dimensions, resolutions, tile sizes, colormaps, metadata, or server health (when `ENABLE_HEALTH` is set). |
| `TIL.cc` | Task Command | `TIL`: extracts raw uncompressed tile data. |
| `IIIF.cc` | Task Command | IIIF Image API v2 & v3 parser and request handler. With `IIIF::extensions` enabled, the format may carry an IIPImage-specific output-depth suffix such as `png:16`, `jxl:16F` or `tif:32F`. |
| `Zoomify.cc` | Task Command | Zoomify protocol emulator (`ImageProperties.xml` and tile paths). |
| `DeepZoom.cc` | Task Command | Microsoft DeepZoom (DZI) protocol emulator (`.dzi` descriptors and tiles). |
| `SPECTRA.cc` | Task Command | `SPECTRA`: extracts multispectral point curve across channels. |
| `PFL.cc` | Task Command | `PFL`: extracts horizontal/vertical cross-section pixel profile. |
| `EXIF.h`, `EXIF.cc` | Metadata | Shared `exif::extract()` / `exif::write()` used for both reading EXIF/GPS from TIFF input (TPTImage) and writing it back into output formats (TIFF, JPEG, WebP, AVIF, JXL, PNG). |
| `ICC.cc` | Task Command | `ICC` command stub (LCMS support disabled); ICC embedding is handled by the compressors. |

---

## 3. Architecture & Request Pipeline

### Request Lifecycle Flow
```
[Client Request via HTTP / Web Server]
                  │
                  ▼ (FastCGI Socket / Port)
     [Main.cc: FCGX_Accept_r]
                  │
         [URI Mapping Check]
          ├─ URI_MAP prefix matches REQUEST_URI? ──> Map to protocol (IIP->FIF, IIIF, Zoomify, DeepZoom)
          │      (a single "prefix=>protocol" mapping; malformed or unsupported values are ignored;
          │       "/health" maps to OBJ=health when ENABLE_HEALTH is set)
          └─ Else ──> QUERY_STRING / POST body
                  │
      [HTTP method checks: OPTIONS -> 204, others than GET/POST/HEAD -> 405,
       missing REQUEST_METHOD -> 400, empty request -> banner + 200]
                  │
      [Memcached lookup (unless If-Modified-Since present) ── hit -> stream cached response, done]
                  │
      [Tokenizer: Parse "KEY=VALUE&..." - only non-empty key/value pairs are kept]
                  │
                  ▼
          [Session Setup]
           - Session binds View, IIPResponse, TileManager, Cache, Compressors, Logger
                  │
       [Task Execution Loop (Task::factory - case-insensitive)]
          ├── FIF: Load/lookup IIPImage in imageCache (frees any previous instance)
          ├── Parameters: BPC, CNT, GAM, ROT, RGN, WID, HEI, CTW, CNV, TFM -> Mutate View
          │    (BPC must precede CVT/JTL/PTL)
          └── Action Commands:
               ├── JTL / PTL / WTL / ATL / TTL / JXTL: Single tile delivery
               ├── CVT: Full region composition & resample
               ├── OBJ: Metadata / JSON / Health response
               ├── IIIF: IIIF API parsing -> route to tile or region
               └── SPECTRA / PFL: Spectral data queries
          (loop stops as soon as an image has been sent)
                  │
         [Image Processing Pipeline (Transforms.cc)]
          ├── Check if View requires floatProcessing() or requireEigenvectors()
          ├── On-demand covariance / eigenvector calculation (if TFM active & cache empty)
          ├── Apply transforms: normalize -> colortwist -> TFM (PCA / D-stretch) -> gamma -> LUT
          │    (each transform dispatches on RawTile::bpc and sampleType; histogram/equalize uses 12-bit bins)
          └── Format convert / scale to output bit depth (View::bpc / View::sample_type)
                  │
        [Compression & Output (Compressor)]
          ├── CVT/JTL: clamp requested depth via closestSupportedBitDepth() before any header is written
          ├── IIIF: reject unsupported depths early (invalid_argument -> HTTP 400)
          ├── Compress via JPEG, PNG, WebP, AVIF, JXL, or TIFF
          └── Stream buffer via FCGIWriter -> Flush; store in memcached if cacheable
```

**Error mapping** (`Main.cc` catch clauses): `file_error` → HTTP 404, `invalid_argument` → HTTP 400, `bad_alloc` → HTTP 500, thrown `int` codes handle 400/405/304/204 and the internal memcached-hit code 100, thrown `string` prints the IIP error/banner, and the default catch-all sends the advertising banner. Within the IIP protocol, an unsupported command produces error code `2 2` and a request with no response produces `2 1`.

**Signals**: `SIGHUP` empties both the metadata and tile caches (`IIPReloadCache`); `SIGUSR1`, `SIGTERM` and `SIGINT` log statistics and exit cleanly. `SIGHUP`/`SIGUSR1` are not registered on Windows.

### Image Pipeline Data Model
1. **`RawTile` Representation**:
   - Stores raw raster bytes in `void* data`.
   - Tracks `width`, `height`, `channels`, `bpc` (bits per channel: 8, 16, 32) and `sampleType` (`SampleType::FIXEDPOINT` vs `SampleType::FLOATINGPOINT`).
   - `memoryManaged` is a `bool`: `true` when the tile owns its allocated buffer (freed in the destructor/deallocate), `false` when it wraps external data such as a cached or passthrough tile. Copy operations always deep-copy the data and take ownership of the new buffer; move operations transfer ownership and clear the source.
   - `capacity` and `dataLength` are `uint32_t`; `allocate()` validates the geometry, guards against overflow and rejects allocations that cannot be represented.
   - Storage is typed: 8-bit samples use `unsigned char`, 16-bit use `unsigned short`, 32-bit fixed use `unsigned int`, and 32-bit float use `float`.
2. **High Bit-Depth Pipeline**:
   - `BPC=8|16|32|16F|32F` is opt-in and must appear before `CVT`/`PTL`/`JTL`. Values are case-insensitive; invalid values are logged and ignored. The command sets `View::bpc` and `View::sample_type` only — there is no separate output-depth field. For `16F`, `View::bpc` is 16 with `sample_type = FLOATINGPOINT`.
   - Floating-point samples are always buffered and processed as 32-bit floats: for `16F`/`32F` requests, `RawTile::bpc` is 32 with `SampleType::FLOATINGPOINT`, and the requested encoded depth is passed to the per-request compressor via the base `Compressor::setBitDepth()`, stored in `Compressor::bpc`. `16F` therefore differs from `32F` only at the encoder: TIFFCompressor converts the float32 buffer to binary16 in place; JXLCompressor leaves the input as float32 and sets 16-bit half-float metadata (`exponent_bits_per_sample = 5`) so libjxl converts internally.
   - IIIF requests can express the same choice via a format suffix when `IIIF::extensions` is enabled: `/color.png:16`, `/color.tif:32F`, `/color.jxl:16F`, etc. The parser converts `8`, `16`, `32`, `16F` and `32F` (case-insensitive) to `View::bpc`/`View::sample_type`, and unsupported depths are rejected early with `invalid_argument`. `info.json` deliberately does not advertise these suffixes.
   - `Transform::normalize()` converts fixed or float samples to normalized `[0,1]` floats and maps `NaN` to 0, `+Inf` to 1 and `-Inf` to 0.
   - `Transform::scale_to_bpc()` and `contrast_and_quantize()` convert back to 8/16/32-bit fixed output or 32-bit float output.
   - Resampling (nearest/bilinear/bicubic/Lanczos-2/Lanczos-3), flip, rotate, flatten, greyscale, binary, histogram equalization and watermark all dispatch by bit depth and sample type.
   - Fixed-point greyscale uses Rec.601 coefficients scaled by `2^22`; the float path uses the same weights in `[0,1]`.
3. **Image Histogram & Statistics**:
   - `IIPImage::histogram` is a `Histogram` from `Statistics.h`, not a bare vector.
   - The histogram uses 12-bit bins (4096 `uint16_t` counters), a `total` field holding the sum of the stored counts, and a `bits` field recording the bin resolution. Any bin reaching 65535 sets `Histogram::saturated` (percentile results are approximate for saturated bins). The CDF is recomputed on demand and is not cached.
   - **Binning caveat**: fixed-point samples are binned on the raw full-range scale `[0, 2^bpc - 1]`, while floating-point samples are normalized through per-channel min/max. A fixed-point source with non-full-range metadata (e.g. TIFF `SMin`/`SMax`) that goes through `normalize()` on a float-processing path still reads the CDF in raw fixed space; normalized sample positions can read past the last deposited bin and collapse highlights toward white.
   - `Transform::threshold()` performs Otsu on the 12-bit bins and returns a **normalized float** in `[0,1]`; `binary()` scales that threshold to the output sample type (rounding fixed-point thresholds).
   - `Transform::equalize()` computes a double-precision `uint32_t` CDF with a LUT and interpolates within a bin, so 16-bit and float outputs are not limited to 4096 discrete levels. Negative values are clamped; constant histograms are left unchanged.
   - Derived statistics (histogram, mean, covariance, eigenvectors) are invalidated when `FIF` detects a changed source timestamp.
4. **Output Encoder Capabilities**:
   - `Compressor::supportsBitDepth()` / `supportsChannels()` are consulted by `TileManager`, `CVT`, `JTL` and `IIIF` before reusing, compressing or accepting a request.
   - TIFF: 8/16/32-bit fixed and 16F/32F float for normal compressions (any channel count >= 1); JPEG-compressed TIFF only 8-bit fixed with 1 or 3 channels; WebP-compressed TIFF only 8-bit fixed with 3 or 4 channels.
   - JXL: 8/16-bit fixed and 16F/32F float (1–4 channels). PNG: 8/16-bit fixed (1–4 channels). AVIF: 8/16-bit fixed, 16-bit encoded as 12-bit AV1 (1/3/4 channels). JPEG: 8-bit fixed, 1 or 3 channels. WebP: 8-bit fixed, 1/3/4 channels.
   - `Compressor::closestSupportedBitDepth()` adjusts unsupported requests to the highest supported depth not exceeding the request: it keeps the requested sample type where possible, tries the alternate sample type at 32 bits before lowering depth, falls back to fixed point at 16/8 bits, and deliberately never upgrades. `CVT::send()` and `JTL::send()` call it at the top of `send()`, before any output header is written, and log the change. `JTL` forces a raw decode/re-encode for floating output at `bpc != 32` (i.e. `16F`) because direct compression of a float32 source tile would emit `32F`. IIIF instead rejects unsupported depths early with `supportsBitDepth()` + `invalid_argument` (clean HTTP 400). Compressor-level guards remain as a final defence.
5. **Tile & Metadata Caching**:
   - **Level 1 (`imageCache`)**: Hash map storing `IIPImage` instances (geometry, channels, metadata, covariance/eigenvectors). Controlled by `MAX_METADATA_CACHE_SIZE`; `0` disables it and `FIF` re-reads image headers on every request.
   - **Level 2 (`tileCache`)**: In-memory LRU cache storing raw decoded or passthrough tiles, keyed by the compact `TileKey` (filename, resolution, tile number, horizontal/vertical sequence, compression, quality). `bpc` and `sampleType` are carried by the cached `RawTile` and are not part of the key. Memory accounting uses the tile `capacity`.
   - **Level 3 (`memcached`)**: Optional distributed response caching via `libmemcached`. Keys are `"iipsrv::" + VERSION + "::" + sha256(request)`; writes are fire-and-forget; the smallest server `item_size_max` caps the writer buffer and oversized responses are not stored.
6. **Covariance & Decorrelation Pipeline**:
   - When `TFM=pca` or `TFM=dstretch` is received, `View::requireEigenvectors()` returns `true`.
   - In `CVT::send()` or `JTL::send()`, if `(*session->image)->eigenvectors` is empty:
     1. Retrieve resolution 0 (thumbnail) tile via `tilemanager.getTile(0, 0, 0, ... RAW)`.
     2. Normalize pixel values to $[0.0, 1.0]$ float representation via `Transform::normalize()`.
     3. Compute channel mean vector via `Transform::mean()`.
     4. Compute inter-band covariance matrix via `Transform::covariance()`.
     5. Compute eigenvalues and eigenvectors using Eigen3's `Eigen::SelfAdjointEigenSolver` (with validation of the results).
     6. Store results in `(*session->image)` and update `session->imageCache`.
   - When rendering tiles or CVT regions:
     - `Transform::decorrelation()` projects pixel vectors onto eigenvectors, normalizes variance using $1/\sqrt{\lambda}$, reprojects to band space scaled by channel standard deviation, restores channel means, and clamps to $[0.0, 1.0]$.
     - `Transform::pca()` rotates pixels into principal component axes and normalizes channel ranges.
   - ICC profile embedding is disabled for these transforms via `View::maxICC()` (as it also is for colormap, hillshade, twist and greyscale requests).

---

## 4. Environment Variables Reference

`iipsrv` is configured at runtime entirely through environment variables passed to the FastCGI process (via web server configuration, Docker `ENV`, or service unit files). Defaults, ranges and clamps are defined in `src/Environment.h`:

| Variable | Default | Description |
| :--- | :--- | :--- |
| `VERBOSITY` | `1` | Logging verbosity. Negative values are clamped to 0; there is no upper cap. `0` off, `1` errors/startup, `2` requests, `3` parameters/timings, `4` transforms, `5` detail (incl. URL decoding), higher values increasingly verbose. |
| `LOGFILE` | `/tmp/iipsrv.log` | Path to the log file (e.g. `/dev/stdout`, `/dev/stderr`), or the literal string `syslog` — only honored when compiled with syslog support, otherwise treated as a file name. If the file cannot be opened, logging is disabled (log level forced to 0). |
| `MAX_IMAGE_CACHE_SIZE` | `10.0` | Maximum memory for the internal tile LRU cache in MB. |
| `MAX_METADATA_CACHE_SIZE` | `1000` | Maximum number of `IIPImage` instances in the metadata cache. `-1` = unlimited, `0` = cache disabled. |
| `FILESYSTEM_PREFIX` | `""` | Base directory prefix prepended to all image paths for security sandboxing. |
| `FILESYSTEM_SUFFIX` | `""` | Suffix appended to image paths (e.g. `.tif`). |
| `FILENAME_PATTERN` | `"_pyr_"` | Filename pattern used for matching image sequences / 3D datasets. |
| `MAX_CVT` | `5000` | Maximum width/height for `CVT` / IIIF exports. `-1` = no limit, `0` = default, values below `-1` become 1. |
| `MAX_LAYERS` | `0` | Maximum quality layers decoded for formats supporting layers. `0` = decoders default to half the available layers, `-1` = all, positive values cap (`View::getLayers()` also caps per-request `LYR`). |
| `JPEG_QUALITY` | `75` | Default JPEG output quality, 1–100 (clamped). |
| `PNG_QUALITY` | `1` | Default PNG zlib compression level, 0–9 (clamped). |
| `WEBP_QUALITY` | `50` | Default WebP quality, -1 to 100. `-1` = lossless. |
| `JXL_QUALITY` | `50` | Default JPEG-XL quality, -1 to 100 (0 = most compression). `-1` = lossless. |
| `AVIF_QUALITY` | `50` | Default AVIF quality, -1 to 100 (0 = most compression). `-1` = lossless. |
| `AVIF_CODEC` | `0` | AVIF encoding codec: `0` (auto), `1` (aom), `2` (rav1e), `3` (svt). Values above 3 become 0. |
| `TIFF_COMPRESSION` | `2` | Default TIFF output compression: `0` (None), `1` (LZW), `2` (Deflate), `3` (JPEG), `4` (WebP), `5` (ZSTD). Invalid values become 0. |
| `TIFF_QUALITY` | `1` | TIFF compression quality, 0–100, then clamped by the compression scheme: max 9 for Deflate, 19 for ZSTD, 100 for JPEG/WebP. |
| `INTERPOLATION` | `1` | Interpolation for resampling: `0` (nearest-neighbour), `1` (bilinear), `2` (bicubic), `3` (Lanczos-2), `4` (Lanczos-3). |
| `ALLOW_UPSCALING` | `true` | Whether requests may scale images larger than the source resolution. |
| `CORS` | `""` | Value for the `Access-Control-Allow-Origin` header (e.g. `*`). |
| `BASE_URL` | `""` | Base URL used when building canonical IIIF URIs in `info.json`. |
| `CACHE_CONTROL` | `"max-age=86400"` | HTTP `Cache-Control` header sent with successful image responses. |
| `URI_MAP` | `""` | A single URI prefix mapping of the form `prefix=>protocol`, where protocol is one of `IIP`, `IIIF`, `Zoomify`, `DeepZoom` (`IIP` is mapped internally to the `FIF` command). Malformed or unsupported values are ignored. |
| `IIIF_VERSION` | `3` | Major IIIF Image API version served (`2` or `3`). Values below 1 fall back to the default. |
| `IIIF_DELIMITER` | `""` | Delimiter for multi-page / image sequence sub-identifiers in IIIF. |
| `IIIF_EXTRA_INFO` | `""` | Custom JSON fragment injected into IIIF `info.json` responses. |
| `IIIF_EXTENSIONS` | `false` | Enable non-standard IIPImage extensions within IIIF: extra `quality` values (`negative`, `stretch`, `equalization`, `log`) and the output-depth format suffix such as `png:16` or `jxl:16F`. |
| `WATERMARK` | `""` | Path to a TIFF image used for dynamic watermarking. |
| `WATERMARK_OPACITY` | `1.0` | Watermark overlay opacity, 0.0–1.0 (clamped). |
| `WATERMARK_PROBABILITY` | `1.0` | Probability (0.0–1.0, clamped) that a tile is stamped with the watermark. |
| `MAX_ICC` | `65536` | Maximum size in bytes of an embedded ICC profile (`-1` = unlimited). ICC embedding is disabled anyway for processing that alters chromaticity (see `View::maxICC()`). |
| `MAX_EXIF` | `65533` | Maximum size in bytes of embedded EXIF metadata (`-1` = unlimited). |
| `CODEC_PASSTHROUGH` | `true` | Allow direct passthrough of pre-encoded tiles (JPEG/WebP tiles inside TIFF) when no processing or manual quality override applies. |
| `KAKADU_READMODE` | `0` | Kakadu read mode (Kakadu builds only): `0` fast, `1` fussy, `2` resilient. Values above 2 are clamped to 2. |
| `ENABLE_HEALTH` | `false` | Enable the health endpoint: `OBJ=health` (IIP) or `/health` (IIIF/URI-mapped). Returns JSON, or HTTP 200 for HEAD requests. |
| `COPYRIGHT` | `""` | Default rights / attribution notice included in responses. |
| `MEMCACHED_SERVERS` | `""` | Comma-separated list of memcached servers. Memcached support is disabled unless this is set. |
| `MEMCACHED_TIMEOUT` | `86400` | Memcached cache expiration in seconds. |
| `DECODER_MODULES` | `""` | Comma-separated external decoder modules (only with `--enable-modules`; read directly in `Main.cc`). |
| `OMP_NUM_THREADS` | OpenMP default | OpenMP runtime variable (not parsed by iipsrv itself) controlling parallel transform threads. |

Boolean variables (`ALLOW_UPSCALING`, `CODEC_PASSTHROUGH`, `IIIF_EXTENSIONS`, `ENABLE_HEALTH`) are parsed with `atoi()`: any non-zero value is true.

---

## 5. Build Systems & Toolchains

### Linux / UNIX (GNU Autotools)

#### 1. System Dependencies
- **Debian / Ubuntu** (the CI package set):
  ```bash
  sudo apt-get update && sudo apt-get install -y \
      build-essential autoconf automake libtool pkg-config \
      libtiff-dev libturbojpeg-dev libfcgi-dev \
      libopenjp2-7-dev libpng-dev libwebp-dev libavif-dev libjxl-dev \
      libmemcached-dev libeigen3-dev
  ```
- **Alpine Linux**:
  ```bash
  apk add --no-cache \
      autoconf automake libtool g++ make \
      fcgi-dev tiff-dev libjpeg-turbo-dev openjpeg-dev \
      libpng-dev libwebp-dev libavif-dev libmemcached-dev eigen-dev
  ```

#### 2. Autotools Build Steps
From a fresh git clone you must run `./autogen.sh` first — `configure`, `Makefile.in` etc. are generated files that only exist after autogen. After any change to `configure.ac` or a `Makefile.am`, re-run `./autogen.sh && ./configure`; plain `make` will not pick up new modules. Configure hard-fails if pkg-config's `pkg.m4` macros are missing (`PKG_PROG_PKG_CONFIG` is called unconditionally).

```bash
# 1. Generate configure script and build files
./autogen.sh

# 2. Configure (optional features are auto-detected)
./configure

#    Example with valid option spellings:
./configure \
    --disable-openmp \
    --disable-jxl \
    --with-openjpeg=/path/to/openjpeg-source-tree \
    CXXFLAGS="-O3"

# 3. Compile
make -j$(nproc)

# 4. Run the test suite (see §6)
make check

# 5. Resulting binary: src/iipsrv.fcgi
```

#### 3. Key `./configure` Arguments
| Argument | Effect |
| :--- | :--- |
| `--enable-debug-mode` | Compile the stdin-driven debug binary (defines `DEBUG`, `KAKADU_DEBUG`, `OPENJPEG_DEBUG`, `JPEG_DEBUG`; removes `--bind`/`--backlog` handling). |
| `--enable-modules` | Enable `dlopen`-based external decoder modules (requires `dlfcn.h` + `dlopen`; defines `ENABLE_DL`). |
| `--disable-glob` / `--disable-openmp` / `--disable-eigen` | Disable globbing / OpenMP / Eigen. Eigen is auto-detected via pkg-config `eigen3`; there is no `--enable-eigen`. |
| `--disable-libmemcached` | Disable memcached support. |
| `--disable-png` / `--disable-webp` / `--disable-avif` / `--disable-jxl` | Disable optional output codecs. JPEG-XL requires `libjxl >= 0.7` and `libjxl_threads >= 0.7` via pkg-config. |
| `--disable-openjpeg` | Turn OpenJPEG off (it is otherwise auto-detected via pkg-config `libopenjp2`). |
| `--with-openjpeg=DIR` | Use an OpenJPEG **source tree** (`DIR/src/lib/openjp2/openjpeg.h`, links `DIR/bin/libopenjp2.so`). |
| `--with-kakadu=DIR` | Use the Kakadu SDK from `DIR` (requires `DIR/managed/all_includes/jpx.h`). Mutually exclusive with OpenJPEG: enabling Kakadu disables it automatically. There is no `--without-kakadu`. |
| `--prefix=DIR` | Installation prefix; the binary installs as `iipsrv` (no `.fcgi`) into `sbindir`. |

#### 4. Bundled FastCGI
If no system `libfcgi` is found (detected via `fcgiapp.h` plus a working `FCGI_Accept`), configure falls back to the bundled FastCGI kit under `fcgi/` and links a private `fcgi/libfcgi/libfcgi.a` directly into `src/iipsrv.fcgi`. `fcgi/` installs no headers, libraries, man pages or other artifacts. There is no dedicated configure flag to force the bundled version; one way to exercise it is to defeat the header check, e.g. `ac_cv_header_fcgiapp_h=no ./configure`.

#### 5. Installation & Distribution
- `make install` installs the binary as `iipsrv` into `sbin` plus the `iipsrv.8` man page — nothing else, and nothing from `fcgi/`.
- `make distcheck` verifies the tarball builds from scratch and runs the full test suite (§6) inside it.

### Windows (MSVC + vcpkg)

Windows builds use MSVC solution files under `windows/` (VS 2010, 2017, 2022 and 2026 solutions are provided; the 2022 solution is shown below). Keep the 2022/2026 project and filter files in sync when adding or removing core source files.

#### 1. Dependencies via vcpkg
```powershell
git clone https://github.com/Microsoft/vcpkg
cd vcpkg
.\bootstrap-vcpkg.bat
.\vcpkg integrate install
.\vcpkg install tiff openjpeg fastcgi libmemcached-awesome libpng libwebp libavif[aom] libjxl eigen3 --triplet x64-windows
```

#### 2. Compiling with MSBuild
```powershell
msbuild "windows\Visual Studio 2022\iipsrv-MSVC2022.sln" /p:Configuration=Release /p:Platform=x64
```

### Docker Containers

- **Alpine Build**:
  ```bash
  docker build -t iipsrv:latest -f docker/Dockerfile .
  ```
- **Debian Slim Build**:
  ```bash
  docker build -t iipsrv:debian -f docker/Dockerfile.debian .
  ```
- **Running Container**:
  ```bash
  docker run -d -p 8080:80 -p 9000:9000 \
      -v /path/to/images:/images:ro \
      -e VERBOSITY=5 \
      -e MAX_IMAGE_CACHE_SIZE=500 \
      iipsrv:latest
  ```

---

## 6. Testing & Development Workflows

### 1. The Automake Test Suite

The test suite lives in `tests/` and is fully integrated into the Autotools build. See `tests/README` for the per-test inventory and instructions for adding new tests. Run it from the top-level build directory:

```bash
make check
```

- The suite consists of **25 tests**: 24 doctest-based test programs plus the CGI smoke test `tests/check_smoke.sh` (with all optional features enabled; feature-gated tests drop out when their codec is disabled).
- Test programs link the **existing object files built in `src/`** (excluding `Main.o`) — there is no separate library archive, so the tests always exercise the exact build configuration of `iipsrv.fcgi`. Run `make` first (or just use `make check`, which builds everything).
- **Always built**: `test_buffer` (RawTile ownership/copy/move, `Compressor::resizeBuffer()` growth), `test_cache` (LRU cache), `test_sha256`, `test_url` (decode/escape/sanitize), `test_view` (sizing/resolution/regions), `test_parameters` (Task parameter handlers incl. `BPC`), `test_transforms`, `test_resample`, `test_geometry` (flip/rotate), `test_channel_transforms` (flatten/greyscale/binary), `test_watermark`, `test_inject` (JPEG metadata injection), `test_iiif`, `test_deepzoom`, `test_zoomify` (protocol handlers), `test_encoder_jpeg`, `test_encoder_tiff`, `test_reader_tiff`, `test_reader_jpeg`.
- **Protocol tests** (`test_iiif`, `test_deepzoom`, `test_zoomify`) serve requests fully in-process through the `tests/test_protocol_utils.h` harness: a real `Session` is wired up with the production compressors, caches and transforms, a generated pyramid TIFF fixture, `FIF::filesystem_prefix` pointing at the fixture directory, the startup statics (`IIIF::version`, `IIIF::extensions`, `FIF::*`, `OBJ::enable_health`) reset to defaults, and a `StringWriter` injected through `Session::out` (a `Writer*`, which is what makes this possible). The captured response is parsed back with libtiff/libjpeg, so whole-request behaviour — URL parsing, FIF, TileManager, transforms, encoders, `info.json` generation, region/size/rotation/quality handling, format and bit-depth negotiation — is verified without a web server. Only the `Main.cc` request loop itself (URI mapping, memcached, exception-to-status mapping) is not covered; the smoke test covers startup.
- **Feature-gated** (mirroring the configure conditionals): `test_encoder_png` (`ENABLE_PNG`), `test_encoder_webp` (`ENABLE_WEBP`), `test_encoder_avif` (`ENABLE_AVIF`), `test_encoder_jxl` (`ENABLE_JXL`), `test_reader_jp2` (`ENABLE_OPENJPEG`).
- Tests use the vendored `tests/doctest/doctest.h` and generate their own image fixtures at run time; **no sample images are needed**.
- `tests/check_smoke.sh` runs `../src/iipsrv.fcgi` in CGI mode with a temporary `LOGFILE` and greps the startup log for `IIPImage` to verify basic startup logging.
- Select an individual test with `make -C tests check TESTS=<name>` (e.g. `TESTS=test_transforms`).
- `make distcheck` runs the whole suite against the distributed tarball.
- Adding a test: see `tests/README` — create a `test_foo.cc` doctest program, register it in `tests/Makefile.am` (`check_PROGRAMS`/`TESTS` + `LDADD`, with the matching `ENABLE_X` conditional for codec tests), then re-run `./autogen.sh && ./configure`.

### 2. Standalone Server Execution
`iipsrv.fcgi` can run as a standalone daemon listening directly on a TCP or UNIX socket without requiring an external web server process manager:
```bash
src/iipsrv.fcgi --bind 0.0.0.0:9000 --backlog 1024
```
`--backlog` must follow `--bind` (argv is matched strictly in order); the default backlog is 2048. Both options are compiled out with `--enable-debug-mode`.

### 3. Testing Queries in Debug Mode
Configure with `./configure --enable-debug-mode` and rebuild. The binary then reads one query per stdin line and writes each response to `iipsrv.debug` in the current directory:
```bash
printf 'FIF=/path/to/image.tif&WID=500&CVT=jpeg\n' | src/iipsrv.fcgi
```

### 4. Testing Queries via CGI Mode
Test individual queries directly in bash using FastCGI/CGI environment emulation:
```bash
REQUEST_METHOD=GET \
QUERY_STRING="FIF=/path/to/image.tif&WID=500&CVT=jpeg" \
./src/iipsrv.fcgi > output.jpg
```
Testing the covariance / decorrelation transform:
```bash
REQUEST_METHOD=GET \
QUERY_STRING="FIF=/path/to/image.tif&TFM=dstretch&WID=800&CVT=jpeg" \
./src/iipsrv.fcgi > output_dstretch.jpg
```
Testing high bit-depth export (`BPC` must precede `CVT`):
```bash
REQUEST_METHOD=GET \
QUERY_STRING="FIF=/path/to/image.tif&BPC=16F&CVT=tif" \
./src/iipsrv.fcgi > output_fp16.tif
```

### 5. Memory & Leak Profiling
Valgrind can be attached to the standalone binary:
```bash
valgrind --leak-check=full --track-origins=yes \
    src/iipsrv.fcgi --bind 127.0.0.1:9000 --backlog 128
```

---

## 7. Coding Standards & Conventions

All contributions and agent code generation must conform strictly to the established patterns in this codebase:

### Language Standard
- **C++11 standard** is enforced across all platforms (`AX_CXX_COMPILE_STDCXX(11)`).
- Avoid C++14/17/20 specific syntax to maintain compatibility across legacy build pipelines and embedded compilers.

### Formatting & Spacing
- **Indentation**: 2 spaces (tab width 8 preserved in legacy code; do not reformat untouched blocks).
- **Control Statements**: Leave spaces inside parentheses for all control flow expressions:
  ```cpp
  if( condition ){
    // code
  }
  else if( other_condition ){
    // code
  }
  for( int i=0; i<channels; i++ ){
    // code
  }
  while( izer.hasMoreTokens() ){
    // code
  }
  ```
- **Function Definitions & Calls**: Function definitions open braces on the next line or same line consistently with module context; calls use spaces around arguments:
  ```cpp
  void Transform::pca( RawTile& in, const vector<vector<float>> eigenvectors ){
    // ...
  }
  ```
- **Include Guards**: Use standard macro guards in headers:
  ```cpp
  #ifndef _FILENAME_H
  #define _FILENAME_H
  // ...
  #endif
  ```
- **Header Order**:
  1. Standard C/C++ library headers (`<vector>`, `<string>`, `<cmath>`).
  2. Third-party library headers guarded by macros (`#ifdef HAVE_EIGEN3`, `#ifdef HAVE_PNG`).
  3. Internal headers (`"RawTile.h"`, `"Transforms.h"`, `"View.h"`).

### Naming Conventions
- **Classes & Structs**: PascalCase (`TileManager`, `RawTile`, `JPEGCompressor`, `IIPImage`).
- **Command Tasks**: 3-letter capital acronyms matching protocol verbs (`CVT`, `JTL`, `FIF`, `TFM`, `OBJ`, `TIL`).
- **Methods**: camelCase or snake_case with clear descriptive names (`getTile`, `floatProcessing`, `sRGB2LAB`, `calculateResolution`).
- **Member Variables**: camelCase or snake_case without prefixes (e.g. `currentX`, `view_width`, `channels`).
- **Constants & Macros**: UPPER_SNAKE_CASE (`PARALLEL_THRESHOLD`, `HAVE_EIGEN3`, `MAX_CVT`).

### Memory & Concurrency Rules
- **Tile Buffer Ownership**: `RawTile` contains `memoryManaged` — a `bool` that is `true` when the tile allocated and owns its buffer, `false` when it wraps an external (e.g. cached or passthrough) pointer. Always set `memoryManaged = true` when allocating `in.data = new unsigned char[...]` or `new float[...]`.
- **Compressor Output Buffers**: Output compressors own their reusable strip buffers and return `unsigned char**` from `CompressStrip()`/`Finish()`; callers must never allocate or free them. Most compressors grow their buffer with the shared `Compressor::resizeBuffer()` (returns `false` rather than throwing on failure, so it is safe from C callbacks); `TIFFCompressor` uses its private `tiff_mem dest` buffer instead.
- **OpenMP Vectorization**: Use OpenMP pragmas on pixel processing loops for large tiles:
  ```cpp
  #if defined(__ICC) || defined(__INTEL_COMPILER)
  #pragma ivdep
  #elif defined(_OPENMP)
  #pragma omp parallel for
  #endif
  for( uint32_t n=0; n<np; n+=in.channels ){ ... }
  ```
- **Logging**: Never use `std::cout` or `printf` for server diagnostics. Always check verbosity and write to `session->logfile`:
  ```cpp
  if( session->loglevel >= 3 ){
    *(session->logfile) << "TFM :: requested transform " << ctype << endl;
  }
  ```
- **Error Propagation**: Throw HTTP status codes (`throw 400;`, `throw 404;`, `throw 405;`), string errors (`throw string("Error description");`), `invalid_argument` for bad request parameters, or `file_error` for image I/O issues. `Main.cc` catches and maps them into standard FCGI HTTP/IIP responses (404/400/500 respectively). Never throw across C library callbacks (e.g. the OpenJPEG error callback).

---

## 8. Rules & Guidelines for Future Subagents

When modifying or extending this codebase, subagents must observe the following invariants:

1. **Never Break Protocol Compatibility**:
   - The IIP Protocol and IIIF specifications have strict contract requirements. Query arguments must remain backward compatible.
   - Do not alter existing return formats for `OBJ`, `CVT`, `JTL`, or `IIIF` without explicit requirements.

2. **Preserve FastCGI State Isolation**:
   - `iipsrv` runs as a long-lived FastCGI process handling millions of requests sequentially or concurrently.
   - **Never store request-specific state in global or static variables**.
   - All request context must be scoped inside `Session`, `View`, or local variables inside `Task::run`.

3. **Maintain Autotools & Build Configuration Integrity**:
   - If adding new `.cc` or `.h` files:
     - Update `src/Makefile.am` in `iipsrv_fcgi_SOURCES` (or `EXTRA_iipsrv_fcgi_SOURCES` if conditionally compiled), plus a conditional `iipsrv_fcgi_LDADD` line for new objects.
     - For optional dependencies, add an `AC_ARG_ENABLE` + detection that sets an `AM_CONDITIONAL([ENABLE_X], ...)` and defines `HAVE_X`, then mirror the same conditional in `tests/Makefile.am` so `make check` works with the feature disabled.
     - Keep the Visual Studio project/filter files under `windows/Visual Studio 2022/` and `2026/` in sync when adding or removing core source files.
     - Re-run `./autogen.sh && ./configure` after touching `configure.ac` or any `Makefile.am`; never edit generated files (`configure`, `Makefile.in`, `Makefile`) directly.
   - If a file is added under `fcgi/`, it must remain non-installed (`noinst_*`).

4. **Maintain Color & Precision Invariants**:
   - When introducing pixel transforms in `Transforms.cc`, dispatch on both `in.bpc` (8, 16, 32) and `in.sampleType` (`FIXEDPOINT` vs `FLOATINGPOINT`). Do not assume 8-bit samples, 32-bit float buffers only for float output, or 256-bin histograms.
   - `threshold()` returns a normalized float in `[0,1]`; `binary()` scales it to the target type. `equalize()` uses 12-bit histogram bins and interpolates the CDF for higher-depth output.
   - The requested encoded output depth lives in `View::bpc`/`View::sample_type` and, at encode time, in `Compressor::bpc` via `setBitDepth()`. **Never add a separate output-depth field to `RawTile`.**
   - If a transform modifies chromaticity (such as `TFM=pca` or `TFM=dstretch`), disable ICC profile embedding via `View::maxICC()`.
   - If a transform requires normalized float calculations, ensure `View::floatProcessing()` returns `true`.

5. **Maintain Cache Consistency**:
   - Any statistics computed for an image (such as covariance matrices, histograms, or eigenvectors) must be cached in `(*session->image)` and written back to `session->imageCache`.
   - When image metadata is reloaded (e.g. a changed source timestamp detected in `FIF`), invalidate all derived statistics: clear `histogram`, `mean`, `covariance` and `eigenvectors`.
   - Ensure cache keys generated via `Cache::TileKey` uniquely identify a source or passthrough tile. `TileKey` deliberately excludes `bpc` and `sampleType`; those describe the cached `RawTile` representation and are not request-output parameters. Output-depth variants belong in the response cache.

6. **Harden Decoder & Input Paths**:
   - Validate tile sizes, component counts, codestream info and passthrough byte counts before allocation or indexing; guard oversized allocations (`RawTile::allocate()` does) and empty/negative writer calls.
   - Never throw across C library callbacks; keep RawTile copy/move ownership semantics intact.

7. **Repository Cleanliness (Git Hygiene)**:
   - Do not stage or commit temporary files, scratch scripts (e.g. `*.py~`, `*.copy`), test images (`*.jpg`, `*.tif`), core dumps, or local log files (`iipsrv.log`, `iipsrv.debug`).
   - `src/iipsrv.fcgi` matches the gitignored `*.fcgi` pattern — never commit it.
   - Preserve existing author and license headers (`/* Copyright (C) 2000-202X Ruven Pillay ... GPLv3 */`).
   - Commit style: a single descriptive line, frequently referencing upstream issues, e.g. `Fixes https://github.com/ruven/iipsrv/issues/294`.
