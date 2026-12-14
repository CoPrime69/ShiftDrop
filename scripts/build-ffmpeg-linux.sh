#!/usr/bin/env bash
# Builds the Linux app's ffmpeg: FFmpeg and the few libraries it needs, built natively for x86-64 Linux
# and linked into one program. LGPL only: no --enable-gpl, no --enable-nonfree.
#
# It is built from the same sources as Windows' ffmpeg.exe: the pins (`sources` and `tarballs`) are
# read from scripts/build-ffmpeg.sh, which this never runs or changes, and the components from
# scripts/ffmpeg-components.txt, less what only Windows has (linux_skip below). The libraries are linked
# in statically and glibc dynamically, so NVENC and NVDEC can load NVIDIA's driver. It runs where the
# glibc is at least the one it was built with, so it is built on the oldest system it is for (a package,
# on each release it is for). CI runs it in a fedora:44 container (.github/workflows/linux.yml); on
# Fedora it needs:
#   sudo dnf install gcc gcc-c++ libstdc++-static make nasm meson ninja-build cmake pkgconf autoconf automake libtool git curl xz diffutils
#
#   scripts/build-ffmpeg-linux.sh [work dir] [output dir]   (defaults: build/ffmpeg-work-linux, build/ffmpeg-linux)
#   scripts/build-ffmpeg-linux.sh --pins                    (prints the pins it reads; CI's cache key has them)
#
# Every source is pinned: a git tag and the commit it must resolve to, or a tarball and its SHA-256.
# A moved tag or a changed download stops the build. The output folder gets ffmpeg, FFMPEG-LICENSE.txt
# (FFmpeg's and every library's licence), FFMPEG-SOURCE.txt (versions, sources and the exact configure
# line) and ffmpeg-sources.tar.xz (the complete corresponding source; SKIP_SOURCES=1 leaves it out).
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)

# build-ffmpeg.sh's `sources=(` and `tarballs=(` blocks, as they are written there.
pins() {
  awk '/^(sources|tarballs)=\($/ { on = 1 } on { print } on && /^\)$/ { on = 0 }' "$here/build-ffmpeg.sh"
}
if [ "${1:-}" = --pins ]; then pins; exit 0; fi

work=$(mkdir -p "${1:-build/ffmpeg-work-linux}" && cd "${1:-build/ffmpeg-work-linux}" && pwd)
out=$(mkdir -p "${2:-build/ffmpeg-linux}" && cd "${2:-build/ffmpeg-linux}" && pwd)
components=$here/ffmpeg-components.txt
src=$work/src
prefix=$work/prefix
jobs=$(nproc)

# What Linux leaves out of the components file: Windows' own encoder and GPU decoding (Media
# Foundation, DXVA2, Direct3D 11), and AMF and QSV, which on Linux need VA-API's library (libva)
# linked in. NVENC and NVDEC load NVIDIA's driver by themselves.
linux_skip=(h264_mf h264_amf h264_qsv '*_dxva2' '*_d3d11va' '*_d3d11va2')
# The pinned sources this script builds, and those it leaves out with them: QSV's dispatcher (libvpl)
# and AMF's headers.
built=(ffmpeg zlib dav1d libvpx opus ogg vorbis openh264 nv-codec-headers lame)
not_built=(libvpl amf)

log() { printf '\n=== %s\n' "$*"; }
field() { local IFS='|'; set -f; local a=($1); set +f; echo "${a[$2]}"; }
among() { local x=$1 y; shift; for y in "$@"; do [ "$x" = "$y" ] && return 0; done; return 1; }

