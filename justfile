# Build, flash and log helpers for the 302_psu channel module (STM32F413RG).
#
#   just                       # this list, with examples
#   just build blink           # one main, all four variants
#   just build-all             # every main, all variants; silence is the pass condition
#   just flash blink         # write blink_release_log to the board over its J-Link
#   just log blink           # uc_log_printer on that image
#
# Mains: the firmware (psu302) and the examples (examples/NN_name/main.cpp, one per chip feature).
#
# Dependencies (Kvasir SDK, chip_stm32f413, kvasir_devices) are sibling checkouts by default,
# overridable with `just chip_root=/path build ...` or $KVASIR_ROOT / $CHIP_ROOT /
# $KVASIR_DEVICES_ROOT; without the siblings CMakeLists.txt clones all three with FetchContent.
# The part is fixed by chip_stm32f413 (STM32F413RG).
# The justfile's own tools (fw.py, tidy.py) come from a shallow SDK clone in .kvasir_sdk/
# when there is no sibling Kvasir_SDK (see kvasir_root below).
#
# `just` itself: `sudo pacman -S just` (or `cargo install just`).

set shell := ["bash", "-euo", "pipefail", "-c"]
# Assignments are evaluated when a recipe uses them: the compiler/library mapping (fw.py config) starts python only
# for a recipe that needs a tree, never for a root recipe that merely loads this module.
set lazy := true

root := source_directory()
self := source_file()   # not justfile(): that names the ROOT justfile when loaded as a module
tree := parent_directory(root)
# The ARM compiler: clang (the default) or gcc. `just compiler=gcc build-all` here, or KVASIR_COMPILER=gcc in the
# environment (the work tree's `just compiler=gcc build` sets it for every module). A gcc build has trees of its
# own - the clang tree's name with _gcc - so both stay configured side by side.
compiler := env('KVASIR_COMPILER', 'clang')
# The C and C++ libraries: llvm (libc++ + llvm-libc, clang's default) or newlib (libstdc++ + newlib, gcc's default).
# `just libs=newlib build-all` here, or KVASIR_LIBS in the environment (the work tree's `just libs=newlib build`).
# The compiler's own default keeps the tree name above; the other one adds _newlib (clang) or _llvm (gcc): build,
# build_newlib, build_gcc, build_gcc_llvm.
libs := env('KVASIR_LIBS', if compiler == "gcc" { "newlib" } else { "llvm" })
compiler_suffix := shell('python3 -B "$1" config --compiler "$2" --libs "$3" suffix', fw, compiler, libs)
compiler_flag := shell('python3 -B "$1" config --compiler "$2" --libs "$3" cmake-flags', fw, compiler, libs)
build_dir := root / "build" + compiler_suffix
# No -j on the cmake --build lines: ninja picks its own parallelism (cpus + 2)
# and, under the work tree's `just build`, draws from GNU make's shared job
# pool instead - an explicit -j would opt it out of that pool.

# Kvasir_SDK: $KVASIR_ROOT, else the sibling checkout, else a shallow clone of master (no submodules) in .kvasir_sdk/ -
# only for its tools (fw.py, tidy.py), which every recipe needs before CMake runs; CMake fetches its own copy into
# build/_deps. `just clean-all` removes the clone, the next recipe clones master again.
sibling_sdk := tree / "Kvasir_SDK"
kvasir_root := env('KVASIR_ROOT', if path_exists(sibling_sdk / "tools" / "fw.py") == "true" { sibling_sdk } else { root / ".kvasir_sdk" })
# The shared guard and build-all filter (Kvasir_SDK/tools/fw.py), from the SDK this tree builds with
fw := shell('[ -f "$1/tools/fw.py" ] || [ "$1" != "$2" ] || git clone --quiet --depth 1 https://github.com/kvasir-io/Kvasir_SDK.git "$1" >&2; echo "$1/tools/fw.py"', kvasir_root, root / ".kvasir_sdk")
chip_root := env('CHIP_ROOT', tree / 'chip_stm32f413')
devices_root := env('KVASIR_DEVICES_ROOT', tree / 'kvasir_devices')

probe := ""

# What `just` lists. build-all does not read it: it builds CMakeLists.txt's all_<variant> umbrellas, which every
# psu302_main joins, so a main missing here is still built.
mains := "psu302 blink timer_tick fan usart_echo spi_adc i2c_temp adc_vin watchdog can boot_guard resources flash health_watchdog fault_inject"
variants := "debug release release_log sanitize"
umbrellas := "all_" + replace(variants, " ", " all_")
default_variant := "release_log"

