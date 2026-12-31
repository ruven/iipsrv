/*  IIP JPEG-XL Compressor Class:
    Handles alpha channels, ICC profiles, XMP and EXIF metadata

    Copyright (C) 2026 Ruven Pillay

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


#include "JXLCompressor.h"
#include <jxl/version.h>
#include <cstdint>
#include <limits>
#include <new>


using namespace std;


#if !defined(JPEGXL_NUMERIC_VERSION) || \
    JPEGXL_NUMERIC_VERSION < JPEGXL_COMPUTE_NUMERIC_VERSION(0,9,0)
namespace {
  float distanceFromQuality( float quality ){
    if( quality >= 100.0f ) return 0.0f;
    if( quality >= 30.0f ) return 0.1f + (100.0f - quality) * 0.09f;
    return 53.0f / 3000.0f * quality * quality - 23.0f / 20.0f * quality + 25.0f;
  }
}
#endif


namespace {

  // Process-wide thread runner. Creating the runner spawns its worker threads,
  // so keep a single instance for the lifetime of the process rather than
  // creating and destroying one for every request.
  struct RunnerHolder {
    void* runner;

    RunnerHolder()
      : runner( JxlThreadParallelRunnerCreate( NULL, JxlThreadParallelRunnerDefaultNumWorkerThreads() ) ) {}

    ~RunnerHolder(){
      if( runner ) JxlThreadParallelRunnerDestroy( runner );
    }
  };

  void* jxlRunner(){
    // C++11 guarantees thread-safe initialisation of function-local statics
    static RunnerHolder holder;
    return holder.runner;
  }

}


/// Constructor
JXLCompressor::JXLCompressor( int quality )
  : Compressor(quality), jxl(NULL), settings(NULL), runner(NULL), chunk_size(0), current_chunk(0) {

  try {

    // Create re-usable global encoder object
    jxl = JxlEncoderCreate( NULL );
    if( jxl == NULL ) throw string( "JXLCompressor :: Unable to create encoder" );

    settings = JxlEncoderFrameSettingsCreate( jxl, NULL );
    if( settings == NULL ) throw string( "JXLCompressor :: Error creating frame settings" );

    // Set parameters for fastest encoding
    if( JxlEncoderFrameSettingsSetOption( settings, JXL_ENC_FRAME_SETTING_EFFORT, 1 ) != JXL_ENC_SUCCESS )
      throw string( "JXLCompressor :: Unable to set effort" );
    if( JxlEncoderFrameSettingsSetOption( settings, JXL_ENC_FRAME_SETTING_RESPONSIVE, 0 ) != JXL_ENC_SUCCESS )
      throw string( "JXLCompressor :: Unable to set responsive option" );
    if( JxlEncoderFrameSettingsSetOption( settings, JXL_ENC_FRAME_SETTING_BROTLI_EFFORT, 0 ) != JXL_ENC_SUCCESS )
      throw string( "JXLCompressor :: Unable to set brotli effort" );
#if defined(JPEGXL_NUMERIC_VERSION) && \
    JPEGXL_NUMERIC_VERSION >= JPEGXL_COMPUTE_NUMERIC_VERSION(0,9,0)
    if( JxlEncoderFrameSettingsSetOption( settings, JXL_ENC_FRAME_SETTING_BUFFERING, 1 ) != JXL_ENC_SUCCESS )
      throw string( "JXLCompressor :: Unable to set buffering option" );
#endif

  }
  catch( const std::string& ){
    // Clean up partially-created resources before rethrowing the original error.
    // The thread runner is a process-wide singleton and is owned by RunnerHolder.
    if( jxl ) JxlEncoderDestroy( jxl );
    throw;
  }

}



/// Destructor
JXLCompressor::~JXLCompressor(){
  // Destroy the encoder (which also frees the frame settings). The thread
  // runner is a process-wide singleton and is owned by RunnerHolder.
  JxlEncoderDestroy( jxl );
}



void JXLCompressor::configure( const RawTile& rawtile ){

  if( rawtile.channels < 1 || rawtile.channels > 4 ){
    throw string( "JXLCompressor :: Only 1 to 4 channels are supported" );
  }

  // Floating point samples are always stored as 32 bit floats. A 16 bit
  // float request is carried in Compressor::bpc: libjxl converts the float
  // input buffer to a 16 bit float codestream internally, so no half-float
  // conversion needed
  const bool floating = rawtile.sampleType == SampleType::FLOATINGPOINT;
  const unsigned int encoded_bpc = bpc ? bpc : rawtile.bpc;
  const unsigned int exponent_bits = floating ? ( encoded_bpc == 16 ? 5 : 8 ) : 0;

  JxlBasicInfo info;

  // Set some basic information
  JxlEncoderInitBasicInfo( &info );
  info.xsize = rawtile.width;
  info.ysize = rawtile.height;
  info.bits_per_sample = encoded_bpc;
  info.exponent_bits_per_sample = exponent_bits;
  info.num_color_channels     = (rawtile.channels >= 3) ? 3 : 1;
  info.alpha_bits             = (rawtile.channels == 4 || rawtile.channels == 2) ? encoded_bpc : 0;
  info.alpha_exponent_bits    = (floating && (rawtile.channels == 4 || rawtile.channels == 2)) ? exponent_bits : 0;
  info.num_extra_channels     = (rawtile.channels == 4 || rawtile.channels == 2) ? 1 : 0;
  // uses_original_profile must be true for lossless and whenever an ICC profile
  // is embedded, so the encoder treats it as the authoritative colour description
  info.uses_original_profile  = (this->Q == -1 || (embedICC && !icc.empty())) ? JXL_TRUE : JXL_FALSE;

  // Define the image pixel format. This describes the input buffer, not the output codestream:
  // Thus, float input = 32 bit even for a 16 bit float output
  JxlDataType sample_type;
  if( rawtile.bpc == 8 && rawtile.sampleType == SampleType::FIXEDPOINT ) sample_type = JXL_TYPE_UINT8;
  else if( rawtile.bpc == 16 && rawtile.sampleType == SampleType::FIXEDPOINT ) sample_type = JXL_TYPE_UINT16;
  else if( rawtile.bpc == 32 && rawtile.sampleType == SampleType::FLOATINGPOINT ) sample_type = JXL_TYPE_FLOAT;
  else throw string( "JXLCompressor :: Unsupported sample type and bit depth. JXL supports 8 and 16 bit integers and 16/32 bit floating point" );

  if( JxlEncoderSetBasicInfo( jxl, &info) != JXL_ENC_SUCCESS ){
    throw string( "JXLCompressor :: JxlEncoderSetBasicInfo() error" );
  }

  // The API requires JxlEncoderSetExtraChannelInfo() to be called for every extra
  // channel (including alpha) between JxlEncoderSetBasicInfo and JxlEncoderAddImageFrame
  if( rawtile.channels == 2 || rawtile.channels == 4 ){
    JxlExtraChannelInfo ec_info;
    JxlEncoderInitExtraChannelInfo( JXL_CHANNEL_ALPHA, &ec_info );
    ec_info.bits_per_sample          = encoded_bpc;
    ec_info.exponent_bits_per_sample = info.exponent_bits_per_sample;
    if( JxlEncoderSetExtraChannelInfo( jxl, 0, &ec_info ) != JXL_ENC_SUCCESS ){
      throw string( "JXLCompressor :: JxlEncoderSetExtraChannelInfo() error" );
    }
  }


  this->pixel_format.num_channels = rawtile.channels;
  this->pixel_format.data_type = sample_type;
  this->pixel_format.endianness = JXL_NATIVE_ENDIAN;
  this->pixel_format.align = 0;                        // align (0 = tightly packed rows)


  // Set lossless encoding if requested
  if( this->Q == -1 ){
    if( JxlEncoderSetFrameLossless( this->settings, JXL_TRUE ) != JXL_ENC_SUCCESS ){
      throw string( "JXLCompressor :: JxlEncoderSetFrameLossless() error" );
    }
  }
  // Otherwise lossy encoding
  else {
    // Convert JPEG-style quality (0-100) to JPEG-XL distance measure where 0.0 = visually lossless and max compression = 25.0
#if defined(JPEGXL_NUMERIC_VERSION) && \
    JPEGXL_NUMERIC_VERSION >= JPEGXL_COMPUTE_NUMERIC_VERSION(0,9,0)
    float distance = JxlEncoderDistanceFromQuality( Q );
#else
    float distance = distanceFromQuality( (float)Q );
#endif
    // Set encoder distance value
    if( JxlEncoderSetFrameDistance( this->settings, distance ) != JXL_ENC_SUCCESS ){
      throw string( "JXLCompressor :: JxlEncoderSetFrameDistance() error" );
    }
  }


  // Set color space
  if( embedICC && !icc.empty() ){
    writeICCProfile();
  }
  else{
    // If no ICC profile or embedding disabled, set to sRGB or grayscale
    JxlColorEncoding color_encoding;
    JXL_BOOL is_gray = (rawtile.channels < 3) ? JXL_TRUE : JXL_FALSE;
    JxlColorEncodingSetToSRGB( &color_encoding, is_gray );
    if( JxlEncoderSetColorEncoding( jxl, &color_encoding ) != JXL_ENC_SUCCESS ){
      throw string( "JXLCompressor :: Error setting color encoding" );
    }
  }


  // Add XMP and EXIF metadata
  bool has_exif = embedEXIF && !exif.empty();
  bool has_xmp = embedXMP && !xmp.empty();
  if( has_exif || has_xmp ){
    if( JxlEncoderUseBoxes( jxl ) != JXL_ENC_SUCCESS ) throw string( "JXLCompressor :: Error enabling metadata boxes" );
    if( has_exif ) writeExifMetadata();
    if( has_xmp ) writeXMPMetadata();
    JxlEncoderCloseBoxes( jxl );  // Returns void
  }

}



/// Encode a single frame and drain the complete compressed output
/** JXL encodes the whole image as a single frame (it is not a line or strip-based
    codec like JPEG or PNG), so we feed the entire input in one go and then drain
    the full compressed codestream into a buffer. The input buffer is not modified.
 */
