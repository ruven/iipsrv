/*
    IIP Session & Generic Task Classes

    Copyright (C) 2006-2026 Ruven Pillay

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program; if not, write to the Free Software Foundation,
    Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA.
*/

#ifndef _TASK_H
#define _TASK_H


#include <string>

#include "IIPImage.h"
#include "IIPResponse.h"
#include "View.h"
#include "TileManager.h"
#include "Timer.h"
#include "Writer.h"
#include "Cache.h"
#include "Watermark.h"
#include "Transforms.h"
#include "Logger.h"



/// Define a cache map type for our image metadata cache
typedef std::unordered_map <std::string,IIPImage> imageCacheMapType;



/// Structure to hold our session data
struct Session {
  IIPImage **image;
  JPEGCompressor* jpeg;
  TIFFCompressor* tiff;
#ifdef HAVE_PNG
  PNGCompressor* png;
#endif
#ifdef HAVE_WEBP
  WebPCompressor* webp;
#endif
#ifdef HAVE_AVIF
  AVIFCompressor* avif;
#endif
#ifdef HAVE_JXL
  JXLCompressor* jxl;
#endif
  View* view;
  IIPResponse* response;
  Watermark* watermark;
  Transform* processor;
  int loglevel;
  Logger* logfile;
  std::map <const std::string, std::string> headers;
  std::map <const std::string, unsigned int> codecOptions;

  imageCacheMapType *imageCache;
  Cache* tileCache;

  /// Output for this request. The concrete writer is provided by the caller
  /// (FCGIWriter or FileWriter in the server, any Writer in tests).
  Writer* out;

  /// Return the compressor for the current request's output format
  Compressor* getCompressor() const {
    return view ? getCompressor( view->output_format ) : jpeg;
  }

  /// Return the compressor for the given output format
  /** Defaults to JPEG for unknown encodings, matching the historical fallback.
   */
  Compressor* getCompressor( ImageEncoding format ) const {
    switch( format ){
      case ImageEncoding::JPEG: return jpeg;
      case ImageEncoding::TIFF: return tiff;
#ifdef HAVE_PNG
      case ImageEncoding::PNG: return png;
#endif
#ifdef HAVE_WEBP
      case ImageEncoding::WEBP: return webp;
#endif
#ifdef HAVE_AVIF
      case ImageEncoding::AVIF: return avif;
#endif
#ifdef HAVE_JXL
      case ImageEncoding::JXL: return jxl;
#endif
      default: return jpeg;
    }
  }

};




/// Generic class to encapsulate various commands
class Task {

 protected:

  /// Timer for each task
  Timer command_timer;

  /// Pointer to our session data
  Session* session;

  /// Argument supplied to the task
  std::string argument;

  /// Parse a string to a validated float
  /** @param s input string
      @param value output float after validation
      @return whether parsing was successful
   */
  static bool parseFloat( const std::string& s, float& value );

  /// Parse a string to a validated int
  /** @param s input string
      @param value output int after validation
      @return whether parsing was successful
   */
  static bool parseInt( const std::string& s, int& value );


 public:

  /// Virtual destructor
  virtual ~Task() {};

  /// Main public function
  /** @param session Session instance
      @param argument string value passed to task
   */
  virtual void run( Session* session, const std::string& argument ) {};

  /// Factory function
  /** @param type command type */
  static Task* factory( const std::string& type );

  /// Check image
  void checkImage();

};




/// OBJ commands
class OBJ : public Task {

 public:

  static bool enable_health;         ///< Whether health endpoint enabled

  void run( Session* session, const std::string& argument );

  void iip();
  void iip_server();
  void max_size();
  void resolution_number();
  void colorspace( std::string arg );
  void tile_size();
  void bits_per_channel();
  void horizontal_views();
  void vertical_views();
  void min_max_values();
  void resolutions();
  void dpi();
  void metadata( const std::string& field );
  void stack();

};


/// JPEG Quality Command
class QLT : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// Output Bits Per Channel Command
class BPC : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// SDS Command
class SDS : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// MINMAX Command
class MINMAX : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// Contrast Command
class CNT : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// Gamma Command
class GAM : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// CVT Width Command
class WID : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// CVT Height Command
class HEI : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// CVT Region Command
class RGN : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// ROT Rotation Command
class ROT : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// FIF Command
class FIF : public Task {
 public:
  /// Store some necessary environment variables
  static long max_metadata_cache_size;          ///< Metadata cache size in bytes
  static std::string filesystem_prefix;         ///< File system prefix
  static std::string filesystem_suffix;         ///< File system suffix
  static std::string filename_pattern;          ///< File name pattern for image sequences
  void run( Session* session, const std::string& argument );
};


/// JPEG Tile Export Command
class JTL : public Task {
 public:
  void run( Session* session, const std::string& argument );

  /// Send out a single tile
  /** @param session our current session
      @param resolution requested image resolution
      @param tile requested tile index
   */
  void send( Session* session, int resolution, int tile );
};


/// PNG Tile Command
class PTL : public JTL {
 public:
  void run( Session* session, const std::string& argument ){
    // Set our encoding format and call JTL::run
    session->view->output_format = ImageEncoding::PNG;
    JTL::run( session, argument );
  };
};


/// WebP Tile Command
class WTL : public JTL {
public:
  void run( Session* session, const std::string& argument ){
    // Set our encoding format and call JTL::run
    session->view->output_format = ImageEncoding::WEBP;
    JTL::run( session, argument );
  };
};


/// AVIF Tile Command
class ATL : public JTL {
public:
  void run( Session* session, const std::string& argument ){
    // Set our encoding format and call JTL::run
    session->view->output_format = ImageEncoding::AVIF;
    JTL::run( session, argument );
  };
};


/// JPEG-XL Tile Command
class JXTL : public JTL {
public:
  void run( Session* session, const std::string& argument ){
    // Set our encoding format and call JTL::run
    session->view->output_format = ImageEncoding::JXL;
    JTL::run( session, argument );
  };
};


/// TIFF Tile Command
class TTL : public JTL {
public:
  void run( Session* session, const std::string& argument ){
    // Set our encoding format and call JTL::run
    session->view->output_format = ImageEncoding::TIFF;
    JTL::run( session, argument );
  };
};


/// JPEG Tile Sequence Command
class JTLS : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// Tile Command
class TIL : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// CVT Region Export Command
class CVT : public Task {
 public:
  void run( Session* session, const std::string& argument );

  /// Send out our requested region
  /** @param session our current session */
  void send( Session* session );
};


/// ICC Profile Command
class ICC : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// Shading Command
class SHD : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// Colormap Command
class CMP : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// Inversion Command
class INV : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// Zoomify Request Command
class Zoomify : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// SPECTRA Request Command
class SPECTRA : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// SPECTRA Request Command
class PFL : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// Quality Layers Command
class LYR : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// DeepZoom Request Command
class DeepZoom : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// IIIF Command
class IIIF : public Task {
 public:

  /// Default IIIF version
  static unsigned int version;

  /// Delimiter for multi-page or image stacks
  static std::string delimiter;

  /// Extra fields for info.json
  static std::string extra_info;

  /// Whether we allow IIPImage-specific IIIF extensions
  static bool extensions;

  void run( Session* session, const std::string& argument );
};


/// Color Twist Command
class CTW : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// Color Conversion Command
class COL : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// CNV Convolution Filter Command
class CNV : public Task {
 public:
  void run( Session* session, const std::string& argument );
};


/// TFM Image Transform Command
class TFM : public Task {
 public:
  void run( Session* session, const std::string& argument );
};

#endif