# The pins are taken only if every line is a block's first or last line, a comment or one quoted
# string with nothing in it the shell would expand, so reading them runs nothing.
read_pins() {
  local text line ok='^(sources|tarballs)=\($|^\)$|^[[:space:]]*(#.*)?$' pin='^[[:space:]]*"[^"$`\\]*"$'
  text=$(pins)
  # The two blocks are the only place the pins are set: anything else (a later sources+=(...)) would
  # be missed here.
  [ "$(grep -cE '(^|[;[:space:]])(sources|tarballs)(\[[^]]*\])?\+?=' "$here/build-ffmpeg.sh")" = 2 ] ||
    { echo "build-ffmpeg.sh sets its pins outside the sources=( and tarballs=( blocks" >&2; exit 1; }
  while IFS= read -r line; do
    [[ $line =~ $ok || $line =~ $pin ]] || { echo "build-ffmpeg.sh: a pin this script can't read: $line" >&2; exit 1; }
  done <<<"$text"
  sources=() tarballs=()
  eval "$text"
  [ "${#sources[@]}" -gt 0 ] && [ "${#tarballs[@]}" -gt 0 ] || { echo "no pins found in build-ffmpeg.sh" >&2; exit 1; }

  # Each pinned source is built or left out on purpose; a new one stops the build until it is one or
  # the other here.
  local s name names=() kept=()
  for s in "${sources[@]}" "${tarballs[@]}"; do
    name=$(field "$s" 0)
    names+=("$name")
    among "$name" "${built[@]}" "${not_built[@]}" || {
      echo "build-ffmpeg.sh pins $name, which build-ffmpeg-linux.sh neither builds nor leaves out" >&2; exit 1; }
  done
  for name in "${built[@]}"; do
    among "$name" "${names[@]}" || { echo "build-ffmpeg.sh has no pin for $name" >&2; exit 1; }
  done
  for s in "${sources[@]}"; do among "$(field "$s" 0)" "${not_built[@]}" || kept+=("$s"); done
  sources=("${kept[@]}")
  kept=()
  for s in "${tarballs[@]}"; do among "$(field "$s" 0)" "${not_built[@]}" || kept+=("$s"); done
  tarballs=("${kept[@]}")
}

fetch() {
  mkdir -p "$src"
  for s in "${sources[@]}"; do
    local name url tag commit
    name=$(field "$s" 0) url=$(field "$s" 1) tag=$(field "$s" 2) commit=$(field "$s" 3)
    if [ "$(git -C "$src/$name" rev-parse HEAD 2>/dev/null)" != "$commit" ]; then
      rm -rf "$src/$name"
      log "fetch $name $tag"
      git -c advice.detachedHead=false clone -q --depth 1 --branch "$tag" "$url" "$src/$name"
    fi
    local got
    got=$(git -C "$src/$name" rev-parse HEAD)
    [ "$got" = "$commit" ] || { echo "$name: tag $tag is $got, expected $commit" >&2; exit 1; }
  done
  for t in "${tarballs[@]}"; do
    local name url sha file
    name=$(field "$t" 0) url=$(field "$t" 1) sha=$(field "$t" 2)
    file=$src/$(basename "$url")
    if [ ! -f "$file" ] || [ "$(sha256sum "$file" | cut -d' ' -f1)" != "$sha" ]; then
      log "fetch $name"
      curl -fsSL --retry 5 --retry-all-errors -o "$file" "$url"
    fi
    echo "$sha  $file" | sha256sum -c --quiet - || { echo "$name: SHA-256 mismatch" >&2; rm -f "$file"; exit 1; }
    if [ ! -d "$src/$name" ]; then
      mkdir -p "$src/$name"
      tar -xzf "$file" -C "$src/$name" --strip-components=1
    fi
  done
}

# ---- toolchain -----------------------------------------------------------------------------------

export CC=gcc CXX=g++ AR=ar RANLIB=ranlib STRIP=strip
export PKG_CONFIG_LIBDIR=$prefix/lib/pkgconfig PKG_CONFIG_PATH=
# Each project's own release optimisation; every function in its own section so the linker drops what
# nothing calls.
export CFLAGS="-ffunction-sections -fdata-sections" CXXFLAGS="-ffunction-sections -fdata-sections"
export CPPFLAGS="-I$prefix/include" LDFLAGS="-L$prefix/lib"

# Native: libraries and headers from the prefix only, never the system's own copies.
cmake_toolchain=$work/linux.cmake
write_toolchain() {
  printf '%s\n' "set(CMAKE_C_COMPILER $CC)" "set(CMAKE_CXX_COMPILER $CXX)" "set(CMAKE_FIND_ROOT_PATH $prefix)" \
    "set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)" "set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)" \
    "set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH)" "set(CMAKE_POSITION_INDEPENDENT_CODE ON)" >"$cmake_toolchain"
}

