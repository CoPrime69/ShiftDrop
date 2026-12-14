#!/usr/bin/env bash
# The Linux counterpart of check-ffmpeg.ps1: asks a Linux ffmpeg what it was built with and fails if
# anything ShiftDrop needs is missing (every encoder, decoder, muxer, demuxer, filter, protocol and
# input device in scripts/ffmpeg-components.txt but the Windows-only ones build-ffmpeg-linux.sh leaves
# out; names with * are patterns and are not checked one by one), if it isn't LGPL-only, or if it needs
# a library beyond glibc's. It also says the oldest glibc it runs with (the newest glibc symbol it
# uses); with MAX_GLIBC=2.34, say, a newer one fails the check too.
#
#   [MAX_GLIBC=x.y] scripts/check-ffmpeg.sh <ffmpeg> [components file]
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
exe=${1:?usage: check-ffmpeg.sh <ffmpeg> [components file]}
components=${2:-$here/ffmpeg-components.txt}
[ -x "$exe" ] || { echo "not found or not executable: $exe" >&2; exit 1; }
# The same list build-ffmpeg-linux.sh builds without, read from it so the two can't differ.
eval "$(grep '^linux_skip=' "$here/build-ffmpeg-linux.sh")"

ask() { "$exe" -hide_banner "$1" 2>&1; }

# Names after the "---" line whose flag column matches: " V....D libvpx-vp9 ...", "  E mp4 ...",
# " ... scale  V->V ..."; formats can be listed together ("mov,mp4,m4a,3gp,3g2,mj2").
listed() {   # <option> <awk regex the line must match> <field holding the name>
  ask "$1" | awk -v re="$2" -v field="$3" 'started && $0 ~ re { n = split($field, a, ","); for (i = 1; i <= n; i++) print a[i] }
                                           /^ *-+ *$/ { started = 1 }' | sort -u
}
declare -A have
have[encoders]=$(listed -encoders '^ [A-Z.]{6} ' 2)
have[decoders]=$(listed -decoders '^ [A-Z.]{6} ' 2)
have[muxers]=$(listed -muxers '^ *[DEd. ]{1,3} ' 2)
have[demuxers]=$(listed -demuxers '^ *[DEd. ]{1,3} ' 2)
have[indevs]=$(listed -devices '^ *[DEd. ]{1,3} ' 2)
have[filters]=$(listed -filters '^ [TSC.]{2,3} +[^ ]+ +[^ ]*->' 2)
have[protocols]=$(ask -protocols | awk '/^Input:/ { on = 1; next } /^Output:/ { on = 0 } on { gsub(/ /, ""); print }' | sort -u)
hwaccels=$(ask -hwaccels | tail -n +2 | tr -d ' ' | sort -u)

skipped() { local s; for s in "${linux_skip[@]}"; do [ "$1" = "$s" ] && return 0; done; return 1; }

missing=()
section=
while IFS= read -r line || [ -n "$line" ]; do
  line=${line%%#*}
  [[ $line =~ ^[[:space:]]*$ ]] && continue
  if [[ $line =~ ^\[([a-z]+)\] ]]; then section=${BASH_REMATCH[1]}; continue; fi
  [ -n "${have[$section]+x}" ] || continue   # parsers, bsfs, hwaccels: not listed by name
  set -f
  for name in $line; do
    [[ $name == *'*'* ]] && continue
    skipped "$name" && continue
    grep -qxF -- "$name" <<<"${have[$section]}" || missing+=("$section/$name")
  done
  set +f
done <"$components"
# -hwaccel auto: CUDA (NVDEC) on NVIDIA.
grep -qx cuda <<<"$hwaccels" || missing+=(hwaccels/cuda)
echo "hwaccels: $(tr '\n' ' ' <<<"$hwaccels")"

# LGPL only: no --enable-gpl or --enable-nonfree, and ffmpeg says so itself.
licence=$("$exe" -hide_banner -L 2>&1 | tr -s ' \n' ' ' || true)   # one line: the text wraps
config=$("$exe" -hide_banner -buildconf 2>&1 || true)
grep -q 'GNU Lesser General Public License as published' <<<"$licence" || missing+=("an LGPL licence (ffmpeg -L)")
if grep -q 'GNU General Public License as published' <<<"$licence"; then missing+=("no GPL licence (ffmpeg -L)"); fi
if grep -qE -- '--enable-(gpl|nonfree|version3)' <<<"$config"; then missing+=("no GPL, version3 or non-free parts"); fi

# Nothing to install to run it: only glibc's libraries (and the dynamic loader).
others=$(ldd "$exe" | awk '{ print $1 }' | grep -vE '^(linux-vdso\.so|/lib64/ld-linux-x86-64\.so|libc\.so|libm\.so|libdl\.so|libpthread\.so|librt\.so|libmvec\.so)' || true)
[ -z "$others" ] || missing+=("only glibc's libraries, not: $(tr '\n' ' ' <<<"$others")")

# The newest glibc symbol it uses: it runs with that glibc or a later one.
# ldd -v lists them (and is in every glibc system, unlike objdump): the program's own section is the
# first after "Version information:".
glibc=$(ldd -v "$exe" | awk '/Version information:/ { v = 1; next } v && /:$/ { n++; next } v && n == 1' |
  grep -oE 'GLIBC_[0-9]+\.[0-9]+' | sed 's/GLIBC_//' | sort -t. -k1,1n -k2,2n | tail -1 || true)
echo "needs glibc ${glibc:-?} or later"
if [ -n "${MAX_GLIBC:-}" ] && [ -n "$glibc" ] && [ "$(printf '%s\n%s\n' "$glibc" "$MAX_GLIBC" | sort -t. -k1,1n -k2,2n | tail -1)" != "$MAX_GLIBC" ]; then
  missing+=("glibc $MAX_GLIBC at most, not $glibc")
fi

printf '%s: %s, %s\n' "$exe" "$(du -h "$exe" | cut -f1)" "$("$exe" -hide_banner -version 2>&1 | head -1)"
if [ ${#missing[@]} -gt 0 ]; then
  printf 'it lacks: %s\n' "${missing[@]}" >&2
  exit 1
fi
echo "OK: $exe has everything in $(basename "$components") that Linux builds, and is LGPL-only."
