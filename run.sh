#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
config=debug
build=true
while (( $# )); do
  case "$1" in
    debug|release|auto) config="$1" ;;
    --no-build) build=false ;;
    --) shift; break ;;
    -h|--help)
      cat <<'HELP'
Usage: ./run.sh [debug|release|auto] [--no-build] [-- <app args...>]

Build and launch the development version (Debug by default).
Use --no-build to start an existing binary or auto to run the most recent build.
Set ARIAMIST_BIN to launch a specific executable directly.
HELP
      exit 0 ;;
    *) break ;;
  esac
  shift
done

if [[ -n "${ARIAMIST_BIN:-}" ]]; then
  if [[ ! -f "$ARIAMIST_BIN" || ! -x "$ARIAMIST_BIN" ]]; then
    echo "ARIAMIST_BIN is not executable: $ARIAMIST_BIN" >&2
    exit 1
  fi
  exec "$ARIAMIST_BIN" "$@"
fi

case "$(uname -s)" in
  Linux) platform=linux ;;
  Darwin) platform=macos ;;
  *) echo "Use run.ps1 on Windows." >&2; exit 1 ;;
esac

configs=("$config")
if [[ "$config" == auto ]]; then
  configs=(debug release)
  build=false
fi

# Reuse the latest matching build tree, including its SDK and CMake options.
find_ariamist() {
  local cfg variant dir path
  local -a candidates
  selected=""
  shopt -s nullglob
  for cfg in "${configs[@]}"; do
    if [[ "$cfg" == debug ]]; then variant=Debug; else variant=Release; fi
    for dir in "$repo_root"/.huxerui/build/home-*/"$platform/$cfg" "$repo_root/build/$cfg" "$repo_root/build"; do
      if [[ "$dir" == "$repo_root/build" && "$config" != auto ]] &&
          ! grep -Eiq "^CMAKE_BUILD_TYPE:[^=]+=$cfg$" "$dir/CMakeCache.txt" 2>/dev/null; then
        continue
      fi
      if [[ "$platform" == linux ]]; then
        candidates=("$dir/ariamist")
      else
        candidates=("$dir"/{,"$variant"/}{ariamist.app/Contents/MacOS/ariamist,Ariamist.app/Contents/MacOS/Ariamist})
      fi
      for path in "${candidates[@]}"; do
        [[ -f "$path" && -x "$path" ]] || continue
        if [[ -z "$selected" || "$path" -nt "$selected" ]]; then
          selected="$path"
          build_dir="$dir"
          build_config="$variant"
        fi
      done
    done
  done
  shopt -u nullglob
}

find_ariamist
if [[ "$build" == true ]]; then
  if [[ -z "$selected" ]]; then
    (cd "$repo_root" && huxerui build "$platform" --config "$config")
    find_ariamist
  elif [[ -f "$build_dir/CMakeCache.txt" ]]; then
    cmake --build "$build_dir" --config "$build_config" --target ariamist
  fi
fi
if [[ -z "$selected" ]]; then
  echo "No $config executable found. Run huxerui build $platform or set ARIAMIST_BIN." >&2
  exit 1
fi
echo "Launching: $selected"
exec "$selected" "$@"
