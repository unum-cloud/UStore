# Build Controls

This folder holds the CMake modules behind UStore's build, and this page lists every switch they read.
Packagers, binding authors and contributors read it to choose what a library holds, how it installs and which machines it targets.

## Targets

One configure defines a handful of targets, each a layer over the one before it.
Everything is spelled `ustore::<name>` in the build tree and once installed.

| Target           | What it holds                                                                 |
| :--------------- | :---------------------------------------------------------------------------- |
| `ustore::abi`    | The C headers of `c/ustore/`, nothing to link                                 |
| `ustore::static` | The archive of the C ABI and every enabled engine, with the siblings' objects |
| `ustore::shared` | The shared library, exporting the C ABI alone                                 |
| `ustore::cpp`    | The C++ SDK of `cpp/ustore/`, over `ustore::abi` and `ustore::static`         |
| `ustore::header` | The templates of `include/ustore/`, header-only                               |

Every engine is its own object inside the archive, so a program links only the engines it opens.
RocksDB, LevelDB and liburing stay archives of their own beside it, exported as `ustore::rocksdb`, `ustore::leveldb` and `ustore::uring`, so a change to UStore never rewrites them.
The shared library exports only `ustore_*` symbols, through a version script on ELF platforms and an exported-symbol list on Apple ones, and its `SOVERSION` is the major version alone, the only break the C ABI admits.
`ustore::header` defines `USTORE_HEADER_ONLY` and links the header targets of ForkUnion, SmashTable and StringZilla, as [the library map](../include/ustore/README.md) describes.

## Library Contents

The `ram` engine always builds, and every other part is a switch, so a library holds only what its build asked for.
A part left out still links: its opens and its collections answer `ustore_status_unsupported_k` at runtime.

| Switch                | Default                     | Adds                                                     |
| :-------------------- | :-------------------------- | :------------------------------------------------------- |
| `USTORE_MODALITIES`   | `strings;docs;graph;pages`  | Modalities beside blobs; empty builds blobs alone        |
| `USTORE_WITH_NVME`    | `OFF`                       | The NVMe engine, with no system dependency               |
| `USTORE_WITH_ROCKSDB` | `OFF`                       | RocksDB, fetched and compiled, with liburing on Linux    |
| `USTORE_WITH_LEVELDB` | `OFF`                       | LevelDB, fetched and compiled                            |

Blobs are the core every other modality and the system collections stand on, so they are no choice of the list.
Each of `strings`, `docs`, `graph` and `pages` adds its verbs to every engine, growing the binary and the compile time, and `ustore_modalities_compiled` reports what a library kept.
The environment seeds `USTORE_MODALITIES` at the first configure, so Cargo, `scikit-build-core` and Go builds narrow it the same way.
The NVMe engine reaches io_uring through raw system calls rather than liburing, and needs a 64-bit native target, refusing WebAssembly and 32-bit ones at configure.
RocksDB and LevelDB are the heaviest switches in compile time and binary size.

## GPU Kernels

Three switches embed device kernels for NVMe's compaction and the VRAM executor, each growing the binary and the compile time.
Every GPU build compiles its host code with Clang, and the CUDA and HIP runtimes open through `dlopen` only when a device is used.

| Switch              | Takes                                          | Classes                                   |
| :------------------ | :--------------------------------------------- | :---------------------------------------- |
| `USTORE_CUDA_ARCH`  | Empty, `all`, `native` or a code like `100f`   | Ampere, Ada, Hopper and both Blackwells   |
| `USTORE_ROCM_ARCH`  | Empty, `all`, `native` or a list like `gfx942` | CDNA3, CDNA4 and CDNA5                    |
| `USTORE_METAL_ARCH` | Empty, `all`, `apple7`, `apple9` or `apple10`  | Apple7 and later                          |

NVIDIA builds need the CUDA toolkit, and AMD builds ROCm's own `clang++`.
Apple builds link Metal and the Objective-C runtime, which every Mac holds, and compile their kernels on the device, so `USTORE_METAL_ARCH` takes no `native`.

## CPU Classes

UStore compiles in one of two shapes, picked by `USTORE_MULTIVERSIONED`.

- __Multiversioned builds are for distribution.__
  One binary runs well across diverse machines, because each CPU and each GPU picks its own class at runtime.
  This is the default, and the shape of the Python wheels and the Rust crate.
- __Monoversioned builds are for throughput.__
  The binary holds only the best code for one machine, so it starts fast and takes little memory and disk.
  Outside that machine it refuses cleanly with `ustore_status_unsupported_k`, never crashing and never falling back to slower code in silence.

A multiversioned build compiles one variant of the RAM and NVMe engines per CPU class in `src/<engine>/variants_<class>.cpp`: `serial`, `intel_haswell`, `intel_skylake`, `intel_icelake`, `intel_sierra`, `aws_g2`, `aws_g5`, `apple_m2`, `alibaba_c930` and `ibm_power10`.
An open picks the newest class the running CPU admits, capped by its `cpu_class_ceiling`.
`USTORE_MULTIVERSIONED=OFF` compiles the single `monoversioned` class instead, and `USTORE_MARCH` names its floor: empty for the architecture's baseline, an ISA level like `x86-64-v3`, `native`, or a CPU like `graniterapids`.
A monoversioned build needs no monoversioned GPU class, as a preset's one GPU architecture already matches a named class.

