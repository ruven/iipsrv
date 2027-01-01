// Shared harness for the protocol handler tests (IIIF, DeepZoom, Zoomify).
//
// A real Session is wired up against an in-memory Writer: a pyramid TIFF
// fixture is generated at run time, the handler's run() function is invoked
// in-process, and the captured response is parsed back with the same
// libraries the server itself uses (libtiff, libjpeg). This exercises the
// full serving path - FIF, TileManager, transforms and encoders - without
// needing a web server or a FCGI socket. Nothing is checked into the
// repository.

#ifndef IIPSRV_TEST_PROTOCOL_UTILS_H
#define IIPSRV_TEST_PROTOCOL_UTILS_H

#include "Task.h"
#include "test_reader_utils.h"

#include <tiffio.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

// Main.cc defines this global. The task handlers reference it through
// session->logfile and the image decoders use it for codec logging, so each
// test program must provide it (Main.o is deliberately not linked).
extern Logger logfile;

namespace test_protocol {

/// In-memory Writer capturing the raw response bytes
class StringWriter : public Writer {
 public:
  std::string data;

  int putStr(const char* msg, int len) {
    if (len == 0) return 0;
    if (len < 0 || msg == NULL) return -1;
    data.append(msg, static_cast<std::size_t>(len));
    return len;
  }

  int putS(const char* msg) {
    if (msg == NULL) return -1;
    const int len = static_cast<int>(std::strlen(msg));
    data.append(msg, msg + len);
    return len;
  }

  int printf(const char* msg) {
    if (msg == NULL) return -1;
    const int len = static_cast<int>(std::strlen(msg));
    data.append(msg, msg + len);
    return len;
  }

  int flush() { return 0; }
};


/// Full server-side session harness with a generated image directory
class ServerFixture {
 public:
  test_reader::TempDir dir;
  Cache tileCache;
  imageCacheMapType imageCache;
  JPEGCompressor jpeg;
  TIFFCompressor tiff;
#ifdef HAVE_PNG
  PNGCompressor png;
#endif
#ifdef HAVE_WEBP
  WebPCompressor webp;
#endif
#ifdef HAVE_AVIF
  AVIFCompressor avif;
#endif
#ifdef HAVE_JXL
  JXLCompressor jxl;
#endif
  View view;
  IIPResponse response;
  Watermark watermark;
  Transform processor;
  StringWriter out;
  Session session;
  IIPImage* image;

  ServerFixture()
      : tileCache(10.0f),
        jpeg(75),
        tiff(2, 1),
#ifdef HAVE_PNG
        png(1),
#endif
#ifdef HAVE_WEBP
        webp(50),
#endif
#ifdef HAVE_AVIF
        avif(50),
#endif
#ifdef HAVE_JXL
        jxl(50),
#endif
        image(NULL) {
    image = NULL;
    session.image = &image;
    session.jpeg = &jpeg;
    session.tiff = &tiff;
#ifdef HAVE_PNG
    session.png = &png;
#endif
#ifdef HAVE_WEBP
    session.webp = &webp;
#endif
#ifdef HAVE_AVIF
    session.avif = &avif;
#endif
#ifdef HAVE_JXL
    session.jxl = &jxl;
#endif
    session.view = &view;
    session.response = &response;
    session.watermark = &watermark;
    session.processor = &processor;
    session.loglevel = 0;
    session.logfile = &logfile;
    session.imageCache = &imageCache;
    session.tileCache = &tileCache;
    session.out = &out;
    session.headers["REQUEST_METHOD"] = "GET";
    session.headers["HTTP_HOST"] = "example.org";
    session.headers["REQUEST_URI"] = "/fcgi/iipsrv.fcgi";
    session.headers["QUERY_STRING"] = "IIIF=";

    // Reset the process-global startup parameters normally set by Main.cc.
    // doctest runs all cases within one process, so every fixture must start
    // from a known state. The filesystem prefix is concatenated verbatim with
    // the request identifier, so it must carry its own trailing slash.
    IIIF::version = 3;
    IIIF::delimiter.clear();
    IIIF::extra_info.clear();
    IIIF::extensions = false;
    FIF::max_metadata_cache_size = 0;
    FIF::filesystem_prefix = dir.path() + "/";
    FIF::filesystem_suffix.clear();
    FIF::filename_pattern.clear();
    OBJ::enable_health = false;

    // Mirror the per-request defaults Main.cc applies to every fresh View
    // (MAX_CVT, ALLOW_UPSCALING, MAX_ICC and MAX_EXIF defaults).
    view.setMaxSize(5000);
    view.setAllowUpscaling(true);
    view.setMaxICC(65536);
    view.setMaxEXIF(65533);

    response.setCacheControl("max-age=86400");
  }

