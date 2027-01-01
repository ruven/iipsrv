// Unit tests for the iipsrv resampling routines.
//
// Build and run with the Makefile in this directory:
//   make
//   ./test_resample
//   make check
//
// Uses the bundled doctest header (header-only, C++11):
//   https://github.com/doctest/doctest

#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

#include "RawTile.h"
#include "Transforms.h"

namespace {

enum class Method { Nearest, Bilinear, Bicubic, Lanczos2, Lanczos3 };

const Method kMethods[] = {
    Method::Nearest, Method::Bilinear, Method::Bicubic,
    Method::Lanczos2, Method::Lanczos3
};

const char* method_name(Method m) {
    switch (m) {
        case Method::Nearest: return "nearest";
        case Method::Bilinear: return "bilinear";
        case Method::Bicubic: return "bicubic";
        case Method::Lanczos2: return "lanczos2";
        case Method::Lanczos3: return "lanczos3";
    }
    return "unknown";
}

void run_method(Transform& t, Method m, RawTile& tile,
                unsigned int w, unsigned int h) {
    switch (m) {
        case Method::Nearest: t.interpolate_nearestneighbour(tile, w, h); break;
        case Method::Bilinear: t.interpolate_bilinear(tile, w, h); break;
        case Method::Bicubic: t.interpolate_bicubic(tile, w, h); break;
        case Method::Lanczos2: t.interpolate_lanczos2(tile, w, h); break;
        case Method::Lanczos3: t.interpolate_lanczos3(tile, w, h); break;
    }
}

// Set up a tile and allocate its buffer. RawTile::allocate() sets capacity
// but not dataLength, so set it explicitly. Defaults to a fixed-point tile;
// pass SampleType::FLOATINGPOINT with bpc == 32 for a float tile.
void init_tile(RawTile& tile, unsigned int w, unsigned int h,
               int channels, int bpc,
               SampleType type = SampleType::FIXEDPOINT) {
    tile.width = w;
    tile.height = h;
    tile.channels = channels;
    tile.bpc = bpc;
    tile.sampleType = type;
    tile.compressionType = ImageEncoding::RAW;
    tile.allocate();
    tile.dataLength = tile.capacity;
}

template <typename SampleT>
SampleT* samples(RawTile& tile) {
    return static_cast<SampleT*>(tile.data);
}

template <typename SampleT>
const SampleT* samples(const RawTile& tile) {
    return static_cast<const SampleT*>(tile.data);
}

template <typename SampleT>
size_t sample_count(const RawTile& tile) {
    return static_cast<size_t>(tile.width) * tile.height * tile.channels;
}

template <typename SampleT>
void fill_constant(RawTile& tile, SampleT value) {
    SampleT* p = samples<SampleT>(tile);
    std::fill(p, p + sample_count<SampleT>(tile), value);
}

// Deterministic non-constant pattern, used where the exact source pixel
// matters (nearest neighbour) or where a constant image would hide bugs.
template <typename SampleT>
void fill_pattern(RawTile& tile, SampleT max_value) {
    SampleT* p = samples<SampleT>(tile);
    const size_t n = sample_count<SampleT>(tile);
    const size_t modulus = static_cast<size_t>(max_value) + 1;
    for (size_t i = 0; i < n; ++i)
        p[i] = static_cast<SampleT>((i * 37 + 11) % modulus);
}

// Reference nearest-neighbour mapping using pixel-center alignment.
template <typename SampleT>
std::vector<SampleT> nearest_reference(const RawTile& src,
                                       unsigned int dw, unsigned int dh) {
    const unsigned int sw = src.width;
    const unsigned int sh = src.height;
    const int channels = src.channels;
    const SampleT* in = samples<SampleT>(src);
    std::vector<SampleT> out(static_cast<size_t>(dw) * dh * channels);
    const float xscale = static_cast<float>(sw) / dw;
    const float yscale = static_cast<float>(sh) / dh;
    for (unsigned int j = 0; j < dh; ++j) {
        const unsigned int jj = std::min(
            static_cast<unsigned int>(sh - 1),
            static_cast<unsigned int>(std::max(0, static_cast<int>(std::floor((static_cast<float>(j) + 0.5f) * yscale)))));
        for (unsigned int i = 0; i < dw; ++i) {
            const unsigned int ii = std::min(
                static_cast<unsigned int>(sw - 1),
                static_cast<unsigned int>(std::max(0, static_cast<int>(std::floor((static_cast<float>(i) + 0.5f) * xscale)))));
            for (int k = 0; k < channels; ++k)
                out[(static_cast<size_t>(j) * dw + i) * channels + k] =
                    in[(static_cast<size_t>(jj) * sw + ii) * channels + k];
        }
    }
    return out;
}

// Double-precision reference for the separable bilinear path using pixel-center
// alignment. The library uses float intermediates, so compare with a small tolerance.
template <typename SampleT>
std::vector<SampleT> bilinear_reference(const RawTile& src,
                                        unsigned int dw, unsigned int dh) {
    const unsigned int sw = src.width;
    const unsigned int sh = src.height;
    const int channels = src.channels;
    const SampleT* in = samples<SampleT>(src);
    std::vector<SampleT> out(static_cast<size_t>(dw) * dh * channels);
    const double xscale = static_cast<double>(sw) / dw;
    const double yscale = static_cast<double>(sh) / dh;
    const double maxv = static_cast<double>(std::numeric_limits<SampleT>::max());
    for (unsigned int j = 0; j < dh; ++j) {
        const double jscale = (static_cast<double>(j) + 0.5) * yscale - 0.5;
        const int floor_j = static_cast<int>(std::floor(jscale));
        const unsigned int jj = std::max(0, std::min(floor_j, static_cast<int>(sh) - 1));
        const unsigned int jj1 = std::max(0, std::min(floor_j + 1, static_cast<int>(sh) - 1));
        const double frac_j = jscale - floor_j;
        const double c = 1.0 - frac_j;
        const double d = frac_j;
        for (unsigned int i = 0; i < dw; ++i) {
            const double iscale = (static_cast<double>(i) + 0.5) * xscale - 0.5;
            const int floor_i = static_cast<int>(std::floor(iscale));
            const unsigned int ii = std::max(0, std::min(floor_i, static_cast<int>(sw) - 1));
            const unsigned int ii1 = std::max(0, std::min(floor_i + 1, static_cast<int>(sw) - 1));
            const double frac_i = iscale - floor_i;
            const double a = 1.0 - frac_i;
            const double b = frac_i;
            for (int k = 0; k < channels; ++k) {
                const double p11 =
                    in[(static_cast<size_t>(jj) * sw + ii) * channels + k];
                const double p12 =
                    in[(static_cast<size_t>(jj1) * sw + ii) * channels + k];
                const double p21 =
                    in[(static_cast<size_t>(jj) * sw + ii1) * channels + k];
                const double p22 =
                    in[(static_cast<size_t>(jj1) * sw + ii1) * channels + k];
                const double tx = p11 * a + p21 * b;
                const double ty = p12 * a + p22 * b;
                double v = tx * c + ty * d;
                v = v < 0.0 ? 0.0 : (v > maxv ? maxv : v);
                out[(static_cast<size_t>(j) * dw + i) * channels + k] =
                    static_cast<SampleT>(v);
            }
        }
    }
    return out;
}

// Double-precision reference for the separable bicubic/Lanczos kernels.
// This mirrors the pixel-centre mapping and minification scaling used by
// Transforms_Resample.cc, but accumulates in double rather than float.
typedef double (*ReferenceKernel)(double x, int support);

double reference_bicubic(double x, int) {
    x = std::abs(x);
    if (x < 1.0) return ((1.5 * x - 2.5) * x * x + 1.0);
    if (x < 2.0) return (((-0.5 * x + 2.5) * x - 4.0) * x + 2.0);
    return 0.0;
}

const double kPi = 3.14159265358979323846;

double reference_lanczos(double x, int support) {
    x = std::abs(x);
    if (x < 1e-6) return 1.0;
    if (x >= static_cast<double>(support)) return 0.0;
    const double px = kPi * x;
    return static_cast<double>(support) * std::sin(px) *
           std::sin(px / static_cast<double>(support)) / (px * px);
}

struct AxisWeights {
    std::vector<int> starts;
    std::vector<std::vector<double> > weights;
};

AxisWeights reference_axis_weights(unsigned int out_size, unsigned int in_size,
                                   int support, ReferenceKernel kernel) {
    AxisWeights axis;
    axis.starts.resize(out_size);
    axis.weights.resize(out_size);
    const double scale = static_cast<double>(in_size) / out_size;
    const double filter_scale = std::max(1.0, scale);
    const double radius = support * filter_scale;

    for (unsigned int pos = 0; pos < out_size; ++pos) {
        const double center = (pos + 0.5) * scale - 0.5;
        int left = static_cast<int>(std::ceil(center - radius));
        int right = static_cast<int>(std::floor(center + radius));
        left = std::max(left, 0);
        right = std::min(right, static_cast<int>(in_size) - 1);

        std::vector<double>& w = axis.weights[pos];
        double sum = 0.0;
        for (int i = left; i <= right; ++i) {
            const double value = kernel((center - i) / filter_scale, support);
            w.push_back(value);
            sum += value;
        }

        if (sum == 0.0) {
            const int nearest = std::min(
                static_cast<int>(in_size) - 1,
                std::max(0, static_cast<int>(std::floor(center + 0.5))));
            w.assign(1, 1.0);
            axis.starts[pos] = nearest;
        }
        else {
            for (size_t i = 0; i < w.size(); ++i) w[i] /= sum;
            axis.starts[pos] = left;
        }
    }
    return axis;
}

template <typename SampleT>
std::vector<SampleT> kernel_reference(const RawTile& src,
                                      unsigned int dw, unsigned int dh,
                                      int support, ReferenceKernel kernel) {
    const unsigned int sw = src.width;
    const unsigned int sh = src.height;
    const int channels = src.channels;
    const SampleT* in = samples<SampleT>(src);
    const AxisWeights xw = reference_axis_weights(dw, sw, support, kernel);
    const AxisWeights yw = reference_axis_weights(dh, sh, support, kernel);
    const double maxv = static_cast<double>(std::numeric_limits<SampleT>::max());
    std::vector<SampleT> out(static_cast<size_t>(dw) * dh * channels);

    for (unsigned int j = 0; j < dh; ++j) {
        for (unsigned int i = 0; i < dw; ++i) {
            for (int k = 0; k < channels; ++k) {
                double acc = 0.0;
                for (size_t yy = 0; yy < yw.weights[j].size(); ++yy) {
                    const size_t row = static_cast<size_t>(yw.starts[j] + yy);
                    for (size_t xx = 0; xx < xw.weights[i].size(); ++xx) {
                        const size_t col = static_cast<size_t>(xw.starts[i] + xx);
                        acc += static_cast<double>(
                                   in[(row * sw + col) * channels + k]) *
                               yw.weights[j][yy] * xw.weights[i][xx];
                    }
                }
                acc = acc < 0.0 ? 0.0 : (acc > maxv ? maxv : acc);
                out[(static_cast<size_t>(j) * dw + i) * channels + k] =
                    static_cast<SampleT>(acc + 0.5);
            }
        }
    }
    return out;
}

template <typename SampleT>
void check_tile_matches(const RawTile& tile,
                        const std::vector<SampleT>& expected,
                        long long tolerance) {
    const SampleT* actual = samples<SampleT>(tile);
    REQUIRE(sample_count<SampleT>(tile) == expected.size());
    for (size_t i = 0; i < expected.size(); ++i) {
        const long long a = static_cast<long long>(actual[i]);
        const long long e = static_cast<long long>(expected[i]);
        INFO("index " << i << ": actual=" << a << " expected=" << e);
        CHECK(std::abs(a - e) <= tolerance);
    }
}

// Deterministic floating-point pattern containing negative and fractional
// values, which the float path must preserve (it applies no clamping to
// [0, max] and no integer rounding).
void fill_float_pattern(RawTile& tile, float amplitude) {
    float* p = samples<float>(tile);
    const size_t n = sample_count<float>(tile);
    for (size_t i = 0; i < n; ++i)
        p[i] = std::sin(static_cast<float>(i) * 0.5f) * amplitude +
               static_cast<float>(static_cast<int>(i) % 5 - 2) * 0.25f;
}

// Double-precision reference for the separable bilinear path on float tiles.
// Unlike bilinear_reference, negative and fractional values are kept, since
// the float path does not clamp or round its output.
std::vector<float> bilinear_reference_float(const RawTile& src,
                                            unsigned int dw, unsigned int dh) {
    const unsigned int sw = src.width;
    const unsigned int sh = src.height;
    const int channels = src.channels;
    const float* in = samples<float>(src);
    std::vector<float> out(static_cast<size_t>(dw) * dh * channels);
    const double xscale = static_cast<double>(sw) / dw;
    const double yscale = static_cast<double>(sh) / dh;
    for (unsigned int j = 0; j < dh; ++j) {
        const double jscale = (static_cast<double>(j) + 0.5) * yscale - 0.5;
        const int floor_j = static_cast<int>(std::floor(jscale));
        const unsigned int jj = std::max(0, std::min(floor_j, static_cast<int>(sh) - 1));
        const unsigned int jj1 = std::max(0, std::min(floor_j + 1, static_cast<int>(sh) - 1));
        const double frac_j = jscale - floor_j;
        const double c = 1.0 - frac_j;
        const double d = frac_j;
        for (unsigned int i = 0; i < dw; ++i) {
            const double iscale = (static_cast<double>(i) + 0.5) * xscale - 0.5;
            const int floor_i = static_cast<int>(std::floor(iscale));
            const unsigned int ii = std::max(0, std::min(floor_i, static_cast<int>(sw) - 1));
            const unsigned int ii1 = std::max(0, std::min(floor_i + 1, static_cast<int>(sw) - 1));
            const double frac_i = iscale - floor_i;
            const double a = 1.0 - frac_i;
            const double b = frac_i;
            for (int k = 0; k < channels; ++k) {
                const double p11 =
                    in[(static_cast<size_t>(jj) * sw + ii) * channels + k];
                const double p12 =
                    in[(static_cast<size_t>(jj1) * sw + ii) * channels + k];
                const double p21 =
                    in[(static_cast<size_t>(jj) * sw + ii1) * channels + k];
                const double p22 =
                    in[(static_cast<size_t>(jj1) * sw + ii1) * channels + k];
                const double tx = p11 * a + p21 * b;
                const double ty = p12 * a + p22 * b;
                out[(static_cast<size_t>(j) * dw + i) * channels + k] =
                    static_cast<float>(tx * c + ty * d);
            }
        }
    }
    return out;
}

// Double-precision reference for the separable bicubic/Lanczos kernels on
// float tiles. Negative and fractional values are preserved (no clamping or
// rounding).
std::vector<float> kernel_reference_float(const RawTile& src,
                                          unsigned int dw, unsigned int dh,
                                          int support, ReferenceKernel kernel) {
    const unsigned int sw = src.width;
    const unsigned int sh = src.height;
    const int channels = src.channels;
    const float* in = samples<float>(src);
    const AxisWeights xw = reference_axis_weights(dw, sw, support, kernel);
    const AxisWeights yw = reference_axis_weights(dh, sh, support, kernel);
    std::vector<float> out(static_cast<size_t>(dw) * dh * channels);

    for (unsigned int j = 0; j < dh; ++j) {
        for (unsigned int i = 0; i < dw; ++i) {
            for (int k = 0; k < channels; ++k) {
                double acc = 0.0;
                for (size_t yy = 0; yy < yw.weights[j].size(); ++yy) {
                    const size_t row = static_cast<size_t>(yw.starts[j] + yy);
                    for (size_t xx = 0; xx < xw.weights[i].size(); ++xx) {
                        const size_t col = static_cast<size_t>(xw.starts[i] + xx);
                        acc += static_cast<double>(
                                   in[(row * sw + col) * channels + k]) *
                               yw.weights[j][yy] * xw.weights[i][xx];
                    }
                }
                out[(static_cast<size_t>(j) * dw + i) * channels + k] =
                    static_cast<float>(acc);
            }
        }
    }
    return out;
}

// Compare float tile samples against a reference within an absolute tolerance.
void check_tile_matches_float(const RawTile& tile,
                              const std::vector<float>& expected,
                              double tolerance) {
    const float* actual = samples<float>(tile);
    REQUIRE(sample_count<float>(tile) == expected.size());
    for (size_t i = 0; i < expected.size(); ++i) {
        const double a = static_cast<double>(actual[i]);
        const double e = static_cast<double>(expected[i]);
        INFO("index " << i << ": actual=" << a << " expected=" << e);
        CHECK(std::fabs(a - e) <= tolerance);
    }
}

}  // namespace


