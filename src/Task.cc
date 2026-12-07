/*
    IIP Command Handler Member Functions

    Copyright (C) 2006-2026 Ruven Pillay.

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


#include "Task.h"
#include "Tokenizer.h"
#include "URL.h"
#include <cstdlib>
#include <cerrno>
#include <cmath>
#include <limits>
#include <algorithm>


using namespace std;


// Parse string to validated float
bool Task::parseFloat( const string& s, float& value ){

  const char* p = s.c_str();
  char* end = NULL;
  float v = strtof( p, &end );
  if( end == p ) return false;
  while( *end == ' ' || *end == '\t' ) ++end;
  if( *end != '\0' || !std::isfinite(v) ) return false;
  value = v;
  return true;
}


// Parse string to validated int
bool Task::parseInt( const string& s, int& value ){

  const char* p = s.c_str();
  char* end = NULL;
  errno = 0;
  long v = strtol( p, &end, 10 );
  if( end == p ) return false;
  while( *end == ' ' || *end == '\t' ) ++end;
  if( *end != '\0' || errno == ERANGE ) return false;
  if( v < numeric_limits<int>::min() || v > numeric_limits<int>::max() ) return false;
  value = (int) v;
  return true;
}



Task* Task::factory( const string& t ){

  // Convert the command string to lower case to handle incorrect
  // viewer implementations

  string type = t;
  transform( type.begin(), type.end(), type.begin(), ::tolower );

  if( type == "obj" ) return new OBJ;
  else if( type == "fif" ) return new FIF;
  else if( type == "qlt" ) return new QLT;
  else if( type == "bpc" ) return new BPC;
  else if( type == "sds" ) return new SDS;
  else if( type == "minmax" ) return new MINMAX;
  else if( type == "cnt" ) return new CNT;
  else if( type == "gam" ) return new GAM;
  else if( type == "wid" ) return new WID;
  else if( type == "hei" ) return new HEI;
  else if( type == "rgn" ) return new RGN;
  else if( type == "rot" ) return new ROT;
  else if( type == "til" ) return new TIL;
#ifdef HAVE_PNG
  else if( type == "ptl" ) return new PTL;
#endif
#ifdef HAVE_WEBP
  else if( type == "wtl" ) return new WTL;
#endif
#ifdef HAVE_AVIF
  else if( type == "atl" ) return new ATL;
#endif
#ifdef HAVE_JXL
  else if( type == "jxtl" ) return new JXTL;
#endif
  else if( type == "jtl" ) return new JTL;
  else if( type == "ttl" ) return new TTL;
  else if( type == "jtls" ) return new JTLS;
  else if( type == "icc" ) return new ICC;
  else if( type == "cvt" ) return new CVT;
  else if( type == "shd" ) return new SHD;
  else if( type == "cmp" ) return new CMP;
  else if( type == "inv" ) return new INV;
  else if( type == "zoomify" ) return new Zoomify;
  else if( type == "spectra" ) return new SPECTRA;
  else if( type == "pfl" ) return new PFL;
  else if( type == "lyr" ) return new LYR;
  else if( type == "deepzoom" ) return new DeepZoom;
  else if( type == "ctw" ) return new CTW;
  else if( type == "col" ) return new COL;
  else if( type == "cnv" ) return new CNV;
  else if( type == "tfm" ) return new TFM;
  else if( type == "iiif" ) return new IIIF;
  else return NULL;

}


void Task::checkImage(){
  if( !*(session->image) ){
    session->response->setError( "1 3", argument );
    throw string( "image not set" );
  }
}



void QLT::run( Session* session, const string& argument ){

  if( argument.empty() ) return;

  string arg = argument;
  transform( arg.begin(), arg.end(), arg.begin(), ::tolower );

  // Check whether we have a compression:quality combination
  std::string::size_type delimitter = arg.find( ":" );
  if( delimitter != string::npos ){
    string comp = arg.substr( 0, delimitter );
    int                          compression = 0;
    if     ( comp == "lzw" )     compression = 1;
    else if( comp == "deflate" ) compression = 2;
    else if( comp == "jpeg" )    compression = 3;
    else if( comp == "webp" )    compression = 4;
    else if( comp == "zstd" )    compression = 5;

    session->tiff->setCompression( compression );
    if( session->loglevel >= 2 ){
      *(session->logfile) << "QLT :: Requested compression is " << TIFFCompressor::getCompressionName(compression) << endl;
    }

    // Strip the compression prefix from our argument
    arg = arg.substr( delimitter+1, -1 );
  }

  // Get the quality factor
  int factor;
  if( !parseInt( arg, factor ) ){
    if( session->loglevel >= 1 ) *(session->logfile) << "QLT :: Invalid quality: " << argument << endl;
    return;
  }

  session->tiff->setQuality( factor );
  session->jpeg->setQuality( factor );

#ifdef HAVE_PNG
  session->png->setQuality( factor );
#endif
#ifdef HAVE_WEBP
  session->webp->setQuality( factor );
#endif
#ifdef HAVE_AVIF
  session->avif->setQuality( factor );
#endif
#ifdef HAVE_JXL
  session->jxl->setQuality( factor );
#endif

  if( session->loglevel >= 2 ) *(session->logfile) << "QLT :: Requested quality is " << factor << endl;

}


void BPC::run( Session* session, const string& argument ){

  if( argument.empty() ) return;

  // Only 8, 16 and 32 bit output are supported, with floating point at 16 and 32 bit
  // Normalize to upper case so that 16f and 16F are accepted interchangeably
  string upper = argument;
  transform( upper.begin(), upper.end(), upper.begin(), ::toupper );

  unsigned int bpc = 0;
  SampleType sample_type = SampleType::FIXEDPOINT;

  if( upper == "8" ) bpc = 8;
  else if( upper == "16" ) bpc = 16;
  else if( upper == "32" ) bpc = 32;
  else if( upper == "16F" ){
    bpc = 16;
    sample_type = SampleType::FLOATINGPOINT;
  }
  else if( upper == "32F" ){
    bpc = 32;
    sample_type = SampleType::FLOATINGPOINT;
  }
  else{
    if( session->loglevel >= 1 ){
      *(session->logfile) << "BPC :: Unsupported output bit depth: " << argument
			  << ". Must be 8, 16, 32, 16F or 32F" << endl;
    }
    return;
  }

  // View::bpc holds the requested output depth (e.g. 16 for 16 bit float);
  // floating point output is still buffered as 32 bit floats upstream.
  session->view->bpc = bpc;
  session->view->sample_type = sample_type;

  if( session->loglevel >= 2 ){
    *(session->logfile) << "BPC :: Output bits per channel set to " << bpc
			<< ( sample_type == SampleType::FLOATINGPOINT ? " (floating point)" : "" )
			<< endl;
  }

}


void SDS::run( Session* session, const string& argument ){

  if( session->loglevel >= 3 ) *(session->logfile) << "SDS handler reached" << endl;

  // Parse one or two comma separated values (yangle defaults to 0)
  Tokenizer izer( argument, "," );
  int values[2] = { 0, 0 };
  for( int n=0; n<2; n++ ){
    if( !izer.hasMoreTokens() ){
      if( n == 0 ){
        if( session->loglevel >= 1 ) *(session->logfile) << "SDS :: Too few values:" << argument << endl;
        return;
      }
      break;
    }
    string token = izer.nextToken();
    if( !parseInt( token, values[n] ) || values[n] < 0 ){
      if( session->loglevel >= 1 ) *(session->logfile) << "SDS :: Invalid value: " << token << endl;
      return;
    }
  }
  if( izer.hasMoreTokens() ){
    if( session->loglevel >= 1 )
      *(session->logfile) << "SDS :: Too many values: " << argument << endl;
    return;
  }

  session->view->xangle = values[0];
  session->view->yangle = values[1];

  if( session->loglevel >= 2 ) *(session->logfile) << "SDS :: set to " << session->view->xangle << ", "
						   << session->view->yangle << endl;

}


/// Syntax: MINXMAX=<channel>:<min>,<max> where channel is an int from 0 to number of channels - 1
/// and min, max are integers or floats
void MINMAX::run( Session* session, const string& argument ){

  int channel = 0;
  float min, max;
  bool all = false;

  if( session->loglevel >= 3 ) *(session->logfile) << "MINMAX handler reached" << endl;

  // Parse the argument and extract our channel index first
  int delimitter = argument.find( ":" );
  if( delimitter == string::npos ){
    if( session->loglevel >= 1 ) *(session->logfile) << "MINMAX :: Invalid argument format (missing ':'): " << argument << endl;
    return;
  }
  string tmp = argument.substr( 0, delimitter );

  if( tmp == "-" ) all = true;
  else if( !parseInt( tmp, channel ) ){
    if( session->loglevel >= 1 ) *(session->logfile) << "MINMAX :: Invalid channel: " << tmp << endl;
    return;
  }

  this->session = session;
  this->checkImage();
  unsigned int nc = (*session->image)->getNumChannels();

  // Sanity check for channel index
  if( channel < 0 || channel >= (int)nc ){
    if( session->loglevel >= 1 ) *(session->logfile) << "MINMAX :: Error: channel number out of bounds: "
						     << tmp.c_str() << endl;
    return;
  }

  // Parse our min and max - ignore the request if either is malformed
  string arg2 = argument.substr( delimitter + 1, string::npos );
  delimitter = arg2.find( "," );
  string arg3 = arg2.substr( delimitter + 1, string::npos );
  if( !parseFloat( arg2.substr( 0, delimitter ), min ) || !parseFloat( arg3, max ) ){
    if( session->loglevel >= 1 ) *(session->logfile) << "MINMAX :: Invalid min/max values: " << argument << endl;
    return;
  }

  // Indicate that we have a user-defined min/max
  session->view->minmax = true;

  if( all ){
    for( unsigned int n=0; n < nc; n++ ){
      (*(session->image))->min[n] = min;
      (*(session->image))->max[n] = max;
    }
  }
  else{
    (*(session->image))->min[channel] = min;
    (*(session->image))->max[channel] = max;
  }

  if( session->loglevel >= 2 ){
    *(session->logfile) << "MINMAX :: min and max input range set to " << min << "-" << max << " for ";
    if( all ) *(session->logfile) << "all channels" << endl;
    else *(session->logfile) << "channel " << channel << endl;
  }
}


// Handle various types of contrast: numerical contrast adjustment, histogram equalization ('EQ' or 'EQUALIZATION') and
// linear contrast stretching ('ST' or 'STRETCH'). Stretching optionally allows percentile clipping via suffix ':<percentile>'.
// For example STRETCH:99 to retain 99% of image range and clip 1%
void CNT::run( Session* session, const string& argument ){

  if( session->loglevel >= 2 ) *(session->logfile) << "CNT handler reached" << endl;

  // Request for histogram equalization
  string arg = argument;
  transform( arg.begin(), arg.end(), arg.begin(), ::tolower );

  if( arg == "eq" || arg == "equalization" ){
    session->view->equalization = true;
    if( session->loglevel >= 3 ) *(session->logfile) << "CNT :: histogram equalization requested" << endl;
  }

  // Linear stretch
  else if( arg.find("st") == 0 || arg.find("stretch") == 0 ){

    // Use reserved value of -1 for contrast stretch
    session->view->contrast = -1;

    if( session->loglevel >= 3 ) *(session->logfile) << "CNT :: contrast stretch requested";

    // Allow percentile clippping via ":<percent>" suffix. For example stretch:99
    size_t pos = arg.find(':');

    // If colon found, try to parse percentile
    if( pos != std::string::npos ){
      string percentile_str = arg.substr( pos + 1 );
      float percentile;

      // Validate a finite value and range (0-100)
      if( !parseFloat( percentile_str, percentile ) || percentile < 0 || percentile > 100 ){
	if( session->loglevel >= 1 ) *(session->logfile) << " but invalid percentile: " << percentile_str;
      }
      else {
	session->view->clip = percentile;
	if( session->loglevel >= 3 ) *(session->logfile) << " with clipping percentile " << percentile;
      }
    }

    if( session->loglevel >= 3 ) *(session->logfile) << endl;
  }

  // Contrast adjustment by pixel multiplication
  else{
    float contrast;
    if( !parseFloat( argument, contrast ) ){
      if( session->loglevel >= 1 ) *(session->logfile) << "CNT :: Invalid contrast: " << argument << endl;
      return;
    }
    session->view->contrast = contrast;
    if( session->loglevel >= 3 ) *(session->logfile) << "CNT :: requested contrast adjustment is " << contrast << endl;
  }
}


void GAM::run( Session* session, const string& argument ){

  string arg = argument;
  transform( arg.begin(), arg.end(), arg.begin(), ::tolower );

  if( session->loglevel >= 2 ) *(session->logfile) << "GAM handler reached" << endl;

  // Log transform
  if( arg == "log" || arg == "logarithm" ){
    // Use reserved value of -1 for logarithm
    session->view->gamma = -1;
    if( session->loglevel >= 3 ) *(session->logfile) << "GAM :: log transform requested" << endl;
  }
  // Exponential transform
  else{
    float gamma;
    if( !parseFloat( argument, gamma ) ){
      if( session->loglevel >= 1 ) *(session->logfile) << "GAM :: Invalid gamma: " << argument << endl;
      return;
    }
    session->view->gamma = gamma;
    if( session->loglevel >= 3 ) *(session->logfile) << "GAM :: requested gamma adjustment is " << gamma << endl;
  }
}


void CVT::run( Session* session, const string& src ){

  // Put the argument into lower case
  string argument = src;
  transform( argument.begin(), argument.end(), argument.begin(), ::tolower );

  if( argument == "jpeg" || argument == "jpg" ){
    session->view->output_format = ImageEncoding::JPEG;
    if( session->loglevel >= 3 ) *(session->logfile) << "CVT :: JPEG output" << endl;
  }
  else if( argument == "tiff" ){
    session->view->output_format = ImageEncoding::TIFF;
    if( session->loglevel >= 3 ) *(session->logfile) << "CVT :: TIFF output" << endl;
  }
#ifdef HAVE_PNG
  else if( argument == "png" ){
    session->view->output_format = ImageEncoding::PNG;
    if( session->loglevel >= 3 ) *(session->logfile) << "CVT :: PNG output" << endl;
  }
#endif
#ifdef HAVE_WEBP
  else if( argument == "webp" ){
    session->view->output_format = ImageEncoding::WEBP;
    if( session->loglevel >= 3 ) *(session->logfile) << "CVT :: WebP output" << endl;
  }
#endif
#ifdef HAVE_AVIF
  else if( argument == "avif" ){
    session->view->output_format = ImageEncoding::AVIF;
    if( session->loglevel >= 3 ) *(session->logfile) << "CVT :: AVIF output" << endl;
  }
#endif
#ifdef HAVE_JXL
  else if( argument == "jxl" ){
    session->view->output_format = ImageEncoding::JXL;
    if( session->loglevel >= 3 ) *(session->logfile) << "CVT :: JPEG-XL output" << endl;
  }
#endif
  else{
    session->view->output_format = ImageEncoding::JPEG;
    if( session->loglevel >= 1 ) *(session->logfile) << "CVT :: Unsupported request: '" << argument << "'. Sending JPEG" << endl;
  }

  this->send( session );
}


void WID::run( Session* session, const string& argument ){

  int requested_width;
  if( !parseInt( argument, requested_width ) || requested_width < 0 ){
    if( session->loglevel >= 1 ) *(session->logfile) << "WID :: Invalid width: " << argument << endl;
    return;
  }

  if( session->loglevel >= 2 ) *(session->logfile) << "WID handler reached" << endl;
  if( session->loglevel >= 3 ) *(session->logfile) << "WID :: requested width is " << requested_width << endl;

  session->view->setRequestWidth( requested_width );

}


void HEI::run( Session* session, const string& argument ){

  int requested_height;
  if( !parseInt( argument, requested_height ) || requested_height < 0 ){
    if( session->loglevel >= 1 ) *(session->logfile) << "HEI :: Invalid height: " << argument << endl;
    return;
  }

  if( session->loglevel >= 2 ) *(session->logfile) << "HEI handler reached" << endl;
  if( session->loglevel >= 3 ) *(session->logfile) << "HEI :: requested height is " << requested_height << endl;

  session->view->setRequestHeight( requested_height );

}


void RGN::run( Session* session, const string& argument ){

  Tokenizer izer( argument, "," );
  int i = 0;

  if( session->loglevel >= 2 ) *(session->logfile) << "RGN handler reached" << endl;

  float region[4];
  while( izer.hasMoreTokens() && i<4 ){
    string token = izer.nextToken();
    float value;
    if( !parseFloat( token, value ) ){
      if( session->loglevel >= 1 ) *(session->logfile) << "RGN :: Invalid region value: " << token << endl;
      return;
    }
    region[i++] = value;
  }

  // Only load this information if our argument was correctly parsed to
  // give 4 values and that we have a width and height greater than zero
  if( i < 4 || izer.hasMoreTokens() || region[2] <= 0 || region[3] <= 0 ){
    if( session->loglevel >= 1 ) *(session->logfile) << "RGN :: Invalid region: " << argument << endl;
    return;
  }

  session->view->setViewLeft( region[0] );
  session->view->setViewTop( region[1] );
  session->view->setViewWidth( region[2] );
  session->view->setViewHeight( region[3] );

  if( session->loglevel >= 3 ){
    *(session->logfile) << "RGN :: requested region is x:" << region[0] << ", y:"
			<< region[1] << ", w:" << region[2] << ", h:" << region[3] << endl;
  }

}


void ROT::run( Session* session, const string& argument ){

  string rotationString = argument;
  if( rotationString.substr(0,1) == "!" ){
    session->view->flip = 1;
    rotationString.erase(0,1);
  }

  float rotation;
  if( !parseFloat( rotationString, rotation ) ){
    if( session->loglevel >= 1 ) *(session->logfile) << "ROT :: Invalid rotation: " << rotationString << endl;
    return;
  }
  rotation = fmodf( rotation, 360.0f );
  if( rotation < 0.0f ) rotation += 360.0f;

  if( session->loglevel >= 2 ) *(session->logfile) << "ROT handler reached" << endl;
  if( session->loglevel >= 3 ) *(session->logfile) << "ROT :: requested rotation is " << rotation << " degrees" << endl;

  // Set rotation - watch for a '!180' request, which is simply a vertical flip
  if( session->view->flip == 1 && rotation == 180 ) session->view->flip = 2;
  else session->view->setRotation( rotation );
}


void JTLS::run( Session* session, const string& argument ){

  /* The argument is comma separated into 4:
     1) xangle
     2) resolution
     3) tile number
     4) yangle
     This is a legacy command. Clients should use SDS to specity the x,y angle and JTL
     for the resolution and tile number.
  */

  Tokenizer izer( argument, "," );

  if( session->loglevel >= 2 ) *(session->logfile) << "JTLS handler reached" << endl;

  int values[4];
  for( int n=0; n<4; n++ ){
    if( !izer.hasMoreTokens() ){
      if( session->loglevel >= 1 )
        *(session->logfile) << "JTLS :: too few values, ignoring" << endl;
      return;
    }
    string token = izer.nextToken();
    if( !parseInt( token, values[n] ) || ((n == 1 || n == 2) && values[n] < 0) ){
      if( session->loglevel >= 1 ) *(session->logfile) << "JTLS :: Invalid value: " << token << endl;
      return;
    }
  }
  if( izer.hasMoreTokens() ){
    if( session->loglevel >= 1 )
      *(session->logfile) << "JTLS :: Too many values: " << argument << endl;
    return;
  }

  session->view->xangle = values[0];
  session->view->yangle = values[3];

  // Simply pass this on to our JTL send command
  JTL jtl;
  jtl.send( session, values[1], values[2] );

}