  ~ServerFixture() {
    delete image;
    image = NULL;
  }

  /// Generate a pyramid TIFF in the fixture directory. Returns the
  /// server-relative identifier to use in requests (resolved by FIF against
  /// FIF::filesystem_prefix, which the fixture points at the directory).
  std::string make_image(const std::string& name, unsigned int w,
                         unsigned int h, unsigned int levels,
                         unsigned int tw = 64, unsigned int th = 64,
                         unsigned int channels = 3, unsigned int bpc = 8) {
    test_reader::write_pyramid_tiff(dir.file(name), w, h, levels, tw, th,
                                    channels, bpc);
    return name;
  }

  /// Reset the View to its production defaults. Commands mutate View state
  /// that is never reset between requests by the handlers themselves, so
  /// tests issuing several requests to one fixture must reset in between.
  void reset_view() {
    view = View();
    view.setMaxSize(5000);
    view.setAllowUpscaling(true);
    view.setMaxICC(65536);
    view.setMaxEXIF(65533);
  }

  /// Reset the response object (sent flag, headers) between requests
  void reset_response() {
    response = IIPResponse();
    response.setCacheControl("max-age=86400");
  }
};


// ---------------------------------------------------------------------------
// Request helpers
// ---------------------------------------------------------------------------

/// Run the IIIF handler on the given request path
inline void run_iiif(ServerFixture& f, const std::string& argument) {
  f.out.data.clear();
  IIIF task;
  task.run(&f.session, argument);
}

/// Run the DeepZoom handler on the given request path
inline void run_deepzoom(ServerFixture& f, const std::string& argument) {
  f.out.data.clear();
  DeepZoom task;
  task.run(&f.session, argument);
}

/// Run the Zoomify handler on the given request path
inline void run_zoomify(ServerFixture& f, const std::string& argument) {
  f.out.data.clear();
  Zoomify task;
  task.run(&f.session, argument);
}


// ---------------------------------------------------------------------------
// Response parsing
// ---------------------------------------------------------------------------

/// Split the captured output at the HTTP header/body boundary
inline bool split_response(const ServerFixture& f, std::string& header,
                           std::string& body) {
  const std::string& raw = f.out.data;
  const std::size_t pos = raw.find("\r\n\r\n");
  if (pos == std::string::npos) return false;
  header = raw.substr(0, pos);
  body = raw.substr(pos + 4);
  return true;
}


// ---------------------------------------------------------------------------
// JPEG response inspection
// ---------------------------------------------------------------------------

struct JpegInfo {
  unsigned int width;
  unsigned int height;
  unsigned int components;
};

/// Read width, height and component count from a JPEG response body
inline JpegInfo jpeg_info(const std::string& body) {
  jpeg_decompress_struct cinfo;
  jpeg_error_mgr jerr;
  cinfo.err = jpeg_std_error(&jerr);
  jpeg_create_decompress(&cinfo);
  jpeg_mem_src(&cinfo,
               reinterpret_cast<const unsigned char*>(body.data()),
               static_cast<unsigned long>(body.size()));
  if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
    jpeg_destroy_decompress(&cinfo);
    throw std::runtime_error("jpeg_read_header() failed");
  }

  JpegInfo info;
  info.width = cinfo.image_width;
  info.height = cinfo.image_height;
  info.components = static_cast<unsigned int>(cinfo.num_components);
  jpeg_destroy_decompress(&cinfo);
  return info;
}

/// Whether the body starts with a JPEG SOI marker
inline bool is_jpeg(const std::string& body) {
  return body.size() > 3 &&
         static_cast<unsigned char>(body[0]) == 0xFF &&
         static_cast<unsigned char>(body[1]) == 0xD8 &&
         static_cast<unsigned char>(body[2]) == 0xFF;
}


// ---------------------------------------------------------------------------
// TIFF response inspection (in-memory, mirroring test_encoder_tiff)
// ---------------------------------------------------------------------------

struct TiffReadMemory {
  const unsigned char* data;
  std::size_t size;
  std::size_t position;
};

