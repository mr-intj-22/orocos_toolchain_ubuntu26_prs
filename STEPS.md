# Steps log

Chronological log of what was done to bring the Orocos Toolchain 2.9 to
Ubuntu 26.04 LTS. Newest entries are at the bottom. Commands are shown as
they were run; `$DEPS` is the local dependency prefix described in step 4.

## 1. Check GitHub SSH access

- `ssh -T git@github.com` first failed (`Host key verification failed`, no
  `~/.ssh`). After a key was set up it answered
  `Hi mr-intj-22! You've successfully authenticated`.

## 2. Inspect the toolchain repositories

- Source list: <https://docs.orocos.org/docs_main/sources.html>.
- Already cloned locally: `orocos_toolchain`, `rtt`, `ocl`, `log4cpp`, all on
  branch `toolchain-2.9` and level with upstream.
- Initialised the seven submodules of `orocos_toolchain` from
  `https://github.com/orocos-toolchain/<name>.git` (the relative submodule
  URLs pointed at forks that do not exist for four of them):

  ```sh
  git submodule init
  for s in rtt ocl log4cpp orogen typelib utilrb rtt_typelib; do
    git config submodule.$s.url https://github.com/orocos-toolchain/$s.git
  done
  git submodule update --recursive
  ```

## 3. Assess Ubuntu 26.04 compatibility (before building)

- Host: Ubuntu 26.04.1 LTS (resolute), x86_64, under WSL2.
- Versions offered by apt: GCC 15.2, CMake 4.2.3, Boost 1.90, Ruby 3.3,
  omniORB 4.3.3, Lua 5.1.5, castxml 0.6.13.
- Expected trouble, from reading the sources: CMake minimum versions below
  3.5 and policy `CMP0026 OLD`; Boost `system` component; `std::auto_ptr`
  and dynamic exception specifications under C++17; Ruby 1.9-2.x era code in
  orogen, typelib and utilrb.

## 4. Create this repository

- Flattened the pinned sources into one repository (no submodules) with
  `git archive HEAD | tar -x` per package, and committed them unmodified as
  the baseline, so that `git diff <first commit>` shows every change made for
  Ubuntu 26.04.

## 5. Get the build dependencies without root

- No compiler, CMake or make was installed and `sudo` needs a password, so
  the Ubuntu 26.04 packages were downloaded (not installed) and unpacked
  into a private prefix. These are the same `.deb` files `apt install` would
  use, only in a different location.

  ```sh
  apt-get -o Dir::State::lists=$S/lists -o Dir::Cache=$S/cache \
          -o Debug::NoLocking=1 update
  apt-get <same options> install --download-only -y --no-install-recommends \
          g++ gcc make libc6-dev binutils cmake pkg-config libboost-dev \
          libboost-{system,filesystem,thread,serialization,test}-dev \
          libboost-{program-options,date-time,regex}-dev libxml2-dev \
          libreadline-dev libncurses-dev omniorb omniidl omniorb-nameserver \
          libomniorb4-dev liblua5.1-0-dev lua5.1 ruby ruby-dev rake castxml
  ```

  Unpacked with `dpkg -x` into `$DEPS`. The compiler was pointed at it with
  `--sysroot` wrappers and `PKG_CONFIG_SYSROOT_DIR`.
- Later replaced by a cleaner setup: a user + mount namespace (`unshare -Urm`)
  that bind-mounts a merged copy of `/usr` (host files plus the unpacked
  packages) over `/usr`. Inside it, g++, cmake, ruby, omniidl and castxml sit
  at their normal paths, so the build runs exactly as it would after
  `apt install`. Nothing on the host was modified.

## 6. Port log4cpp and RTT

- First configure failed: "Compatibility with CMake < 3.5 has been removed".
  Raised every `cmake_minimum_required` to 3.5, including the templates and
  `UseOROCOS-RTT.cmake`.
- Removed RTT's `CMP0026 OLD` block and replaced the `LOCATION` property by a
  post-build copy using generator expressions.