void JTL::run( Session* session, const string& argument ){

  /* The argument should consist of 2 comma separated values:
     1) resolution
     2) tile number
  */

  // Parse the argument list
  Tokenizer izer( argument, "," );
  int values[2];
  for( int n=0; n<2; n++ ){
    if( !izer.hasMoreTokens() ){
      if( session->loglevel >= 1 ) *(session->logfile) << "JTL :: Too few values: " << argument << endl;
      return;
    }
    string token = izer.nextToken();
    if( !parseInt( token, values[n] ) || values[n] < 0 ){
      if( session->loglevel >= 1 ) *(session->logfile) << "JTL :: Invalid value: " << token << endl;
      return;
    }
  }
  if( izer.hasMoreTokens() ){
    if( session->loglevel >= 1 ) *(session->logfile) << "JTL :: Too many values: " << argument << endl;
    return;
  }

  // Send out the requested tile
  this->send( session, values[0], values[1] );
}


void SHD::run( Session* session, const string& argument ){

  /* The argument is comma separated into the 3D angles of incidence of the
     light source in degrees for the angle in the horizontal plane from 12 o'clock
     and downwards in the vertical plane, where 0 represents a source pointing
     horizontally
  */

  Tokenizer izer( argument, "," );

  if( session->loglevel >= 2 ) *(session->logfile) << "SHD handler reached" << endl;

  int values[2];
  for( int n=0; n<2; n++ ){
    if( !izer.hasMoreTokens() ){
      if( session->loglevel >= 1 )
        *(session->logfile) << "SHD :: too few values, ignoring" << endl;
      return;
    }
    string token = izer.nextToken();
    if( !parseInt( token, values[n] ) ){
      if( session->loglevel >= 1 ) *(session->logfile) << "SHD :: invalid value: " << token << endl;
      return;
    }
  }
  if( izer.hasMoreTokens() ){
    if( session->loglevel >= 1 ) *(session->logfile) << "SHD :: Too many values: " << argument << endl;
    return;
  }

  session->view->shaded = true;
  session->view->shade[0] = values[0];
  session->view->shade[1] = values[1];

  if( session->loglevel >= 3 ) *(session->logfile) << "SHD :: requested shade incidence angle is "
						   << values[0] << "," << values[1]  << endl;
}