# This list, with examples. `just` on its own.
default:
    @just --list --unsorted
    @echo ""
    @echo "EXAMPLES"
    @echo "  just build blink               one main, all four variants"
    @echo "  just build-all                   every main, all variants"
    @echo "  just flash blink               build {{ default_variant }}, then write it to the board"
    @echo "  just log blink                 uc_log_printer on that image"
    @echo ""
    @echo "MAINS     {{ mains }}"
    @echo "VARIANTS  {{ variants }}"
    @echo "PATHS     KVASIR_ROOT  {{ kvasir_root }}"
    @echo "          CHIP_ROOT    {{ chip_root }}"
    @echo "          DEVICES_ROOT {{ devices_root }}"
    @echo "          (missing ones are cloned by FetchContent into build/_deps)"

# Wipe a build tree the checkout outgrew: a moved source directory, a recorded dependency checkout (any *_ROOT in
# the cache) that no longer exists, a tree configured with another generator (every recipe here drives Ninja), or a
# configure that never finished (an interrupted one leaves a CMakeCache.txt without CMAKE_PROJECT_NAME). Without
# this CMake refuses outright: "the current CMakeCache.txt directory ... is different than the directory".
# Kvasir_SDK/tools/fw.py guard.
[private]
guard:
    @python3 -B "{{ fw }}" guard --tree "{{ build_dir }}" --source "{{ root }}"

# Configure build/ if it is not configured yet (no-op afterwards)
configure: guard
    #!/usr/bin/env bash
    set -euo pipefail
    # build.ninja, not CMakeCache.txt: an interrupted configure leaves a cache and no build files.
    if [ -f "{{ build_dir }}/build.ninja" ]; then exit 0; fi
    # All three roots or none: a half-filled set would mix a sibling SDK with
    # freshly cloned masters of the other two; the tools clone in .kvasir_sdk/
    # has no submodules and never goes to CMake.
    roots=()
    if [ "{{ kvasir_root }}" != "{{ root }}/.kvasir_sdk" ] && [ -d "{{ chip_root }}" ] && [ -d "{{ devices_root }}" ]; then
        roots=(-DKVASIR_ROOT="{{ kvasir_root }}"
               -DCHIP_ROOT="{{ chip_root }}"
               -DKVASIR_DEVICES_ROOT="{{ devices_root }}")
    else
        echo "==> no sibling checkouts; FetchContent will clone into {{ build_dir }}/_deps"
    fi
    # CC/CXX are for the NATIVE sub-builds (uc_log_printer, svd_converter);
    # the ARM toolchain file is chosen by the SDK from COMPILE_TARGET.
    env CC=clang CXX=clang++ cmake -S "{{ root }}" -B "{{ build_dir }}" -G Ninja \
        {{ compiler_flag }} \
        "${roots[@]}" \
        -DUSE_FORCE_FETCH=ON \
        {{ if probe == "" { "" } else { "-DJLINK_PROBE='" + probe + "'" } }}

# Wipe build/ and configure it again
reconfigure: clean configure

# Build one main, all four variants. e.g. `just build blink`
build main: configure
    cmake --build "{{ build_dir }}" --target {{ main }}

# Every main in every variant. Silence is the pass condition - a warning is a failure.
build-all: configure
    @python3 -B "{{ fw }}" build-all --tree "{{ build_dir }}" --ok "every main built warning-free in all four variants" -- {{ umbrellas }}

# The host trees (tests/, tui/) build as CI does: Release with its asserts (-O3, no NDEBUG; their CMakeLists' default,
# spelled out). A tree configured otherwise before (Debug, or Release with NDEBUG) is switched in place, once.
release_with_asserts := "-DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE=-O3"
ra_in_place := 'grep -qxF CMAKE_BUILD_TYPE:STRING=Release "$dir/CMakeCache.txt" && grep -qxF CMAKE_CXX_FLAGS_RELEASE:STRING=-O3 "$dir/CMakeCache.txt" || cmake "$dir" ' + release_with_asserts + ' > /dev/null'

# The host tests of the application logic (tests/): dither, scaling, fan curve, relays, calibration record, protocol
test:
    #!/usr/bin/env bash
    set -euo pipefail
    dir="{{ root }}/build/tests"
    if [ ! -f "$dir/CMakeCache.txt" ]; then
        cmake -S "{{ root }}/tests" -B "$dir" -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_COMPILE_WARNING_AS_ERROR=ON \
            {{ release_with_asserts }}
    else
        {{ ra_in_place }}
    fi
    cmake --build "$dir"
    ctest --test-dir "$dir" --output-on-failure -j{{ num_cpus() }}

