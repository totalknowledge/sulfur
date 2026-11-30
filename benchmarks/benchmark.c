#define _POSIX_C_SOURCE 200809L
#include "benchmarks/benchmark.h"

#include "benchmarks/raw_vulkan.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sulfur/device.h>
#include <time.h>
#include <unistd.h>

double bench_now_seconds(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1.0e-9;
}

uint64_t bench_splitmix64(uint64_t *state)
{
    uint64_t z = (*state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31U);
}

double bench_rand_unit(uint64_t *state)
{
    return (double)(bench_splitmix64(state) >> 11U) * (1.0 / 9007199254740992.0);
}

bool bench_mul_u64(uint64_t a, uint64_t b, uint64_t *out)
{
    if (a != 0U && b > UINT64_MAX / a) {
        return false;
    }
    *out = a * b;
    return true;
}

const char *bench_backend_name(bench_backend_id id)
{
    switch (id) {
        case BENCH_BACKEND_NATIVE_SINGLE: return "native-single";
        case BENCH_BACKEND_NATIVE_MULTI: return "native-multi";
        case BENCH_BACKEND_RAW_VULKAN: return "raw-vulkan";
        case BENCH_BACKEND_SULFUR_COMPUTE: return "sulfur-compute";
        case BENCH_BACKEND_SULFUR_MATH: return "sulfur-math";
        default: return "unknown";
    }
}

const char *bench_size_name(bench_size_preset size)
{
    switch (size) {
        case BENCH_SIZE_SMALL: return "small";
        case BENCH_SIZE_MEDIUM: return "medium";
        case BENCH_SIZE_LARGE: return "large";
        case BENCH_SIZE_EXTREME: return "extreme";
        default: return "unknown";
    }
}

const char *bench_precision_name(bench_precision prec)
{
    return prec == BENCH_PREC_FP64 ? "fp64" : "fp32";
}

const char *bench_sort_type_name(bench_sort_type t)
{
    switch (t) {
        case BENCH_SORT_U32: return "u32";
        case BENCH_SORT_U64: return "u64";
        case BENCH_SORT_F32: return "f32";
        case BENCH_SORT_F64: return "f64";
        default: return "unknown";
    }
}

const char *bench_sort_dist_name(bench_sort_dist d)
{
    switch (d) {
        case BENCH_DIST_UNIFORM: return "uniform";
        case BENCH_DIST_SORTED: return "sorted";
        case BENCH_DIST_REVERSE: return "reverse";
        case BENCH_DIST_DUPLICATES: return "duplicates";
        default: return "unknown";
    }
}

const char *bench_sort_algo_name(bench_sort_algo a)
{
    switch (a) {
        case BENCH_SORT_ALGO_AUTO: return "auto";
        case BENCH_SORT_ALGO_BITONIC: return "bitonic";
        case BENCH_SORT_ALGO_RADIX: return "radix";
        case BENCH_SORT_ALGO_RADIX4: return "radix4";
        default: return "unknown";
    }
}

static uint32_t default_thread_count(void)
{
    const long n = sysconf(_SC_NPROCESSORS_ONLN);
    return (n > 0 && n <= 1024) ? (uint32_t)n : 1U;
}

void bench_config_init(bench_config *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->size = BENCH_SIZE_MEDIUM;
    cfg->precision = BENCH_PREC_FP32;
    cfg->repeat = 5U;
    cfg->warmup = 1U;
    cfg->threads = default_thread_count();
    cfg->seed = 42ULL;
    cfg->gpu_index = -1;
    cfg->sort_type = BENCH_SORT_F32;
    cfg->sort_dist = BENCH_DIST_UNIFORM;
    cfg->fractal_min_x = -2.0;
    cfg->fractal_max_x = 1.0;
    cfg->fractal_min_y = -1.5;
    cfg->fractal_max_y = 1.5;
    for (uint32_t i = 0U; i < BENCH_BACKEND_COUNT; ++i) {
        cfg->backend_enabled[i] = true;
    }
}

static bool parse_u64(const char *s, uint64_t *out)
{
    if (s == NULL || *s == '\0' || *s == '-') {
        return false;
    }
    errno = 0;
    char *end = NULL;
    const unsigned long long val = strtoull(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0') {
        return false;
    }
    *out = (uint64_t)val;
    return true;
}

static bool parse_u32(const char *s, uint32_t *out)
{
    uint64_t v = 0U;
    if (!parse_u64(s, &v) || v > UINT32_MAX) {
        return false;
    }
    *out = (uint32_t)v;
    return true;
}

static bool parse_f64(const char *s, double *out)
{
    if (s == NULL || *s == '\0') {
        return false;
    }
    errno = 0;
    char *end = NULL;
    const double val = strtod(s, &end);
    if (errno != 0 || end == s || *end != '\0' || !isfinite(val)) {
        return false;
    }
    *out = val;
    return true;
}

static bool parse_backend_name(const char *s, bench_backend_id *out)
{
    for (uint32_t i = 0U; i < BENCH_BACKEND_COUNT; ++i) {
        if (strcmp(s, bench_backend_name((bench_backend_id)i)) == 0) {
            *out = (bench_backend_id)i;
            return true;
        }
    }
    return false;
}