- "Could NOT find Boost": deleted the bundled `FindBoost.cmake`; made the
  `system` component optional.
- log4cpp: removed dynamic exception specifications (error under C++17);
  added `#include <ctime>`.
- RTT: `is_complete()` -> `is_absolute()`, `leaf()` -> `filename()`.
- First RTT `ctest` run: 19 of 46 failed. Cause: my plugin copy step produced
  `lib*.so.2.9.0`, which the plugin loader skips. Fixed with
  `$<TARGET_LINKER_FILE_NAME:...>`.
- Final RTT `ctest`: 46 of 46 pass (CORBA with omniORB and the mqueue
  transport enabled; `corba-ipc-server` and `corba-mqueue-ipc-server` have to
  be started by hand for two of the tests, as upstream).

## 7. Port OCL

- Configure failed with "target Boost::serialization was not found": RTT
  exported Boost imported-target names. Added `ORO_RESOLVE_BOOST_LIBRARIES`
  to RTT to export file paths instead.
- Made Boost.System optional in OCL. No C++ change was needed.
- `-DBUILD_TESTS=ON` fails on an undefined macro (`GLOBAL_ADD_TEST`); this is
  the same upstream and was left off.

## 8. Three components over CORBA

- Wrote `migration_tests/three_components`: Producer, Processor and Consumer
  components, three deployment scripts and a checker program (61 checks:
  naming service, proxies, introspection, life cycle, properties,
  attributes, operations called and sent, buffered and unbuffered data flow,
  peers, periodic execution, clean shutdown).
- Each component runs in its own `deployer-corba-gnulinux` process; the
  checker is a fourth process.
- Found a real RTT bug: calling a zero-argument operation on a CORBA proxy
  through `OperationCallerC` failed ("call() called on incomplete
  OperationCallerC"). Fixed in `rtt/rtt/internal/OperationCallerC.cpp`.
- Two mistakes of my own in the checker (a missing `_duplicate` and deleting
  proxies after the ORB shutdown) caused a crash at exit; fixed.
- Result: 61 passed, 0 failed, three runs in a row.

## 9. OCL tools

- `migration_tests/ocl_tools/ocl_test.lua` (65 checks, run with
  `rttlua-gnulinux`): deployer import / load / connect, Lua ports and
  properties, property marshalling to XML and back, scripting programs and
  state machines, HelloWorld, TimerComponent, file reporting.
- `deploy_xml_test.lua` (11 checks): XML kick-start of the three-component
  pipeline.
- `migration_tests/rt_logging`: real-time logging through OCL's log4cpp
  appender components.
- TaskBrowser driven through a pseudo-terminal; `orocreate-pkg` output built
  and loaded.

## 10. Top-level build

- The super-build cloned or updated submodules. Changed it to use the package
  directories as they are when they are not git checkouts.
- `./configure --prefix=... --enable-corba --omniorb && make install` builds
  log4cpp, RTT and OCL from a clean tree.

## 11. oroGen stack (utilrb, typelib, rtt_typelib, oroGen)

- typelib C++: bundled `FindBoost.cmake` removed, libxml2 headers included
  explicitly. Its two C++ test suites pass.
- typelib / utilrb Ruby, in the order the errors appeared: missing
  `facets/kernel/constant`; `lambda(&block)`; "wrong argument type
  Typelib::CXXRegistry (expected Data)" (allocator not inherited by
  subclasses created before the extension loads, Ruby >= 3.2); keyword
  arguments; `Fixnum`.
- A typelib Ruby test aborted inside libstdc++: `&(*v)[i]` with
  `i == size()`. Replaced by pointer arithmetic on `data()`. One of my edits
  touched two lines where the operand is a raw pointer and broke the build;
  reverted those two lines.
- `container_memory_leak_on_resize.rb` ran out of memory under its 300 MB
  address-space limit. Measured without the limit: resident memory stays at
  30 MB over 30 iterations, so there is no leak; Ruby 3.3 simply maps 468 MB
  at start. Made the limit relative to the start-up size.