RawTile JXLCompressor::encode( const RawTile& rawtile ){

  // Validate input before reading from the buffer to avoid out-of-bounds access
  if( rawtile.data == NULL ) throw string( "JXLCompressor :: NULL input data" );
  if( rawtile.width == 0 || rawtile.height == 0 ) throw string( "JXLCompressor :: Invalid image dimensions" );

  // Total byte size of input pixel data (overflow-checked). Floating point
  // buffers are always 32 bit floats, independent of the encoded depth.
  const unsigned int bytes_per_sample = (rawtile.sampleType == SampleType::FLOATINGPOINT)
                                        ? 4u : (unsigned int)( rawtile.bpc / 8 );
  unsigned int bytes_per_pixel = (unsigned int) rawtile.channels * bytes_per_sample;
  if( bytes_per_pixel == 0 ) throw string( "JXLCompressor :: Invalid bit depth" );
  size_t bytes = (size_t) rawtile.width * (size_t) rawtile.height;
  if( bytes > std::numeric_limits<size_t>::max() / bytes_per_pixel ) throw string( "JXLCompressor :: Input too large" );
  bytes *= bytes_per_pixel;

  // Make sure we don't read beyond the valid data
  if( bytes > rawtile.dataLength ) throw string( "JXLCompressor :: Input data length smaller than image dimensions" );

  // Attach the process-wide thread runner on first use. Creating the runner
  // spawns its worker threads, so only do this when JPEG-XL is actually encoded.
  if( !runner ){
    void* shared_runner = jxlRunner();
    if( shared_runner == NULL ) throw string( "JXLCompressor :: Unable to create parallel runner" );
    if( JxlEncoderSetParallelRunner( jxl, JxlThreadParallelRunner, shared_runner ) != JXL_ENC_SUCCESS ){
      throw string( "JXLCompressor :: Unable to set parallel runner" );
    }
    runner = shared_runner;
  }

  // Setup and configure encoder
  this->configure( rawtile );

  // Add image data
  if( JxlEncoderAddImageFrame( settings, &this->pixel_format, (const void*) rawtile.data, bytes ) != JXL_ENC_SUCCESS ){
    throw string( "JXLCompressor :: JxlEncoderAddImageFrame() error" );
  }

  // Signal that there is no more input. For a single-frame image this is called immediately after adding the frame
  JxlEncoderCloseInput( jxl );

  // Drain the complete compressed frame from the encoder. Use a temporary dynamic buffer,
  // then allocate exact size to avoid heap memory waste in cache
  size_t buf_capacity = 65536;
  if( buf_capacity < bytes / 2 ) buf_capacity = bytes / 2;
  unsigned char* temp_buffer = (unsigned char*) malloc( buf_capacity );
  if( !temp_buffer ) throw string( "JXLCompressor :: Out of memory" );

  unsigned char* next_out  = temp_buffer;
  size_t avail_out = buf_capacity;
  JxlEncoderStatus status = JXL_ENC_NEED_MORE_OUTPUT;

  while( status == JXL_ENC_NEED_MORE_OUTPUT ){

    status = JxlEncoderProcessOutput( jxl, &next_out, &avail_out );

    if( status == JXL_ENC_NEED_MORE_OUTPUT ){
      size_t offset = next_out - temp_buffer;
      size_t new_capacity = buf_capacity + buf_capacity / 2;
      unsigned char* new_buf = (unsigned char*) realloc( temp_buffer, new_capacity );
      if( !new_buf ){
        free( temp_buffer );
        throw string( "JXLCompressor :: Out of memory reallocating output buffer" );
      }
      temp_buffer = new_buf;
      buf_capacity = new_capacity;
      next_out   = temp_buffer + offset;
      avail_out  = buf_capacity - offset;
    }
  }

  if( status != JXL_ENC_SUCCESS ){
    free( temp_buffer );
    throw string( "JXLCompressor :: JxlEncoderProcessOutput failed: status " + std::to_string(status) );
  }

  const size_t dataLength = next_out - temp_buffer;
  if( dataLength > std::numeric_limits<uint32_t>::max() ){
    free( temp_buffer );
    throw string( "JXLCompressor :: Output too large" );
  }

  // Allocate the exact output buffer using RawTile's allocator so that the
  // buffer element type matches the tile's bpc and sampleType
  RawTile output( 0, 0, 0, 0, rawtile.width, rawtile.height, rawtile.channels, rawtile.bpc );
  output.sampleType = rawtile.sampleType;
  try {
    output.allocate( (uint32_t) dataLength );
  }
  catch( const std::bad_alloc& ){
    free( temp_buffer );
    throw string( "JXLCompressor :: Out of memory allocating output buffer" );
  }
  catch( ... ){
    free( temp_buffer );
    throw;
  }
  memcpy( output.data, temp_buffer, dataLength );
  free( temp_buffer );
  output.dataLength = (uint32_t) dataLength;

  return output;
}



