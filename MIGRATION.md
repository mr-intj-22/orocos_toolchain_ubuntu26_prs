# Migrating the Orocos Toolchain 2.9 to Ubuntu 26.04 LTS

This document lists what is different on Ubuntu 26.04 ("resolute") compared
with the systems the Orocos Toolchain 2.9 was written for, and what had to
change in the sources because of it. It stays at a high level; the exact
edits are in the git history (`git diff 2b3d214 HEAD -- . ':!migration_tests'`
shows all of them: 63 files, +234 / -3247 lines, most of the removed lines
being three bundled copies of `FindBoost.cmake`).

For how the work went and what was tested, see [REPORT.md](REPORT.md). For
the step-by-step log, see [STEPS.md](STEPS.md).

## 1. What changed in the platform

| Component | Toolchain 2.9 era (Ubuntu 16.04 - 20.04) | Ubuntu 26.04 | Effect on the toolchain |
|---|---|---|---|
| CMake | 2.8 - 3.16 | 4.2.3 | Projects declaring a minimum below 3.5 are rejected. Policy `CMP0026 OLD` (the `LOCATION` target property) no longer exists. |
| GCC | 5 - 9, default C++98/C++14 | 15.2, default C++17 | Dynamic exception specifications (`throw(X)`) are errors. Some headers no longer pull in `<ctime>` indirectly. |
| libstdc++ | assertions off | built with `_GLIBCXX_ASSERTIONS` | `&v[v.size()]` aborts the process instead of silently working. |
| Boost | 1.58 - 1.71 | 1.90 | No `boost_system` library (header-only since 1.69). CMake finds Boost through `BoostConfig.cmake`, which returns imported targets (`Boost::thread`) instead of file paths. Old Boost.Filesystem v2 names are gone. |
| Ruby | 2.3 - 2.7 | 3.3.8 | Keyword arguments are separate from hashes; `lambda(&block)`, `File.exists?`, `Fixnum` and positional `ERB.new` arguments were removed; allocators are fixed when a subclass is created. |
| Ruby gems | facets 2/3 | facets 4.3 | `facets/kernel/constant` no longer exists. |
| libxml2 | 2.9 | 2.15 | Headers no longer include each other; `parser.h` and `tree.h` must be included explicitly. |
| GCC-XML | available | gone | typelib must use its castxml importer (castxml 0.6.13 is packaged). |
| omniORB | 4.1 - 4.2 | 4.3.3 | No source change needed. |
| Lua | 5.1 | 5.1.5 still packaged | No source change needed. |

## 2. Changes required, by area

### 2.1 Build system (all packages)

- **Minimum CMake version.** Every `cmake_minimum_required` (and one
  `cmake_policy(VERSION ...)`) was raised to 3.5. This includes the files the
  toolchain *generates or installs* for user packages: `UseOROCOS-RTT.cmake`,
  the `orocreate-pkg` templates and the oroGen templates.
- **`LOCATION` target property (RTT).** RTT copied its typekit and plugin
  libraries into the build tree using the `LOCATION` property under
  `CMP0026 OLD`. This is now a post-build `add_custom_command` using
  `$<TARGET_FILE:...>`. The copy must keep the unversioned file name
  (`$<TARGET_LINKER_FILE_NAME:...>`), because the plugin loader ignores
  `lib*.so.2.9.0`.
- **Bundled `FindBoost.cmake` removed** from RTT, typelib and the oroGen
  templates. These copies predate Boost 1.70 and cannot find Boost 1.90.
  CMake's own lookup is used instead.
- **Boost.System is optional** everywhere (RTT, OCL, typelib, generated
  oroGen deployments). Boost.Filesystem remains required.
- **Boost imported targets.** RTT writes the Boost libraries it uses into its
  installed `.pc` and CMake config files. With Boost 1.90 these would contain
  target names such as `Boost::serialization`, which downstream packages
  cannot resolve. A small macro (`ORO_RESOLVE_BOOST_LIBRARIES`) turns them
  back into library file paths before they are exported.
- **Top-level build.** The super-build expected git submodules. It now also
  accepts the packages as plain directories, which is how this repository
  stores them.

### 2.2 C++ sources

- **log4cpp:** removed `throw(std::invalid_argument)` and
  `throw(ConfigureFailure)` from 12 files; added `#include <ctime>` in
  `DailyRollingFileAppender.hh`.