TEST_CASE("resampling updates tile metadata") {
    const int bpcs[] = { 8, 16 };
    for (int bpc : bpcs) {
        for (Method m : kMethods) {
            INFO("method=" << method_name(m) << " bpc=" << bpc);
            RawTile tile;
            init_tile(tile, 8, 8, 3, bpc);
            if (bpc == 8) fill_constant<unsigned char>(tile, 100);
            else fill_constant<unsigned short>(tile, 40000);

            Transform t;
            run_method(t, m, tile, 4, 4);

            CHECK(tile.width == 4);
            CHECK(tile.height == 4);
            CHECK(tile.channels == 3);
            CHECK(tile.bpc == bpc);
            CHECK(tile.sampleType == SampleType::FIXEDPOINT);
            CHECK(tile.memoryManaged == 1);
            CHECK(tile.dataLength ==
                  static_cast<uint32_t>(4 * 4 * 3 * (bpc / 8)));
            CHECK(tile.capacity == tile.dataLength);
        }
    }
}


TEST_CASE("constant images stay constant") {
    struct Case {
        unsigned int sw, sh, dw, dh;
        const char* name;
    };
    const Case cases[] = {
        { 8, 8, 4, 4, "downscale" },
        { 4, 4, 8, 8, "upscale" }
    };
    const int bpcs[] = { 8, 16 };

    for (int bpc : bpcs) {
        for (Method m : kMethods) {
            for (const Case& c : cases) {
                INFO("method=" << method_name(m) << " bpc=" << bpc
                     << " " << c.name);
                RawTile tile;
                init_tile(tile, c.sw, c.sh, 3, bpc);
                const long value = (bpc == 8) ? 100 : 40000;
                if (bpc == 8)
                    fill_constant<unsigned char>(
                        tile, static_cast<unsigned char>(value));
                else
                    fill_constant<unsigned short>(
                        tile, static_cast<unsigned short>(value));

                Transform t;
                run_method(t, m, tile, c.dw, c.dh);

                const size_t n = sample_count<unsigned char>(tile);
                const long tol = (m == Method::Nearest) ? 0 : 1;
                for (size_t i = 0; i < n; ++i) {
                    const long actual = (bpc == 8)
                        ? static_cast<long>(samples<unsigned char>(tile)[i])
                        : static_cast<long>(samples<unsigned short>(tile)[i]);
                    INFO("index " << i << " actual=" << actual);
                    CHECK(std::abs(actual - value) <= tol);
                }
            }
        }
    }
}