void CMP::run( Session* session, const string& argument ){

  /* The argument is the colormap type: available colormaps are
     HOT, COLD, JET, BLUE, GREEN, RED
   */

  // Convert to lower case in order to do our string comparison
  string ctype = argument;
  transform( ctype.begin(), ctype.end(), ctype.begin(), ::tolower );

  if( session->loglevel >= 2 ) *(session->logfile) << "CMP handler reached" << endl;
  if( session->loglevel >= 3 ) *(session->logfile) << "CMP :: requested colormap is " << ctype << endl;
  session->view->cmapped = true;

  if (ctype=="hot") session->view->cmap = HOT;
  else if (ctype=="cold") session->view->cmap = COLD;
  else if (ctype=="jet") session->view->cmap = JET;
  else if (ctype=="blue") session->view->cmap = BLUE;
  else if (ctype=="green") session->view->cmap = GREEN;
  else if (ctype=="red") session->view->cmap = RED;
  else session->view->cmapped = false;
}


void INV::run( Session* session, const string& argument ){
  // Does not take an argument
  if( session->loglevel >= 2 ) *(session->logfile) << "INV handler reached" << endl;
  session->view->inverted = true;
}


void LYR::run( Session* session, const string& argument ){

  if( argument.length() ){

    if( session->loglevel >= 2 ) *(session->logfile) << "LYR handler reached" << endl;

    int layer;
    if( !parseInt( argument, layer ) || layer < 1 || layer > 256 ){
      if( session->loglevel >= 1 ) *(session->logfile) << "LYR :: Invalid layer: " << argument << endl;
      return;
    }
    if( session->loglevel >= 3 ) *(session->logfile) << "LYR :: requested layer is " << layer << endl;

    session->view->setLayers( layer );
  }

}