bool bench_parse_args(int argc, char **argv, bench_config *cfg, char *err, size_t err_size)
{
    bench_config_init(cfg);
    for (int i = 1; i < argc; ++i) {
        const char *arg = argv[i];
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            cfg->help_only = true;
            return true;
        }
        if (strcmp(arg, "--list") == 0) {
            cfg->list_only = true;
            return true;
        }
        if (arg[0] != '-') {
            if (bench_registry_find(arg) == NULL) {
                snprintf(err, err_size, "unknown benchmark '%s' (use --list)", arg);
                return false;
            }
            if (cfg->selected_count >= BENCH_MAX_SELECTED) {
                snprintf(err, err_size, "too many benchmarks selected");
                return false;
            }
            cfg->selected[cfg->selected_count++] = arg;
            continue;
        }
        if (i + 1 >= argc) {
            snprintf(err, err_size, "missing value for option '%s'", arg);
            return false;
        }
        const char *val = argv[++i];
        if (strcmp(arg, "--size") == 0) {
            if (strcmp(val, "small") == 0) {
                cfg->size = BENCH_SIZE_SMALL;
            } else if (strcmp(val, "medium") == 0) {
                cfg->size = BENCH_SIZE_MEDIUM;
            } else if (strcmp(val, "large") == 0) {
                cfg->size = BENCH_SIZE_LARGE;
            } else if (strcmp(val, "extreme") == 0) {
                cfg->size = BENCH_SIZE_EXTREME;
            } else {
                snprintf(err, err_size, "invalid --size '%s' (small|medium|large|extreme)", val);
                return false;
            }
        } else if (strcmp(arg, "--precision") == 0) {
            if (strcmp(val, "fp32") == 0) {
                cfg->precision = BENCH_PREC_FP32;
            } else if (strcmp(val, "fp64") == 0) {
                cfg->precision = BENCH_PREC_FP64;
            } else {
                snprintf(err, err_size, "invalid --precision '%s' (fp32|fp64)", val);
                return false;
            }
        } else if (strcmp(arg, "--repeat") == 0) {
            if (!parse_u32(val, &cfg->repeat) || cfg->repeat == 0U) {
                snprintf(err, err_size, "invalid --repeat '%s' (must be >= 1)", val);
                return false;
            }
        } else if (strcmp(arg, "--warmup") == 0) {
            if (!parse_u32(val, &cfg->warmup)) {
                snprintf(err, err_size, "invalid --warmup '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--threads") == 0) {
            if (!parse_u32(val, &cfg->threads) || cfg->threads == 0U) {
                snprintf(err, err_size, "invalid --threads '%s' (must be >= 1)", val);
                return false;
            }
        } else if (strcmp(arg, "--seed") == 0) {
            if (!parse_u64(val, &cfg->seed)) {
                snprintf(err, err_size, "invalid --seed '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--gpu") == 0) {
            uint32_t g = 0U;
            if (!parse_u32(val, &g) || g > INT32_MAX) {
                snprintf(err, err_size, "invalid --gpu '%s'", val);
                return false;
            }
            cfg->gpu_index = (int32_t)g;
        } else if (strcmp(arg, "--backend") == 0) {
            if (!cfg->backend_explicit) {
                for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
                    cfg->backend_enabled[b] = false;
                }
                cfg->backend_explicit = true;
            }
            if (strcmp(val, "all") == 0) {
                for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
                    cfg->backend_enabled[b] = true;
                }
            } else {
                bench_backend_id bid = BENCH_BACKEND_NATIVE_SINGLE;
                if (!parse_backend_name(val, &bid)) {
                    snprintf(err, err_size, "unknown --backend '%s'", val);
                    return false;
                }
                cfg->backend_enabled[bid] = true;
            }
        } else if (strcmp(arg, "--json") == 0) {
            cfg->json_path = val;
        } else if (strcmp(arg, "--m") == 0) {
            if (!parse_u64(val, &cfg->mat_m) || cfg->mat_m == 0U) {
                snprintf(err, err_size, "invalid --m '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--k") == 0) {
            if (!parse_u64(val, &cfg->mat_k) || cfg->mat_k == 0U) {
                snprintf(err, err_size, "invalid --k '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--n") == 0) {
            if (!parse_u64(val, &cfg->mat_n) || cfg->mat_n == 0U) {
                snprintf(err, err_size, "invalid --n '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--bodies") == 0) {
            if (!parse_u64(val, &cfg->gravity_bodies) || cfg->gravity_bodies == 0U) {
                snprintf(err, err_size, "invalid --bodies '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--steps") == 0) {
            uint32_t s = 0U;
            if (!parse_u32(val, &s) || s == 0U) {
                snprintf(err, err_size, "invalid --steps '%s'", val);
                return false;
            }
            cfg->gravity_steps = s;
            cfg->mc_steps = s;
        } else if (strcmp(arg, "--rays") == 0) {
            if (!parse_u64(val, &cfg->intersect_rays) || cfg->intersect_rays == 0U) {
                snprintf(err, err_size, "invalid --rays '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--triangles") == 0) {
            if (!parse_u32(val, &cfg->intersect_triangles) || cfg->intersect_triangles == 0U) {
                snprintf(err, err_size, "invalid --triangles '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--spheres") == 0) {
            if (!parse_u32(val, &cfg->sphere_count) || cfg->sphere_count == 0U) {
                snprintf(err, err_size, "invalid --spheres '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--points") == 0) {
            if (!parse_u32(val, &cfg->nearest_points) || cfg->nearest_points == 0U) {
                snprintf(err, err_size, "invalid --points '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--queries") == 0) {
            if (!parse_u64(val, &cfg->nearest_queries) || cfg->nearest_queries == 0U) {
                snprintf(err, err_size, "invalid --queries '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--intervals") == 0) {
            if (!parse_u64(val, &cfg->integrate_intervals) || cfg->integrate_intervals == 0U) {
                snprintf(err, err_size, "invalid --intervals '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--trials") == 0) {
            if (!parse_u64(val, &cfg->mc_trials) || cfg->mc_trials == 0U) {
                snprintf(err, err_size, "invalid --trials '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--elements") == 0) {
            if (!parse_u64(val, &cfg->sort_elements) || cfg->sort_elements == 0U) {
                snprintf(err, err_size, "invalid --elements '%s'", val);
                return false;
            }
            cfg->reduction_elements = cfg->sort_elements;
        } else if (strcmp(arg, "--reduce-op") == 0) {
            if (strcmp(val, "sum") == 0) cfg->reduction_op = BENCH_REDUCE_SUM;
            else if (strcmp(val, "min") == 0) cfg->reduction_op = BENCH_REDUCE_MIN;
            else if (strcmp(val, "max") == 0) cfg->reduction_op = BENCH_REDUCE_MAX;
            else if (strcmp(val, "dot") == 0) cfg->reduction_op = BENCH_REDUCE_DOT;
            else {
                snprintf(err, err_size, "invalid --reduce-op '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--type") == 0) {
            cfg->sort_type_explicit = true;
            if (strcmp(val, "u32") == 0) {
                cfg->sort_type = BENCH_SORT_U32;
            } else if (strcmp(val, "u64") == 0) {
                cfg->sort_type = BENCH_SORT_U64;
            } else if (strcmp(val, "f32") == 0) {
                cfg->sort_type = BENCH_SORT_F32;
            } else if (strcmp(val, "f64") == 0) {
                cfg->sort_type = BENCH_SORT_F64;
            } else {
                snprintf(err, err_size, "invalid --type '%s' (u32|u64|f32|f64)", val);
                return false;
            }
        } else if (strcmp(arg, "--dist") == 0) {
            if (strcmp(val, "uniform") == 0) {
                cfg->sort_dist = BENCH_DIST_UNIFORM;
            } else if (strcmp(val, "sorted") == 0) {
                cfg->sort_dist = BENCH_DIST_SORTED;
            } else if (strcmp(val, "reverse") == 0) {
                cfg->sort_dist = BENCH_DIST_REVERSE;
            } else if (strcmp(val, "duplicates") == 0) {
                cfg->sort_dist = BENCH_DIST_DUPLICATES;
            } else {
                snprintf(err, err_size, "invalid --dist '%s' (uniform|sorted|reverse|duplicates)",
                         val);
                return false;
            }
        } else if (strcmp(arg, "--sort-algo") == 0) {
            if (strcmp(val, "auto") == 0) {
                cfg->sort_algo = BENCH_SORT_ALGO_AUTO;
            } else if (strcmp(val, "bitonic") == 0) {
                cfg->sort_algo = BENCH_SORT_ALGO_BITONIC;
            } else if (strcmp(val, "radix") == 0) {
                cfg->sort_algo = BENCH_SORT_ALGO_RADIX;
            } else if (strcmp(val, "radix4") == 0) {
                cfg->sort_algo = BENCH_SORT_ALGO_RADIX4;
            } else {
                snprintf(err, err_size,
                         "invalid --sort-algo '%s' (auto|bitonic|radix|radix4)", val);
                return false;
            }
        } else if (strcmp(arg, "--width") == 0) {
            if (!parse_u32(val, &cfg->conv_width) || cfg->conv_width == 0U) {
                snprintf(err, err_size, "invalid --width '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--height") == 0) {
            if (!parse_u32(val, &cfg->conv_height) || cfg->conv_height == 0U) {
                snprintf(err, err_size, "invalid --height '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--radius") == 0) {
            if (!parse_u32(val, &cfg->conv_radius) || cfg->conv_radius > 512U) {
                snprintf(err, err_size, "invalid --radius '%s' (0..512)", val);
                return false;
            }
            cfg->conv_radius_explicit = true;
        } else if (strcmp(arg, "--sigma") == 0) {
            if (!parse_f64(val, &cfg->conv_sigma) || cfg->conv_sigma <= 0.0) {
                snprintf(err, err_size, "invalid --sigma '%s' (> 0)", val);
                return false;
            }
        } else if (strcmp(arg, "--passes") == 0) {
            if (!parse_u32(val, &cfg->conv_passes) || cfg->conv_passes == 0U) {
                snprintf(err, err_size, "invalid --passes '%s' (>= 1)", val);
                return false;
            }
        } else if (strcmp(arg, "--iterations") == 0) {
            if (!parse_u32(val, &cfg->fractal_iterations) || cfg->fractal_iterations == 0U) {
                snprintf(err, err_size, "invalid --iterations '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--min-x") == 0) {
            if (!parse_f64(val, &cfg->fractal_min_x)) return false;
        } else if (strcmp(arg, "--max-x") == 0) {
            if (!parse_f64(val, &cfg->fractal_max_x)) return false;
        } else if (strcmp(arg, "--min-y") == 0) {
            if (!parse_f64(val, &cfg->fractal_min_y)) return false;
        } else if (strcmp(arg, "--max-y") == 0) {
            if (!parse_f64(val, &cfg->fractal_max_y)) return false;
        } else if (strcmp(arg, "--nrhs") == 0) {
            if (!parse_u64(val, &cfg->linear_nrhs) || cfg->linear_nrhs == 0U) return false;
        } else if (strcmp(arg, "--charges") == 0) {
            if (!parse_u32(val, &cfg->electrostatic_charges) ||
                cfg->electrostatic_charges == 0U) return false;
        } else if (strcmp(arg, "--observations") == 0) {
            if (!parse_u64(val, &cfg->electrostatic_obs) || cfg->electrostatic_obs == 0U)
                return false;
        } else if (strcmp(arg, "--softening") == 0) {
            if (!parse_f64(val, &cfg->softening) || cfg->softening < 0.0) return false;
        } else if (strcmp(arg, "--heat-bc") == 0) {
            if (strcmp(val, "dirichlet") == 0) cfg->heat_bc = 0U;
            else if (strcmp(val, "neumann") == 0) cfg->heat_bc = 1U;
            else {
                snprintf(err, err_size, "invalid --heat-bc '%s'", val);
                return false;
            }
        } else if (strcmp(arg, "--collision-objects") == 0) {
            if (!parse_u32(val, &cfg->collision_objects) || cfg->collision_objects == 0U)
                return false;
        } else if (strcmp(arg, "--collision-dist") == 0) {
            if (!parse_u32(val, &cfg->collision_dist) || cfg->collision_dist > 2U)
                return false;
        } else if (strcmp(arg, "--sdf-dim") == 0) {
            if (!parse_u32(val, &cfg->sdf_dim) || cfg->sdf_dim == 0U) return false;
        } else if (strcmp(arg, "--sdf-primitives") == 0) {
            if (!parse_u32(val, &cfg->sdf_primitives) || cfg->sdf_primitives == 0U)
                return false;
        } else if (strcmp(arg, "--fft-length") == 0) {
            if (!parse_u64(val, &cfg->fft_length) || cfg->fft_length == 0U) return false;
        } else if (strcmp(arg, "--fft-batch") == 0) {
            if (!parse_u64(val, &cfg->fft_batch) || cfg->fft_batch == 0U) return false;
        } else if (strcmp(arg, "--trajectories") == 0) {
            if (!parse_u64(val, &cfg->ode_trajectories) || cfg->ode_trajectories == 0U)
                return false;
        } else if (strcmp(arg, "--ode-steps") == 0) {
            if (!parse_u32(val, &cfg->ode_steps) || cfg->ode_steps == 0U) return false;
        } else if (strcmp(arg, "--ode-system") == 0) {
            if (!parse_u32(val, &cfg->ode_system) || cfg->ode_system > 3U) return false;
        } else if (strcmp(arg, "--kmeans-points") == 0) {
            if (!parse_u64(val, &cfg->kmeans_points) || cfg->kmeans_points == 0U)
                return false;
        } else if (strcmp(arg, "--kmeans-dim") == 0) {
            if (!parse_u32(val, &cfg->kmeans_dim) || cfg->kmeans_dim == 0U) return false;
        } else if (strcmp(arg, "--clusters") == 0) {
            if (!parse_u32(val, &cfg->kmeans_clusters) || cfg->kmeans_clusters == 0U)
                return false;
        } else if (strcmp(arg, "--max-iter") == 0) {
            if (!parse_u32(val, &cfg->kmeans_max_iter) || cfg->kmeans_max_iter == 0U)
                return false;
        } else if (strcmp(arg, "--bins") == 0) {
            if (!parse_u32(val, &cfg->hist_bins) || cfg->hist_bins == 0U) return false;
        } else if (strcmp(arg, "--hist-dist") == 0) {
            if (!parse_u32(val, &cfg->hist_dist) || cfg->hist_dist > 2U) return false;
        } else if (strcmp(arg, "--data-type") == 0) {
            cfg->data_type_explicit = true;
            if (strcmp(val, "i32") == 0) cfg->data_type = SULFUR_MATH_I32;
            else if (strcmp(val, "u32") == 0) cfg->data_type = SULFUR_MATH_U32;
            else if (strcmp(val, "i64") == 0) cfg->data_type = SULFUR_MATH_I64;
            else if (strcmp(val, "u64") == 0) cfg->data_type = SULFUR_MATH_U64;
            else if (strcmp(val, "f32") == 0) cfg->data_type = SULFUR_MATH_F32;
            else if (strcmp(val, "f64") == 0) cfg->data_type = SULFUR_MATH_F64;
            else {
                snprintf(err, err_size,
                         "invalid --data-type '%s' (f32|f64|i32|u32|i64|u64)", val);
                return false;
            }
        } else if (strcmp(arg, "--operation") == 0) {
            cfg->operation = val;
        } else if (strcmp(arg, "--in-place") == 0) {
            uint32_t enabled = 0U;
            if (!parse_u32(val, &enabled) || enabled > 1U) return false;
            cfg->in_place = enabled != 0U;
        } else if (strcmp(arg, "--density") == 0) {
            if (!parse_u32(val, &cfg->compact_density) || cfg->compact_density > 100U)
                return false;
            cfg->compact_density_explicit = true;
        } else if (strcmp(arg, "--messages") == 0) {
            if (!parse_u64(val, &cfg->sha256_messages) || cfg->sha256_messages == 0U)
                return false;
        } else if (strcmp(arg, "--message-length") == 0) {
            if (!parse_u32(val, &cfg->sha256_msg_len)) return false;
        } else if (strcmp(arg, "--fir-length") == 0) {
            if (!parse_u64(val, &cfg->fir_length) || cfg->fir_length == 0U) return false;
        } else if (strcmp(arg, "--taps") == 0) {
            if (!parse_u32(val, &cfg->fir_taps) || cfg->fir_taps == 0U) return false;
        } else if (strcmp(arg, "--fir-batch") == 0) {
            if (!parse_u32(val, &cfg->fir_batch) || cfg->fir_batch == 0U) return false;
        } else if (strcmp(arg, "--fir-filter") == 0) {
            if (!parse_u32(val, &cfg->fir_filter) || cfg->fir_filter > 2U) return false;
        } else if (strcmp(arg, "--block-size") == 0) {
            if (!parse_u32(val, &cfg->dct_block_size) || cfg->dct_block_size == 0U)
                return false;
        } else {
            snprintf(err, err_size, "unknown option '%s' (use --help)", arg);
            return false;
        }
    }
    if (!cfg->sort_type_explicit) {
        cfg->sort_type = cfg->precision == BENCH_PREC_FP64 ? BENCH_SORT_F64 : BENCH_SORT_F32;
    }
    if (!(cfg->fractal_max_x > cfg->fractal_min_x) ||
        !(cfg->fractal_max_y > cfg->fractal_min_y)) {
        snprintf(err, err_size, "invalid Mandelbrot coordinate bounds");
        return false;
    }
    return true;
}

static int cmp_double(const void *a, const void *b)
{
    const double da = *(const double *)a;
    const double db = *(const double *)b;
    return (da > db) - (da < db);
}

static double median_of(double *arr, uint32_t count)
{
    if (count == 0U) {
        return 0.0;
    }
    qsort(arr, count, sizeof(double), cmp_double);
    if ((count & 1U) != 0U) {
        return arr[count / 2U];
    }
    return 0.5 * (arr[count / 2U - 1U] + arr[count / 2U]);
}

void bench_compute_stats(const bench_run_timing *samples, uint32_t count,
                         double primary_work, double secondary_work, bench_stats *out)
{
    memset(out, 0, sizeof(*out));
    if (samples == NULL || count == 0U) {
        return;
    }
    double *totals = malloc(count * sizeof(double));
    double *uploads = malloc(count * sizeof(double));
    double *chosts = malloc(count * sizeof(double));
    double *cdevs = malloc(count * sizeof(double));
    double *reads = malloc(count * sizeof(double));
    if (totals == NULL || uploads == NULL || chosts == NULL || cdevs == NULL || reads == NULL) {
        free(totals);
        free(uploads);
        free(chosts);
        free(cdevs);
        free(reads);
        return;
    }
    double sum = 0.0;
    double mn = samples[0].total_s;
    double mx = samples[0].total_s;
    uint32_t dev_count = 0U;
    for (uint32_t i = 0U; i < count; ++i) {
        const double t = samples[i].total_s;
        totals[i] = t;
        uploads[i] = samples[i].upload_s;
        chosts[i] = samples[i].compute_host_s;
        reads[i] = samples[i].readback_s;
        if (samples[i].has_device_time) {
            cdevs[dev_count++] = samples[i].compute_device_s;
        }
        sum += t;
        if (t < mn) {
            mn = t;
        }
        if (t > mx) {
            mx = t;
        }
    }
    const double mean = sum / (double)count;
    double var = 0.0;
    for (uint32_t i = 0U; i < count; ++i) {
        const double d = samples[i].total_s - mean;
        var += d * d;
    }
    const double stddev = count > 1U ? sqrt(var / (double)(count - 1U)) : 0.0;

    out->first_s = samples[0].total_s;
    out->min_s = mn;
    out->max_s = mx;
    out->median_s = median_of(totals, count);
    out->mean_s = mean;
    out->stddev_s = stddev;
    out->median_upload_s = median_of(uploads, count);
    out->median_compute_host_s = median_of(chosts, count);
    out->median_readback_s = median_of(reads, count);
    out->has_device_time = dev_count > 0U;
    out->median_compute_device_s = dev_count > 0U ? median_of(cdevs, dev_count) : 0.0;
    if (out->median_s > 0.0) {
        out->primary_throughput = primary_work / out->median_s;
        out->secondary_throughput = secondary_work / out->median_s;
    }
    free(totals);
    free(uploads);
    free(chosts);
    free(cdevs);
    free(reads);
}

void bench_apply_sulfur_diag(sulfur_math_context *ctx, bench_run_timing *timing)
{
    if (ctx == NULL || timing == NULL) {
        return;
    }
    if (sulfur_math_last_diagnostics(ctx, &timing->sulfur_diag) != SULFUR_STATUS_SUCCESS) {
        return;
    }
    timing->has_sulfur_diag = true;
    if (timing->sulfur_diag.path == SULFUR_MATH_EXECUTION_SCHEDULED) {
        timing->upload_s = timing->sulfur_diag.upload_seconds;
        timing->compute_host_s = timing->sulfur_diag.compute_host_seconds;
        timing->readback_s = timing->sulfur_diag.readback_seconds;
        if (timing->sulfur_diag.compute_device_seconds > 0.0) {
            timing->compute_device_s = timing->sulfur_diag.compute_device_seconds;
            timing->has_device_time = true;
        }
    }
}

double bench_workload_score(const bench_backend_result *result)
{
    if (result == NULL || !result->executed || !result->verify.passed ||
        !isfinite(result->stats.mean_s) || result->stats.mean_s < 0.0) {
        return 0.0;
    }
    return fmax(1.0, 1000.0 - result->stats.mean_s * 1000.0);
}

void bench_score_accumulate(bench_score_totals *totals,
                            const bench_backend_result *result)
{
    if (totals == NULL || result == NULL) {
        return;
    }
    double score = bench_workload_score(result);
    if (score > 0.0) {
        ++totals->verified;
        totals->score += score;
        totals->total_mean_ms += result->stats.mean_s * 1000.0;
        if (score == 1.0) {
            ++totals->floor_count;
        }
    } else if (result->executed ||
               strncmp(result->skip_reason, "prepare failed", 14U) == 0 ||
               strncmp(result->skip_reason, "warm-up failed", 14U) == 0 ||
               strncmp(result->skip_reason, "run ", 4U) == 0) {
        ++totals->failed;
    } else {
        ++totals->skipped;
    }
}

bool bench_common_verified(const bench_backend_result results[BENCH_BACKEND_COUNT],
                           const bool enabled[BENCH_BACKEND_COUNT])
{
    if (results == NULL || enabled == NULL) {
        return false;
    }
    bool any_enabled = false;
    for (uint32_t i = 0U; i < BENCH_BACKEND_COUNT; ++i) {
        if (enabled[i]) {
            any_enabled = true;
            if (bench_workload_score(&results[i]) == 0.0) {
                return false;
            }
        }
    }
    return any_enabled;
}

uint32_t bench_registry_count(void)
{
    return 58U;
}

const bench_descriptor *bench_registry_get(uint32_t index)
{
    switch (index) {
        case 0U: return bench_matrix_descriptor();
        case 1U: return bench_gravity_descriptor();
        case 2U: return bench_intersection_descriptor();
        case 3U: return bench_integration_descriptor();
        case 4U: return bench_monte_carlo_descriptor();
        case 5U: return bench_sorting_descriptor();
        case 6U: return bench_convolution_descriptor();
        case 7U: return bench_ray_sphere_descriptor();
        case 8U: return bench_nearest_descriptor();
        case 9U: return bench_reduction_descriptor();
        case 10U: return bench_mandelbrot_descriptor();
        case 11U: return bench_solar_descriptor();
        case 12U: return bench_linear_solve_descriptor();
        case 13U: return bench_cholesky_descriptor();
        case 14U: return bench_electrostatic_descriptor();
        case 15U: return bench_heat_diffusion_descriptor();
        case 16U: return bench_collision_descriptor();
        case 17U: return bench_distance_field_descriptor();
        case 18U: return bench_fft_descriptor();
        case 19U: return bench_runge_kutta_descriptor();
        case 20U: return bench_kmeans_descriptor();
        case 21U: return bench_histogram_descriptor();
        case 22U: return bench_compaction_descriptor();
        case 23U: return bench_sha256_descriptor();
        case 24U: return bench_fir_descriptor();
        case 25U: return bench_dct_descriptor();
        case 26U: return bench_array_float_descriptor();
        case 27U: return bench_array_integer_descriptor();
        case 28U: return bench_scalar_math_descriptor();
        case 29U: return bench_descriptive_float_descriptor();
        case 30U: return bench_descriptive_integer_descriptor();
        case 31U: return bench_primitive_box_descriptor();
        case 32U: return bench_primitive_sphere_descriptor();
        case 33U: return bench_primitive_cylinder_descriptor();
        case 34U: return bench_primitive_torus_descriptor();
        case 35U: return bench_primitive_capsule_descriptor();
        case 36U: return bench_primitive_elevation_descriptor();
        case 37U: return bench_coordinate_single_descriptor();
        case 38U: return bench_coordinate_cartesian_descriptor();
        case 39U: return bench_coordinate_spherical_descriptor();
        case 40U: return bench_coordinate_geodetic_descriptor();
        case 41U: return bench_coordinate_mixed_descriptor();
        case 42U: return bench_coordinate_custom_descriptor();
        case 43U: return bench_coordinate_frames_descriptor();
        case 44U: return bench_coordinate_static_scene_descriptor();
        case 45U: return bench_coordinate_dynamic_scene_descriptor();
        case 46U: return bench_coordinate_moving_descriptor();
        case 47U: return bench_coordinate_full_scene_descriptor();
        case 48U: return bench_native_vector_descriptor();
        case 49U: return bench_native_fixed_matrix_descriptor();
        case 50U: return bench_native_inverse_descriptor();
        case 51U: return bench_native_quaternion_descriptor();
        case 52U: return bench_native_normals_descriptor();
        case 53U: return bench_scene_machinery_descriptor();
        case 54U: return bench_scene_buildings_descriptor();
        case 55U: return bench_scene_deep_descriptor();
        case 56U: return bench_scene_mixed_descriptor();
        case 57U: return bench_scene_animated_descriptor();
        default: return NULL;
    }
}

const bench_descriptor *bench_registry_find(const char *name)
{
    if (name == NULL) {
        return NULL;
    }
    const uint32_t count = bench_registry_count();
    for (uint32_t i = 0U; i < count; ++i) {
        const bench_descriptor *desc = bench_registry_get(i);
        if (desc != NULL && strcmp(desc->name, name) == 0) {
            return desc;
        }
    }
    return NULL;
}

static void print_usage(void)
{
    puts("Sulfur Computational Benchmark Suite");
    puts("Usage: benchmark [options] [benchmark ...]");
    puts("");
    puts("General options:");
    puts("  --list                     List available benchmarks and exit");
    puts("  --help, -h                 Show this help message and exit");
    puts("  --size <preset>            small | medium (default) | large | extreme");
    puts("  --precision <prec>         fp32 (default) | fp64");
    puts("  --repeat <n>               Measured iterations per backend (default: 5)");
    puts("  --warmup <n>               Warm-up iterations per backend (default: 1)");
    puts("  --backend <name>           Repeatable: native-single | native-multi |");
    puts("                             raw-vulkan | sulfur-compute | sulfur-math | all");
    puts("  --threads <n>              Worker threads for native-multi (default: online cores)");
    puts("  --seed <n>                 Deterministic RNG seed (default: 42)");
    puts("  --gpu <index>              Vulkan GPU index for raw-vulkan and sulfur-compute");
    puts("  --json <path>              Write structured JSON report to file");
    puts("");
    puts("Benchmark-specific options:");
    puts("  matrix:        --m <n> --k <n> --n <n>");
    puts("  gravity:       --bodies <n> --steps <n>");
    puts("  solar:         --bodies <n> --steps <n>");
    puts("  intersection:  --rays <n> --triangles <n>");
    puts("  ray-sphere:    --rays <n> --spheres <n>");
    puts("  nearest:       --points <n> --queries <n>");
    puts("  reduction:     --elements <n> --reduce-op <sum|min|max|dot>");
    puts("  mandelbrot:    --width <n> --height <n> --iterations <n>");
    puts("                 --min-x <f> --max-x <f> --min-y <f> --max-y <f>");
    puts("  integration:   --intervals <n>");
    puts("  monte-carlo:   --trials <n> --steps <n>");
    puts("  sorting:       --elements <n> --type <u32|u64|f32|f64>");
    puts("                 --dist <uniform|sorted|reverse|duplicates>");
    puts("                 --sort-algo <auto|bitonic|radix|radix4>");
    puts("  convolution:   --width <n> --height <n> --radius <n> --sigma <f> --passes <n>");
    puts("  linear-solve:  --m <n> --nrhs <n>");
    puts("  electrostatic: --charges <n> --observations <n> --softening <f>");
    puts("  heat-diffusion: --width <n> --height <n> --steps <n> --heat-bc <dirichlet|neumann>");
    puts("  collision:     --collision-objects <n> --collision-dist <0|1|2>");
    puts("  distance-field: --sdf-dim <n> --sdf-primitives <n>");
    puts("  fft:           --fft-length <power-of-two> --fft-batch <n>");
    puts("  runge-kutta:   --trajectories <n> --ode-steps <n> --ode-system <0..3>");
    puts("  k-means:       --kmeans-points <n> --kmeans-dim <n> --clusters <n> --max-iter <n>");
    puts("  histogram:     --elements <n> --bins <n> --hist-dist <0..2> --data-type <type>");
    puts("  compaction:    --elements <n> --density <0..100> --data-type <type>");
    puts("  sha256:        --messages <n> --message-length <n>");
    puts("  fir:           --fir-length <n> --taps <n> --fir-batch <n> --fir-filter <0..2>");
    puts("  dct:           --width <n> --height <n> --block-size <n>");
    puts("  array-float:   --elements <n> --operation <add|sub|mul|div|neg|abs|min|max|");
    puts("                 scale|add-scalar|scalar-div|clamp|lerp> --in-place <0|1>");
    puts("  array-integer: --elements <n> --data-type <i32|u32|i64|u64>");
    puts("                 --operation <add|sub|mul|div> --in-place <0|1>");
    puts("  scalar-math:   --elements <n> --data-type <f32|f64|i32|u32|i64|u64>");
    puts("                 --operation <abs|min|max|clamp|lerp|approx|deg-to-rad|");
    puts("                 rad-to-deg|wrap-angle> (type restrictions apply)");
    puts("  descriptive-float: --elements <n> --operation <mean|product|sum|min|max>");
    puts("  descriptive-integer: --elements <n> --data-type <i32|u32|i64|u64>");
    puts("                 --operation <sum|min|max>");
}

static void print_list(void)
{
    puts("Available Sulfur benchmarks:");
    puts("------------------------------------------------------------------------------");
    const uint32_t count = bench_registry_count();
    for (uint32_t i = 0U; i < count; ++i) {
        const bench_descriptor *d = bench_registry_get(i);
        printf("  %-14s %-22s %s\n", d->name, d->discipline, d->title);
        printf("                 Sizes: %s\n", d->size_summary);
    }
}

static void read_cpu_model(char *out, size_t out_size)
{
    snprintf(out, out_size, "Unknown CPU");
    FILE *fp = fopen("/proc/cpuinfo", "r");
    if (fp == NULL) {
        return;
    }
    char line[256];
    while (fgets(line, sizeof(line), fp) != NULL) {
        if (strncmp(line, "model name", 10U) == 0) {
            const char *colon = strchr(line, ':');
            if (colon != NULL) {
                ++colon;
                while (*colon == ' ' || *colon == '\t') {
                    ++colon;
                }
                size_t len = strlen(colon);
                while (len > 0U && (colon[len - 1U] == '\n' || colon[len - 1U] == '\r')) {
                    --len;
                }
                if (len >= out_size) {
                    len = out_size - 1U;
                }
                memcpy(out, colon, len);
                out[len] = '\0';
                break;
            }
        }
    }
    fclose(fp);
}

static const char *compiler_string(void)
{
#if defined(__clang__)
    return "Clang " __clang_version__;
#elif defined(__GNUC__)
    return "GCC " __VERSION__;
#else
    return "Unknown C compiler";
#endif
}

static const char *build_mode_string(void)
{
#if defined(NDEBUG)
    return "optimized (NDEBUG)";
#else
    return "non-release (assertions enabled)";
#endif
}

static void print_system_banner(const bench_config *cfg)
{
    char cpu[128];
    read_cpu_model(cpu, sizeof(cpu));
    puts("==============================================================================");
    puts("Sulfur Computational Benchmark Suite");
    puts("==============================================================================");
    printf("CPU:        %s (%u threads configured, %u online)\n",
           cpu, cfg->threads, default_thread_count());
    printf("Compiler:   %s | Build: %s\n", compiler_string(), build_mode_string());
    printf("Config:     size=%s precision=%s warmup=%u repeat=%u seed=%llu\n",
           bench_size_name(cfg->size), bench_precision_name(cfg->precision),
           cfg->warmup, cfg->repeat, (unsigned long long)cfg->seed);

    raw_vk_device_info vk_devs[16];
    const uint32_t vk_count = raw_vk_enumerate_devices(vk_devs, 16U);
    const int32_t sel_gpu = cfg->gpu_index >= 0 ? cfg->gpu_index : raw_vk_default_gpu_index();
    printf("Vulkan:     %u physical device(s) discovered (selected --gpu=%d for raw-vulkan/sulfur-compute)\n",
           vk_count, sel_gpu);
    for (uint32_t i = 0U; i < vk_count && i < 16U; ++i) {
        printf("  [%u] %s | VRAM=%.2f GiB | FP64=%s | Timestamps=%s%s\n",
               vk_devs[i].index, vk_devs[i].name,
               (double)vk_devs[i].device_local_bytes / (1024.0 * 1024.0 * 1024.0),
               vk_devs[i].supports_fp64 ? "yes" : "no",
               vk_devs[i].supports_timestamps ? "yes" : "no",
               (int32_t)vk_devs[i].index == sel_gpu ? "  <-- selected" : "");
    }
    sulfur_device_context *sctx = NULL;
    if (sulfur_device_init(&sctx) == SULFUR_STATUS_SUCCESS) {
        size_t scount = 0U;
        if (sulfur_device_count(sctx, &scount) == SULFUR_STATUS_SUCCESS) {
            printf("Sulfur:     %zu compute device(s) available for automatic scheduling\n", scount);
            for (size_t i = 0U; i < scount; ++i) {
                sulfur_device_info sinfo = {0};
                if (sulfur_device_get(sctx, i, &sinfo) == SULFUR_STATUS_SUCCESS) {
                    printf("  [%zu] %s | SG=%s(%u) CoopMat=%s(%u) RayQuery=%s IntDot=%s\n",
                           i, sinfo.name,
                           sinfo.capabilities.subgroup_arithmetic && sinfo.capabilities.subgroup_compute
                               ? "yes" : "no",
                           sinfo.specialized.subgroup_size,
                           sinfo.capabilities.cooperative_matrix ? "yes" : "no",
                           sinfo.specialized.coop_matrix_mode_count,
                           sinfo.capabilities.ray_query ? "yes" : "no",
                           sinfo.capabilities.integer_dot_product ? "yes" : "no");
                }
            }
        }
        sulfur_device_destroy(sctx);
    }
    puts("==============================================================================");
}

static void format_bytes(uint64_t bytes, char *out, size_t out_size)
{
    if (bytes >= (1024ULL * 1024ULL * 1024ULL)) {
        snprintf(out, out_size, "%.2f GiB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= (1024ULL * 1024ULL)) {
        snprintf(out, out_size, "%.2f MiB", (double)bytes / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        snprintf(out, out_size, "%.2f KiB", (double)bytes / 1024.0);
    } else {
        snprintf(out, out_size, "%llu B", (unsigned long long)bytes);
    }
}

static void print_benchmark_report(const bench_descriptor *desc,
                                   const bench_workload_info *info,
                                   const bench_backend_result results[BENCH_BACKEND_COUNT],
                                   const bench_config *cfg)
{
    char in_mem[32];
    char out_mem[32];
    format_bytes(info->input_host_bytes, in_mem, sizeof(in_mem));
    format_bytes(info->output_host_bytes, out_mem, sizeof(out_mem));

    printf("\n[%s] %s (%s)\n", desc->name, desc->title, desc->discipline);
    printf("Workload:   %s | Precision: %s | Input: %s | Output: %s\n",
           info->description, info->precision_label, in_mem, out_mem);
    puts("----------------------------------------------------------------------------------------------------");
    printf("%-15s %9s %9s %9s %9s %13s %9s %9s %7s\n",
           "Backend", "Median ms", "Min ms", "Mean ms", "Std ms",
           info->primary_unit, "vs CPU1", "vs RawVK", "Verify");
    puts("----------------------------------------------------------------------------------------------------");

    const double base_cpu = (results[BENCH_BACKEND_NATIVE_SINGLE].executed &&
                             results[BENCH_BACKEND_NATIVE_SINGLE].verify.passed)
        ? results[BENCH_BACKEND_NATIVE_SINGLE].stats.median_s : 0.0;
    const double base_vk = (results[BENCH_BACKEND_RAW_VULKAN].executed &&
                            results[BENCH_BACKEND_RAW_VULKAN].verify.passed)
        ? results[BENCH_BACKEND_RAW_VULKAN].stats.median_s : 0.0;

    for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
        if (!cfg->backend_enabled[b]) {
            continue;
        }
        const bench_backend_result *r = &results[b];
        if (!r->supported) {
            printf("%-15s SKIPPED (%s)\n", bench_backend_name((bench_backend_id)b), r->skip_reason);
            continue;
        }
        if (!r->executed) {
            printf("%-15s FAILED (%s)\n", bench_backend_name((bench_backend_id)b), r->skip_reason);
            continue;
        }
        if (!r->verify.passed) {
            printf("%-15s %9s %9s %9s %9s %13s %9s %9s %7s\n",
                   bench_backend_name((bench_backend_id)b), "-", "-", "-", "-", "-", "-", "-",
                   "FAIL");
            printf("                Verification failed: %s\n", r->verify.summary);
            continue;
        }
        char vs_cpu[16] = "-";
        char vs_vk[16] = "-";
        if (base_cpu > 0.0 && r->stats.median_s > 0.0) {
            snprintf(vs_cpu, sizeof(vs_cpu), "%.2fx", base_cpu / r->stats.median_s);
        }
        if (base_vk > 0.0 && r->stats.median_s > 0.0) {
            snprintf(vs_vk, sizeof(vs_vk), "%.2fx", base_vk / r->stats.median_s);
        }
        printf("%-15s %9.3f %9.3f %9.3f %9.3f %13.2f %9s %9s %7s\n",
               bench_backend_name((bench_backend_id)b),
               r->stats.median_s * 1000.0,
               r->stats.min_s * 1000.0,
               r->stats.mean_s * 1000.0,
               r->stats.stddev_s * 1000.0,
               r->stats.primary_throughput,
               vs_cpu, vs_vk, "PASS");
    }
    puts("----------------------------------------------------------------------------------------------------");
    puts("Breakdown & Diagnostics:");
    for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
        if (!cfg->backend_enabled[b] || !results[b].supported || !results[b].executed) {
            continue;
        }
        const bench_backend_result *r = &results[b];
        char dmem[32];
        if (r->has_sulfur_diag &&
            r->sulfur_diag.path == SULFUR_MATH_EXECUTION_SCHEDULED) {
            format_bytes(r->sulfur_diag.retained_allocated_bytes, dmem, sizeof(dmem));
        } else if (r->init.device_bytes != 0U) {
            format_bytes(r->init.device_bytes, dmem, sizeof(dmem));
        } else {
            snprintf(dmem, sizeof(dmem), "unavailable");
        }
        printf("  %-15s init=%.2fms cold=%.2fms up=%.2fms comp=%.2fms",
               bench_backend_name((bench_backend_id)b),
               r->init.init_s * 1000.0,
               r->cold_s * 1000.0,
               r->stats.median_upload_s * 1000.0,
               r->stats.median_compute_host_s * 1000.0);
        if (r->stats.has_device_time) {
            printf(" (gpu=%.2fms)", r->stats.median_compute_device_s * 1000.0);
        }
        const double phase_gap = r->stats.median_s - r->stats.median_upload_s -
                                 r->stats.median_compute_host_s - r->stats.median_readback_s;
        printf(" down=%.2fms phase-gap=%+.2fms devmem=%s",
               r->stats.median_readback_s * 1000.0, phase_gap * 1000.0, dmem);
        if (info->secondary_unit[0] != '\0' && r->verify.passed) {
            printf(" | %.2f %s", r->stats.secondary_throughput, info->secondary_unit);
        }
        if (r->verify.summary[0] != '\0') {
            printf(" | %s", r->verify.summary);
        }
        putchar('\n');
        if (r->has_sulfur_diag) {
            const sulfur_math_diagnostics *d = &r->sulfur_diag;
            uint32_t sched_reps = 0U;
            uint32_t multi_reps = 0U;
            uint32_t single_reps = 0U;
            uint32_t variant_switches = 0U;
            uint32_t max_native_workers = d->native_workers;
            const char *prev_var = NULL;
            for (uint32_t si = 0U; si < r->sample_count; ++si) {
                if (!r->samples[si].has_sulfur_diag) {
                    continue;
                }
                const sulfur_math_diagnostics *sd = &r->samples[si].sulfur_diag;
                if (sd->path == SULFUR_MATH_EXECUTION_SCHEDULED) {
                    ++sched_reps;
                } else if (sd->native_workers > 1U) {
                    ++multi_reps;
                } else {
                    ++single_reps;
                }
                if (sd->native_workers > max_native_workers) {
                    max_native_workers = sd->native_workers;
                }
                if (prev_var != NULL && strcmp(prev_var, sd->variant) != 0) {
                    ++variant_switches;
                }
                prev_var = sd->variant;
            }
            const uint32_t total_diag_reps = sched_reps + multi_reps + single_reps;
            printf("                  sulfur-math: path=%s reps=%u(sched=%u,mt=%u,st=%u,sw=%u) discovered=%zu eligible=%zu participating=%zu nworkers=%u stages=%llu partitions=%llu subs=%llu disp=%llu barriers=%llu resident=%s variant=%s",
                   d->path == SULFUR_MATH_EXECUTION_SCHEDULED ? "scheduled" : "native",
                   total_diag_reps, sched_reps, multi_reps, single_reps, variant_switches,
                   d->discovered_devices, d->eligible_devices, d->participating_devices,
                   max_native_workers,
                   (unsigned long long)d->scheduled_stages,
                   (unsigned long long)d->partitions,
                   (unsigned long long)d->queue_submissions,
                   (unsigned long long)d->dispatches,
                   (unsigned long long)d->memory_barriers,
                   d->device_resident ? "yes" : "no",
                   d->variant[0] != '\0' ? d->variant : "default");
            if (d->preparation_seconds > 0.0) {
                printf(" prep=%.2fms", d->preparation_seconds * 1000.0);
            }
            if (d->selection_reason[0] != '\0') {
                printf(" reason=\"%s\"", d->selection_reason);
            }
            if (d->exclusion_reason[0] != '\0') {
                printf(" excl=\"%s\"", d->exclusion_reason);
            }
            printf("\n                               workers=%llu alloc=%llu reuse=%llu upB=%llu dnB=%llu xdevB=%llu active=%llu cached=%llu staging=%llu retained=%llu peak=%llu bytes\n",
                   (unsigned long long)d->worker_creations,
                   (unsigned long long)d->buffer_allocations,
                   (unsigned long long)d->buffer_reuses,
                   (unsigned long long)d->upload_bytes,
                   (unsigned long long)d->readback_bytes,
                   (unsigned long long)d->cross_device_bytes,
                   (unsigned long long)d->active_buffer_bytes,
                   (unsigned long long)d->cached_buffer_bytes,
                   (unsigned long long)d->staging_bytes,
                   (unsigned long long)d->retained_allocated_bytes,
                   (unsigned long long)d->peak_allocated_bytes);
        }
        if (r->has_sort_diag) {
            const bench_sort_diag *sd = &r->sort_diag;
            char thost[32], tdev[32];
            format_bytes(sd->temp_host_bytes, thost, sizeof(thost));
            format_bytes(sd->temp_device_bytes, tdev, sizeof(tdev));
            printf("                  sort-diag: algo=%s type=%s dist=%s",
                   sd->algorithm, sd->key_type, sd->distribution);
            if (sd->has_radix) {
                printf(" radix=%ubx%up", sd->radix_bits, sd->radix_passes);
            } else {
                printf(" radix=unavailable");
            }
            if (sd->has_histogram) {
                printf(" hist=%.2fms", sd->histogram_host_s * 1000.0);
                if (sd->has_device_time) {
                    printf("(gpu=%.2fms)", sd->histogram_device_s * 1000.0);
                }
            } else {
                printf(" hist=unavailable");
            }
            if (sd->has_prefix) {
                printf(" prefix=%.2fms", sd->prefix_host_s * 1000.0);
                if (sd->has_device_time) {
                    printf("(gpu=%.2fms)", sd->prefix_device_s * 1000.0);
                }
            } else {
                printf(" prefix=unavailable");
            }
            if (sd->has_scatter) {
                printf(" scatter=%.2fms", sd->scatter_host_s * 1000.0);
                if (sd->has_device_time) {
                    printf("(gpu=%.2fms)", sd->scatter_device_s * 1000.0);
                }
            } else {
                printf(" scatter=unavailable");
            }
            printf(" conv=%.2fms recon=%.2fms", sd->convert_s * 1000.0, sd->reconstruct_s * 1000.0);
            if (sd->has_merge) {
                printf(" merge=%.2fms", sd->merge_s * 1000.0);
            } else {
                printf(" merge=unavailable");
            }
            printf(" disp=%u sub=%u dev=%u temp_host=%s temp_dev=%s",
                   sd->dispatches, sd->submissions, sd->participating_devices, thost, tdev);
            if (sd->has_buffer_counts) {
                printf(" alloc=%llu reuse=%llu",
                       (unsigned long long)sd->buffer_allocations,
                       (unsigned long long)sd->buffer_reuses);
            } else {
                printf(" alloc=unavailable reuse=unavailable");
            }
            putchar('\n');
        }
    }
}

static void json_escape(FILE *fp, const char *s)
{
    fputc('"', fp);
    for (const char *p = s; p != NULL && *p != '\0'; ++p) {
        if (*p == '"' || *p == '\\') {
            fputc('\\', fp);
            fputc(*p, fp);
        } else if (*p == '\n') {
            fputs("\\n", fp);
        } else {
            fputc(*p, fp);
        }
    }
    fputc('"', fp);
}

typedef struct bench_json_record {
    const bench_descriptor *desc;
    bench_workload_info info;
    bench_backend_result results[BENCH_BACKEND_COUNT];
} bench_json_record;

static const char *bench_category(const char *discipline);

static bool write_json_report(const char *path, const bench_config *cfg,
                              const bench_json_record *recs, uint32_t rec_count)
{
    FILE *fp = fopen(path, "w");
    if (fp == NULL) {
        fprintf(stderr, "error: could not open JSON output '%s'\n", path);
        return false;
    }
    char cpu[128];
    read_cpu_model(cpu, sizeof(cpu));
    fputs("{\n", fp);
    fputs("  \"system\": {\n", fp);
    fputs("    \"cpu\": ", fp); json_escape(fp, cpu); fputs(",\n", fp);
    fprintf(fp, "    \"threads\": %u,\n", cfg->threads);
    fputs("    \"compiler\": ", fp); json_escape(fp, compiler_string()); fputs(",\n", fp);
    fputs("    \"build_mode\": ", fp); json_escape(fp, build_mode_string()); fputs(",\n", fp);
    fputs("    \"size\": ", fp); json_escape(fp, bench_size_name(cfg->size)); fputs(",\n", fp);
    fputs("    \"precision\": ", fp); json_escape(fp, bench_precision_name(cfg->precision));
    fputs(",\n", fp);
    fprintf(fp, "    \"repeat\": %u,\n", cfg->repeat);
    fprintf(fp, "    \"warmup\": %u,\n", cfg->warmup);
    fprintf(fp, "    \"seed\": %llu,\n", (unsigned long long)cfg->seed);
    fputs("    \"operation\": ", fp);
    if (cfg->operation != NULL) json_escape(fp, cfg->operation);
    else fputs("null", fp);
    fputs(",\n", fp);
    fprintf(fp, "    \"in_place\": %s,\n", cfg->in_place ? "true" : "false");
    fputs("    \"scoring_version\": 1,\n", fp);
    fputs("    \"score_reference_ms\": 1000.0\n", fp);
    fputs("  },\n", fp);
    fputs("  \"benchmarks\": [\n", fp);
    for (uint32_t i = 0U; i < rec_count; ++i) {
        const bench_json_record *rec = &recs[i];
        fputs("    {\n", fp);
        fputs("      \"name\": ", fp); json_escape(fp, rec->desc->name); fputs(",\n", fp);
        fputs("      \"discipline\": ", fp); json_escape(fp, rec->desc->discipline); fputs(",\n", fp);
        fputs("      \"workload\": ", fp); json_escape(fp, rec->info.description); fputs(",\n", fp);
        fputs("      \"precision\": ", fp); json_escape(fp, rec->info.precision_label);
        fputs(",\n", fp);
        fputs("      \"primary_unit\": ", fp); json_escape(fp, rec->info.primary_unit);
        fputs(",\n", fp);
        fputs("      \"secondary_unit\": ", fp); json_escape(fp, rec->info.secondary_unit);
        fputs(",\n", fp);
        fputs("      \"backends\": [\n", fp);
        bool first_be = true;
        for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
            if (!cfg->backend_enabled[b]) {
                continue;
            }
            const bench_backend_result *r = &rec->results[b];
            if (!first_be) {
                fputs(",\n", fp);
            }
            first_be = false;
            fputs("        {\n", fp);
            fputs("          \"backend\": ", fp);
            json_escape(fp, bench_backend_name((bench_backend_id)b)); fputs(",\n", fp);
            fprintf(fp, "          \"supported\": %s,\n", r->supported ? "true" : "false");
            fprintf(fp, "          \"executed\": %s,\n", r->executed ? "true" : "false");
            fprintf(fp, "          \"verified\": %s,\n",
                    (r->executed && r->verify.passed) ? "true" : "false");
            double score = bench_workload_score(r);
            if (score > 0.0) {
                fprintf(fp, "          \"score\": %.6f,\n", score);
            } else if (r->executed ||
                       strncmp(r->skip_reason, "prepare failed", 14U) == 0 ||
                       strncmp(r->skip_reason, "warm-up failed", 14U) == 0 ||
                       strncmp(r->skip_reason, "run ", 4U) == 0) {
                fputs("          \"score\": 0.0,\n", fp);
            } else {
                fputs("          \"score\": null,\n", fp);
            }
            if (!r->supported || !r->executed) {
                fputs("          \"reason\": ", fp); json_escape(fp, r->skip_reason); fputs("\n", fp);
            } else {
                fprintf(fp, "          \"init_ms\": %.6f,\n", r->init.init_s * 1000.0);
                fprintf(fp, "          \"cold_ms\": %.6f,\n", r->cold_s * 1000.0);
                fprintf(fp, "          \"median_ms\": %.6f,\n", r->stats.median_s * 1000.0);
                fprintf(fp, "          \"min_ms\": %.6f,\n", r->stats.min_s * 1000.0);
                fprintf(fp, "          \"max_ms\": %.6f,\n", r->stats.max_s * 1000.0);
                fprintf(fp, "          \"mean_ms\": %.6f,\n", r->stats.mean_s * 1000.0);
                fprintf(fp, "          \"stddev_ms\": %.6f,\n", r->stats.stddev_s * 1000.0);
                fprintf(fp, "          \"upload_ms\": %.6f,\n", r->stats.median_upload_s * 1000.0);
                fprintf(fp, "          \"compute_host_ms\": %.6f,\n",
                        r->stats.median_compute_host_s * 1000.0);
                fprintf(fp, "          \"compute_device_ms\": %.6f,\n",
                        r->stats.median_compute_device_s * 1000.0);
                fprintf(fp, "          \"readback_ms\": %.6f,\n",
                        r->stats.median_readback_s * 1000.0);
                fprintf(fp, "          \"phase_gap_ms\": %.6f,\n",
                        (r->stats.median_s - r->stats.median_upload_s -
                         r->stats.median_compute_host_s - r->stats.median_readback_s) * 1000.0);
                fprintf(fp, "          \"primary_throughput\": %.6f,\n",
                        r->verify.passed ? r->stats.primary_throughput : 0.0);
                fprintf(fp, "          \"secondary_throughput\": %.6f,\n",
                        r->verify.passed ? r->stats.secondary_throughput : 0.0);
                if (r->has_sulfur_diag) {
                    const sulfur_math_diagnostics *d = &r->sulfur_diag;
                    uint32_t sched_reps = 0U;
                    uint32_t multi_reps = 0U;
                    uint32_t single_reps = 0U;
                    uint32_t variant_switches = 0U;
                    uint32_t max_native_workers = d->native_workers;
                    const char *prev_var = NULL;
                    for (uint32_t si = 0U; si < r->sample_count; ++si) {
                        if (!r->samples[si].has_sulfur_diag) {
                            continue;
                        }
                        const sulfur_math_diagnostics *sd = &r->samples[si].sulfur_diag;
                        if (sd->path == SULFUR_MATH_EXECUTION_SCHEDULED) {
                            ++sched_reps;
                        } else if (sd->native_workers > 1U) {
                            ++multi_reps;
                        } else {
                            ++single_reps;
                        }
                        if (sd->native_workers > max_native_workers) {
                            max_native_workers = sd->native_workers;
                        }
                        if (prev_var != NULL && strcmp(prev_var, sd->variant) != 0) {
                            ++variant_switches;
                        }
                        prev_var = sd->variant;
                    }
                    fputs("          \"execution_path\": ", fp);
                    json_escape(fp, d->path == SULFUR_MATH_EXECUTION_SCHEDULED ? "scheduled" : "native");
                    fputs(",\n", fp);
                    fprintf(fp, "          \"scheduled_reps\": %u,\n", sched_reps);
                    fprintf(fp, "          \"native_multi_reps\": %u,\n", multi_reps);
                    fprintf(fp, "          \"native_single_reps\": %u,\n", single_reps);
                    fprintf(fp, "          \"variant_switches\": %u,\n", variant_switches);
                    fprintf(fp, "          \"native_workers\": %u,\n", max_native_workers);
                    fprintf(fp, "          \"preparation_ms\": %.6f,\n", d->preparation_seconds * 1000.0);
                    fputs("          \"selection_reason\": ", fp);
                    if (d->selection_reason[0] != '\0') {
                        json_escape(fp, d->selection_reason);
                    } else {
                        fputs("null", fp);
                    }
                    fputs(",\n", fp);
                    fputs("          \"variant\": ", fp);
                    if (d->variant[0] != '\0') {
                        json_escape(fp, d->variant);
                    } else {
                        fputs("null", fp);
                    }
                    fputs(",\n", fp);
                    fputs("          \"exclusion_reason\": ", fp);
                    if (d->exclusion_reason[0] != '\0') {
                        json_escape(fp, d->exclusion_reason);
                    } else {
                        fputs("null", fp);
                    }
                    fputs(",\n", fp);
                }
                if (r->has_sulfur_diag &&
                    r->sulfur_diag.path == SULFUR_MATH_EXECUTION_SCHEDULED) {
                    const sulfur_math_diagnostics *d = &r->sulfur_diag;
                    fprintf(fp, "          \"device_bytes\": %llu,\n",
                            (unsigned long long)d->retained_allocated_bytes);
                    fprintf(fp, "          \"active_buffer_bytes\": %llu,\n",
                            (unsigned long long)d->active_buffer_bytes);
                    fprintf(fp, "          \"cached_buffer_bytes\": %llu,\n",
                            (unsigned long long)d->cached_buffer_bytes);
                    fprintf(fp, "          \"staging_bytes\": %llu,\n",
                            (unsigned long long)d->staging_bytes);
                    fprintf(fp, "          \"peak_allocated_bytes\": %llu,\n",
                            (unsigned long long)d->peak_allocated_bytes);
                    fprintf(fp, "          \"scheduled_stages\": %llu,\n",
                            (unsigned long long)d->scheduled_stages);
                    fprintf(fp, "          \"queue_submissions\": %llu,\n",
                            (unsigned long long)d->queue_submissions);
                    fprintf(fp, "          \"dispatches\": %llu,\n",
                            (unsigned long long)d->dispatches);
                    fprintf(fp, "          \"memory_barriers\": %llu,\n",
                            (unsigned long long)d->memory_barriers);
                    fprintf(fp, "          \"upload_bytes\": %llu,\n",
                            (unsigned long long)d->upload_bytes);
                    fprintf(fp, "          \"readback_bytes\": %llu,\n",
                            (unsigned long long)d->readback_bytes);
                    fprintf(fp, "          \"cross_device_bytes\": %llu,\n",
                            (unsigned long long)d->cross_device_bytes);
                    fprintf(fp, "          \"device_resident\": %s,\n",
                            d->device_resident ? "true" : "false");
                    fprintf(fp, "          \"buffer_allocations\": %llu,\n",
                            (unsigned long long)d->buffer_allocations);
                    fprintf(fp, "          \"buffer_reuses\": %llu,\n",
                            (unsigned long long)d->buffer_reuses);
                    fprintf(fp, "          \"worker_creations\": %llu,\n",
                            (unsigned long long)d->worker_creations);
                } else if (r->init.device_bytes != 0U) {
                    fprintf(fp, "          \"device_bytes\": %llu,\n",
                            (unsigned long long)r->init.device_bytes);
                } else {
                    fputs("          \"device_bytes\": null,\n", fp);
                }
                if (r->has_sort_diag) {
                    const bench_sort_diag *sd = &r->sort_diag;
                    fputs("          \"sort_diagnostics\": {\n", fp);
                    fputs("            \"algorithm\": ", fp); json_escape(fp, sd->algorithm); fputs(",\n", fp);
                    fputs("            \"key_type\": ", fp); json_escape(fp, sd->key_type); fputs(",\n", fp);
                    fputs("            \"distribution\": ", fp); json_escape(fp, sd->distribution); fputs(",\n", fp);
                    if (sd->has_radix) {
                        fprintf(fp, "            \"radix_bits\": %u,\n", sd->radix_bits);
                        fprintf(fp, "            \"radix_passes\": %u,\n", sd->radix_passes);
                    } else {
                        fputs("            \"radix_bits\": null,\n", fp);
                        fputs("            \"radix_passes\": null,\n", fp);
                    }
                    if (sd->has_histogram) {
                        fprintf(fp, "            \"histogram_host_ms\": %.6f,\n", sd->histogram_host_s * 1000.0);
                        if (sd->has_device_time) {
                            fprintf(fp, "            \"histogram_device_ms\": %.6f,\n", sd->histogram_device_s * 1000.0);
                        } else {
                            fputs("            \"histogram_device_ms\": null,\n", fp);
                        }
                    } else {
                        fputs("            \"histogram_host_ms\": null,\n", fp);
                        fputs("            \"histogram_device_ms\": null,\n", fp);
                    }
                    if (sd->has_prefix) {
                        fprintf(fp, "            \"prefix_host_ms\": %.6f,\n", sd->prefix_host_s * 1000.0);
                        if (sd->has_device_time) {
                            fprintf(fp, "            \"prefix_device_ms\": %.6f,\n", sd->prefix_device_s * 1000.0);
                        } else {
                            fputs("            \"prefix_device_ms\": null,\n", fp);
                        }
                    } else {
                        fputs("            \"prefix_host_ms\": null,\n", fp);
                        fputs("            \"prefix_device_ms\": null,\n", fp);
                    }
                    if (sd->has_scatter) {
                        fprintf(fp, "            \"scatter_host_ms\": %.6f,\n", sd->scatter_host_s * 1000.0);
                        if (sd->has_device_time) {
                            fprintf(fp, "            \"scatter_device_ms\": %.6f,\n", sd->scatter_device_s * 1000.0);
                        } else {
                            fputs("            \"scatter_device_ms\": null,\n", fp);
                        }
                    } else {
                        fputs("            \"scatter_host_ms\": null,\n", fp);
                        fputs("            \"scatter_device_ms\": null,\n", fp);
                    }
                    fprintf(fp, "            \"convert_ms\": %.6f,\n", sd->convert_s * 1000.0);
                    fprintf(fp, "            \"reconstruct_ms\": %.6f,\n", sd->reconstruct_s * 1000.0);
                    if (sd->has_merge) {
                        fprintf(fp, "            \"merge_ms\": %.6f,\n", sd->merge_s * 1000.0);
                    } else {
                        fputs("            \"merge_ms\": null,\n", fp);
                    }
                    fprintf(fp, "            \"dispatches\": %u,\n", sd->dispatches);
                    fprintf(fp, "            \"submissions\": %u,\n", sd->submissions);
                    fprintf(fp, "            \"participating_devices\": %u,\n", sd->participating_devices);
                    fprintf(fp, "            \"temp_host_bytes\": %llu,\n",
                            (unsigned long long)sd->temp_host_bytes);
                    fprintf(fp, "            \"temp_device_bytes\": %llu,\n",
                            (unsigned long long)sd->temp_device_bytes);
                    if (sd->has_buffer_counts) {
                        fprintf(fp, "            \"buffer_allocations\": %llu,\n",
                                (unsigned long long)sd->buffer_allocations);
                        fprintf(fp, "            \"buffer_reuses\": %llu\n",
                                (unsigned long long)sd->buffer_reuses);
                    } else {
                        fputs("            \"buffer_allocations\": null,\n", fp);
                        fputs("            \"buffer_reuses\": null\n", fp);
                    }
                    fputs("          },\n", fp);
                }
                fputs("          \"verify_summary\": ", fp);
                json_escape(fp, r->verify.summary); fputs("\n", fp);
            }
            fputs("        }", fp);
        }
        fputs("\n      ]\n", fp);
        fprintf(fp, "    }%s\n", (i + 1U < rec_count) ? "," : "");
    }
    fputs("  ],\n", fp);
    fprintf(fp, "  \"score_summary\": {\n    \"partial\": %s,\n",
            rec_count == 49U && cfg->selected_count == 0U ? "false" : "true");
    fputs("    \"backends\": [\n", fp);
    bool first_score_backend = true;
    for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
        if (!cfg->backend_enabled[b]) continue;
        bench_score_totals totals = {0};
        for (uint32_t i = 0U; i < rec_count; ++i) {
            bench_score_accumulate(&totals, &recs[i].results[b]);
        }
        if (!first_score_backend) fputs(",\n", fp);
        first_score_backend = false;
        fputs("      {\"name\": ", fp);
        json_escape(fp, bench_backend_name((bench_backend_id)b));
        fprintf(fp, ", \"verified\": %u, \"failed\": %u, \"skipped\": %u, "
                    "\"floor_count\": %u, \"total_mean_ms\": ",
                totals.verified, totals.failed, totals.skipped, totals.floor_count);
        if (totals.verified != 0U) fprintf(fp, "%.6f", totals.total_mean_ms);
        else fputs("null", fp);
        fprintf(fp, ", \"score\": %.6f, \"theoretical_max\": %.6f}",
                totals.score, 1000.0 * (double)(totals.verified + totals.failed));
    }
    fputs("\n    ],\n", fp);
    uint32_t common_count = 0U;
    double common_scores[BENCH_BACKEND_COUNT] = {0};
    for (uint32_t i = 0U; i < rec_count; ++i) {
        if (!bench_common_verified(recs[i].results, cfg->backend_enabled)) continue;
        ++common_count;
        for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
            if (cfg->backend_enabled[b]) {
                common_scores[b] += bench_workload_score(&recs[i].results[b]);
            }
        }
    }
    fprintf(fp, "    \"common_verified_count\": %u,\n"
                "    \"common_theoretical_max\": %.6f,\n"
                "    \"common_scores\": {", common_count, 1000.0 * (double)common_count);
    bool first_common = true;
    for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
        if (!cfg->backend_enabled[b]) continue;
        if (!first_common) fputs(",", fp);
        first_common = false;
        fputs("\n      ", fp);
        json_escape(fp, bench_backend_name((bench_backend_id)b));
        fprintf(fp, ": %.6f", common_scores[b]);
    }
    fputs("\n    },\n    \"categories\": [\n", fp);
    static const char *categories[] = {
        "Linear Algebra", "Physics", "Computational Geometry", "Numerical Mathematics",
        "Statistics", "Parallel Algorithms", "Signal / Image Processing", "Other",
    };
    bool first_category = true;
    for (size_t c = 0U; c < sizeof(categories) / sizeof(categories[0]); ++c) {
        double category_scores[BENCH_BACKEND_COUNT] = {0};
        bool present = false;
        for (uint32_t i = 0U; i < rec_count; ++i) {
            if (strcmp(bench_category(recs[i].desc->discipline), categories[c]) != 0) continue;
            present = true;
            for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
                if (cfg->backend_enabled[b]) {
                    category_scores[b] += bench_workload_score(&recs[i].results[b]);
                }
            }
        }
        if (!present) continue;
        if (!first_category) fputs(",\n", fp);
        first_category = false;
        fputs("      {\"name\": ", fp);
        json_escape(fp, categories[c]);
        fputs(", \"scores\": {", fp);
        bool first_backend = true;
        for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
            if (!cfg->backend_enabled[b]) continue;
            if (!first_backend) fputs(", ", fp);
            first_backend = false;
            json_escape(fp, bench_backend_name((bench_backend_id)b));
            fprintf(fp, ": %.6f", category_scores[b]);
        }
        fputs("}}", fp);
    }
    fputs("\n    ]\n  }\n", fp);
    fputs("}\n", fp);
    fclose(fp);
    printf("\nWrote JSON report to %s\n", path);
    return true;
}

static bool execute_single_benchmark(const bench_descriptor *desc, const bench_config *cfg,
                                     bench_json_record *rec)
{
    memset(rec, 0, sizeof(*rec));
    rec->desc = desc;
    void *bench_ctx = NULL;
    char err[256] = {0};
    if (!desc->prepare(cfg, &bench_ctx, &rec->info, err, sizeof(err))) {
        fprintf(stderr, "error: benchmark '%s' prepare failed: %s\n", desc->name, err);
        for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
            snprintf(rec->results[b].skip_reason, sizeof(rec->results[b].skip_reason),
                     "prepare failed: %.200s", err);
        }
        return false;
    }

    void *be_ctx[BENCH_BACKEND_COUNT] = {0};
    for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
        rec->results[b].backend = (bench_backend_id)b;
        if (!cfg->backend_enabled[b]) {
            continue;
        }
        const double t0 = bench_now_seconds();
        char skip[256] = {0};
        if (!desc->init_backend(bench_ctx, (bench_backend_id)b, &be_ctx[b],
                                &rec->results[b].init, skip, sizeof(skip))) {
            rec->results[b].supported = false;
            snprintf(rec->results[b].skip_reason, sizeof(rec->results[b].skip_reason), "%s",
                     skip[0] != '\0' ? skip : "unsupported");
            continue;
        }
        rec->results[b].init.init_s = bench_now_seconds() - t0;
        rec->results[b].supported = true;
        rec->results[b].samples = calloc(cfg->repeat, sizeof(bench_run_timing));
        if (rec->results[b].samples == NULL) {
            rec->results[b].supported = false;
            snprintf(rec->results[b].skip_reason, sizeof(rec->results[b].skip_reason),
                     "sample buffer allocation failed");
        }
    }

    bool all_ok = true;
    /* Warm-up pass (records cold time on first execution) */
    for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
        if (!cfg->backend_enabled[b] || !rec->results[b].supported) {
            continue;
        }
        for (uint32_t w = 0U; w < cfg->warmup; ++w) {
            bench_run_timing wt = {0};
            char rerr[256] = {0};
            if (!desc->run_once(bench_ctx, (bench_backend_id)b, be_ctx[b], &wt,
                                rerr, sizeof(rerr))) {
                rec->results[b].supported = false;
                snprintf(rec->results[b].skip_reason, sizeof(rec->results[b].skip_reason),
                         "warm-up failed: %.200s", rerr);
                all_ok = false;
                break;
            }
            if (w == 0U) {
                rec->results[b].cold_s = wt.total_s;
            }
        }
    }

    /* Alternating measured runs across enabled backends */
    for (uint32_t r = 0U; r < cfg->repeat; ++r) {
        for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
            if (!cfg->backend_enabled[b] || !rec->results[b].supported) {
                continue;
            }
            bench_run_timing rt = {0};
            char rerr[256] = {0};
            if (!desc->run_once(bench_ctx, (bench_backend_id)b, be_ctx[b], &rt,
                                rerr, sizeof(rerr))) {
                rec->results[b].executed = false;
                snprintf(rec->results[b].skip_reason, sizeof(rec->results[b].skip_reason),
                         "run %u failed: %.200s", r, rerr);
                rec->results[b].supported = false;
                all_ok = false;
                continue;
            }
            if (cfg->warmup == 0U && r == 0U) {
                rec->results[b].cold_s = rt.total_s;
            }
            rec->results[b].samples[rec->results[b].sample_count++] = rt;
            rec->results[b].executed = true;
            if (rt.has_sulfur_diag) {
                rec->results[b].has_sulfur_diag = true;
                rec->results[b].sulfur_diag = rt.sulfur_diag;
            }
            if (rt.has_sort_diag) {
                rec->results[b].has_sort_diag = true;
                rec->results[b].sort_diag = rt.sort_diag;
            }
        }
    }

    /* Verify and compute statistics */
    for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
        if (!cfg->backend_enabled[b] || !rec->results[b].executed) {
            continue;
        }
        desc->verify(bench_ctx, (bench_backend_id)b, be_ctx[b], &rec->results[b].verify);
        if (!rec->results[b].verify.passed) {
            all_ok = false;
        }
        bench_compute_stats(rec->results[b].samples, rec->results[b].sample_count,
                            rec->info.primary_work, rec->info.secondary_work,
                            &rec->results[b].stats);
    }

    print_benchmark_report(desc, &rec->info, rec->results, cfg);

    for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
        if (be_ctx[b] != NULL) {
            desc->cleanup_backend(bench_ctx, (bench_backend_id)b, be_ctx[b]);
        }
    }
    desc->destroy(bench_ctx);
    return all_ok;
}

static const char *bench_category(const char *discipline)
{
    if (strncmp(discipline, "Linear Algebra", 14U) == 0) return "Linear Algebra";
    if (strncmp(discipline, "Physics", 7U) == 0) return "Physics";
    if (strncmp(discipline, "Computational Geometry", 22U) == 0) return "Computational Geometry";
    if (strncmp(discipline, "Numerical Mathematics", 21U) == 0 ||
        strncmp(discipline, "Calculus", 8U) == 0) return "Numerical Mathematics";
    if (strncmp(discipline, "Statistics", 10U) == 0 ||
        strncmp(discipline, "Stochastic", 10U) == 0) return "Statistics";
    if (strncmp(discipline, "Parallel Algorithms", 19U) == 0) return "Parallel Algorithms";
    if (strncmp(discipline, "Signal / Image Processing", 25U) == 0)
        return "Signal / Image Processing";
    return "Other";
}

static void print_suite_tables(const bench_config *cfg, const bench_json_record *recs,
                               uint32_t rec_count)
{
    static const char *categories[] = {
        "Linear Algebra", "Physics", "Computational Geometry", "Numerical Mathematics",
        "Statistics", "Parallel Algorithms", "Signal / Image Processing", "Other",
    };
    bench_score_totals totals[BENCH_BACKEND_COUNT] = {0};
    double common_scores[BENCH_BACKEND_COUNT] = {0};
    double common_means[BENCH_BACKEND_COUNT] = {0};
    uint32_t common_count = 0U;
    printf("\nConsolidated summary | scoring v1 | reference=1000.000 ms | precision=%s "
           "| size=%s | repeat=%u | warmup=%u | operation=%s | in-place=%s | %s\n",
           bench_precision_name(cfg->precision), bench_size_name(cfg->size),
           cfg->repeat, cfg->warmup, cfg->operation == NULL ? "default" : cfg->operation,
           cfg->in_place ? "yes" : "no",
           rec_count == 49U && cfg->selected_count == 0U ? "complete" : "partial");
    printf("%-24s %11s %11s %11s %11s %11s %10s %9s %15s\n",
           "Benchmark", "CPU1 ms", "CPU-MT ms", "RawVK ms", "Compute ms",
           "Math ms", "Math/Raw", "Verify", "Fastest");
    for (size_t c = 0U; c < sizeof(categories) / sizeof(categories[0]); ++c) {
        double category_means[BENCH_BACKEND_COUNT] = {0};
        uint32_t category_common = 0U;
        bool any = false;
        for (uint32_t i = 0U; i < rec_count; ++i) {
            if (strcmp(bench_category(recs[i].desc->discipline), categories[c]) != 0) {
                continue;
            }
            any = true;
            char cells[BENCH_BACKEND_COUNT][24];
            const char *fastest = "-";
            double fastest_time = INFINITY;
            bool failed = false;
            bool skipped = false;
            for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
                if (!cfg->backend_enabled[b]) {
                    snprintf(cells[b], sizeof(cells[b]), "n/a");
                    continue;
                }
                const bench_backend_result *result = &recs[i].results[b];
                bench_score_totals one = {0};
                bench_score_accumulate(&one, result);
                if (one.verified != 0U) {
                    snprintf(cells[b], sizeof(cells[b]), "%.3f", result->stats.mean_s * 1000.0);
                    if (result->stats.mean_s < fastest_time) {
                        fastest_time = result->stats.mean_s;
                        fastest = bench_backend_name((bench_backend_id)b);
                    }
                } else {
                    snprintf(cells[b], sizeof(cells[b]), "%s",
                             one.failed != 0U ? "failed" : "skipped");
                    failed |= one.failed != 0U;
                    skipped |= one.skipped != 0U;
                }
            }
            char speedup[24] = "n/a";
            const bench_backend_result *raw = &recs[i].results[BENCH_BACKEND_RAW_VULKAN];
            const bench_backend_result *math = &recs[i].results[BENCH_BACKEND_SULFUR_MATH];
            if (cfg->backend_enabled[BENCH_BACKEND_RAW_VULKAN] &&
                cfg->backend_enabled[BENCH_BACKEND_SULFUR_MATH] &&
                bench_workload_score(raw) > 0.0 && bench_workload_score(math) > 0.0 &&
                math->stats.mean_s > 0.0) {
                snprintf(speedup, sizeof(speedup), "%.3fx",
                         raw->stats.mean_s / math->stats.mean_s);
            }
            printf("%-24s %11s %11s %11s %11s %11s %10s %9s %15s\n",
                   recs[i].desc->name, cells[0], cells[1], cells[2], cells[3], cells[4],
                   speedup, failed ? "FAIL" : skipped ? "PARTIAL" : "PASS", fastest);
            if (bench_common_verified(recs[i].results, cfg->backend_enabled)) {
                ++category_common;
                ++common_count;
                for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
                    if (cfg->backend_enabled[b]) {
                        double mean_ms = recs[i].results[b].stats.mean_s * 1000.0;
                        category_means[b] += mean_ms;
                        common_means[b] += mean_ms;
                        common_scores[b] += bench_workload_score(&recs[i].results[b]);
                    }
                }
            }
            for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
                if (cfg->backend_enabled[b]) {
                    bench_score_accumulate(&totals[b], &recs[i].results[b]);
                }
            }
        }
        if (any) {
            printf("  %-22s common=%u", categories[c], category_common);
            for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
                if (cfg->backend_enabled[b]) {
                    if (category_common != 0U) {
                        printf(" | %s %.3f ms", bench_backend_name((bench_backend_id)b),
                               category_means[b]);
                    } else {
                        printf(" | %s n/a", bench_backend_name((bench_backend_id)b));
                    }
                }
            }
            putchar('\n');
        }
    }
    printf("Overall comparable set: %u workload(s)", common_count);
    for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
        if (cfg->backend_enabled[b]) {
            if (common_count != 0U) {
                printf(" | %s %.3f ms", bench_backend_name((bench_backend_id)b), common_means[b]);
            } else {
                printf(" | %s n/a", bench_backend_name((bench_backend_id)b));
            }
        }
    }
    putchar('\n');
    puts("\nBenchmark score (verified workloads only):");
    printf("%-15s %8s %8s %8s %7s %13s %13s %13s\n",
           "Backend", "Verified", "Failed", "Skipped", "Floor", "Mean total ms",
           "Score", "Max score");
    for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
        if (!cfg->backend_enabled[b]) continue;
        const bench_score_totals *t = &totals[b];
        char total_mean[24];
        if (t->verified != 0U) {
            snprintf(total_mean, sizeof(total_mean), "%.3f", t->total_mean_ms);
        } else {
            snprintf(total_mean, sizeof(total_mean), "n/a");
        }
        printf("%-15s %8u %8u %8u %7u %13s %13.3f %13.3f%s\n",
               bench_backend_name((bench_backend_id)b), t->verified, t->failed, t->skipped,
               t->floor_count, total_mean, t->score,
               1000.0 * (double)(t->verified + t->failed),
               t->failed != 0U ? " INVALID" : "");
    }
    puts("Category scores:");
    for (size_t c = 0U; c < sizeof(categories) / sizeof(categories[0]); ++c) {
        double scores[BENCH_BACKEND_COUNT] = {0};
        bool any = false;
        for (uint32_t i = 0U; i < rec_count; ++i) {
            if (strcmp(bench_category(recs[i].desc->discipline), categories[c]) != 0) continue;
            any = true;
            for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
                if (cfg->backend_enabled[b]) scores[b] += bench_workload_score(&recs[i].results[b]);
            }
        }
        if (!any) continue;
        printf("  %-24s", categories[c]);
        for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
            if (cfg->backend_enabled[b]) {
                printf(" %s=%.3f", bench_backend_name((bench_backend_id)b), scores[b]);
            }
        }
        putchar('\n');
    }
    const char *winner = "-";
    double best = -1.0;
    for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
        if (cfg->backend_enabled[b] && common_count != 0U && common_scores[b] > best) {
            best = common_scores[b];
            winner = bench_backend_name((bench_backend_id)b);
        }
    }
    printf("Common verified set: %u workload(s), maximum %.3f, highest score %s",
           common_count, 1000.0 * (double)common_count, winner);
    if (common_count != 0U) printf(" (%.3f)", best);
    putchar('\n');
    uint32_t floors = 0U;
    for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) floors += totals[b].floor_count;
    printf("Score floor reached by %u verified backend workload(s).\n", floors);
}