TEST_CASE("nearest neighbour matches reference mapping") {
    SUBCASE("8-bit downscale") {
        RawTile tile;
        init_tile(tile, 8, 8, 3, 8);
        fill_pattern<unsigned char>(tile, 255);
        const std::vector<unsigned char> expected =
            nearest_reference<unsigned char>(tile, 5, 3);
        Transform t;
        t.interpolate_nearestneighbour(tile, 5, 3);
        check_tile_matches<unsigned char>(tile, expected, 0);
    }

    SUBCASE("8-bit upscale") {
        RawTile tile;
        init_tile(tile, 5, 3, 3, 8);
        fill_pattern<unsigned char>(tile, 255);
        const std::vector<unsigned char> expected =
            nearest_reference<unsigned char>(tile, 11, 7);
        Transform t;
        t.interpolate_nearestneighbour(tile, 11, 7);
        check_tile_matches<unsigned char>(tile, expected, 0);
    }

    SUBCASE("16-bit downscale") {
        RawTile tile;
        init_tile(tile, 8, 8, 3, 16);
        fill_pattern<unsigned short>(tile, 65535);
        const std::vector<unsigned short> expected =
            nearest_reference<unsigned short>(tile, 5, 3);
        Transform t;
        t.interpolate_nearestneighbour(tile, 5, 3);
        check_tile_matches<unsigned short>(tile, expected, 0);
    }

    SUBCASE("16-bit upscale") {
        RawTile tile;
        init_tile(tile, 5, 3, 3, 16);
        fill_pattern<unsigned short>(tile, 65535);
        const std::vector<unsigned short> expected =
            nearest_reference<unsigned short>(tile, 11, 7);
        Transform t;
        t.interpolate_nearestneighbour(tile, 11, 7);
        check_tile_matches<unsigned short>(tile, expected, 0);
    }
}