/// Initialize chunk-based encoding for the CVT handler
void JXLCompressor::InitCompression( const RawTile& rawtile, unsigned int strip_height ){

  // Free any previously compressed output buffer from an earlier request
  if( tile.data != NULL ) tile.deallocate( tile.data );

  // JXL encodes the whole region as a single frame, so compress the entire buffer in one go
  tile = encode( rawtile );

  current_chunk = 0;
  chunk_size = 0;
}



// JXL cannot handle line or region-based encoding, so simulate strip-based output using byte chunks
unsigned int JXLCompressor::CompressStrip( unsigned char* source, unsigned char** output, unsigned int tile_height ){

  if( tile.height == 0 ) throw string( "JXLCompressor :: Invalid zero-height tile" );

  // Initialize our chunk size only once at the start of the sequence
  if( current_chunk == 0 ){
    chunk_size = ( ( (uint64_t) tile.dataLength * tile_height ) + (tile_height / 2) ) / tile.height;
  }

  // Clamp to the bytes remaining without allowing the cursor to pass the end.
  if( current_chunk >= tile.dataLength ) chunk_size = 0;
  else if( chunk_size > tile.dataLength - current_chunk ) chunk_size = tile.dataLength - current_chunk;

  unsigned char* data = (unsigned char*) tile.data;
  *output = chunk_size ? data + current_chunk : NULL;
  current_chunk += chunk_size;

  return chunk_size;
}



