/*

    IIIF Request Command Handler Class Member Function

    Copyright (C) 2014-2026 Ruven Pillay

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program; if not, write to the Free Software Foundation,
    Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA.
*/

#include <algorithm>
#include <sstream>
#include <cmath>
#include <limits>
#include <cstdlib>
#include "Task.h"
#include "Tokenizer.h"
#include "Transforms.h"
#include "URL.h"

// Define several IIIF strings
#define IIIF_SYNTAX "IIIF syntax is {identifier}/{region}/{size}/{rotation}/{quality}{.format}"

// The canonical IIIF protocol URI
#define IIIF_PROTOCOL "http://iiif.io/api/image"

// The context is the protocol plus API version
#define IIIF_CONTEXT IIIF_PROTOCOL "/%d/context.json"

// IIIF compliance level
#ifdef HAVE_PNG
#define IIIF_PROFILE "level2"
#else
#define IIIF_PROFILE "level1"
#endif


using namespace std;



// Need to initialize static members
unsigned int IIIF::version;
string IIIF::delimiter = "";
string IIIF::extra_info = "";
bool IIIF::extensions;


// The request is in the form {identifier}/{region}/{size}/{rotation}/{quality}{.format}
//     eg. filename.tif/full/full/0/native.jpg
// or in the form {identifier}/info.json
//    eg. filename.jp2/info.json

