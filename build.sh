#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")"

preset=linux
config=Release
fresh=()
tests=OFF
defines=()

for arg in "$@"; do
    case "$arg" in
        Debug|Release|RelWithDebInfo|MinSizeRel) config="$arg" ;;
        clean) fresh=(--fresh) ;;
        test) tests=ON ;;
        tests) preset=linux-tests ;;
        -D*) defines+=("$arg") ;;
        *)
            echo "Usage: build.sh [Debug|Release|RelWithDebInfo|MinSizeRel] [clean] [test|tests] [-DVAR=VALUE ...]" >&2
            exit 1
            ;;
    esac
done

if [ "$preset" = linux-tests ]; then
    tests=ON
elif [ "$config" = Debug ]; then
    preset=linux-debug
elif [ "$config" != Release ]; then
    defines+=("-DCMAKE_BUILD_TYPE=$config")
fi
if [ "$preset" != linux-tests ]; then
    defines+=("-DGITTOOLS_TESTS=$tests")
fi

clean_first=()
if [ ${#fresh[@]} -gt 0 ]; then clean_first=(--clean-first); fi

cmake --preset "$preset" ${fresh[@]+"${fresh[@]}"} ${defines[@]+"${defines[@]}"}
cmake --build --preset "$preset" ${clean_first[@]+"${clean_first[@]}"}
if [ "$tests" = ON ]; then
    ctest --preset "$preset"
fi
