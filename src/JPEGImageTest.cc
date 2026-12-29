/* Verify the virtual JPEG pyramid against the native 1/8 decoder. */
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include <unistd.h>

#include "JPEGImage.h"
#include "Logger.h"

Logger logfile;

class TestFailure : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

static void require( bool condition, const char* message ){
  if( !condition ) throw TestFailure( message );
}

static void writeJPEG( const std::string& path, unsigned int width, unsigned int height,
                       bool grayscale ){
  const unsigned int channels = grayscale ? 1 : 3;
  std::vector<unsigned char> row( width * channels );
  std::unique_ptr<FILE, decltype(&fclose)> file( fopen(path.c_str(), "wb"), &fclose );
  require( file.get() != nullptr, "Cannot create JPEG fixture" );

  jpeg_compress_struct cinfo = {};
  jpeg_error_mgr jerr = {};
  cinfo.err = jpeg_std_error( &jerr );
  jpeg_create_compress( &cinfo );
  jpeg_stdio_dest( &cinfo, file.get() );
  cinfo.image_width = width;
  cinfo.image_height = height;
  cinfo.input_components = channels;
  cinfo.in_color_space = grayscale ? JCS_GRAYSCALE : JCS_RGB;
  jpeg_set_defaults( &cinfo );
  if( !grayscale ){
    cinfo.comp_info[0].h_samp_factor = 4;
    cinfo.comp_info[0].v_samp_factor = 1;
  }
  jpeg_set_quality( &cinfo, 85, TRUE );
  if( grayscale ) jpeg_simple_progression( &cinfo );
  jpeg_start_compress( &cinfo, TRUE );
  while( cinfo.next_scanline < cinfo.image_height ){
    const unsigned int y = cinfo.next_scanline;
    for( unsigned int x=0; x<width; ++x )
      for( unsigned int k=0; k<channels; ++k )
        row[x*channels+k] = (unsigned char)((x*(k+3) + y*(2*k+5) + (x/17)*(y/23) + 37*k) % 256);
    JSAMPROW line = row.data();
    jpeg_write_scanlines( &cinfo, &line, 1 );
  }
  jpeg_finish_compress( &cinfo );
  jpeg_destroy_compress( &cinfo );
}

struct TestStats {
  unsigned int checks = 0;
  size_t samples = 0;
};

static void checkMetadata( const RawTile& tile, unsigned int res, unsigned int w,
                           unsigned int h, unsigned int channels ){
  require( tile.width == w && tile.height == h && tile.channels == channels &&
           tile.bpc == 8 && tile.resolution == (int)res &&
           tile.compressionType == ImageEncoding::RAW &&
           tile.data != nullptr && tile.dataLength == (size_t)w*h*channels,
           "Unexpected output metadata or byte length" );
}

static void compareSamples( const RawTile& actual, const RawTile& native, unsigned int factor, TestStats& stats ){
  const unsigned char* a = static_cast<const unsigned char*>(actual.data);
  const unsigned char* n = static_cast<const unsigned char*>(native.data);
  for( unsigned int y=0; y<actual.height; ++y ){
    for( unsigned int x=0; x<actual.width; ++x ){
      size_t ai = ((size_t)y*actual.width + x)*actual.channels;
      size_t ni = ((size_t)y*factor*native.width + (size_t)x*factor)*native.channels;
      require( std::equal(a+ai, a+ai+actual.channels, n+ni), "Incorrect virtual JPEG sample" );
      stats.samples += actual.channels;
    }
  }
  ++stats.checks;
}

static void checkRegion( JPEGImage& image, unsigned int res, unsigned int native,
                         unsigned int x, unsigned int y, unsigned int w, unsigned int h,
                         bool tileRequest, unsigned int tileNumber, TestStats& stats ){
  const unsigned int factor = 1u << (image.getNativeResolution(res)-3);
  const unsigned int channels = image.getNumChannels();

  // Decode the corresponding native region independently of manual resampling.
  RawTile reference = image.getRegion( 0, 90, native, -1, x*factor, y*factor, w*factor, h*factor );
  checkMetadata( reference, native, w*factor, h*factor, channels );

  RawTile actual = tileRequest ? image.getTile( 0, 90, res, -1, tileNumber )
                               : image.getRegion( 0, 90, res, -1, x, y, w, h );
  checkMetadata( actual, res, w, h, channels );
  require( actual.filename == reference.filename && actual.timestamp == reference.timestamp &&
           actual.hSequence == reference.hSequence && actual.vSequence == reference.vSequence,
           "Unexpected image identity metadata" );
  compareSamples( actual, reference, factor, stats );

  // Re-read the same output after changing the native decode state.
  RawTile repeat = image.getRegion( 0, 90, res, -1, x, y, w, h );
  checkMetadata( repeat, res, w, h, channels );
  compareSamples( repeat, reference, factor, stats );
}

static void checkImage( const std::string& path, TestStats& stats ){
  JPEGImage image( path );
  image.Initialise();
  image.openImage();
  require( image.getNumResolutions() >= 7, "Expected manual factors 2, 4 and 8" );
  const unsigned int native = image.getNumResolutions() - 4;
  unsigned int factors = 0;

  for( unsigned int res=0; res<native; ++res ){
    const unsigned int factor = 1u << (image.getNativeResolution(res)-3);
    factors |= factor;
    const unsigned int w = image.getImageWidth( res );
    const unsigned int h = image.getImageHeight( res );
    require( w>0 && h>0, "Expected a nonempty image resolution" );

    checkRegion( image, res, native, 0, 0, w, h, false, 0, stats );
    checkRegion( image, res, native, w-1, h-1, 1, 1, false, 0, stats );

    const unsigned int x = std::min(3u, w-1), y = std::min(1u, h-1);
    checkRegion( image, res, native, x, y, std::min(127u,w-x), std::min(13u,h-y), false, 0, stats );
    checkRegion( image, res, native, 0, h-1, w, 1, false, 0, stats );
    checkRegion( image, res, native, w-1, 0, 1, h, false, 0, stats );

    const unsigned int tw = image.getTileWidth(res), th = image.getTileHeight(res);
    const unsigned int nx = (w+tw-1)/tw, ny = (h+th-1)/th;
    const unsigned int tx = (nx-1)*tw, ty = (ny-1)*th;
    checkRegion( image, res, native, tx, ty, w-tx, h-ty, true, nx*ny-1, stats );
    checkRegion( image, res, native, 0, 0, std::min(tw,w), std::min(th,h), true, 0, stats );
  }
  require( (factors & 14u) == 14u, "Missing expected manual scale coverage" );
}

int main(){
  std::string directory = "jpeg-regression-XXXXXX";
  if( !mkdtemp(&directory[0]) ) return 1;
  const std::string path = directory + "/pyramid.jpg";
  int result = 0;
  TestStats stats;
  try {
    writeJPEG( path, 16387, 259, false );
    checkImage( path, stats );
    writeJPEG( path, 259, 16387, true );
    checkImage( path, stats );
    require( stats.checks == 84, "Missing JPEG contract checks" );
    std::cout << "JPEG contract: " << stats.checks << " checks, " << stats.samples << " samples PASS" << std::endl;
  }
  catch( const std::exception& e ){
    std::cerr << e.what() << std::endl;
    result = 1;
  }
  catch( const std::string& e ){
    std::cerr << e << std::endl;
    result = 1;
  }
  std::remove( path.c_str() );
  rmdir( directory.c_str() );
  return result;
}
