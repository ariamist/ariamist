#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
config="auto"

case "${1:-}" in
  debug|release)
    config="$1"
    shift
    ;;
  -h|--help)
    cat <<'EOF'
Usage: ./run.sh [debug|release] [-- <app args...>]

Launch the most recently built Ariamist desktop executable without rebuilding.
Set ARIAMIST_BIN to run a specific binary path.
EOF
    exit 0
    ;;
  --)
    shift
    ;;
esac

if [[ "${1:-}" == "--" ]]; then
  shift
fi

if [[ -n "${ARIAMIST_BIN:-}" ]]; then
  if [[ ! -x "$ARIAMIST_BIN" ]]; then
    echo "ARIAMIST_BIN is not executable: $ARIAMIST_BIN" >&2
    exit 1
  fi
  echo "Launching: $ARIAMIST_BIN"
  exec "$ARIAMIST_BIN" "$@"
fi

uname_s="$(uname -s)"
case "$uname_s" in
  Linux)
    platform="linux"
    ;;
  Darwin)
    platform="macos"
    ;;
  *)
    echo "Unsupported OS for run.sh: $uname_s (use run.ps1 on Windows)" >&2
    exit 1
    ;;
esac

if [[ "$config" == "auto" ]]; then
  configs=(release debug)
else
  configs=("$config")
fi

shopt -s nullglob
candidates=()
for cfg in "${configs[@]}"; do
  if [[ "$platform" == "linux" ]]; then
    candidates+=("$repo_root"/.huxerui/build/home-*/linux/"$cfg"/ariamist)
    candidates+=("$repo_root"/build/"$cfg"/ariamist)
  else
    candidates+=("$repo_root"/.huxerui/build/home-*/macos/"$cfg"/ariamist.app/Contents/MacOS/ariamist)
    candidates+=("$repo_root"/.huxerui/build/home-*/macos/"$cfg"/Ariamist.app/Contents/MacOS/Ariamist)
    candidates+=("$repo_root"/build/"$cfg"/ariamist.app/Contents/MacOS/ariamist)
    candidates+=("$repo_root"/build/"$cfg"/Ariamist.app/Contents/MacOS/Ariamist)
  fi
done
if [[ "$config" == "auto" && "$platform" == "linux" ]]; then
  candidates+=("$repo_root"/build/ariamist)
fi
shopt -u nullglob

selected=""
for path in "${candidates[@]}"; do
  [[ -f "$path" && -x "$path" ]] || continue
  if [[ -z "$selected" || "$path" -nt "$selected" ]]; then
    selected="$path"
  fi
done

if [[ -z "$selected" ]]; then
  if [[ "$config" == "auto" ]]; then
    echo "No built Ariamist binary found for $platform. Build it first with: huxerui build $platform" >&2
  else
    echo "No built Ariamist $config binary found for $platform. Build it first with: huxerui build $platform --config $config" >&2
  fi
  exit 1
fi

echo "Launching: $selected"
exec "$selected" "$@"