TEST_CASE("bilinear matches a double-precision reference") {
    SUBCASE("8-bit downscale") {
        RawTile tile;
        init_tile(tile, 8, 8, 3, 8);
        fill_pattern<unsigned char>(tile, 255);
        const std::vector<unsigned char> expected =
            bilinear_reference<unsigned char>(tile, 5, 3);
        Transform t;
        t.interpolate_bilinear(tile, 5, 3);
        check_tile_matches<unsigned char>(tile, expected, 1);
    }

    SUBCASE("8-bit upscale") {
        RawTile tile;
        init_tile(tile, 5, 3, 3, 8);
        fill_pattern<unsigned char>(tile, 255);
        const std::vector<unsigned char> expected =
            bilinear_reference<unsigned char>(tile, 11, 7);
        Transform t;
        t.interpolate_bilinear(tile, 11, 7);
        check_tile_matches<unsigned char>(tile, expected, 1);
    }

    SUBCASE("16-bit downscale") {
        RawTile tile;
        init_tile(tile, 8, 8, 3, 16);
        fill_pattern<unsigned short>(tile, 65535);
        const std::vector<unsigned short> expected =
            bilinear_reference<unsigned short>(tile, 5, 3);
        Transform t;
        t.interpolate_bilinear(tile, 5, 3);
        check_tile_matches<unsigned short>(tile, expected, 1);
    }

    SUBCASE("16-bit upscale") {
        RawTile tile;
        init_tile(tile, 5, 3, 3, 16);
        fill_pattern<unsigned short>(tile, 65535);
        const std::vector<unsigned short> expected =
            bilinear_reference<unsigned short>(tile, 11, 7);
        Transform t;
        t.interpolate_bilinear(tile, 11, 7);
        check_tile_matches<unsigned short>(tile, expected, 1);
    }
}