cmake_build() {   # <source dir> <cmake options...>
  local dir=$1; shift
  rm -rf "$dir/_build"
  # Everything here is in lib (Fedora would install into lib64). Fedora's CMake 4 also refuses vorbis
  # 1.3.7's cmake_minimum_required(2.8) unless told this.
  cmake -S "$dir" -B "$dir/_build" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$cmake_toolchain" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
    -DBUILD_SHARED_LIBS=OFF "$@"
  cmake --build "$dir/_build" -j "$jobs"
  cmake --install "$dir/_build"
}

# ---- libraries -------------------------------------------------------------------------------------

build_deps() {
  rm -rf "$prefix"
  mkdir -p "$prefix/include" "$prefix/lib/pkgconfig"

  log zlib
  (cd "$src/zlib" && (make distclean >/dev/null 2>&1 || true) && CFLAGS="-O3 -fPIC $CFLAGS" ./configure --static --prefix="$prefix" && \
    make -j "$jobs" libz.a && make install)

  log dav1d
  rm -rf "$src/dav1d/_build"
  meson setup "$src/dav1d/_build" "$src/dav1d" --prefix "$prefix" --libdir lib \
    --buildtype release --default-library static -Denable_tools=false -Denable_tests=false -Denable_examples=false
  ninja -C "$src/dav1d/_build" install

  log libvpx
  # VP9 encoding only (FFmpeg's own decoders are faster for VP8/VP9); high bit depth as on Windows, so
  # 10-bit sources keep their depth in WebM.
  (cd "$src/libvpx" && rm -rf _build && mkdir _build && cd _build && \
    CROSS= CC="$CC" CXX="$CXX" ../configure --target=x86_64-linux-gcc --prefix="$prefix" --as=nasm \
      --disable-shared --enable-static --enable-pic --disable-examples --disable-tools --disable-docs --disable-unit-tests \
      --disable-vp8 --disable-vp9-decoder --enable-vp9-highbitdepth --enable-runtime-cpu-detect && \
    make -j "$jobs" && make install)

  log opus
  cmake_build "$src/opus" -DOPUS_BUILD_PROGRAMS=OFF -DOPUS_BUILD_TESTING=OFF -DOPUS_STACK_PROTECTOR=OFF -DOPUS_FORTIFY_SOURCE=OFF

  log ogg
  cmake_build "$src/ogg" -DINSTALL_DOCS=OFF -DBUILD_TESTING=OFF
  log vorbis
  cmake_build "$src/vorbis" -DCMAKE_PREFIX_PATH="$prefix" -DBUILD_TESTING=OFF

  log lame
  (cd "$src/lame" && (make distclean >/dev/null 2>&1 || true) && \
    ./configure --with-pic --prefix="$prefix" --disable-shared --enable-static --disable-frontend --disable-decoder \
      --disable-gtktest --enable-nasm && make -j "$jobs" && make install)

  log openh264
  (cd "$src/openh264" && make clean >/dev/null 2>&1 || true; \
    make -C "$src/openh264" -j "$jobs" OS=linux ARCH=x86_64 CC="$CC" CXX="$CXX" AR="$AR" \
      PREFIX="$prefix" install-static)

  log nv-codec-headers
  make -C "$src/nv-codec-headers" PREFIX="$prefix" install

  touch "$prefix/linux"   # SKIP_DEPS reuses a prefix only if this script built it
}

# ---- FFmpeg ------------------------------------------------------------------------------------------

# The configure name of a component, from the name ffmpeg prints (scripts/ffmpeg-components.txt): the
# same names as build-ffmpeg.sh's configure_name.
configure_name() {
  case "$1:$2" in
    muxers:3gp) echo tgp ;;
    muxers:mpeg) echo mpeg1system ;;
    muxers:s16le) echo pcm_s16le ;;
    demuxers:mpeg) echo mpegps ;;
    demuxers:shn) echo shorten ;;
    decoders:012v) echo zero12v ;;
    decoders:8bps) echo eightbps ;;
    decoders:msmpeg4) echo msmpeg4v3 ;;
    decoders:camtasia) echo tscc ;;
    decoders:atrac3plus) echo atrac3p ;;
    decoders:atrac3plusal) echo atrac3pal ;;
    decoders:real_144) echo ra_144 ;;
    decoders:real_288) echo ra_288 ;;
    *) echo "${2//-/_}" ;;
  esac
}

