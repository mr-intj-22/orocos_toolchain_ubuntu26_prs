# Migration report: Orocos Toolchain 2.9 on Ubuntu 26.04 LTS

## Result

The complete toolchain builds and runs on Ubuntu 26.04.1 LTS (x86_64):
log4cpp, RTT, OCL, and the oroGen stack (utilrb, typelib, rtt_typelib,
oroGen). CORBA (omniORB 4.3.3) and the POSIX message-queue transport are
enabled.

Verified from a clean `git clone` of this repository, built with
`-DENABLE_CORBA=ON -DCORBA_IMPLEMENTATION=OMNIORB -DBUILD_OROGEN=ON`, and
with RTT's unit tests enabled in its build tree afterwards:

| Suite | Result |
|---|---|
| Build of all seven packages | succeeds |
| RTT's own unit tests (`ctest`) | 46 of 46 pass |
| Three components in three processes over CORBA | 61 of 61 checks pass |
| OCL tools from Lua (deployer, marshalling, scripting, reporting, timer, HelloWorld) | 65 of 65 checks pass |
| XML deployment (kick-start) | 11 of 11 checks pass |
| TaskBrowser on a pseudo-terminal | pass |
| Real-time logging to file | pass |
| `orocreate-pkg`: generated package builds and loads | pass |
| typegen: generated typekit, struct sent over CORBA | 17 of 17 checks pass |
| oroGen: generated component in its generated deployment, over CORBA | 13 of 13 checks pass |

Other test suites that ship with the sources, run once by hand:

| Suite | Result |
|---|---|
| typelib C++ tests | 2 of 2 pass |
| typelib Ruby tests, excluding importers | all files pass |
| typelib castxml importer tests | 36 of 42 pass (see below) |
| oroGen specification tests (`suite_spec.rb`) | 112 of 112 pass |
| oroGen loader tests (`suite_loaders.rb`) | 33 of 77 pass (see below) |

The last nine rows are what `migration_tests/run_all.sh` runs. The whole set
passed in two consecutive runs. In one earlier run RTT's `ports_test` failed
immediately; it passed when run alone and in every later run, and the cause
was not found.

## What the three-component test covers

Producer, Processor and Consumer each run in their own
`deployer-corba-gnulinux` process and register with the naming service. A
fourth process, the checker, connects to all three and runs 61 checks:

- lookup through the naming service and proxy creation;
- remote introspection of ports, operations, properties and attributes;
- the life cycle driven remotely: configure, start, stop, cleanup, and the
  refusal to start an unconfigured component;
- properties and attributes read and written remotely (numbers and strings);
- operations called in the caller's thread and in the component's own
  thread, sent asynchronously and collected, with a string return value and
  a reference out-argument;
- buffered data flow through all three processes for `double`,
  `std::vector<double>` and `std::string`, with the sums checked;
- component-to-component calls: the Consumer calls and sends an operation of
  the Processor, which lives in another process;
- a remote output port connected to a local input port of the checker;
- disconnecting a port, and reconnecting it with an unbuffered connection;
- periodic execution (10 ms period, cycle count checked);
- shutdown through the proxies, all three server processes still alive at
  the end, and a clean ORB shutdown.

## How it went

**Build system first.** Nothing configured at the start: CMake 4 rejects the
declared minimum versions, and the bundled Boost finders cannot find Boost
1.90. These were mechanical fixes. Two were less obvious: the build-tree
copy of RTT's plugins had to keep unversioned file names (19 of 46 RTT tests
failed until it did), and RTT had to stop exporting Boost's imported-target
names to downstream packages.

**Little C++ had to change.** log4cpp needed its dynamic exception
specifications removed; RTT needed two renamed Boost.Filesystem calls. OCL
needed no C++ change. The CORBA transport worked on omniORB 4.3 as it was.

**The tests found one real RTT bug.** Calling an operation without arguments
on a CORBA proxy through the scripting interface failed. The cause is in
`OperationCallerC` and is independent of the Ubuntu version. It is fixed.

**The oroGen stack took the most iterations.** It is Ruby code written for
Ruby 2, and each fix exposed the next error: removed methods, keyword
arguments, an allocator change in Ruby 3.2 that broke typelib's C extension,
and an out-of-range `&v[i]` that Ubuntu's hardened libstdc++ turns into an
abort. After the Ruby side worked, the CMake code oroGen generates turned out
to be inconsistent on this branch regardless of platform, and was fixed in
the templates.

**Corrections made along the way.** Three mistakes were mine and were caught
by the tests: an empty source file committed by accident (removed), two
lifetime errors in the checker program, and an edit to typelib that broke its
build for one iteration (reverted).

## Open points

- **castxml importer tests, 6 of 42 fail.** They compare metadata strings
  recorded with an older castxml. The types imported are correct; typegen and
  oroGen use this importer in the two passing suites above.
- **oroGen loader tests, 44 of 77 fail.** The failures are in the tests'
  mocks, which expect options as a positional hash where the code passes
  keywords. The loaders themselves are exercised by every `orogen` and
  `typegen` run. The mocks were not updated. oroGen's code-generation test
  suites (`suite_gen.rb`) were not run.
- **OCL's own unit tests do not configure**, same as upstream.
- **Warnings remain** (deprecations in CMake and libstdc++, and
  `ServiceRequester::requires()` being a C++20 keyword). They do not affect
  the default C++17 build.
- **How the build environment was provided.** The machine had no compiler
  and no root access, so the Ubuntu 26.04 packages were downloaded and
  presented at their normal `/usr` paths inside a private mount namespace.
  The compilers, libraries and versions are exactly those of `apt install`,
  but a build after a real `apt install` of the packages listed in the README
  has not been done.
- **Not tested:** TAO, real-time targets other than `gnulinux`, static
  builds, ROS integration.

## Reproducing

```sh
./configure --prefix=$HOME/orocos-2.9 --enable-corba --omniorb -DBUILD_OROGEN=ON
make install -j$(nproc)
migration_tests/run_all.sh $HOME/orocos-2.9
```

`run_all.sh` prints one line per suite and exits with the number of failed
suites. To include RTT's unit tests, enable them in RTT's build tree and
name it (the top-level build does not forward `ENABLE_TESTS`):

```sh
cmake -DENABLE_TESTS=ON build/rtt && make -C build/rtt -j$(nproc)
RTT_BUILD_DIR=$PWD/build/rtt migration_tests/run_all.sh $HOME/orocos-2.9
```

## Publishing

Published as <https://github.com/mr-intj-22/orocos_toolchain_ubuntu26>,
branch `main`. The first commit holds the unmodified upstream sources, so
`git diff 2b3d214 HEAD` shows every change made for Ubuntu 26.04.