TEST_CASE("bicubic and Lanczos match a double-precision reference") {
    struct Case {
        unsigned int sw, sh, dw, dh;
        const char* name;
    };
    const Case cases[] = {
        { 8, 8, 5, 3, "downscale" },
        { 5, 3, 11, 7, "upscale" }
    };
    const int bpcs[] = { 8, 16 };

    for (int bpc : bpcs) {
        for (const Case& c : cases) {
            SUBCASE("bicubic") {
                INFO("bpc=" << bpc << " " << c.name);
                RawTile tile;
                init_tile(tile, c.sw, c.sh, 3, bpc);
                if (bpc == 8) fill_pattern<unsigned char>(tile, 255);
                else fill_pattern<unsigned short>(tile, 65535);

                if (bpc == 8) {
                    const std::vector<unsigned char> expected =
                        kernel_reference<unsigned char>(
                            tile, c.dw, c.dh, 2, reference_bicubic);
                    Transform t;
                    t.interpolate_bicubic(tile, c.dw, c.dh);
                    check_tile_matches<unsigned char>(tile, expected, 1);
                }
                else {
                    const std::vector<unsigned short> expected =
                        kernel_reference<unsigned short>(
                            tile, c.dw, c.dh, 2, reference_bicubic);
                    Transform t;
                    t.interpolate_bicubic(tile, c.dw, c.dh);
                    check_tile_matches<unsigned short>(tile, expected, 1);
                }
            }

            SUBCASE("Lanczos-2") {
                INFO("bpc=" << bpc << " " << c.name);
                RawTile tile;
                init_tile(tile, c.sw, c.sh, 3, bpc);
                if (bpc == 8) fill_pattern<unsigned char>(tile, 255);
                else fill_pattern<unsigned short>(tile, 65535);

                if (bpc == 8) {
                    const std::vector<unsigned char> expected =
                        kernel_reference<unsigned char>(
                            tile, c.dw, c.dh, 2, reference_lanczos);
                    Transform t;
                    t.interpolate_lanczos2(tile, c.dw, c.dh);
                    check_tile_matches<unsigned char>(tile, expected, 1);
                }
                else {
                    const std::vector<unsigned short> expected =
                        kernel_reference<unsigned short>(
                            tile, c.dw, c.dh, 2, reference_lanczos);
                    Transform t;
                    t.interpolate_lanczos2(tile, c.dw, c.dh);
                    check_tile_matches<unsigned short>(tile, expected, 1);
                }
            }

            SUBCASE("Lanczos-3") {
                INFO("bpc=" << bpc << " " << c.name);
                RawTile tile;
                init_tile(tile, c.sw, c.sh, 3, bpc);
                if (bpc == 8) fill_pattern<unsigned char>(tile, 255);
                else fill_pattern<unsigned short>(tile, 65535);

                if (bpc == 8) {
                    const std::vector<unsigned char> expected =
                        kernel_reference<unsigned char>(
                            tile, c.dw, c.dh, 3, reference_lanczos);
                    Transform t;
                    t.interpolate_lanczos3(tile, c.dw, c.dh);
                    check_tile_matches<unsigned char>(tile, expected, 1);
                }
                else {
                    const std::vector<unsigned short> expected =
                        kernel_reference<unsigned short>(
                            tile, c.dw, c.dh, 3, reference_lanczos);
                    Transform t;
                    t.interpolate_lanczos3(tile, c.dw, c.dh);
                    check_tile_matches<unsigned short>(tile, expected, 1);
                }
            }
        }
    }
}


TEST_CASE("bilinear interpolates a two-pixel ramp") {
    SUBCASE("8-bit") {
        RawTile tile;
        init_tile(tile, 2, 1, 1, 8);
        samples<unsigned char>(tile)[0] = 0;
        samples<unsigned char>(tile)[1] = 100;

        Transform t;
        t.interpolate_bilinear(tile, 4, 1);

        const unsigned char* out = samples<unsigned char>(tile);
        CHECK(out[0] == 0);
        CHECK(out[1] == 25);
        CHECK(out[2] == 75);
        CHECK(out[3] == 100);
    }

    SUBCASE("16-bit") {
        RawTile tile;
        init_tile(tile, 2, 1, 1, 16);
        samples<unsigned short>(tile)[0] = 0;
        samples<unsigned short>(tile)[1] = 65535;

        Transform t;
        t.interpolate_bilinear(tile, 4, 1);

        const unsigned short* out = samples<unsigned short>(tile);
        CHECK(out[0] == 0);
        CHECK(out[1] == 16383);
        CHECK(out[2] == 49151);
        CHECK(out[3] == 65535);
    }
}


