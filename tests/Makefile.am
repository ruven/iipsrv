# Unit and integration tests for iipsrv.
#
# Tests link against the object files built in ../src by the main build, so
# run "make check" from the top-level build directory (or run "make" first).

AM_CPPFLAGS = @AM_CPPFLAGS@ -I$(srcdir) -I$(top_srcdir)/src

noinst_HEADERS = test_encoder_utils.h test_reader_utils.h test_protocol_utils.h
EXTRA_DIST = doctest/doctest.h check_smoke.sh

check_PROGRAMS = \
	test_buffer \
	test_resample \
	test_inject \
	test_transforms \
	test_view \
	test_geometry \
	test_channel_transforms \
	test_cache \
	test_sha256 \
	test_url \
	test_encoder_jpeg \
	test_encoder_tiff \
	test_watermark \
	test_parameters \
	test_iiif \
	test_deepzoom \
	test_zoomify \
	test_reader_tiff \
	test_reader_jpeg

if ENABLE_PNG
check_PROGRAMS += test_encoder_png
endif

if ENABLE_WEBP
check_PROGRAMS += test_encoder_webp
endif

if ENABLE_AVIF
check_PROGRAMS += test_encoder_avif
endif

if ENABLE_JXL
check_PROGRAMS += test_encoder_jxl
endif

if ENABLE_OPENJPEG
check_PROGRAMS += test_reader_jp2
endif

TESTS = check_smoke.sh $(check_PROGRAMS)

test_buffer_SOURCES = test_buffer.cc
test_cache_SOURCES = test_cache.cc
test_sha256_SOURCES = test_sha256.cc
test_url_SOURCES = test_url.cc

TRANSFORM_OBJFILES = \
	$(top_builddir)/src/Transforms.$(OBJEXT) \
	$(top_builddir)/src/Transforms_Resample.$(OBJEXT)

test_resample_SOURCES = test_resample.cc
test_resample_LDADD = $(TRANSFORM_OBJFILES)

test_transforms_SOURCES = test_transforms.cc
test_transforms_LDADD = $(TRANSFORM_OBJFILES)

test_geometry_SOURCES = test_geometry.cc
test_geometry_LDADD = $(TRANSFORM_OBJFILES)

test_channel_transforms_SOURCES = test_channel_transforms.cc
test_channel_transforms_LDADD = $(TRANSFORM_OBJFILES)

test_view_SOURCES = test_view.cc
test_view_LDADD = $(top_builddir)/src/View.$(OBJEXT)

test_watermark_SOURCES = test_watermark.cc
test_watermark_LDADD = $(top_builddir)/src/Watermark.$(OBJEXT)

test_inject_SOURCES = test_inject.cc
test_inject_LDADD = $(top_builddir)/src/JPEGCompressor.$(OBJEXT)

test_encoder_jpeg_SOURCES = test_encoder_jpeg.cc
test_encoder_jpeg_LDADD = $(top_builddir)/src/JPEGCompressor.$(OBJEXT)

test_encoder_tiff_SOURCES = test_encoder_tiff.cc
test_encoder_tiff_LDADD = \
	$(top_builddir)/src/TIFFCompressor.$(OBJEXT) \
	$(top_builddir)/src/EXIF.$(OBJEXT)

if ENABLE_PNG
test_encoder_png_SOURCES = test_encoder_png.cc
test_encoder_png_LDADD = $(top_builddir)/src/PNGCompressor.$(OBJEXT)
endif

if ENABLE_WEBP
test_encoder_webp_SOURCES = test_encoder_webp.cc
test_encoder_webp_LDADD = $(top_builddir)/src/WebPCompressor.$(OBJEXT)
endif

if ENABLE_AVIF
test_encoder_avif_SOURCES = test_encoder_avif.cc
test_encoder_avif_LDADD = $(top_builddir)/src/AVIFCompressor.$(OBJEXT)
endif

if ENABLE_JXL
test_encoder_jxl_SOURCES = test_encoder_jxl.cc
test_encoder_jxl_LDADD = $(top_builddir)/src/JXLCompressor.$(OBJEXT)
endif