extern "C" inline tsize_t tiff_read(thandle_t handle, tdata_t buffer,
                                    tsize_t count) {
  TiffReadMemory* memory = static_cast<TiffReadMemory*>(handle);
  if (memory->position >= memory->size) return 0;
  const std::size_t remaining = memory->size - memory->position;
  const std::size_t length = remaining < static_cast<std::size_t>(count)
                                 ? remaining
                                 : static_cast<std::size_t>(count);
  std::memcpy(buffer, memory->data + memory->position, length);
  memory->position += length;
  return static_cast<tsize_t>(length);
}

extern "C" inline tsize_t tiff_write(thandle_t, tdata_t, tsize_t) {
  return 0;
}

extern "C" inline toff_t tiff_seek(thandle_t handle, toff_t offset, int whence) {
  TiffReadMemory* memory = static_cast<TiffReadMemory*>(handle);
  toff_t position = memory->position;
  switch (whence) {
    case SEEK_SET:
      position = offset;
      break;
    case SEEK_CUR:
      position += offset;
      break;
    case SEEK_END:
      position = static_cast<toff_t>(memory->size) + offset;
      break;
    default:
      return static_cast<toff_t>(-1);
  }
  if (position > memory->size) return static_cast<toff_t>(-1);
  memory->position = position;
  return position;
}

extern "C" inline int tiff_close(thandle_t) { return 0; }

extern "C" inline toff_t tiff_size(thandle_t handle) {
  return static_cast<toff_t>(static_cast<TiffReadMemory*>(handle)->size);
}

extern "C" inline int tiff_map(thandle_t, tdata_t*, toff_t*) { return 0; }

extern "C" inline void tiff_unmap(thandle_t, tdata_t, toff_t) {}

/// Decoded TIFF response
struct TiffImage {
  unsigned int width;
  unsigned int height;
  int channels;
  int bit_depth;
  int sample_format;
  std::vector<unsigned char> pixels;  // 8 or 16 bit contiguous samples

  TiffImage() : width(0), height(0), channels(0), bit_depth(0),
                sample_format(SAMPLEFORMAT_UINT) {}
};

/// Decode a TIFF response body into width, height, channel count, bit depth,
/// sample format and the pixel data (converted to 8 bit per channel values).
inline bool decode_tiff(const std::string& body, TiffImage& image) {
  TiffReadMemory memory;
  memory.data = reinterpret_cast<const unsigned char*>(body.data());
  memory.size = body.size();
  memory.position = 0;

  TIFF* tiff = TIFFClientOpen("memory", "r", static_cast<thandle_t>(&memory),
                              tiff_read, tiff_write, tiff_seek, tiff_close,
                              tiff_size, tiff_map, tiff_unmap);
  if (!tiff) return false;

  uint32_t width = 0;
  uint32_t height = 0;
  uint16_t channels = 0;
  uint16_t bits = 0;
  uint16_t sample_format = SAMPLEFORMAT_UINT;

  if (!TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &width) ||
      !TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &height)) {
    TIFFClose(tiff);
    return false;
  }

  TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLESPERPIXEL, &channels);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_BITSPERSAMPLE, &bits);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLEFORMAT, &sample_format);

  image.width = width;
  image.height = height;
  image.channels = channels;
  image.bit_depth = bits;
  image.sample_format = sample_format;

  // Read the pixel data row by row, shifting 16 bit samples down to 8 bit so
  // that callers can compare with 8 bit reference patterns.
  const std::size_t row_bytes =
      static_cast<std::size_t>(width) * channels * (bits / 8 ? bits / 8 : 1);
  std::vector<unsigned char> row(row_bytes);
  image.pixels.assign(
      static_cast<std::size_t>(width) * height * channels, 0);

  for (uint32_t y = 0; y < height; ++y) {
    if (TIFFReadScanline(tiff, row.data(), y, 0) < 0) {
      TIFFClose(tiff);
      return false;
    }
    if (bits == 16) {
      const unsigned short* samples =
          reinterpret_cast<const unsigned short*>(row.data());
      for (uint32_t x = 0; x < width; ++x) {
        for (uint16_t c = 0; c < channels; ++c) {
          image.pixels[(static_cast<std::size_t>(y) * width + x) * channels +
                        c] =
              static_cast<unsigned char>(samples[static_cast<std::size_t>(x) *
                                                      channels +
                                                  c] >>
                                         8);
        }
      }
    } else {
      for (uint32_t x = 0; x < width; ++x) {
        for (uint16_t c = 0; c < channels; ++c) {
          image.pixels[(static_cast<std::size_t>(y) * width + x) * channels + c] =
              row[static_cast<std::size_t>(x) * channels + c];
        }
      }
    }
  }

  TIFFClose(tiff);
  return true;
}

}  // namespace test_protocol

#endif