TEST_CASE("resizing to the same dimensions is exact") {
    const int bpcs[] = { 8, 16 };
    for (int bpc : bpcs) {
        for (Method m : kMethods) {
            INFO("method=" << method_name(m) << " bpc=" << bpc);
            RawTile tile;
            init_tile(tile, 7, 5, 3, bpc);
            if (bpc == 8) fill_pattern<unsigned char>(tile, 255);
            else fill_pattern<unsigned short>(tile, 65535);

            std::vector<unsigned char> before8;
            std::vector<unsigned short> before16;
            if (bpc == 8) {
                before8.assign(samples<unsigned char>(tile),
                               samples<unsigned char>(tile) +
                                   sample_count<unsigned char>(tile));
            }
            else {
                before16.assign(samples<unsigned short>(tile),
                                samples<unsigned short>(tile) +
                                    sample_count<unsigned short>(tile));
            }

            Transform t;
            run_method(t, m, tile, 7, 5);

            if (bpc == 8) check_tile_matches<unsigned char>(tile, before8, 0);
            else check_tile_matches<unsigned short>(tile, before16, 0);
        }
    }
}


TEST_CASE("a single pixel upscales to a constant image") {
    const int bpcs[] = { 8, 16 };
    for (int bpc : bpcs) {
        for (Method m : kMethods) {
            INFO("method=" << method_name(m) << " bpc=" << bpc);
            RawTile tile;
            init_tile(tile, 1, 1, 3, bpc);
            const long value = (bpc == 8) ? 123 : 40000;
            if (bpc == 8)
                fill_constant<unsigned char>(
                    tile, static_cast<unsigned char>(value));
            else
                fill_constant<unsigned short>(
                    tile, static_cast<unsigned short>(value));

            Transform t;
            run_method(t, m, tile, 4, 4);

            const size_t n = sample_count<unsigned char>(tile);
            for (size_t i = 0; i < n; ++i) {
                const long actual = (bpc == 8)
                    ? static_cast<long>(samples<unsigned char>(tile)[i])
                    : static_cast<long>(samples<unsigned short>(tile)[i]);
                INFO("index " << i << " actual=" << actual);
                CHECK(actual == value);
            }
        }
    }
}


TEST_CASE("non-square and multi-channel images resize correctly") {
    const int channel_counts[] = { 1, 2, 3, 4, 5 };
    for (int channels : channel_counts) {
        for (Method m : kMethods) {
            INFO("method=" << method_name(m) << " channels=" << channels);
            RawTile tile;
            init_tile(tile, 4, 2, channels, 8);
            fill_constant<unsigned char>(tile, 200);

            Transform t;
            run_method(t, m, tile, 8, 4);

            CHECK(tile.width == 8);
            CHECK(tile.height == 4);
            CHECK(tile.channels == channels);

            const size_t n = sample_count<unsigned char>(tile);
            const long tol = (m == Method::Nearest) ? 0 : 1;
            for (size_t i = 0; i < n; ++i) {
                INFO("index " << i);
                CHECK(std::abs(
                          static_cast<long>(samples<unsigned char>(tile)[i]) -
                          200) <= tol);
            }
        }
    }
}


TEST_CASE("16-bit samples near the maximum do not wrap") {
    for (Method m : kMethods) {
        INFO("method=" << method_name(m));
        RawTile tile;
        init_tile(tile, 8, 8, 3, 16);
        fill_constant<unsigned short>(tile, 65535);

        Transform t;
        run_method(t, m, tile, 4, 4);

        const size_t n = sample_count<unsigned short>(tile);
        const long tol = (m == Method::Nearest) ? 0 : 1;
        for (size_t i = 0; i < n; ++i) {
            INFO("index " << i);
            CHECK(std::abs(
                      static_cast<long>(samples<unsigned short>(tile)[i]) -
                      65535) <= tol);
        }
    }
}


TEST_CASE("32-bit samples near the maximum do not wrap") {
    for (Method m : kMethods) {
        INFO("method=" << method_name(m));
        RawTile tile;
        init_tile(tile, 8, 8, 3, 32);
        fill_constant<unsigned int>(
            tile, std::numeric_limits<unsigned int>::max());

        Transform t;
        run_method(t, m, tile, 4, 4);

        const size_t n = sample_count<unsigned int>(tile);
        const long long tol = (m == Method::Nearest) ? 0 : 1024;
        for (size_t i = 0; i < n; ++i) {
            const long long actual =
                static_cast<long long>(samples<unsigned int>(tile)[i]);
            INFO("index " << i << " actual=" << actual);
            CHECK(std::abs(actual -
                             static_cast<long long>(
                                 std::numeric_limits<unsigned int>::max())) <= tol);
        }
    }
}


TEST_CASE("32-bit tiles keep their metadata") {
    const SampleType types[] = {
        SampleType::FIXEDPOINT, SampleType::FLOATINGPOINT
    };
    for (SampleType type : types) {
        for (Method m : kMethods) {
            INFO("type=" << static_cast<int>(type)
                 << " method=" << method_name(m));
            RawTile tile;
            init_tile(tile, 8, 8, 3, 32, type);
            if (type == SampleType::FIXEDPOINT)
                fill_constant<unsigned int>(tile, 12345u);
            else
                fill_constant<float>(tile, 12.5f);

            Transform t;
            run_method(t, m, tile, 4, 4);

            CHECK(tile.width == 4);
            CHECK(tile.height == 4);
            CHECK(tile.channels == 3);
            CHECK(tile.bpc == 32);
            CHECK(tile.sampleType == type);
            CHECK(tile.memoryManaged == 1);
            CHECK(tile.dataLength == static_cast<uint32_t>(4 * 4 * 3 * 4));
            CHECK(tile.capacity == tile.dataLength);
        }
    }
}