# Builds tui/ into build_tui/ on first use (with the glaze the firmware build has already fetched; RTXUI is fetched
# into build_tui itself), then
# connects to the duplex socket `just log psu302` opens (build/rtt_log/psu302_<variant>/duplex.0.sock, whichever
# variant runs) - or to the path given: `just tui /dev/ttyUSB0` (the DEBUG header's UART), `just tui x/duplex.0.sock`.
# `just tui --dump [on|off|get|store|set=V,A|volts=V|amps=A|fan=auto|N|cal=a,b,c,d,e ...] [seconds=N] [until=REGEX ...] [socket=PATH]`
# prints the reports without a screen; `just tui --render [socket=PATH] [WxH] [until=REGEX | keys=TEXT | click=TEXT ...]`
# prints the screen once, as text, after those steps.
# The remote control (psu302_tui): live status, setpoints, output, fan, calibration
[positional-arguments]
tui *args: _tui-build
    "{{ root }}/build_tui/psu302_tui" "$@"

# The tui's end-to-end test: psu302_tui --dump and --render against psu302_fake (the firmware's Controller behind a unix
# socket)
tui-test: _tui-build
    ctest --test-dir "{{ root }}/build_tui" --output-on-failure -j{{ num_cpus() }}

[private]
_tui-build:
    #!/usr/bin/env bash
    set -euo pipefail
    dir="{{ root }}/build_tui"
    if [ ! -f "$dir/build.ninja" ]; then
        hints=()
        for pair in "GLAZE:{{ root }}/build/_deps/glaze-src"; do
            [ -d "${pair#*:}" ] && hints+=("-DFETCHCONTENT_SOURCE_DIR_${pair%%:*}=${pair#*:}")
        done
        env CXX=clang++ cmake -S "{{ root }}/tui" -B "$dir" -G Ninja {{ release_with_asserts }} "${hints[@]}"
    else
        {{ ra_in_place }}
    fi
    cmake --build "$dir"

# Which J-Link the board is on, asked before anything touches it (Kvasir_SDK/tools/fw.py): `just probe=<nickname or
# serial> ...` puts the tree on it, and there it stays; no name anywhere is refused
[private]
_jlink: configure
    @python3 -B "{{ fw }}" jlink --tree "{{ build_dir }}" --want '{{ probe }}'

# Build a main's variant and write it to the board over J-Link
flash main variant=default_variant: _jlink
    cmake --build "{{ build_dir }}" --target flash_{{ main }}_{{ variant }}

# Run uc_log_printer against a flashed main's log
log main variant=default_variant: _jlink
    cmake --build "{{ build_dir }}" --target log_{{ main }}_{{ variant }}

# Reset the board through the probe
reset: _jlink
    cmake --build "{{ build_dir }}" --target reset

# Every target CMake generates, for when a name is not obvious
targets: configure
    @cmake --build "{{ build_dir }}" --target help | sed 's/^\.\.\. //' | sort

# Remove build/
clean:
    rm -rf "{{ build_dir }}"

# Every build tree this repo makes (build/, the tui's build_tui/) and the cloned SDK tools (.kvasir_sdk/)
clean-all: clean
    rm -rf "{{ root }}/build_tui" "{{ root }}/.kvasir_sdk"

# --- clang-tidy ----------------------------------------------------------------

# Kvasir_SDK/tools/tidy.py with the SDK's .clang-tidy: findings in this repository fail, the libraries' count as
# foreign. `just tidy --changed`, `just tidy --fix`, `--audit <check>`, `--only '<glob>'`. A gcc tree (compiler=gcc)
# is refused.
# clang-tidy over the firmware's clang tree and the host tests' tree (exit 0 clean, 1 findings)
[positional-arguments]
tidy *args: configure
    #!/usr/bin/env bash
    set -euo pipefail
    trees=(--tree "{{ build_dir }}")
    [ ! -f "{{ root }}/build/tests/compile_commands.json" ] || trees+=(--tree "{{ root }}/build/tests")
    exec python3 -B "{{ kvasir_root }}/tools/tidy.py" "${trees[@]}" --repo "{{ root }}" \
        {{ if path_exists(tree / "tools" / "tidy_keep_workspace.toml") == "true" { "--overlay '" + tree / "tools" / "tidy_keep_workspace.toml" + "'" } else { "" } }} "$@"

# The configured clang trees `tidy` reads, one per line (the workspace's `just tidy` collects them)
tidy-trees:
    #!/usr/bin/env bash
    set -euo pipefail
    d=$(KVASIR_COMPILER=clang KVASIR_LIBS=llvm just --justfile "{{ source_file() }}" --evaluate build_dir)
    [ ! -f "$d/compile_commands.json" ] || echo "$d"
    [ ! -f "{{ root }}/build/tests/compile_commands.json" ] || echo "{{ root }}/build/tests"