# --enable-<type>=a,b,c for each section of the components file, but linux_skip. Patterns are expanded
# against configure's own lists, and a name configure doesn't know stops the build.
component_flags() {
  local section="" line name cname list flags=()
  declare -A lists
  local -A kind=( [encoders]=encoder [decoders]=decoder [muxers]=muxer [demuxers]=demuxer [filters]=filter
                  [parsers]=parser [bsfs]=bsf [protocols]=protocol [indevs]=indev [hwaccels]=hwaccel )
  set -f
  while IFS= read -r line || [ -n "$line" ]; do
    line=${line%%#*}
    [[ $line =~ ^[[:space:]]*$ ]] && continue
    if [[ $line =~ ^\[([a-z]+)\] ]]; then
      section=${BASH_REMATCH[1]}
      [ -n "${kind[$section]:-}" ] || { echo "unknown section [$section] in $components" >&2; exit 1; }
      lists[$section]=$("$src/ffmpeg/configure" --list-$section | tr -s ' \t' '\n' | sort -u)
      continue
    fi
    for name in $line; do
      among "$name" "${linux_skip[@]}" && continue
      cname=$(configure_name "$section" "$name")
      if [[ $cname == *'*'* ]]; then
        local re="^${cname//\*/.*}\$" matched
        matched=$(grep -E "$re" <<<"${lists[$section]}" | tr '\n' ',' | sed 's/,$//')
        [ -n "$matched" ] || { echo "$section: $name matches nothing" >&2; exit 1; }
        flags+=("--enable-${kind[$section]}=$matched")
      else
        grep -qx "$cname" <<<"${lists[$section]}" || { echo "$section: configure has no $cname ($name)" >&2; exit 1; }
        flags+=("--enable-${kind[$section]}=$cname")
      fi
    done
  done <"$components"
  set +f
  printf '%s\n' "${flags[@]}"
}

# The libraries from the prefix linked in statically (and libstdc++, which OpenH264 needs), glibc
# dynamically: NVENC and NVDEC open NVIDIA's driver library at run time, which a fully static program
# can't. No VA-API, Vulkan or X11: nothing outside glibc is needed to run it. -lm: vorbis' .pc leaves
# out the maths library.
ffmpeg_flags() {
  cat <<EOF
--prefix=$prefix
--arch=x86_64
--target-os=linux
--cc=$CC
--cxx=$CXX
--pkg-config=pkg-config
--pkg-config-flags=--static
--extra-cflags=-I$prefix/include
--extra-ldflags=-L$prefix/lib
--extra-ldflags=-Wl,--gc-sections
--extra-ldflags=-static-libgcc
--extra-ldflags=-static-libstdc++
--enable-static
--disable-shared
--disable-debug
--disable-doc
--disable-ffplay
--disable-ffprobe
--disable-network
--disable-autodetect
--disable-everything
--enable-pthreads
--enable-zlib
--enable-libdav1d
--enable-libvpx
--enable-libopus
--enable-libvorbis
--enable-libmp3lame
--enable-libopenh264
--enable-ffnvcodec
--enable-nvenc
--enable-nvdec
--enable-cuda
--extra-libs=-lm
EOF
  component_flags
}

build_ffmpeg() {
  log ffmpeg
  local b=$src/ffmpeg/_build
  rm -rf "$b" && mkdir -p "$b"
  ffmpeg_flags >"$work/configure-flags.txt"
  (cd "$b" && mapfile -t flags <"$work/configure-flags.txt" && ../configure "${flags[@]}") || {
    tail -50 "$b/ffbuild/config.log"; exit 1; }
  make -C "$b" -j "$jobs" ffmpeg
  "$STRIP" -o "$out/ffmpeg" "$b/ffmpeg"
  # No GPL or non-free code may be in it.
  grep -q '^#define CONFIG_GPL 0' "$b/config.h" && grep -q '^#define CONFIG_NONFREE 0' "$b/config.h" || {
    echo "the build is not LGPL-only" >&2; exit 1; }
}

# ---- notices and the corresponding source ------------------------------------------------------------

write_notices() {
  local f=$out/FFMPEG-LICENSE.txt rule
  rule=$(printf '=%.0s' {1..78})
  : >"$f"
  for s in "${sources[@]}" "${tarballs[@]}"; do
    local name files l path lines
    name=$(field "$s" 0)
    files=$(field "$s" "$([ "$name" = lame ] && echo 3 || echo 4)")
    for l in $files; do
      path=$src/$name/${l%@*} lines=
      [[ $l == *@* ]] && lines=${l#*@}
      [ -f "$path" ] || { echo "no licence file $l in $name" >&2; exit 1; }
      printf '%s\n%s (%s)\n%s\n' "$rule" "$name" "${l%@*}" "$rule" >>"$f"
      if [ -n "$lines" ]; then head -n "$lines" "$path" >>"$f"; else cat "$path" >>"$f"; fi
      printf '\n' >>"$f"
    done
  done

  local version s
  for s in "${sources[@]}"; do [ "$(field "$s" 0)" = ffmpeg ] && version=$(field "$s" 2); done
  {
    echo "ffmpeg is FFmpeg $version, built by ShiftDrop's CI from unmodified sources and licensed under"
    echo "the GNU Lesser General Public License version 2.1 or later (FFMPEG-LICENSE.txt). It contains no"
    echo "GPL or non-free parts. The libraries linked into it are listed below with their licences."
    echo
    echo "Build script: scripts/build-ffmpeg-linux.sh, with the pins in scripts/build-ffmpeg.sh, and"
    echo "scripts/ffmpeg-components.txt in https://github.com/CoPrime69/ShiftDrop (this version's source code)."
    echo "Complete corresponding source: ShiftDrop-<version>-ffmpeg-sources.tar.xz, published with each"
    echo "ShiftDrop release on GitHub, or from each project at the exact commit below."
    echo
    echo "Sources:"
    for s in "${sources[@]}"; do
      printf '  %-17s %s %s (commit %s)\n' "$(field "$s" 0)" "$(field "$s" 1)" "$(field "$s" 2)" "$(field "$s" 3)"
    done
    for t in "${tarballs[@]}"; do
      printf '  %-17s %s (SHA-256 %s)\n' "$(field "$t" 0)" "$(field "$t" 1)" "$(field "$t" 2)"
    done
    echo
    echo "Toolchain: $($CC --version | head -1); built for x86_64 Linux: the libraries above, and GCC's"
    echo "runtime (libstdc++, libgcc, under the GCC Runtime Library Exception), linked statically;"
    echo "glibc dynamically: $(ldd --version | head -1)."
    echo
    echo "FFmpeg configure options:"
    sed -e "s#$work#<work>#g" -e 's/^/  /' "$work/configure-flags.txt"
  } >"$out/FFMPEG-SOURCE.txt"
}

pack_sources() {
  log "corresponding source"
  local names=()
  for s in "${sources[@]}"; do names+=("$(field "$s" 0)"); done
  for t in "${tarballs[@]}"; do names+=("$(field "$t" 0)"); done
  # openh264's res/ is 60 MB of test bitstreams, not needed to build it.
  tar -C "$src" --exclude=.git --exclude=openh264/res --sort=name --owner=0 --group=0 \
    --mtime='2026-01-01 00:00Z' -cf - "${names[@]}" -C "$here" build-ffmpeg-linux.sh build-ffmpeg.sh ffmpeg-components.txt |
    xz -T0 -6 >"$out/ffmpeg-sources.tar.xz"
}

read_pins
write_toolchain
fetch
[ "${SKIP_SOURCES:-0}" = 1 ] || pack_sources   # before anything is built in the source trees
if [ "${SKIP_DEPS:-0}" != 1 ] || [ ! -f "$prefix/linux" ] || [ ! -f "$prefix/lib/libvpx.a" ]; then build_deps; fi
build_ffmpeg
write_notices
ls -l "$out"
