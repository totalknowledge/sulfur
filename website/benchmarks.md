# Benchmarks

The repository benchmarks compare validated workloads across native execution, raw Vulkan, Sulfur Compute and adaptive Sulfur Math. Use optimized mode, preserve the input and precision, and record driver, hardware, thread count and whether the run was warm or cold.

```bash
bazel run --config=release //benchmarks:benchmark
```

## Published measurements

An existing build-boundary comparison used optimized Clang 21 on a Ryzen 9 3950X with an RTX 3080 Ti and llvmpipe available. The following are historical medians from that machine.

| Workload | Execution path | Median |
| --- | --- | ---: |
| FP64 matrix inversion | Native single-threaded | 1.931 ms |
| Dense FP32 matrix multiplication | Sulfur Math, tiled resident GEMM | 0.529 ms |
| Conversion of 1,048,576 affine points | Native multithreaded | 1.833 ms |
| Same affine workload, with transfers | Sulfur Math, two Vulkan devices | 5.298 ms |

The last workload moved 48 MiB to participating devices. The comparison illustrates why adaptive execution considers transfer and launch costs. [Full workload matrix and rerun notes](technical-reference.html#build-boundary-benchmark-comparison)

## Graphics and scene measurements

The existing scene benchmark records renderer preparation, stale-cache versus warm behavior, and frame costs in its stated configuration. Treat measurements as workload-specific. [Scene renderer benchmark](technical-reference.html#release-benchmark-results) · [Coordinate and hierarchy measurements](technical-reference.html#shared-scene-measurements)

## Reproducing results

Use the benchmark's verification output and inspect unsupported or skipped backend combinations. Pin the configuration and workload before comparing results. [Benchmark runner and methodology](technical-reference.html#computational-benchmark-suite)
