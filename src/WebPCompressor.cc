/*  IIP WebP Compressor Class:
    Handles alpha channels, ICC profiles and XMP metadata

    Copyright (C) 2022-2026 Ruven Pillay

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


#include "WebPCompressor.h"

using namespace std;



/// Initialize chunk-based encoding for the CVT handler
void WebPCompressor::InitCompression( const RawTile& rawtile, unsigned int strip_height ){

  if( rawtile.bpc != 8 ) throw string( "WebPCompressor: WebP can only handle 8 bit images" );

  // Compress() may have allocated a replacement buffer for a previous request
  if( tile.memoryManaged ) tile.deallocate( tile.data );

  // Manually set up the correct width and height for this particular tile and point to the existing data buffer
  tile.width = rawtile.width;
  tile.height = rawtile.height;
  tile.channels = rawtile.channels;
  tile.bpc = rawtile.bpc;
  tile.data = rawtile.data;
  tile.dataLength = rawtile.dataLength;
  tile.capacity = rawtile.capacity;
  tile.memoryManaged = false;   // We don't want the RawTile destructor to free this memory

  // libwebp cannot handle strip or region-based encoding, so compress the entire image in one go
  this->Compress( tile );

  current_chunk = 0;
  chunk_size = 0;
}



/// libwebp cannot handle line or region-based encoding, so simulate strip-based output using byte chunks
unsigned int WebPCompressor::CompressStrip( unsigned char* source, unsigned char** output, unsigned int tile_height ){

  if( tile.height == 0 ) throw string( "WebPCompressor :: Invalid zero-height tile" );

  // Initialize our chunk size only once at the start of the sequence
  if( current_chunk == 0 ){
    chunk_size = (unsigned int)( ( (uint64_t) tile.dataLength * tile_height + (tile_height / 2) ) / tile.height );
  }

  // Clamp to the bytes remaining without subtracting from a zero length.
  if( current_chunk >= tile.dataLength ) chunk_size = 0;
  else if( chunk_size > tile.dataLength - current_chunk ) chunk_size = tile.dataLength - current_chunk;

  unsigned char* data = (unsigned char*) tile.data;
  *output = chunk_size ? data + current_chunk : NULL;
  current_chunk += chunk_size;

  return chunk_size;
}



unsigned int WebPCompressor::Finish( unsigned char** output ){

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



/// Compress a single tile of data
unsigned int WebPCompressor::Compress( RawTile& rawtile ){

  if( rawtile.bpc != 8 ) throw string( "WebPCompressor: WebP can only handle 8 bit images" );

  // WebP cannot handle greyscale, so duplicate our data to 3 bands
  if( rawtile.channels == 1 ) rawtile.triplicate();

  // Import data from our RawTile structure
  const uint8_t* rgb = (uint8_t*) rawtile.data;

  // Declare all WebP resources outside try block so that they can be released on catch
  WebPPicture pic;
  WebPMemoryWriter writer;
  WebPData output;
  WebPPictureInit( &pic );
  WebPMemoryWriterInit( &writer );
  WebPDataInit( &output );

  try {

    // Lossless WebP must use the ARGB path to preserve RGB exactly
    pic.use_argb = ( config.lossless != 0 );
    pic.width = rawtile.width;
    pic.height = rawtile.height;
    //  WebPPictureAlloc( &pic );     // WebPPictureImport calls this itself

    pic.writer = WebPMemoryWrite;
    pic.custom_ptr = &writer;


    if( rawtile.channels == 4 ){
      if( WebPPictureImportRGBA( &pic, rgb, rawtile.width * rawtile.channels ) == 0 ){
        throw string( "WebPCompressor :: WebPPictureImportRGBA() error" );
      }
    }
    else{
      if( WebPPictureImportRGB( &pic, rgb, rawtile.width * rawtile.channels ) == 0 ){
        throw string( "WebPCompressor :: WebPPictureImportRGB() error" );
      }
    }


    // Encode our image buffer
    if( !WebPEncode( &config, &pic ) ){
      throw string( "WebPCompressor :: WebPEncode() error" );
    }

    const uint8_t* buffer;
    size_t size = 0;

    // Use the WebP muxer only if we need to
    if( icc.size() > 0 || xmp.size() > 0 || exif.size() > 0 ){

      // Add ICC profile and XMP metadata to our output bitstream
      writeICCProfile();
      writeXMPMetadata();
      writeExifMetadata();

      // Add our image data chunk. Copy it: the mux persists across requests,
      // whereas writer.mem is released below.
      WebPData chunk;
      chunk.bytes = writer.mem;
      chunk.size = writer.size;
      if( WebPMuxSetImage( mux, &chunk, 1 ) != WEBP_MUX_OK ){
        throw string( "WebPCompressor :: WebPMuxSetImage() error" );
      }

      // Assemble our chunks
      if( WebPMuxAssemble( mux, &output ) != WEBP_MUX_OK ){
        throw string( "WebPCompressor :: WebPMuxAssemble() error" );
      }

      buffer = output.bytes;
      size = output.size;
    }
    else{
      buffer = writer.mem;
      size = writer.size;
    }


    // Allocate the appropriate amount of memory if the encoded WebP is larger than the raw image buffer
    if( size > rawtile.capacity ){
      unsigned char* replacement = new unsigned char[size];
      if( rawtile.memoryManaged ) delete[] (unsigned char*) rawtile.data;
      rawtile.data = replacement;
      rawtile.capacity = size;
      rawtile.memoryManaged = true;   // We now own this newly allocated buffer
    }


    // Copy our data back into our rawtile buffer
    memcpy( rawtile.data, buffer, size );
    rawtile.dataLength = size;
  }
  catch( ... ){
    // Free allocated structures
    WebPPictureFree( &pic );
    WebPMemoryWriterClear( &writer );
    WebPDataClear( &output );
    throw;
  }


  // Free allocated structures
  WebPPictureFree( &pic );
  WebPMemoryWriterClear( &writer );
  WebPDataClear( &output );


  // Return our compressed tile
  rawtile.quality = this->Q;
  rawtile.compressionType = ImageEncoding::WEBP;
  return rawtile.dataLength;
}



/// Write ICC profile
void WebPCompressor::writeICCProfile()
{
  // Skip if profile embedding disabled or no profile exists
  if( !embedICC || icc.empty() ) return;

  WebPData chunk;
  chunk.bytes = (const uint8_t*) icc.c_str();
  chunk.size = icc.size();

  if( WebPMuxSetChunk( mux, "ICCP", &chunk, 0 ) != WEBP_MUX_OK ){
    throw string( "WebPCompressor :: Error setting ICC profile chunk" );
  }                                               ;
}



/// Write XMP metadata
void WebPCompressor::writeXMPMetadata()
{
  // Skip if XMP embedding disabled or no XMP chunk exists
  if( !embedXMP || xmp.empty() ) return;

  WebPData chunk;
  chunk.bytes = (const uint8_t*) xmp.c_str();
  chunk.size = xmp.size();

  if( WebPMuxSetChunk( mux, "XMP ", &chunk, 0 ) != WEBP_MUX_OK ){
    throw string( "WebPCompressor :: Error setting XMP chunk" );
  }
}



/// Write EXIF metadata
void WebPCompressor::writeExifMetadata()
{
  // Skip if EXIF embedding disabled or no EXIF chunk exists
  if( !embedEXIF || exif.empty() ) return;

  WebPData chunk;
  chunk.bytes = (const uint8_t*) exif.c_str();
  chunk.size = exif.size();

  if( WebPMuxSetChunk( mux, "EXIF", &chunk, 0 ) != WEBP_MUX_OK ){
    throw string( "WebPCompressor :: Error setting EXIF chunk" );
  }
}



void WebPCompressor::injectMetadata( RawTile& rawtile )
{
  if( (!embedICC && !embedXMP && !embedEXIF) || (icc.empty() && xmp.empty() && exif.empty()) ) return;

  // The RIFF header and the fourcc we inspect below occupy bytes 0..15
  if( rawtile.dataLength < 16 ) return;

  WebPData input;
  input.bytes = (const uint8_t*) rawtile.data;
  input.size = rawtile.dataLength;

  // Only add ICC or metadata if we have a raw WebP stream:
  // Bytes 8-16 should be exactly "WEBPVP8 " (lossy) or "WEBPVP8L" (lossless)
  static const unsigned char lossy_header[8] = {0x57,0x45,0x42,0x50,0x56,0x50,0x38,0x20};
  static const unsigned char lossless_header[8] = {0x57,0x45,0x42,0x50,0x56,0x50,0x38,0x4c};

  if( (memcmp( &input.bytes[8], lossy_header, 8 ) == 0) ||
      (memcmp( &input.bytes[8], lossless_header, 8 ) == 0) ){

    WebPData output;
    WebPDataInit( &output );

    try {

      // Add ICC profile, XMP and EXIF metadata to our output bitstream
      writeICCProfile();
      writeXMPMetadata();
      writeExifMetadata();

      // Add our raw image bitstream data. Copy it: the mux persists across
      // requests and rawtile.data is replaced below.
      if( WebPMuxSetImage( mux, &input, 1 ) != WEBP_MUX_OK ){
        throw string( "WebPCompressor :: WebPMuxSetImage() error" );
      }

      // Assemble our chunks
      if( WebPMuxAssemble( mux, &output ) != WEBP_MUX_OK ){
        throw string( "WebPCompressor :: WebPMuxAssemble() error" );
      }

      // Allocate the appropriate amount of memory for the final muxed data
      unsigned char* data = new unsigned char[output.size];
      memcpy( data, output.bytes, output.size );

      // Replace the old buffer, then transfer ownership of the new one
      if( rawtile.memoryManaged ) delete[] (unsigned char*) rawtile.data;
      rawtile.data = data;
      rawtile.capacity = output.size;
      rawtile.dataLength = output.size;
      rawtile.memoryManaged = true;
    }
    catch( ... ){
      WebPDataClear( &output );
      throw;
    }

    // Release WebPData memory
    WebPDataClear( &output );
  }
}
