#!/usr/bin/env bash
# Usage: scripts/conformance.sh <format|format-check|codespell-check|codespell-fix|pre-push>
# Runs the same clang-format and codespell checks as .github/workflows/ci-tests.yaml, plus
# automatic formatting and spelling fixes.
set -euo pipefail

REQUIRED_CLANG_FORMAT_VERSION="23.1.5"
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

# GUI IDEs such as CLion often omit ~/.local/bin from PATH, where pipx and uv install tools.
if [ -n "${HOME:-}" ] && [ -d "${HOME}/.local/bin" ]; then
    case ":${PATH}:" in
    *":${HOME}/.local/bin:"*) ;;
    *) PATH="${PATH}:${HOME}/.local/bin" ;;
    esac
fi

CLANG_FORMAT_CMD=()
CLANG_FORMAT_VERSION=""
CODESPELL_CMD=()

extract_clang_format_version() {
    "$1" --version 2>/dev/null | sed -nE 's/.*clang-format version ([0-9]+\.[0-9]+\.[0-9]+).*/\1/p' | head -n 1
}

resolve_clang_format() {
    if [ -n "${CAPIO_CLANG_FORMAT:-}" ]; then
        if ! command -v "$CAPIO_CLANG_FORMAT" >/dev/null 2>&1; then
            echo "error: CAPIO_CLANG_FORMAT='${CAPIO_CLANG_FORMAT}' is not executable" >&2
            return 1
        fi
        CLANG_FORMAT_CMD=("$CAPIO_CLANG_FORMAT")
        CLANG_FORMAT_VERSION="$(extract_clang_format_version "$CAPIO_CLANG_FORMAT" || true)"
        if [ -n "$CLANG_FORMAT_VERSION" ] && [ "$CLANG_FORMAT_VERSION" != "$REQUIRED_CLANG_FORMAT_VERSION" ]; then
            echo "warning: CI uses clang-format ${REQUIRED_CLANG_FORMAT_VERSION}, using override ${CLANG_FORMAT_VERSION} (${CAPIO_CLANG_FORMAT})" >&2
        fi
        return 0
    fi

    local candidate=""
    local mismatched_bin=""
    local mismatched_ver=""
    local bin=""
    local ver=""
    for bin in clang-format clang-format-23; do
        if candidate="$(command -v "$bin" 2>/dev/null)"; then
            ver="$(extract_clang_format_version "$candidate" || true)"
            if [ "$ver" = "$REQUIRED_CLANG_FORMAT_VERSION" ]; then
                CLANG_FORMAT_CMD=("$candidate")
                CLANG_FORMAT_VERSION="$ver"
                return 0
            fi
            if [ -z "$mismatched_bin" ] && [ -n "$ver" ]; then
                mismatched_bin="$candidate"
                mismatched_ver="$ver"
            fi
        fi
    done

    local runner=""
    if runner="$(command -v uvx 2>/dev/null)"; then
        CLANG_FORMAT_CMD=("$runner" --from "clang-format==${REQUIRED_CLANG_FORMAT_VERSION}" clang-format)
        CLANG_FORMAT_VERSION="$REQUIRED_CLANG_FORMAT_VERSION"
        return 0
    fi
    if runner="$(command -v pipx 2>/dev/null)"; then
        CLANG_FORMAT_CMD=("$runner" run "clang-format==${REQUIRED_CLANG_FORMAT_VERSION}")
        CLANG_FORMAT_VERSION="$REQUIRED_CLANG_FORMAT_VERSION"
        return 0
    fi

    if [ -n "$mismatched_bin" ]; then
        echo "error: found clang-format ${mismatched_ver} (${mismatched_bin}), but CI requires ${REQUIRED_CLANG_FORMAT_VERSION}" >&2
    else
        echo "error: clang-format ${REQUIRED_CLANG_FORMAT_VERSION} not found" >&2
    fi
    echo "Install it with 'pipx install clang-format==${REQUIRED_CLANG_FORMAT_VERSION}' (or set CAPIO_CLANG_FORMAT to override)." >&2
    return 1
}

resolve_codespell() {
    if [ -n "${CAPIO_CODESPELL:-}" ]; then
        if ! command -v "$CAPIO_CODESPELL" >/dev/null 2>&1; then
            echo "error: CAPIO_CODESPELL='${CAPIO_CODESPELL}' is not executable" >&2
            return 1
        fi
        CODESPELL_CMD=("$CAPIO_CODESPELL")
        return 0
    fi

    local bin=""
    if bin="$(command -v codespell 2>/dev/null)"; then
        CODESPELL_CMD=("$bin")
        return 0
    fi
    if bin="$(command -v uvx 2>/dev/null)"; then
        CODESPELL_CMD=("$bin" codespell)
        return 0
    fi
    if bin="$(command -v pipx 2>/dev/null)"; then
        CODESPELL_CMD=("$bin" run codespell)
        return 0
    fi

    echo "error: codespell not found" >&2
    echo "Install it with 'pipx install codespell' (or set CAPIO_CODESPELL to override)." >&2
    return 1
}