void CTW::run( Session* session, const string& src ){

  /* Matrices should be formatted as CTW=[a,b,c;d,e,f;g,h,i] where commas separate the column
     values within a single row and semi-colons separate each row.
     Thus, the above example represents the 3x3 square matrix:
     [ a b c
       d e f
       g h i ]
     Each row represents an output channel and each column the coefficients to be used for
     each input band. There should, therefore, be as many columns (coefficients) as input
     channels and as many rows as required output channels
  */

  // First URL decode our string
  URL url( src );
  string argument = url.decode();

  if( argument.length() ){
    if( session->loglevel >= 2 ) *(session->logfile) << "CTW handler reached" << endl;
  }

  size_t pos1 = argument.find("[");
  size_t pos2 = argument.find("]");

  if( pos1 == string::npos || pos2 == string::npos || pos2 <= pos1 ){
    if( session->loglevel >= 1 ) *(session->logfile) << "CTW :: Invalid or missing matrix brackets: " << argument << endl;
    return;
  }

  // Extract the contents of the array
  string line = argument.substr( pos1+1, pos2-pos1-1 );

  // Tokenize on rows
  Tokenizer col_izer( line, ";" );

  // Limit the total number of matrix elements (up to a 256 element twist matrix)
  const size_t MAX_CTW_ELEMENTS = 256;
  size_t total = 0;
  Tokenizer row_izer;
  vector< vector<float> > matrix;
  bool valid = true;

  while( valid && col_izer.hasMoreTokens() && total < MAX_CTW_ELEMENTS ){

    // Fill each row item
    row_izer = Tokenizer( col_izer.nextToken(), "," );
    vector<float> row;

    while( row_izer.hasMoreTokens() && total < MAX_CTW_ELEMENTS ){
      string token = row_izer.nextToken();
      float value;
      if( !parseFloat( token, value ) ){
        valid = false;
        break;
      }
      row.push_back( value );
      ++total;
    }
    if( valid ) matrix.push_back( std::move(row) );
  }

  // If either tokenizer still has tokens, the cap stopped us early
  if( !valid || col_izer.hasMoreTokens() || row_izer.hasMoreTokens() ){
    if( session->loglevel >= 1 ) *(session->logfile) << "CTW :: Invalid or oversized matrix: " << argument << endl;
    session->view->ctw.clear();
    return;
  }

  // Reject an empty matrix before logging or applying it
  if( matrix.empty() || matrix[0].empty() ){
    if( session->loglevel >= 1 ) *(session->logfile) << "CTW :: Empty matrix: " << argument << endl;
    session->view->ctw.clear();
    return;
  }

  session->view->ctw = std::move(matrix);

  if( session->loglevel >= 3 ){
    *(session->logfile) << "CTW :: " << session->view->ctw[0].size() << "x" << session->view->ctw.size() << " matrix: " << endl;
    for( unsigned int i=0; i<session->view->ctw.size(); i++ ){
      *(session->logfile) <<  "CTW ::   ";
      for( unsigned int j=0;j<session->view->ctw[0].size(); j++ ){
	*(session->logfile) << session->view->ctw[i][j] << " ";
      }
      *(session->logfile) << endl;
    }
  }

}


