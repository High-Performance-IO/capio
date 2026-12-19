#!/bin/sh
# Sets up a Headscale server for the tailnet backend of CAPIO, with Docker Compose, by asking
# questions: Caddy (HTTPS, certificates from Let's Encrypt), Headscale, and optionally Authelia
# (login of the nodes and of the web UI with a user name and a password) and Headplane (web UI).
#
# Run it on the machine that has the public IP address. It needs docker (with the compose plugin),
# bash, openssl and awk. It writes the files in a directory (default ~/capio-headscale) and, if
# you want, starts the containers.
#
#   From a clone of the repository:
#     scripts/setup_headscale.sh [--yes] [--no-start]
#
#   Without a clone (it downloads the files it needs, from the same place, to a temporary folder):
#     curl -fsSL https://raw.githubusercontent.com/High-Performance-IO/capio/<ref>/scripts/setup_headscale.sh \
#       | CAPIO_HS_REF=<ref> sh -s -- [--yes] [--no-start]
#   <ref> is a branch, a tag or a commit. Read the script before you run it.
#
# Every question can be answered beforehand with an environment variable (CAPIO_HS_DIR,
# CAPIO_HS_HOST, CAPIO_HS_PUBLIC_IP, CAPIO_HS_BASE_DOMAIN, CAPIO_HS_WORKFLOWS, CAPIO_HS_CAPIO_PORT,
# CAPIO_HS_ACL, CAPIO_HS_AUTHELIA, CAPIO_HS_AUTH_HOST, CAPIO_HS_ADMIN_USER, CAPIO_HS_ADMIN_NAME,
# CAPIO_HS_ADMIN_EMAIL, CAPIO_HS_ADMIN_PASSWORD, CAPIO_HS_EXTRA_OWNERS, CAPIO_HS_HEADPLANE,
# CAPIO_HS_START). A question that has an answer is not asked. With --yes the questions without an
# answer take their default value, and the script never waits for you. With --no-start the
# containers are not started. The default values (the versions of the images, for one) are in
# scripts/headscale/defaults.env, and the files that are written are the templates of
# scripts/headscale/templates.
#
# This file only finds the rest (scripts/headscale/) and runs it with bash.
set -eu

ref=${CAPIO_HS_REF:-master}
base=${CAPIO_HS_RAW_BASE:-https://raw.githubusercontent.com/High-Performance-IO/capio/$ref/scripts/headscale}

case ${1:-} in
-h | --help)
    sed -n '2,/^# This file only/p' "$0" | sed '$d; s/^# \{0,1\}//'
    exit 0
    ;;
esac

command -v bash >/dev/null 2>&1 || {
    echo "error: bash is needed" >&2
    exit 1
}

# Next to a clone: use it
folder=
case $0 in
*/setup_headscale.sh | setup_headscale.sh)
    candidate=$(cd "$(dirname "$0")" 2>/dev/null && pwd) || candidate=
    if [ -n "$candidate" ] && [ -f "$candidate/headscale/setup.bash" ]; then
        folder=$candidate/headscale
    fi
    ;;
esac

temporary=
cleanup() { [ -z "$temporary" ] || rm -rf "$temporary"; }
trap cleanup EXIT INT TERM

if [ -z "$folder" ]; then
    # Piped into sh, or copied alone: download the rest
    fetch() { # path destination
        if command -v curl >/dev/null 2>&1; then
            curl -fsSL "$base/$1" -o "$2"
        elif command -v wget >/dev/null 2>&1; then
            wget -q "$base/$1" -O "$2"
        else
            echo "error: curl or wget is needed" >&2
            exit 1
        fi
    }
    temporary=$(mktemp -d)
    folder=$temporary
    mkdir -p "$folder/templates"
    echo "Downloading the files from $base"
    for name in setup.bash render.awk defaults.env manifest.txt; do
        fetch "$name" "$folder/$name" || {
            echo "error: cannot download $base/$name" >&2
            exit 1
        }
    done
    for template in $(grep -v -E '^[[:space:]]*(#|$)' "$folder/manifest.txt" | awk '{print $1}'); do
        fetch "templates/$template" "$folder/templates/$template" || {
            echo "error: cannot download $base/templates/$template" >&2
            exit 1
        }
    done
fi

# When the script comes from a pipe, the keyboard is not the standard input: read it from the terminal
if [ ! -t 0 ] && (: </dev/tty) 2>/dev/null; then
    bash "$folder/setup.bash" "$@" </dev/tty
else
    bash "$folder/setup.bash" "$@"
fi