collect_cpp_files() {
    CPP_FILES=()
    local f=""
    while IFS= read -r -d '' f; do
        CPP_FILES+=("$f")
    done < <(find capio -type f \( -name '*.h' -o -name '*.c' -o -name '*.hpp' -o -name '*.cpp' \) -print0)
}

collect_codespell_files() {
    CODESPELL_FILES=()
    if command -v git >/dev/null 2>&1 && git rev-parse --is-inside-work-tree >/dev/null 2>&1; then
        local f=""
        while IFS= read -r -d '' f; do
            if [ -f "$f" ] && [ ! -L "$f" ]; then
                CODESPELL_FILES+=("$f")
            fi
        done < <(
            git ls-files -z
            git ls-files --others --exclude-standard -z -- capio scripts
        )
    fi
}

run_format() {
    resolve_clang_format || return 1
    collect_cpp_files || return 1
    if [ "${#CPP_FILES[@]}" -eq 0 ]; then
        echo "No C/C++ files found under capio/."
        return 0
    fi
    printf '%s\0' "${CPP_FILES[@]}" | xargs -0 "${CLANG_FORMAT_CMD[@]}" -i || return 1
    echo "Formatted ${#CPP_FILES[@]} file(s) with clang-format ${CLANG_FORMAT_VERSION:-override}."
}

run_format_check() {
    resolve_clang_format || return 1
    collect_cpp_files || return 1
    if [ "${#CPP_FILES[@]}" -eq 0 ]; then
        echo "No C/C++ files found under capio/."
        return 0
    fi
    if ! printf '%s\0' "${CPP_FILES[@]}" | xargs -0 "${CLANG_FORMAT_CMD[@]}" --dry-run --Werror; then
        echo "clang-format check failed. Run the 'format' target (or scripts/conformance.sh format) to fix formatting." >&2
        return 1
    fi
    echo "clang-format check passed (${#CPP_FILES[@]} file(s), clang-format ${CLANG_FORMAT_VERSION:-override})."
}

run_codespell() {
    local mode="$1"
    resolve_codespell || return 1

    collect_codespell_files || return 1
    if [ "${#CODESPELL_FILES[@]}" -gt 0 ]; then
        if [ "$mode" = "fix" ]; then
            printf '%s\0' "${CODESPELL_FILES[@]}" | xargs -0 "${CODESPELL_CMD[@]}" -w || return 1
            echo "codespell finished fixing ${#CODESPELL_FILES[@]} file(s)."
        else
            if ! printf '%s\0' "${CODESPELL_FILES[@]}" | xargs -0 "${CODESPELL_CMD[@]}"; then
                echo "codespell check failed. Fix the reported typos (or run the 'codespell-fix' target)." >&2
                return 1
            fi
            echo "codespell check passed (${#CODESPELL_FILES[@]} file(s))."
        fi
    else
        # Fallback when running outside a git checkout (e.g. a release tarball).
        local skip=".git,build,cmake-build-*,doxy,capio_logs,capiocl_logs"
        if [ "$mode" = "fix" ]; then
            "${CODESPELL_CMD[@]}" -w --skip="$skip" . || return 1
            echo "codespell finished."
        else
            if ! "${CODESPELL_CMD[@]}" --skip="$skip" .; then
                echo "codespell check failed. Fix the reported typos (or run the 'codespell-fix' target)." >&2
                return 1
            fi
            echo "codespell check passed."
        fi
    fi
}

run_pre_push() {
    local status=0
    echo "== Checking clang-format =="
    if ! run_format_check; then
        status=1
    fi
    echo "== Checking codespell =="
    if ! run_codespell check; then
        status=1
    fi
    if [ "$status" -ne 0 ]; then
        echo "Pre-push conformance checks failed." >&2
        return "$status"
    fi
    echo "All pre-push conformance checks passed."
}

usage() {
    echo "Usage: $0 <format|format-check|codespell-check|codespell-fix|pre-push>" >&2
}

if [ "$#" -ne 1 ]; then
    usage
    exit 2
fi

case "$1" in
format)
    run_format
    ;;
format-check)
    run_format_check
    ;;
codespell-check)
    run_codespell check
    ;;
codespell-fix)
    run_codespell fix
    ;;
pre-push)
    run_pre_push
    ;;
*)
    usage
    exit 2
    ;;
esac