int bench_run_cli(int argc, char **argv)
{
    bench_config cfg;
    char err[256] = {0};
    if (!bench_parse_args(argc, argv, &cfg, err, sizeof(err))) {
        fprintf(stderr, "error: %s\n", err);
        return 2;
    }
    if (cfg.help_only) {
        print_usage();
        return 0;
    }
    if (cfg.list_only) {
        print_list();
        return 0;
    }

    const bench_descriptor *to_run[BENCH_MAX_SELECTED];
    uint32_t run_count = 0U;
    if (cfg.selected_count == 0U) {
        const uint32_t total = bench_registry_count();
        for (uint32_t i = 0U; i < total; ++i) {
            to_run[run_count++] = bench_registry_get(i);
        }
    } else {
        for (uint32_t i = 0U; i < cfg.selected_count; ++i) {
            to_run[run_count++] = bench_registry_find(cfg.selected[i]);
        }
    }

    print_system_banner(&cfg);

    bench_json_record *recs = calloc(run_count == 0U ? 1U : run_count, sizeof(*recs));
    if (recs == NULL) {
        fprintf(stderr, "error: allocation failed\n");
        return 1;
    }
    bool all_passed = true;
    for (uint32_t i = 0U; i < run_count; ++i) {
        if (!execute_single_benchmark(to_run[i], &cfg, &recs[i])) {
            all_passed = false;
        }
    }
    print_suite_tables(&cfg, recs, run_count);
    if (cfg.json_path != NULL) {
        if (!write_json_report(cfg.json_path, &cfg, recs, run_count)) {
            all_passed = false;
        }
    }
    uint32_t passed = 0U;
    uint32_t failed = 0U;
    uint32_t skipped = 0U;
    for (uint32_t i = 0U; i < run_count; ++i) {
        for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
            if (!cfg.backend_enabled[b]) {
                continue;
            }
            const bench_backend_result *result = &recs[i].results[b];
            bench_score_totals one = {0};
            bench_score_accumulate(&one, result);
            passed += one.verified;
            failed += one.failed;
            skipped += one.skipped;
        }
    }
    printf("\nSuite summary: %u workload(s), %u backend run(s) passed, "
           "%u failed, %u skipped\n", run_count, passed, failed, skipped);
    for (uint32_t i = 0U; i < run_count; ++i) {
        for (uint32_t b = 0U; b < BENCH_BACKEND_COUNT; ++b) {
            free(recs[i].results[b].samples);
        }
    }
    free(recs);
    return all_passed ? 0 : 1;
}