# The parameter and reader tests link all server objects except Main.o so that
# they exercise the same build configuration as iipsrv.fcgi.
SERVER_OBJFILES = \
	$(top_builddir)/src/IIPImage.$(OBJEXT) \
	$(top_builddir)/src/EXIF.$(OBJEXT) \
	$(top_builddir)/src/TPTImage.$(OBJEXT) \
	$(top_builddir)/src/JPEGImage.$(OBJEXT) \
	$(top_builddir)/src/TIFFCompressor.$(OBJEXT) \
	$(top_builddir)/src/JPEGCompressor.$(OBJEXT) \
	$(top_builddir)/src/TileManager.$(OBJEXT) \
	$(top_builddir)/src/IIPResponse.$(OBJEXT) \
	$(top_builddir)/src/View.$(OBJEXT) \
	$(top_builddir)/src/Transforms.$(OBJEXT) \
	$(top_builddir)/src/Transforms_Resample.$(OBJEXT) \
	$(top_builddir)/src/Task.$(OBJEXT) \
	$(top_builddir)/src/OBJ.$(OBJEXT) \
	$(top_builddir)/src/FIF.$(OBJEXT) \
	$(top_builddir)/src/JTL.$(OBJEXT) \
	$(top_builddir)/src/TIL.$(OBJEXT) \
	$(top_builddir)/src/ICC.$(OBJEXT) \
	$(top_builddir)/src/CVT.$(OBJEXT) \
	$(top_builddir)/src/Zoomify.$(OBJEXT) \
	$(top_builddir)/src/DeepZoom.$(OBJEXT) \
	$(top_builddir)/src/SPECTRA.$(OBJEXT) \
	$(top_builddir)/src/PFL.$(OBJEXT) \
	$(top_builddir)/src/IIIF.$(OBJEXT) \
	$(top_builddir)/src/Watermark.$(OBJEXT)

if ENABLE_KAKADU
SERVER_OBJFILES += $(top_builddir)/src/KakaduImage.$(OBJEXT)
endif

if ENABLE_OPENJPEG
SERVER_OBJFILES += $(top_builddir)/src/OpenJPEGImage.$(OBJEXT)
endif

if ENABLE_PNG
SERVER_OBJFILES += $(top_builddir)/src/PNGCompressor.$(OBJEXT)
endif

if ENABLE_WEBP
SERVER_OBJFILES += $(top_builddir)/src/WebPCompressor.$(OBJEXT)
endif

if ENABLE_AVIF
SERVER_OBJFILES += $(top_builddir)/src/AVIFCompressor.$(OBJEXT)
endif

if ENABLE_JXL
SERVER_OBJFILES += $(top_builddir)/src/JXLCompressor.$(OBJEXT)
endif

if ENABLE_MODULES
SERVER_OBJFILES += $(top_builddir)/src/DSOImage.$(OBJEXT)
endif

if BUNDLED_FCGI
BUNDLED_FCGI_LIB = $(top_builddir)/fcgi/libfcgi/libfcgi.a
endif

test_parameters_SOURCES = test_parameters.cc
test_parameters_LDADD = $(SERVER_OBJFILES) @KAKADU_OBJS@ $(BUNDLED_FCGI_LIB)

# The protocol tests drive the full request pipeline in-process against a
# generated image fixture and an in-memory Writer
test_iiif_SOURCES = test_iiif.cc
test_iiif_LDADD = $(SERVER_OBJFILES) @KAKADU_OBJS@ $(BUNDLED_FCGI_LIB)

test_deepzoom_SOURCES = test_deepzoom.cc
test_deepzoom_LDADD = $(SERVER_OBJFILES) @KAKADU_OBJS@ $(BUNDLED_FCGI_LIB)

test_zoomify_SOURCES = test_zoomify.cc
test_zoomify_LDADD = $(SERVER_OBJFILES) @KAKADU_OBJS@ $(BUNDLED_FCGI_LIB)

test_reader_tiff_SOURCES = test_reader_tiff.cc
test_reader_tiff_LDADD = $(SERVER_OBJFILES) @KAKADU_OBJS@ $(BUNDLED_FCGI_LIB)

test_reader_jpeg_SOURCES = test_reader_jpeg.cc
test_reader_jpeg_LDADD = $(SERVER_OBJFILES) @KAKADU_OBJS@ $(BUNDLED_FCGI_LIB)

if ENABLE_OPENJPEG
test_reader_jp2_SOURCES = test_reader_jp2.cc
test_reader_jp2_LDADD = $(SERVER_OBJFILES) @KAKADU_OBJS@ $(BUNDLED_FCGI_LIB)
endif