void COL::run( Session* session, const string& argument ){
  /* The argument is the output color conversion. Supported values:
     GREY/GRAY: grayscale, BINARY: binary (bilevel)
  */

  // Convert to lower case in order to do our string comparison
  string ctype = argument;
  transform( ctype.begin(), ctype.end(), ctype.begin(), ::tolower );

  if( session->loglevel >= 2 ) *(session->logfile) << "COL handler reached" << endl;
  if( session->loglevel >= 3 ) *(session->logfile) << "COL :: requested color transform to " << ctype << endl;

  if( ctype == "grey" || ctype == "gray" ) session->view->colorspace = ColorSpace::GREYSCALE;
  else if( ctype == "binary" ) session->view->colorspace = ColorSpace::BINARY;
  
}


void CNV::run( Session* session, const string& src ){

  /* The argument is a predefined convolution kernel name or a comma separated
     list of values which are entries in a convolution filter kernel matrix.
     The matrix must be square and of odd dimension.
  */

  if( session->loglevel >= 3 ) *(session->logfile) << "CNV handler reached" << endl;

  // First URL decode our string
  URL url( src );
  string argument = url.decode();

  // Predefined kernel names may be given with or without brackets
  string ctype = argument;
  transform( ctype.begin(), ctype.end(), ctype.begin(), ::tolower );

  // Strip any surrounding brackets, e.g. "[sobel]", before matching
  if( ctype.size() >= 2 && ctype[0] == '[' && ctype[ctype.size()-1] == ']' ){
    ctype = ctype.substr( 1, ctype.size()-2 );
  }

  if( ctype == "sobel" ){
    session->view->convolution = { -1, 0, +1,
				   -2, 0, +2,
				   -1, 0, +1 };
  }
  else if( ctype == "prewitt" ){
    session->view->convolution = { +1, 0, -1,
				   +1, 0, -1,
				   +1, 0, -1 };
  }
  else if( ctype == "scharr" ){
    session->view->convolution = { -3, 0, +3,
				  -10, 0, 10,
				   -3, 0, +3 };
  }
  else if( ctype == "laplace" ){
    session->view->convolution = { -1, -1, -1,
				   -1, +8, -1,
				   -1, -1, -1 };
  }
  else if( ctype == "gaussian" ){
    session->view->convolution = { 1, 2, 1,
				   2, 4, 2,
				   1, 2, 1 };
  }
  else if( ctype == "sharpen" ){
    session->view->convolution = {  0, -1,  0,
				   -1,  5, -1,
				    0, -1,  0 };
  }
  else if( ctype == "emboss" ){
    session->view->convolution = { -2, -1, 0,
				   -1,  1, 1,
				    0,  1, 2 };
  }
  else{

    // Numeric kernel matrices must be given in brackets
    size_t pos1 = argument.find("[");
    size_t pos2 = argument.find("]");
    if( pos1 == string::npos || pos2 == string::npos || pos2 <= pos1 ){
      if( session->loglevel >= 1 ) *(session->logfile) << "CNV :: Invalid or missing matrix brackets: " << argument << endl;
      return;
    }

    string matrix = argument.substr( pos1+1, pos2-pos1-1 );

    Tokenizer izer( matrix, "," );

    vector<float> kernel;

    // Cap the kernel at 5x5 (25 elements)
    const size_t MAX_CNV_KERNEL = 25;

    bool valid = true;
    while( valid && izer.hasMoreTokens() && kernel.size() < MAX_CNV_KERNEL ){
      string token = izer.nextToken();
      float value;
      if( !parseFloat( token, value ) ){
        valid = false;
        break;
      }
      kernel.push_back( value );
    }

    // If the tokenizer still has tokens, we stopped early -> input exceeded the cap
    if( !valid || izer.hasMoreTokens() ){
      if( session->loglevel >= 1 ){
	*(session->logfile) << "CNV :: Invalid value or matrix larger than 5x5. Supplied matrix: "
			    << argument << " will be ignored" << endl;
      }
      return;
    }

    unsigned int dimension = (unsigned int) sqrtf( kernel.size() );

    if( dimension * dimension != kernel.size() ){
      if( session->loglevel >= 2 ){
	*(session->logfile) << "CNV :: Convolution matrix must be square. Supplied matrix: "
			    << argument << " will be ignored" << endl;
      }
    }
    else if( dimension % 2 == 0 ){
      if( session->loglevel >= 2 ){
	*(session->logfile) << "CNV :: Convolution matrix must have odd dimension. Supplied matrix: "
			    << argument << " will be ignored" << endl;
      }
    }
    else {
      session->view->convolution = std::move(kernel);
    }
  }
}


// Transform request
void TFM::run( Session* session, const string& argument ){

  // Convert to lower case in order to do our string comparison
  string ctype = argument;
  transform( ctype.begin(), ctype.end(), ctype.begin(), ::tolower );

  if( session->loglevel >= 2 ) *(session->logfile) << "TFM handler reached" << endl;
  if( session->loglevel >= 3 ) *(session->logfile) << "TFM :: requested transform " << ctype << endl;

  if( ctype == "pca" ) session->view->pca = true;
  else if( ctype == "dstretch" ) session->view->decorrelation = true;

}