- typelib Ruby tests after this: all files pass except the importer tests
  (castxml: 36 of 42; GCC-XML and clang importers not available).
- oroGen: `File.exists?`, positional `ERB.new` arguments, and two
  hash-versus-keyword call sites. After that `orogen` and `typegen` generate
  code.
- The generated CMake code did not configure or link: bundled
  `FindBoost.cmake`, missing include of the RTT macros, missing
  `orogen_pkg_check_modules`, old typekit library names, missing runtime
  path. Fixed in the templates (see MIGRATION.md section 2.4).
- Wrote `migration_tests/typegen_types` (17 checks) and
  `migration_tests/orogen_project` (13 checks). In the first version of the
  typegen test the Lua script called `os.exit()` while the ORB was running,
  which blocks in omniORB's static destructors; the script now returns
  normally.

## 12. Master test script and verification from a clean clone

- `migration_tests/run_all.sh <prefix>` builds the test packages against an
  installed toolchain, starts a naming service if none is running and runs
  all suites.
- Verification: `git clone` of this repository into an empty directory,
  full build with `-DENABLE_CORBA=ON -DCORBA_IMPLEMENTATION=OMNIORB
  -DBUILD_OROGEN=ON`, then `run_all.sh`: 9 of 9 suites pass.
- `-DENABLE_TESTS=ON` given to the top-level build is not forwarded to RTT
  (the super-build collects command-line variables but does not use them;
  left as upstream). Enabled the tests in RTT's build tree directly
  (`cmake -DENABLE_TESTS=ON build/rtt`) and ran `run_all.sh` again with
  `RTT_BUILD_DIR` set. Results are in REPORT.md.
- Also ran oroGen's own Ruby suites once: specification tests 112 of 112;
  loader tests 33 of 77, the failures being mock expectations written for
  Ruby 2 argument passing.

- Found that `run_all.sh` left its logging, typegen and oroGen server
  processes running (it signalled a wrapper shell instead of the program).
  Fixed with `exec`, stopped the leftovers, and re-ran: 9 of 9 suites pass
  with the script's own naming service and no process is left behind.

## 13. Documentation and publishing

- Wrote MIGRATION.md, REPORT.md and the Ubuntu 26.04 section of README.md.
- Installed the GitHub CLI without root (Ubuntu's `gh` package, unpacked to
  `~/.local/bin`) and signed in through the browser device flow.
- `gh repo create orocos_toolchain_ubuntu26 --private --source=. --push`
  created the repository and pushed `main`.

## 14. Review repository with one pull request per original repository

- Created a second, public repository,
  <https://github.com/mr-intj-22/orocos_toolchain_ubuntu26_prs>, whose `main`
  branch is the unmodified upstream import (commit `2b3d214`).
- First split the port into one branch and one pull request per change per
  original repository (33 pull requests).
- Then, as requested, combined them into one pull request per original
  repository (rtt, ocl, log4cpp, orogen, typelib, utilrb, rtt_typelib, and
  orocos_toolchain for the top level, documentation and tests). Each combined
  branch starts from `main` and keeps one commit per change. The 33 earlier
  pull requests were closed in favour of these.
- Checked that merging the eight branches gives exactly the tree of this
  repository. The pull requests are left open and unmerged.

## 15. IMU / AHRS test application

- Wrote `test_apps/imu_ahrs`, all in one folder: message types (typekit
  generated by typegen), the components `ImuSim` (used twice: 200 Hz 9-axis
  and 800 Hz 6-axis, different error models), `MahonyAhrs`, `BodySim` (true
  motion) and `WebMonitor` (page on localhost, keyboard control), a
  deployment script, `run.sh` and a headless `test.sh`.
- First deployment script did not parse: the scripting language does not
  accept a comment after a statement on the same line.