- **RTT:** `boost::filesystem::path::is_complete()` became `is_absolute()`
  and `leaf()` became `filename()` in the plugin and component loaders.
- **typelib:** include libxml2's `parser.h`, `tree.h` and `xmlstring.h`
  explicitly; replace `&v[i]` by `v.data() + i` where `i` can equal
  `v.size()` (container resize and copy code, Ruby extension).

### 2.3 Ruby sources (typelib, utilrb, oroGen)

- `lambda(&block)` replaced by `block`.
- Options passed consistently as keywords, and the two public entry points
  that old callers use with a hash (`Registry#import`, `CXX.preprocess`)
  accept both forms.
- `File.exists?` replaced by `File.exist?`; `Fixnum` by `Integer`.
- `ERB.new(src, nil, "<>", name)` became
  `ERB.new(src, trim_mode: "<>", eoutvar: name)`.
- utilrb: `facets/kernel/constant` replaced by `const_get` (the same change
  upstream utilrb 3.2 made).
- typelib's Ruby extension: `typelib.rb` defines subclasses of `Type`,
  `Registry` and `MetaData` before the C extension registers their allocator.
  Up to Ruby 3.1 subclasses looked the allocator up at `new`; since 3.2 it is
  copied when the subclass is created. The extension now hands the allocator
  down to the existing subclasses when it is loaded.

### 2.4 Defects found on the way that are not specific to Ubuntu 26.04

These were already wrong upstream on the `toolchain-2.9` branch, but they
blocked the tests, so they are fixed here:

- **RTT, remote operations without arguments.** `OperationCallerC`'s
  `setCaller()` copy path dropped the resolved operation when the operation
  had no arguments, so `call()` failed with "call() called on incomplete
  OperationCallerC". Seen when calling zero-argument operations on a CORBA
  proxy through the scripting interface.
- **oroGen templates** were left half-way through a move to the RTT CMake
  macros: typekits are built with `orocos_typekit()`, but projects did not
  load `UseOROCOS-RTT.cmake`, typegen typekits did not define
  `orogen_pkg_check_modules()`, task libraries and deployments linked the
  typekit under its old library name, and the runtime path did not contain
  the directory the typekit is installed to.

### 2.5 What did not need changing

OCL needed only the CMake minimum and the optional Boost.System. The CORBA
transport (omniORB 4.3), the POSIX message-queue transport, the Lua bindings,
the scripting engine, the deployer, the TaskBrowser and `rtt_typelib` compile
and work unchanged.

## 3. What a user of the toolchain has to change

For component packages built against this toolchain:

- Declare `cmake_minimum_required(VERSION 3.5)` or newer.
- Do not link `boost_system`; do not ship an old `FindBoost.cmake`.
- Remove dynamic exception specifications; the code is compiled as C++17 by
  default.
- For oroGen: set `TYPELIB_CXX_LOADER=castxml` or leave it unset (castxml is
  the default); GCC-XML is not available. Install the gems `facets` and
  `metaruby`.
- `rttlua-corba` only initialises its ORB when the command line contains a
  `--` separator (this is unchanged behaviour, but easy to miss).

## 4. Known limitations

- **Deprecation warnings remain.** CMake warns that compatibility with
  versions below 3.10 will be removed, and about the `FindBoost` module
  (policy `CMP0167`). GCC warns about `std::unary_function` /
  `std::binary_function` and that `ServiceRequester::requires()` uses a name
  that is a keyword in C++20. None of them affects C++17 builds, but RTT's
  public headers will not compile as C++20 until `requires()` is renamed,
  which is an API change and was left alone.
- **typelib's castxml importer:** 6 of its 42 Ruby tests fail. All six
  compare metadata text (for example `::std::vector<double>` now comes
  without the allocator argument) against strings recorded with an older
  castxml. The imported types themselves are correct, and typegen and oroGen
  work with them. The GCC-XML and clang importer tests cannot run because
  those tools are not available.
- **OCL's own unit tests** (`-DBUILD_TESTS=ON`) do not configure: they call a
  CMake macro that does not exist in the OCL tree. This is the same upstream.
- **oroGen's own Ruby test suite** was not run. oroGen was tested through
  its two uses: `typegen` and a generated component project.
- **Not tested:** the TAO ORB, the Xenomai / LXRT / macOS / Windows targets,
  static builds (`BUILD_STATIC`), and ROS integration.
