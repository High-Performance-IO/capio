#!/usr/bin/env bash
# Usage: scripts/code_changed.sh BASE HEAD
# Prints "true" if the commits BASE..HEAD change what is built and tested: C and C++ code (not
# only its comments), CMake files, the Dockerfile, or any other file under capio/ that is not
# Markdown. Prints "false" otherwise.
set -euo pipefail

base=$1 head=$2

# The file as the compiler sees it, without comments and blank lines
strip_comments() { # commit:path
    git show "$1" | g++ -fpreprocessed -dD -E -P -x c++ - | sed '/^[[:space:]]*$/d'
}

files=$(git diff --no-renames --name-status "$base" "$head")
while IFS=$'\t' read -r status path; do
    case $path in
    *.md) ;;
    *.c | *.h | *.cpp | *.hpp)
        # An added or removed file changes the build
        if [[ $status != M ]]; then
            echo true
            exit
        fi
        old=$(strip_comments "$base:$path")
        new=$(strip_comments "$head:$path")
        if [[ $old != "$new" ]]; then
            echo true
            exit
        fi
        ;;
    capio/* | CMakeLists.txt | *.cmake | Dockerfile | .dockerignore | scripts/gen_syscallnames.sh)
        echo true
        exit
        ;;
    esac
done <<<"$files"
echo false