unsigned int JXLCompressor::Finish( unsigned char** output ){

  *output = NULL;

  // Output any remaining bytes
  if( current_chunk < tile.dataLength ){
    unsigned char* data = (unsigned char*) tile.data;
    chunk_size = tile.dataLength - current_chunk;
    *output = data + current_chunk;
    current_chunk += chunk_size;
    return chunk_size;
  }

  chunk_size = 0;
  return 0;
}



/// Oneshot encoding of a single tile of data
unsigned int JXLCompressor::Compress( RawTile& rawtile ){

  // Encode the entire tile into a newly allocated buffer without touching the input
  RawTile encoded = encode( rawtile );

  // Adopt the encoded payload, preserving the source tile's metadata
  // Only free the original input buffer if we own it, otherwise
  // leave the caller's externally-managed buffer intact
  if( rawtile.memoryManaged ) rawtile.deallocate( rawtile.data );

  rawtile.data = encoded.data;
  rawtile.capacity = encoded.capacity;
  rawtile.dataLength = encoded.dataLength;
  rawtile.memoryManaged = true;
  encoded.data = NULL;   // Ownership transferred to rawtile

  rawtile.quality = this->Q;
  rawtile.compressionType = ImageEncoding::JXL;

  return rawtile.dataLength;
}



/// Write ICC profile
void JXLCompressor::writeICCProfile()
{
  if( !embedICC || icc.empty() ) return;

  size_t len = icc.size();
  if( JxlEncoderSetICCProfile( jxl, (const uint8_t*) icc.c_str(), len ) != JXL_ENC_SUCCESS ){
    throw string( "JXLCompressor :: Error adding ICC profile" );
  }
}



/// Write XMP metadata
void JXLCompressor::writeXMPMetadata()
{
  if( !embedXMP || xmp.empty() ) return;

  size_t len = xmp.size();
  if( JxlEncoderAddBox( jxl, "xml ", (const uint8_t*) xmp.c_str(), len, JXL_FALSE ) != JXL_ENC_SUCCESS ){
    throw string( "JXLCompressor :: Error adding XMP metadata" );
  }
}



/// Write EXIF metadata
void JXLCompressor::writeExifMetadata()
{
  if( !embedEXIF || exif.empty() ) return;

  // In JPEG XL container format, the Exif box content must be prefixed with a 4-byte
  // TIFF header offset (big-endian uint32). A value of 0 means the TIFF header
  // starts immediately after these 4 bytes.
  std::string exif_box( 4, '\0' );
  exif_box.append( exif );

  if( JxlEncoderAddBox( jxl, "Exif", (const uint8_t*) exif_box.data(), exif_box.size(), JXL_FALSE ) != JXL_ENC_SUCCESS ){
    throw string( "JXLCompressor :: Error adding EXIF metadata" );
  }
}
