#!/usr/bin/env bash
# ./scripts.sh build | test | bench | run
set -euo pipefail
cd "$(dirname "$0")"
case "${1:-test}" in
  build) cmake -S . -B build && cmake --build build ;;
  test)  "$0" build && ./build/ember-tests ;;
  bench) "$0" build && for s in 1 16; do ./build/emberkv-bench 8 300000 "$s"; done ;;
  run)   "$0" build && ./build/emberkv-server --log data.log ;;
  *) echo "usage: $0 build|test|bench|run"; exit 2 ;;
esac