## Optional Builds

The suites, benchmarks and tools stay out of a default configure.

| Switch                    | Default | Builds                                                       |
| :------------------------ | :------ | :----------------------------------------------------------- |
| `USTORE_BUILD_LIBRARIES`  | `OFF`   | Both libraries in the default build, and their installs      |
| `USTORE_BUILD_TEST`       | `OFF`   | The suites of `test/`, `c/` and `cpp/`                       |
| `USTORE_BUILD_BENCH`      | `OFF`   | The benchmarks of `bench/`                                   |
| `USTORE_BUILD_TOOLS`      | `OFF`   | `ustore_cli` of `tools/`                                     |
| `USTORE_BUILD_STUB`       | `OFF`   | A brute-force stand-in for the C ABI, which Go's suite runs  |
| `USTORE_BUILD_PYTHON`     | `OFF`   | The CPython extension, which `scikit-build-core` switches on |
| `USTORE_BUILD_SANITIZERS` | `off`   | `address`, with undefined behavior, or `thread`              |
| `USTORE_WERROR`           | `OFF`   | Warnings as errors                                           |
| `USTORE_WITH_LINUX_SPDK`  | `OFF`   | SPDK's user-space NVMe transport                             |

`USTORE_WITH_LINUX_SPDK` links the SPDK and DPDK archives of the finished SPDK build that `USTORE_SPDK_ROOT` names, and needs free huge pages at runtime.
Without `USTORE_BUILD_LIBRARIES`, the libraries build only for the targets that link them.

## Installing

`USTORE_INSTALL`, on when UStore is the top-level project, installs the C headers and a CMake package that `find_package(ustore)` reads.
The libraries, the C++ SDK and a `ustore.pc` for `pkg-config --cflags --libs ustore` join them only with `USTORE_BUILD_LIBRARIES=ON`.
The templates of `include/ustore/` install only with `USTORE_INSTALL_HEADER=ON`, and none of the siblings' headers, so the package then finds each sibling's own and `find_package(ustore COMPONENTS header)` fails without it.

```sh
cmake -B build_release -D USTORE_BUILD_LIBRARIES=ON -D USTORE_WITH_ROCKSDB=ON
cmake --build build_release && cmake --install build_release --prefix /opt/ustore
```

A major version is the only break the C interface admits, so the package accepts any later minor of the major a consumer asks for.
`USTORE_LIBRARY_DIR` names the `lib/` of an installed core, and a configure given it builds only the bindings over that core.
`USTORE_BUNDLE_SIBLINGS`, on by default, copies the ForkUnion and StringZilla objects into `ustore_static`, and Cargo turns it off to link their own.

## Machine Presets

`CMakePresets.json` spells every configuration CI runs, each building into `build_<preset>`.

| Preset                                    | Builds                                                       |
| :---------------------------------------- | :----------------------------------------------------------- |
| `release`                                 | Every CPU class with RocksDB, LevelDB, suites and benchmarks |
| `debug`, `check`, `dev`, `relwithdebinfo` | Suites at growing optimization, `check` with `-Werror`       |
| `asan`, `tsan`                            | Suites under AddressSanitizer or ThreadSanitizer             |
| `cuda`, `rocm`, `metal`                   | The NVMe engine with GPU compaction on one vendor            |
| `linux_cuda_rocm`                         | One library over both NVIDIA and AMD                         |
| `linux_arm64`, `linux_riscv64`, ...       | Cross builds run under QEMU                                  |
| `wasm32_wasi`, `android_arm64`, ...       | WebAssembly and Android                                      |

The `xeon4_hopper`, `xeon6_blackwell`, `grace_hopper`, `vera_rubin` and `venice_mi450` presets spell whole machines: a monoversioned build for one CPU and one GPU, with the NVMe engine.
Toolchain files for cross builds sit in this folder as `toolchain-<target>.cmake`.

## Binding Builds

Each binding drives this same CMake, so the switches above reach it through its own build tool.

- __Python.__
  `pip install .` builds through `scikit-build-core` with RocksDB, LevelDB and NVMe on, and `CMAKE_ARGS="-DUSTORE_WITH_LEVELDB=OFF"` leaves an engine out.
- __Rust.__
  `build.rs` maps the crate's `rocksdb`, `leveldb` and `nvme` features onto `USTORE_WITH_*`, forwards `USTORE_MODALITIES`, and skips CMake when `USTORE_LIBRARY_DIR` names installed archives.
- __Go.__
  cgo links `libustore_static` from the linker's path or `CGO_LDFLAGS`, and the `ustore_rocksdb` and `ustore_leveldb` build tags link the engine archives beside it.
- __Mojo.__
  The package opens the shared library at runtime, and `pixi run test` builds it through this CMake.

Every binding's environment honors `USTORE_MARCH=native` and `USTORE_MULTIVERSIONED=OFF`, which seed the cache at the first configure.