TEST_CASE("32-bit fixed-point resampling matches references") {
    struct Case {
        unsigned int sw, sh, dw, dh;
        const char* name;
    };
    const Case cases[] = {
        { 8, 8, 5, 3, "downscale" },
        { 5, 3, 11, 7, "upscale" },
        { 8, 8, 5, 8, "horizontal only" },
        { 8, 8, 8, 3, "vertical only" }
    };

    for (const Case& c : cases) {
        SUBCASE("nearest") {
            INFO(c.name);
            RawTile tile;
            init_tile(tile, c.sw, c.sh, 3, 32);
            fill_pattern<unsigned int>(tile, 4000000000u);
            const std::vector<unsigned int> expected =
                nearest_reference<unsigned int>(tile, c.dw, c.dh);
            Transform t;
            t.interpolate_nearestneighbour(tile, c.dw, c.dh);
            check_tile_matches<unsigned int>(tile, expected, 0);
        }

        SUBCASE("bilinear") {
            INFO(c.name);
            RawTile tile;
            init_tile(tile, c.sw, c.sh, 3, 32);
            // 2^20: large enough to be meaningful, small enough to be exact
            // in the float intermediates used by the implementation.
            fill_pattern<unsigned int>(tile, 1048576u);
            const std::vector<unsigned int> expected =
                bilinear_reference<unsigned int>(tile, c.dw, c.dh);
            Transform t;
            t.interpolate_bilinear(tile, c.dw, c.dh);
            check_tile_matches<unsigned int>(tile, expected, 1);
        }

        SUBCASE("bicubic") {
            INFO(c.name);
            RawTile tile;
            init_tile(tile, c.sw, c.sh, 3, 32);
            fill_pattern<unsigned int>(tile, 1048576u);
            const std::vector<unsigned int> expected =
                kernel_reference<unsigned int>(
                    tile, c.dw, c.dh, 2, reference_bicubic);
            Transform t;
            t.interpolate_bicubic(tile, c.dw, c.dh);
            check_tile_matches<unsigned int>(tile, expected, 1);
        }

        SUBCASE("Lanczos-2") {
            INFO(c.name);
            RawTile tile;
            init_tile(tile, c.sw, c.sh, 3, 32);
            fill_pattern<unsigned int>(tile, 1048576u);
            const std::vector<unsigned int> expected =
                kernel_reference<unsigned int>(
                    tile, c.dw, c.dh, 2, reference_lanczos);
            Transform t;
            t.interpolate_lanczos2(tile, c.dw, c.dh);
            check_tile_matches<unsigned int>(tile, expected, 1);
        }

        SUBCASE("Lanczos-3") {
            INFO(c.name);
            RawTile tile;
            init_tile(tile, c.sw, c.sh, 3, 32);
            fill_pattern<unsigned int>(tile, 1048576u);
            const std::vector<unsigned int> expected =
                kernel_reference<unsigned int>(
                    tile, c.dw, c.dh, 3, reference_lanczos);
            Transform t;
            t.interpolate_lanczos3(tile, c.dw, c.dh);
            check_tile_matches<unsigned int>(tile, expected, 1);
        }
    }
}


TEST_CASE("floating-point resampling matches references") {
    struct Case {
        unsigned int sw, sh, dw, dh;
        const char* name;
    };
    const Case cases[] = {
        { 8, 8, 5, 3, "downscale" },
        { 5, 3, 11, 7, "upscale" },
        { 8, 8, 5, 8, "horizontal only" },
        { 8, 8, 8, 3, "vertical only" }
    };

    for (const Case& c : cases) {
        SUBCASE("nearest") {
            INFO(c.name);
            RawTile tile;
            init_tile(tile, c.sw, c.sh, 3, 32, SampleType::FLOATINGPOINT);
            fill_float_pattern(tile, 100.0f);
            const std::vector<float> expected =
                nearest_reference<float>(tile, c.dw, c.dh);
            Transform t;
            t.interpolate_nearestneighbour(tile, c.dw, c.dh);
            check_tile_matches_float(tile, expected, 0.0);
        }

        SUBCASE("bilinear") {
            INFO(c.name);
            RawTile tile;
            init_tile(tile, c.sw, c.sh, 3, 32, SampleType::FLOATINGPOINT);
            fill_float_pattern(tile, 100.0f);
            const std::vector<float> expected =
                bilinear_reference_float(tile, c.dw, c.dh);
            Transform t;
            t.interpolate_bilinear(tile, c.dw, c.dh);
            check_tile_matches_float(tile, expected, 0.01);
        }

        SUBCASE("bicubic") {
            INFO(c.name);
            RawTile tile;
            init_tile(tile, c.sw, c.sh, 3, 32, SampleType::FLOATINGPOINT);
            fill_float_pattern(tile, 100.0f);
            const std::vector<float> expected =
                kernel_reference_float(tile, c.dw, c.dh, 2, reference_bicubic);
            Transform t;
            t.interpolate_bicubic(tile, c.dw, c.dh);
            check_tile_matches_float(tile, expected, 0.01);
        }

        SUBCASE("Lanczos-2") {
            INFO(c.name);
            RawTile tile;
            init_tile(tile, c.sw, c.sh, 3, 32, SampleType::FLOATINGPOINT);
            fill_float_pattern(tile, 100.0f);
            const std::vector<float> expected =
                kernel_reference_float(tile, c.dw, c.dh, 2, reference_lanczos);
            Transform t;
            t.interpolate_lanczos2(tile, c.dw, c.dh);
            check_tile_matches_float(tile, expected, 0.01);
        }

        SUBCASE("Lanczos-3") {
            INFO(c.name);
            RawTile tile;
            init_tile(tile, c.sw, c.sh, 3, 32, SampleType::FLOATINGPOINT);
            fill_float_pattern(tile, 100.0f);
            const std::vector<float> expected =
                kernel_reference_float(tile, c.dw, c.dh, 3, reference_lanczos);
            Transform t;
            t.interpolate_lanczos3(tile, c.dw, c.dh);
            check_tile_matches_float(tile, expected, 0.01);
        }
    }
}