- The first test run showed two weaknesses, both fixed: the magnetometer
  corrected heading with only a fraction of the gain (now the horizontal
  field is used, as a rotation about the vertical), and the filter had to
  learn the gyro bias again when falling back to the slow IMU (now carried
  over from the difference of the two gyros). "Level" was a jump of the true
  attitude; it is now a motion the sensors see.
- Result: `test.sh` 30 of 30 checks, four runs in a row. Measured rates
  200.0 / 800.0 / 1000.0 Hz. The real-time scheduler is requested but not
  granted on this machine (`ulimit -r` is 0), so timing was only measured
  with the normal scheduler.
- Checked the page with headless Chrome on the Windows side
  (`http://localhost:8765/`), which also confirms that the port is reachable
  from Windows.
- Opened as its own pull request in the review repository.
- Later, with sudo: raised only the real-time priority limit of the launching
  shell (`sudo prlimit --pid $$ --rtprio=95:95`); the application still runs
  as the normal user. The threads then run under `SCHED_FIFO` (priorities 90,
  80, 80, 70), `test.sh` passes 30 of 30, and the worst jitter over 20 s is
  1.2 to 2.6 ms, no better than before: WSL2 has no real-time kernel.

## 16. Madgwick filter, magnetometer, time stamps

- Added a second filter, `MadgwickAhrs`, next to Mahony. Both now derive from
  `AhrsBase`, get the same samples, and are compared on the page and at the
  end of `test.sh`.
- Moved the magnetometer out of imu_a into its own component, `MagSim`, at
  50 Hz. It delivers each reading one period (20 ms) late, stamped with the
  time of the measurement. New message type `MagSample`.
- The filters now compare every reading with the attitude at the time of its
  stamp, using a short history of how the body turned, instead of with the
  present attitude. Checked by switching it off: in a turn at 180 deg/s the
  mean error goes from about 0.7 to 3.5 deg (Mahony) and 1.1 to 3.9 deg
  (Madgwick).
- Found while testing: knocking the estimate off by 40 deg made both filters
  learn a wrong gyro bias of 1 to 2 deg/s, which took tens of seconds to
  fade; after a reset in an inverted attitude it was over 4 deg/s. Added a
  limit on the bias estimate (3 deg/s).
- A test failure that was the test's fault: it asked the body to level while
  the previous turn command was still held, which cancels levelling.
- Result: `test.sh` 55 of 55 checks, three runs in a row, with `SCHED_FIFO`.

## 17. Filter rate

- The filters used to wake up and publish on every sample of every sensor,
  about 1050 times per second (800 + 200 + 50), a quarter of the outputs
  without a new gyro step. Now they publish once per sample of the gyro in
  use: 800 Hz, or 200 Hz when imu_a has taken over. Readings of the other
  sensors are folded in as corrections and go out with the next gyro step.
- Result: `test.sh` 56 of 56 checks, three runs in a row; both filters
  measure 800.0 Hz, and 200.0 Hz on imu_a alone. Accuracy unchanged within
  run-to-run variation.

## 18. IMU / AHRS application over CORBA

- Added a second deployment of the test application: body and sensors in one
  `deployer-corba` process, filters and monitor in another, with a private
  omniNames. `run_corba.sh` starts it, `test.sh <port> corba` tests it. No
  component code changed.
- The first runs crashed in the filters with "stack smashing detected". Not a
  fault of the application or of RTT: my build directory was an incremental
  one, and four object files of the generated typekit and its CORBA transport
  were still compiled against the message header from before the
  magnetometer change, with a larger `ImuSample`. In one process the stale
  transport was never used, so it went unnoticed. A build from scratch works.
  Worth knowing: after changing a message header, the typekit that typegen
  generates is not reliably rebuilt by `make`; build it from scratch.
- Two smaller things: RTT registers components under `TaskContexts/` in the
  naming service, and a shell script started in the background ignores INT,
  so the test stops the launcher with TERM.
- Result: 57 of 57 checks over CORBA, twice; 56 of 56 in one process, from
  the same clean build.