void IIIF::run( Session* session, const string& src )
{

  if ( session->loglevel >= 3 ) *(session->logfile) << "IIIF handler reached" << endl;

  // Time this command
  if ( session->loglevel >= 2 ) command_timer.start();

  // Various string variables
  string suffix, filename, params;

  // First filter and decode our URL
  URL url( src );
  string argument = url.decode();

  if ( session->loglevel >= 1 ){
    if ( url.warning().length() > 0 ) *(session->logfile) << "IIIF :: " << url.warning() << endl;
    if ( session->loglevel >= 5 ){
      *(session->logfile) << "IIIF :: URL decoded to " << argument << endl;
    }
  }

  // Check if there is slash in argument and if it is not last / first character, extract identifier and suffix
  size_t lastSlashPos = argument.find_last_of("/");
  if ( lastSlashPos != string::npos ){

    suffix = argument.substr( lastSlashPos + 1, string::npos );

    // If we have an info command, file name must be everything
    if ( suffix.substr(0, 4) == "info" ){
      filename = argument.substr(0, lastSlashPos);
    }
    else{
      size_t positionTmp = lastSlashPos;
      for ( int i = 0; i < 3; i++ ){
        positionTmp = argument.find_last_of("/", positionTmp - 1);
        if ( positionTmp == string::npos ){
          throw invalid_argument( "IIIF :: Not enough parameters: " + argument );
        }
      }
      filename = argument.substr(0, positionTmp);
      params = argument.substr(positionTmp + 1, string::npos);
    }
  }
  else{
    // No parameters, so redirect to info request
    string id;
    string host = session->headers["BASE_URL"];
    if ( host.length() > 0 ){
      id = host + (session->headers["QUERY_STRING"]).substr(5, string::npos);
    }
    else{
      string request_uri = session->headers["REQUEST_URI"];
      request_uri.erase( request_uri.length() - suffix.length(), string::npos );
      id = "//" + session->headers["HTTP_HOST"] + request_uri;
    }
    string header = string( "Status: 303 See Other\r\n" )
                    + "Location: " + id + "/info.json\r\n"
                    + "Server: iipsrv/" + VERSION + "\r\n"
                    + "X-Powered-By: IIPImage\r\n"
                    + "\r\n";
    session->out->putStr( header.c_str(), (int) header.size() );
    session->response->setImageSent();
    if ( session->loglevel >= 2 ){
      *(session->logfile) << "IIIF :: Sending HTTP 303 See Other : " << id + "/info.json" << endl;
    }
    return;
  }

  // Re-usable string position variable
  size_t pos;

  // Extract any meta-identifier in the file name that may refer to a page within an image stack or multi-page image
  // These consist of a semi-colon and a page or stack index of the form <image>;<index> For example: image.tif;3
  if( IIIF::delimiter.size() && ( (pos=filename.rfind(IIIF::delimiter)) != string::npos ) ){
    int page = 0;
    string pageString = filename.substr(pos+1);
    if( parseInt( pageString, page ) ){
      session->view->xangle = page;
      filename = filename.substr(0,pos);
      if ( session->loglevel >= 3 ){
	*(session->logfile) << "IIIF :: Requested stack or page index: " << page << endl;
      }
    }
    else{
      if( session->loglevel >= 1 ) *(session->logfile) << "IIIF :: Invalid page index: " << pageString << endl;
    }
  }

  // Check whether requested image exists
  FIF fif;
  fif.run( session, filename );

  // Reload our filename
  filename = (*session->image)->getImagePath();

  // Get the information about image, that can be shown in info.json
  unsigned int requested_width;
  unsigned int requested_height;
  unsigned int width = (*session->image)->getImageWidth();
  unsigned int height = (*session->image)->getImageHeight();
  unsigned tw = (*session->image)->getTileWidth();
  unsigned th = (*session->image)->getTileHeight();
  unsigned numResolutions = (*session->image)->getNumResolutions();

  session->view->setImageSize( width, height );
  session->view->setMaxResolutions( numResolutions );

  // Set a default IIIF version
  int iiif_version = IIIF::version;

  // Check whether the client has requested a specific IIIF version within the HTTP Accept header
  //  - first look for the protocol prefix
  pos = session->headers["HTTP_ACCEPT"].find( IIIF_PROTOCOL );
  if( pos != string::npos ){
    // The Accept header should contain a versioned context string of the form http://iiif.io/api/image/3/context.json
    string profile = session->headers["HTTP_ACCEPT"].substr( pos, string(IIIF_PROTOCOL).size()+15 );
    // Make sure the string is correctly terminated
    if( profile.substr( string(IIIF_PROTOCOL).size()+2 ) == "/context.json" ){
      int v;
      if( sscanf( profile.c_str(), IIIF_CONTEXT, &v ) == 1 ){
        // Set cache control to private if user request is not for the default version
        if( v != (int)iiif_version ) session->response->setCacheControl( "private" );
        iiif_version = v;
        if ( session->loglevel >= 2 ) *(session->logfile) << "IIIF :: User request for IIIF version " << iiif_version << endl;
      }
    }
  }

  // PARSE INPUT PARAMETERS

  // info.json
  if ( suffix == "info.json" ){

    // Our string buffer
    stringstream infoStringStream;

    // Generate our @id - use our BASE_URL environment variable if we are
    //  behind a web server rewrite function
    string id;
    string host = session->headers["BASE_URL"];
    if ( host.length() > 0 ){
      string query = (session->headers["QUERY_STRING"]);
      // Strip off the "IIIF=" query prefix
      query = query.substr( 5, query.length() - suffix.length() - 6 );
      id = host + query;
    }
    else{

      string request_uri = session->headers["REQUEST_URI"];
      string scheme = session->headers["HTTPS"].empty() ? "http://" : "https://";

      if (request_uri.empty()){
        throw invalid_argument( "IIIF :: REQUEST_URI was not set in FastCGI request, so the ID parameter cannot be set" );
      }

      // Need to decode in case URL is encoded
      URL uri( request_uri );
      string decoded_uri = uri.decode();

      // Remove the suffix and the preceding "/"
      decoded_uri.erase( decoded_uri.length() - suffix.length() - 1, string::npos );
      id = scheme + session->headers["HTTP_HOST"] + decoded_uri;
    }

    // Decode and escape any URL-encoded characters from our file name for JSON
    URL json(id);
    string escapedFilename = json.escape();
    string iiif_id = session->headers["HTTP_X_IIIF_ID"].empty() ? escapedFilename : session->headers["HTTP_X_IIIF_ID"];

    if ( session->loglevel >= 5 ){
      *(session->logfile) << "IIIF :: ID is set to " << iiif_id << endl;
    }

    // Set the context URL string
    char iiif_context[48];
    snprintf( iiif_context, 48, IIIF_CONTEXT, iiif_version );

    // Get rights field if set either in image metadata or globally
    string rights = (*session->image)->metadata["rights"];
    if( rights.empty() ) rights = session->headers["COPYRIGHT"];


    infoStringStream << "{" << endl
                     << "  \"@context\" : \"" << iiif_context << "\"," << endl
                     << "  \"protocol\" : \"" << IIIF_PROTOCOL << "\"," << endl
                     << "  \"width\" : " << width << "," << endl
                     << "  \"height\" : " << height << "," << endl
                     << "  \"sizes\" : [" << endl
                     << "     { \"width\" : " << (*session->image)->image_widths[numResolutions - 1]
                     << ", \"height\" : " << (*session->image)->image_heights[numResolutions - 1] << " }";


    // Need to keep track of maximum allowable image export sizes
    unsigned int max = session->view->getMaxSize();

    for ( int i = numResolutions - 2; i > 0; i-- ){
      unsigned int w = (*session->image)->image_widths[i];
      unsigned int h = (*session->image)->image_heights[i];
      infoStringStream << "," << endl
		       << "     { \"width\" : " << w << ", \"height\" : " << h << " }";
    }

    infoStringStream << endl << "  ]," << endl
                     << "  \"tiles\" : [" << endl
                     << "     { \"width\" : " << tw << ", \"height\" : " << th
                     << ", \"scaleFactors\" : [ 1"; // Scale 1 is original image

    for( unsigned int i = 1; i < numResolutions; i++ ){
      infoStringStream << ", " << (int) roundf( (float) width / (*session->image)->image_widths[i] );
    }

    infoStringStream << " ] }" << endl
                     << "  ]," << endl;

    // Create extraFormats string
    string extraFormats = "";
#ifdef HAVE_WEBP
    extraFormats += ",\"webp\"";
#endif
#ifdef HAVE_AVIF
    extraFormats += ",\"avif\"";
#endif
#ifdef HAVE_JXL
    extraFormats += ",\"jxl\"";
#endif

    // extraQualities string
    string extraQualities = ( ((*session->image)->getNumChannels()>=3) ? "\"color\"," : "" ) + string("\"gray\",\"bitonal\"");
    if( IIIF::extensions ) extraQualities += ",\"negative\",\"stretch\",\"equalization\",\"log\"";


    // Profile for IIIF version 3 and above
    if( iiif_version >= 3 ){
      infoStringStream << "  \"id\" : \"" << iiif_id << "\"," << endl
		       << "  \"type\": \"ImageService3\"," << endl
		       << "  \"profile\" : \"" << IIIF_PROFILE << "\"," << endl
		       << "  \"maxWidth\" : " << max << "," << endl
		       << "  \"maxHeight\" : " << max << "," << endl
	               // Only add color if have enough channels
		       << "  \"extraQualities\": [" << extraQualities << "]," << endl
		       << "  \"extraFormats\": [\"tif\"" << extraFormats << "]," << endl
		       << "  \"extraFeatures\": [\"regionByPct\",\"sizeByPct\",\"sizeByConfinedWh\",\"sizeUpscaling\",\"rotationBy90s\",\"mirroring\"]";

      if( !rights.empty() ){
	infoStringStream << "," << endl
			 << "  \"rights\": \"" << rights << "\"";
      }

    }
    // Profile for IIIF versions 1 and 2
    else {
      infoStringStream << "  \"@id\" : \"" << iiif_id << "\"," << endl
		       << "  \"profile\" : [" << endl
		       << "     \"" << IIIF_PROTOCOL << "/" << iiif_version << "/" << IIIF_PROFILE << ".json\"," << endl
		       << "     { \"formats\" : [\"jpg\",\"png\",\"tif\"" << extraFormats << "]," << endl
		       << "       \"qualities\" : [\"native\"," << extraQualities << "]," << endl
		       << "       \"supports\" : [\"regionByPct\",\"regionSquare\",\"max\",\"sizeByConfinedWh\",\"sizeByForcedWh\",\"sizeByWh\",\"sizeAboveFull\",\"rotationBy90s\",\"mirroring\"]," << endl
		       << "       \"maxWidth\" : " << max << "," << endl
		       << "       \"maxHeight\" : " << max << "\n     }" << endl
		       << "  ]";

      if( !rights.empty() ){
	infoStringStream << "," << endl
			 << "  \"license\": \"" << rights << "\"";
      }
    }

    // Add any extra info fields
    if( IIIF::extra_info.size() > 0 ){
      infoStringStream << "," << endl
		       << "  " << IIIF::extra_info;
    }

    // Add physical dimensions service if DPI resolution exists
    if( (*session->image)->dpi_x ){
      infoStringStream << "," << endl
		       << "  \"service\": [" << endl
		       << "    {" << endl
		       << "      \"@context\": \"http://iiif.io/api/annex/services/physdim/1/context.json\"," << endl
		       << "      \"profile\": \"http://iiif.io/api/annex/services/physdim\"," << endl
		       << "      \"physicalScale\": " << 1.0/(*session->image)->dpi_x << "," << endl
		       << "      \"physicalUnits\": " << ( ((*session->image)->dpi_units==1) ? "\"in\"" : "\"cm\"" ) << endl
		       << "    }" << endl
		       << "  ]" << endl;
    }

    // Add final closing brackets
    infoStringStream << endl << "}";

    // Now output the HTTP header and info text
    string mime = string("application/ld+json;profile=\"") + iiif_context + "\"";
    stringstream header;
    header << session->response->createHTTPHeader( mime, (*session->image)->getTimestamp() )
	   << infoStringStream.str();

    session->out->putStr( header.str().c_str(), (int) header.tellp() );
    session->response->setImageSent();

    // Because of our ability to serve different versions and because of possible content-negotiation
    // do not cache any info.json files via Memcached
    session->response->setCachability( false );

    return;

  }
  // Parse image request - anything other than info requests are considered image requests
  else{

    // IIIF requests are / separated with no CGI style '&' separators
    Tokenizer izer( params, "/" );

    // Keep track of the number of parameters than have been given
    int numOfTokens = 0;

    // Our region parameters (always between 0 and 1)
    float region[4] = {0.0f, 0.0f, 1.0f, 1.0f};

    // Region Parameter: { "full"; "square"; "x,y,w,h"; "pct:x,y,w,h" }
    if ( izer.hasMoreTokens() ){

      // Get our region string and convert to lower case if necessary
      string regionString = izer.nextToken();
      transform( regionString.begin(), regionString.end(), regionString.begin(), ::tolower );

      // Export request for full image
      if ( regionString == "full" ){
	// Do nothing - region array already initialized
      }
      // Square region export using centered crop - avaialble in IIIF version 3
      else if (regionString == "square" ){
        if ( height > width ){
	  region[3] = (float)width / (float)height;
	  region[1] = (1.0-region[3]) / 2.0;
        }
	else if ( width > height ){
	  region[2] = (float)height / (float)width;
	  region[0] = (1.0-region[2]) / 2.0;
        }
	// No need for default else clause if image is already perfectly square
      }

      // Export request for region from image
      else{

        // Check for pct (%) and strip it from the beginning
        bool isPCT = false;
        if ( regionString.substr(0, 4) == "pct:" ){
          isPCT = true;
          // Strip this from our string
          regionString.erase( 0, 4 );
        }

        // Extract x,y,w,h tokenizing on ","
        Tokenizer regionIzer(regionString, ",");
        int n = 0;

        // Extract our region values
        while ( regionIzer.hasMoreTokens() && n < 4 ){
          string token = regionIzer.nextToken();
          if( !parseFloat( token, region[n] ) ) throw invalid_argument( "IIIF :: Incorrect region format: " + regionString );
          n++;
        }

        // Define our denominators as our session view expects a ratio, not pixel values
        double wd = (double) width;
        double hd = (double) height;

        if( isPCT ){
	  wd = 100.0;
	  hd = 100.0;
        }

	region[0] = region[0] / wd;
	region[1] = region[1] / hd;
	region[2] = region[2] / wd;
	region[3] = region[3] / hd;

	// Sanity check of region sizes
	if( region[0] + region[2] > 1.0 ) region[2] = 1.0 - region[0];
	if( region[1] + region[3] > 1.0 ) region[3] = 1.0 - region[1];

        // Incorrect region request
        if ( region[2] <= 0.0 || region[3] <= 0.0 || regionIzer.hasMoreTokens() || n < 4 ){
          throw invalid_argument( "IIIF :: Incorrect region format: " + regionString );
        }

      } // end of else - end of parsing x,y,w,h

      // Update our view with our region values
      session->view->setViewLeft( region[0] );
      session->view->setViewTop( region[1] );
      session->view->setViewWidth( region[2] );
      session->view->setViewHeight( region[3] );

      numOfTokens++;

      if ( session->loglevel > 4 ){
        *(session->logfile) << "IIIF :: Requested Region (x, y, w. h): " << round( region[0] * width ) << ", " << round( region[1] * height )
			    << ", " << round( region[2] * width ) << ", " << round( region[3] * height ) << " (ratios: "
			    << region[0] << ", " << region[1] << ", " << region[2] << ", " << region[3] << ")" << endl;
      }

    }

    // Size Parameter: { "full/max"; "w,"; ",h"; "pct:n"; "w,h"; "!w,h" }
    // Note that "full" will be deprecated in favour of "max" in version 3.0
    if ( izer.hasMoreTokens() ){

      string sizeString = izer.nextToken();
      transform( sizeString.begin(), sizeString.end(), sizeString.begin(), ::tolower );

      // Flag for confined "!w,h" requests, which must be clamped to the region
      // rather than rejected when the source is smaller than the box
      bool confined = false;

      // Calculate the width and height of our region at full resolution
      // Round rather than truncate as our floating point ratios may be slightly smaller than the exact value
      requested_width = round( region[2] * width );   // view->getViewWidth not trustworthy yet (no resolution set)
      requested_height = round( region[3] * height );

      // Calculate ratio - use region float array directly to avoid rounding errors
      float ratio = (region[2] * width) / (region[3] * height);

      unsigned int max_size = session->view->getMaxSize();

      // ^ request prefix (upscaling) - remove ^ symbol and continue usual parsing
      if( iiif_version >= 3 ){
	if ( sizeString.substr(0, 1) == "^" ) sizeString.erase(0, 1);
	else session->view->allow_upscaling = false;
      }

      // "full" or "max" request
      if ( sizeString == "full" || sizeString == "max" ){
        // No need to do anything
      }

      // "pct:n" request
      else if ( sizeString.substr(0, 4) == "pct:" ){

        string scaleString = sizeString.substr( sizeString.find_first_of(":") + 1, string::npos );
        float scale;
        if( !parseFloat( scaleString, scale ) || scale <= 0.0f ) throw invalid_argument( "IIIF :: Invalid percentage: " + scaleString );

        double w = (double)requested_width * scale / 100.0;
        double h = (double)requested_height * scale / 100.0;
        if( w > (double)numeric_limits<unsigned int>::max() || h > (double)numeric_limits<unsigned int>::max() ){
          throw invalid_argument( "IIIF :: Requested percentage size exceeds maximum limits: " + scaleString );
        }
        requested_width = std::max( 1u, static_cast<unsigned int>( round( w ) ) );
        requested_height = std::max( 1u, static_cast<unsigned int>( round( h ) ) );
      }

      // "w,h", "w,", ",h", "!w,h" requests
      else{

        // !w,h request (do not break aspect ratio) - remove the !, store the info and continue usual parsing
	if( !sizeString.empty() && sizeString[0] == '!' ){
	  confined = true;
	  sizeString.erase(0, 1);
	}
	else session->view->maintain_aspect = false;

        size_t pos = sizeString.find_first_of(",");

        // If no comma, size is invalid
        if ( pos == string::npos ){
          throw invalid_argument( "IIIF :: Invalid size: no comma found: " + sizeString );
        }

        // If comma is at the beginning, we have a ",height" request
        else if ( pos == 0 ){
          string heightString = sizeString.substr( 1 );
          int h;
          if( !parseInt( heightString, h ) || h <= 0 ){
            throw invalid_argument( "IIIF :: Invalid height: " + heightString );
          }
          requested_height = h;
          requested_width = std::max( 1u, static_cast<unsigned int>( round( (double)requested_height * ratio ) ) );
	  // Maintain aspect ratio in this case
 	  session->view->maintain_aspect = true;
        }

        // If comma is at the end, we have a "width," request
        else if ( pos == sizeString.length() - 1 ){
          string widthString = sizeString.substr( 0, pos );
          int w;
          if( !parseInt( widthString, w ) || w <= 0 ){
            throw invalid_argument( "IIIF :: Invalid width: " + widthString );
          }
          requested_width = w;
          requested_height = std::max( 1u, static_cast<unsigned int>( round( (double)requested_width / ratio ) ) );
	  // Maintain aspect ratio in this case
 	  session->view->maintain_aspect = true;
        }

        // Remaining case is "width,height"
        else{
          string widthString = sizeString.substr( 0, pos );
          string heightString = sizeString.substr( pos + 1 );
          int w, h;
          if( !parseInt( widthString, w ) || w <= 0 ){
            throw invalid_argument( "IIIF :: Invalid width: " + widthString );
          }
          if( !parseInt( heightString, h ) || h <= 0 ){
            throw invalid_argument( "IIIF :: Invalid height: " + heightString );
          }
          requested_width = w;
          requested_height = h;
	}
      }


      if ( requested_width <= 0 || requested_height <= 0 ){
        throw invalid_argument( "IIIF :: Invalid size: " + sizeString );
      }

      // Check for upscaling request. A confined "!w,h" request that exceeds the
      // region is clamped down to fit within it (issue #271, IIIF Image API 3.0
      // §4.2) rather than rejected; aspect ratio is preserved downstream in
      // View::getRequestSize(). Any other size form that exceeds the region without
      // a '^' prefix is genuine upscaling and remains an error.
      bool over_region = ( iiif_version >= 3 && session->view->allow_upscaling == false &&
			   ( requested_width > round(width*region[2]) || requested_height > round(height*region[3]) ) );
      if( over_region && confined ){
	unsigned int region_width = round( width * region[2] );
	unsigned int region_height = round( height * region[3] );
	requested_width = (requested_width > region_width) ? region_width : requested_width;
	requested_height = (requested_height > region_height) ? region_height : requested_height;
      }
      else if( over_region ){
	throw invalid_argument( "IIIF :: Upscaling should be prefixed with ^: " + sizeString );
      }

      // Limit our requested size to the maximum allowable size if necessary
      if( max_size > 0 && ( requested_width > max_size || requested_height > max_size ) ){
	if( ratio > 1.0 ){
	  requested_width = max_size;
	  requested_height = session->view->maintain_aspect ? std::max( 1u, static_cast<unsigned int>( round( (double)max_size / ratio ) ) ) : max_size;
	}
	else{
	  requested_height = max_size;
	  requested_width = session->view->maintain_aspect ? std::max( 1u, static_cast<unsigned int>( round( (double)max_size * ratio ) ) ) : max_size;
	}
      }

      session->view->setRequestWidth( requested_width );
      session->view->setRequestHeight( requested_height );

      numOfTokens++;

      if ( session->loglevel >= 4 ){
        *(session->logfile) << "IIIF :: Requested Size: " << requested_width << "x" << requested_height << endl;
      }

    }

    // Rotation Parameter
    if ( izer.hasMoreTokens() ){

      string rotationString = izer.nextToken();

      // Flip requests (IIIF 2.0 API)
      if ( rotationString.substr(0, 1) == "!" ){
        session->view->flip = 1;
        rotationString.erase(0, 1);
      }

      // Convert our string to a float
      float rotation = 0;
      if ( !parseFloat( rotationString, rotation ) ) throw invalid_argument( "IIIF :: Invalid rotation: " + rotationString );


      // Check if converted value is supported
      if (!( rotation == 0 || rotation == 90 || rotation == 180 || rotation == 270 || rotation == 360 )){
        throw invalid_argument( "IIIF :: Currently implemented rotation angles are 0, 90, 180 and 270 degrees: " + rotationString );
      }

      // Set rotation - watch for a '!180' request, which is simply a vertical flip
      if ( rotation == 180 && session->view->flip == 1 ) session->view->flip = 2;
      else session->view->setRotation( rotation );

      numOfTokens++;

      if ( session->loglevel >= 4 ){
        *(session->logfile) << "IIIF :: Requested Rotation: " << rotation << " degrees";
        if ( session->view->flip != 0 ) *(session->logfile) << " with horizontal flip";
        *(session->logfile) << endl;
      }

    }

    // Quality and Format Parameters
    if ( izer.hasMoreTokens() ){
      string format = "jpg";
      string quality = izer.nextToken();
      transform( quality.begin(), quality.end(), quality.begin(), ::tolower );

      // Strip off any query suffixes that use the ? character
      // For example versioning such as ../default.jpg?t=23421232
      size_t pos = quality.find_first_of("?");
      if ( pos != string::npos ) quality = quality.substr( 0, pos );

      // Check for a format specifier
      pos = quality.find_last_of(".");

      // Get requested output format: JPEG, PNG, WebP, AVIF, JPEG-XL and TIFF are currently supported
      if ( pos != string::npos ){
        format = quality.substr( pos + 1, string::npos );
        quality.erase( pos, string::npos );

        // IIIF does not define bit depths, so allow an IIPImage-specific
        // suffix such as color.png:16 or color.png:32F when extensions are enabled
        if( IIIF::extensions ){
          const size_t colon = format.find_last_of(":");
          if( colon != string::npos ){
            string depth = format.substr( colon + 1 );
            format.erase( colon, string::npos );
            transform( depth.begin(), depth.end(), depth.begin(), ::toupper );

            if( depth == "8" ){
              session->view->bpc = 8;
              session->view->sample_type = SampleType::FIXEDPOINT;
            }
            else if( depth == "16" ){
              session->view->bpc = 16;
              session->view->sample_type = SampleType::FIXEDPOINT;
            }
            else if( depth == "32" ){
              session->view->bpc = 32;
              session->view->sample_type = SampleType::FIXEDPOINT;
            }
            else if( depth == "16F" ){
              session->view->bpc = 16;
              session->view->sample_type = SampleType::FLOATINGPOINT;
            }
            else if( depth == "32F" ){
              session->view->bpc = 32;
              session->view->sample_type = SampleType::FLOATINGPOINT;
            }
            else throw invalid_argument( "IIIF :: Unsupported output bit depth: " + depth );
          }
        }

	if( format == "jpg" )       session->view->output_format = ImageEncoding::JPEG;
	else if( format == "tif" )  session->view->output_format = ImageEncoding::TIFF;
#ifdef HAVE_PNG
	else if( format == "png" )  session->view->output_format = ImageEncoding::PNG;
#endif
#ifdef HAVE_WEBP
	else if( format == "webp" ) session->view->output_format = ImageEncoding::WEBP;
#endif
#ifdef HAVE_AVIF
	else if( format == "avif" ) session->view->output_format = ImageEncoding::AVIF;
#endif
#ifdef HAVE_JXL
	else if( format == "jxl" )  session->view->output_format = ImageEncoding::JXL;
#endif
	else throw invalid_argument( "IIIF :: Unsupported output format: " + format );

	// Make sure our format supports the output bit depth and sample type
        Compressor* compressor = session->getCompressor();
	if( ! compressor->supportsBitDepth( session->view->bpc, session->view->sample_type ) ){
	  throw invalid_argument( "IIIF :: Bit depth and sample type unsupported by " + format );
	}
      }


      // Quality
      if( quality == "native" || quality == "color" || quality == "default" ){
        // Do nothing
      }
      else if( quality == "grey" || quality == "gray" ){
        session->view->colorspace = ColorSpace::GREYSCALE;
      }
      else if( quality == "bitonal" ){
        session->view->colorspace = ColorSpace::BINARY;
      }
      // Include some IIPImage-specific qualities for constrast stretching, inversion (negative) and histogram equalization
      else if( IIIF::extensions && quality == "stretch" ){
	session->view->contrast = -1;
      }
      else if( IIIF::extensions && quality == "negative" ){
	session->view->inverted = true;
      }
      else if( IIIF::extensions && quality == "equalization" ){
	session->view->equalization = true;
      }
      else if( IIIF::extensions && quality == "log" ){
	session->view->gamma = -1;
      }
      else if( IIIF::extensions && quality == "pca" ){
	session->view->pca = true;
      }
      else if( IIIF::extensions && quality == "dstretch" ){
	session->view->decorrelation = true;
      }
      else{
        throw invalid_argument( "IIIF :: Unsupported quality parameter: " + quality );
      }

      numOfTokens++;

      if( session->loglevel >= 4 ){
        *(session->logfile) << "IIIF :: Requested Quality: " << quality << " with format: " << format << endl;
      }
    }

    // Too many parameters
    if( izer.hasMoreTokens() ){
      throw invalid_argument( "IIIF :: Query has too many parameters. " IIIF_SYNTAX );
    }

    // Not enough parameters
    if( numOfTokens < 4 ){
      throw invalid_argument( "IIIF :: Query has too few parameters. " IIIF_SYNTAX );
    }

  }
  // End of parsing input parameters


  // Get most suitable resolution and recalculate width and height of region in this resolution
  int requested_res = session->view->getResolution( (*session->image)->image_widths, (*session->image)->image_heights );
  unsigned int im_width = (*session->image)->image_widths[numResolutions - requested_res - 1];
  unsigned int im_height = (*session->image)->image_heights[numResolutions - requested_res - 1];


  // Write info about request to log
  if ( session->loglevel >= 3 ){
    if ( suffix == "info.json" ){
      *(session->logfile) << "IIIF :: " << suffix << " request for " << (*session->image)->getImagePath() << endl;
    }
    else{
      *(session->logfile) << "IIIF :: image request for " << (*session->image)->getImagePath()
                          << " with arguments: scaled region: " << session->view->getViewLeft() << "," << session->view->getViewTop() << ","
                          << session->view->getViewWidth() << "," << session->view->getViewHeight()
                          << "; size: " << requested_width << "x" << requested_height
                          << "; rotation: " << session->view->getRotation()
                          << "; mirroring: " << session->view->flip
                          << endl;
    }
  }


  unsigned int view_left, view_top;
  if ( session->view->viewPortSet() ){
    // Set the absolute viewport size and extract the co-ordinates
    view_left = session->view->getViewLeft();
    view_top = session->view->getViewTop();
  }
  else{
    view_left = 0;
    view_top = 0;
  }


  // For edge tiles, adjust the tile width and height accordingly so that we can detect pure tile requests
  unsigned int vtw = tw;
  unsigned int vth = th;
  if( (width%tw > 0) && (view_left == im_width - (im_width%tw)) ) vtw = im_width%tw;
  if( (height%th > 0) && (view_top == im_height - (im_height%th)) ) vth = im_height%th;


  // Determine whether this is a request for an individual tile which, therefore, coincides exactly with our tile boundaries
  if(
     // Left / top boundaries align with tile positions
     (view_left % tw == 0) && (view_top % th == 0) &&
     // Request is for exact tile dimensions (taking into account edge tile sizes)
     (requested_width == vtw) && (requested_height == vth) &&
     // View size should also be identical to tile dimensions
     (session->view->getViewWidth() == vtw) && (session->view->getViewHeight() == vth)
     ){

    // Get the width and height for last row and column tiles
    unsigned int rem_x = im_width % tw;

    // Calculate the number of tiles in each direction
    unsigned int ntlx = (im_width / tw) + (rem_x == 0 ? 0 : 1);

    // Calculate tile index
    unsigned int i = view_left / tw;
    unsigned int j = view_top / th;
    unsigned int tile = (j * ntlx) + i;

    // Simply pass this on to our JTL send command
    JTL jtl;
    jtl.send( session, requested_res, tile );

  }
  else{
    // Otherwise do a CVT style region request
    CVT cvt;
    cvt.send( session );
  }

  // Total IIIF response time
  if ( session->loglevel >= 2 ){
    *(session->logfile) << "IIIF :: Total command time " << command_timer.getTime() << " microseconds" << endl;
  }

}