TEST_CASE("floating-point negative samples are preserved") {
    const Method methods[] = {
        Method::Bilinear, Method::Bicubic,
        Method::Lanczos2, Method::Lanczos3
    };
    for (Method m : methods) {
        INFO("method=" << method_name(m));
        RawTile tile;
        init_tile(tile, 4, 4, 1, 32, SampleType::FLOATINGPOINT);
        fill_constant<float>(tile, -50.0f);

        Transform t;
        run_method(t, m, tile, 2, 2);

        const size_t n = sample_count<float>(tile);
        for (size_t i = 0; i < n; ++i) {
            const double v = static_cast<double>(samples<float>(tile)[i]);
            INFO("index " << i << " actual=" << v);
            CHECK(v < 0.0);
            CHECK(std::fabs(v - (-50.0)) <= 0.5);
        }
    }
}


TEST_CASE("invalid inputs are ignored") {
    Transform t;

    SUBCASE("zero source dimensions") {
        RawTile tile;
        tile.width = 0;
        tile.height = 0;
        tile.channels = 3;
        tile.bpc = 8;
        tile.sampleType = SampleType::FIXEDPOINT;
        tile.data = nullptr;
        tile.dataLength = 0;

        t.interpolate_bilinear(tile, 4, 4);

        CHECK(tile.data == nullptr);
        CHECK(tile.width == 0);
        CHECK(tile.height == 0);
    }

    SUBCASE("zero target dimensions") {
        RawTile tile;
        init_tile(tile, 8, 8, 3, 8);
        fill_constant<unsigned char>(tile, 100);
        void* before = tile.data;

        t.interpolate_bilinear(tile, 0, 0);

        CHECK(tile.data == before);
        CHECK(tile.width == 8);
        CHECK(tile.height == 8);
    }

    SUBCASE("zero channels") {
        RawTile tile;
        tile.width = 8;
        tile.height = 8;
        tile.channels = 0;
        tile.bpc = 8;
        tile.sampleType = SampleType::FIXEDPOINT;
        tile.data = nullptr;
        tile.dataLength = 0;

        t.interpolate_bilinear(tile, 4, 4);

        CHECK(tile.data == nullptr);
    }

    SUBCASE("null data pointer with non-zero dimensions") {
        RawTile tile;
        tile.width = 8;
        tile.height = 8;
        tile.channels = 3;
        tile.bpc = 8;
        tile.sampleType = SampleType::FIXEDPOINT;
        tile.data = nullptr;
        tile.dataLength = 0;

        t.interpolate_nearestneighbour(tile, 4, 4);
        CHECK(tile.data == nullptr);

        t.interpolate_bilinear(tile, 4, 4);
        CHECK(tile.data == nullptr);

        t.interpolate_bicubic(tile, 4, 4);
        CHECK(tile.data == nullptr);

        t.interpolate_lanczos2(tile, 4, 4);
        CHECK(tile.data == nullptr);

        t.interpolate_lanczos3(tile, 4, 4);
        CHECK(tile.data == nullptr);
    }
}


TEST_CASE("bicubic and Lanczos preserve a centred impulse symmetrically") {
    const Method methods[] = {
        Method::Bicubic, Method::Lanczos2, Method::Lanczos3
    };
    for (Method m : methods) {
        INFO("method=" << method_name(m));
        RawTile tile;
        init_tile(tile, 9, 1, 1, 8);
        fill_constant<unsigned char>(tile, 0);
        samples<unsigned char>(tile)[4] = 255;

        Transform t;
        run_method(t, m, tile, 18, 1);

        const unsigned char* out = samples<unsigned char>(tile);
        for (unsigned int i = 0; i < 18; ++i) {
            const long a = out[i];
            const long b = out[17 - i];
            INFO("i=" << i << " out[i]=" << a << " out[17-i]=" << b);
            CHECK(std::abs(a - b) <= 1);
        }
    }
}


#ifdef _OPENMP
TEST_CASE("output is independent of thread count") {
    const int old_threads = omp_get_max_threads();
    for (Method m : kMethods) {
        INFO("method=" << method_name(m));

        RawTile single;
        init_tile(single, 512, 512, 3, 8);
        fill_pattern<unsigned char>(single, 255);

        RawTile multi;
        init_tile(multi, 512, 512, 3, 8);
        std::memcpy(multi.data, single.data, single.dataLength);

        Transform t1, t2;
        omp_set_num_threads(1);
        run_method(t1, m, single, 371, 371);
        omp_set_num_threads(4);
        run_method(t2, m, multi, 371, 371);

        REQUIRE(single.dataLength == multi.dataLength);
        CHECK(std::memcmp(single.data, multi.data, single.dataLength) == 0);
    }
    omp_set_num_threads(old_threads);
}
#endif
