#!/usr/bin/env bash
# The questions and the actions of scripts/setup_headscale.sh. Do not run it directly: the script
# next to the folder of this file runs it, and gives it the folder of the templates.
#
# The files that are written are the templates of templates/, listed in manifest.txt and filled in
# by render.awk with the variables of this script. The default values are in defaults.env.
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)

assume_yes=false
no_start=false
for argument in "$@"; do
    case $argument in
    --yes | -y) assume_yes=true ;;
    --no-start) no_start=true ;;
    *)
        echo "unknown option: $argument (see --help)" >&2
        exit 2
        ;;
    esac
done

bold=$'\033[1m'
yellow=$'\033[1;33m'
red=$'\033[1;31m'
reset=$'\033[0m'
say() { printf '%s\n' "$*"; }
step() { printf '\n%s== %s%s\n' "$bold" "$*" "$reset"; }
warn() { printf '%s%s%s\n' "$yellow" "$*" "$reset" >&2; }
die() {
    printf '%serror: %s%s\n' "$red" "$*" "$reset" >&2
    exit 1
}

# The default values: the environment wins over defaults.env
while IFS='=' read -r name value; do
    [[ -z $name || $name == \#* ]] && continue
    [[ -n ${!name+set} ]] || printf -v "$name" '%s' "$value"
done <"$here/defaults.env"

interactive() { ! $assume_yes && [[ -t 0 ]]; }

# ask VARIABLE "question" "default" [validation regex] [environment variable]
# Takes the answer from CAPIO_HS_<VARIABLE>, else asks (else the default, with --yes).
ask() {
    local name=$1 question=$2 default=${3:-} pattern=${4:-} environment=${5:-CAPIO_HS_$1} answer
    answer=${!environment:-}
    while true; do
        if [[ -z $answer ]]; then
            if interactive; then
                read -r -p "$question${default:+ [$default]}: " answer
                answer=${answer:-$default}
            else
                answer=$default
            fi
        fi
        if [[ -z $pattern || $answer =~ $pattern ]]; then
            break
        fi
        warn "  not valid, try again"
        interactive || die "the value of $environment is not valid: '$answer'"
        answer=
    done
    printf -v "$name" '%s' "$answer"
}

# ask_yes VARIABLE "question" y|n : sets VARIABLE to "yes", or to "" (the templates test it)
ask_yes() {
    local name=$1 question=$2 default=$3 reply
    ask reply "$question (y/n)" "$default" '^[YyNn]' "CAPIO_HS_$name"
    case $reply in [Yy]*) printf -v "$name" yes ;; *) printf -v "$name" '' ;; esac
}

# ask_secret VARIABLE "question" : asks twice, hidden, at least 8 characters
ask_secret() {
    local name=$1 question=$2 first second
    if [[ -n ${CAPIO_HS_ADMIN_PASSWORD:-} ]]; then
        printf -v "$name" '%s' "$CAPIO_HS_ADMIN_PASSWORD"
        return
    fi
    interactive || die "the password needs CAPIO_HS_ADMIN_PASSWORD when the script cannot ask"
    while true; do
        read -r -s -p "$question: " first
        printf '\n'
        read -r -s -p "  again: " second
        printf '\n'
        if [[ $first != "$second" ]]; then
            warn "  the two passwords differ"
        elif ((${#first} < 8)); then
            warn "  use at least 8 characters"
        else
            break
        fi
    done
    printf -v "$name" '%s' "$first"
}

# tag_of NAME : the Headscale tag for the servers of a workflow
tag_of() {
    printf 'tag:%s' "$(printf '%s' "$1" | tr '[:upper:]' '[:lower:]' | sed 's/[^a-z0-9]/-/g')"
}

random_hex() { openssl rand -hex "$1"; }

# render TEMPLATE : prints the template filled in with the variables
render() {
    awk -f "$here/render.awk" "$here/templates/$1"
}

# --- Requirements ---------------------------------------------------------------------------

step "Checking the requirements"
command -v docker >/dev/null || die "docker is not installed"
docker compose version >/dev/null 2>&1 || die "the docker compose plugin is not installed"
docker info >/dev/null 2>&1 || die "cannot talk to docker: is it running, and are you in the docker group?"
command -v openssl >/dev/null || die "openssl is not installed"
command -v awk >/dev/null || die "awk is not installed"
say "docker, docker compose, openssl and awk are available."

# --- Questions ------------------------------------------------------------------------------

step "Where"
ask DIR "Directory for the files" "$HOME/$DEFAULT_DIRECTORY_NAME"
DIR=${DIR/#\~/$HOME}

step "The server"
detected_ip=
if [[ -z ${CAPIO_HS_PUBLIC_IP:-} && -z ${CAPIO_HS_HOST:-} ]] && command -v curl >/dev/null &&
    interactive; then
    read -r -p "Look up the public IP address of this machine with $PUBLIC_IP_LOOKUP_URL? (y/n) [y]: " lookup
    if [[ ${lookup:-y} =~ ^[Yy] ]]; then
        detected_ip=$(curl -fsS --max-time 5 "$PUBLIC_IP_LOOKUP_URL" 2>/dev/null || true)
        [[ $detected_ip =~ ^[0-9]+(\.[0-9]+){3}$ ]] || detected_ip=
    fi
fi
ask PUBLIC_IP "Public IPv4 address of this machine" "$detected_ip" '^[0-9]+(\.[0-9]+){3}$'
default_host=
[[ -n $PUBLIC_IP ]] && default_host="${PUBLIC_IP//./-}.sslip.io"
say "A DNS name for the server. Without a domain, sslip.io gives one for free: $default_host"
ask HOST "DNS name of the server (it must point to $PUBLIC_IP)" "$default_host" \
    '^[A-Za-z0-9]([A-Za-z0-9.-]*[A-Za-z0-9])?$'
ask BASE_DOMAIN "Name of the private network (MagicDNS), not under $HOST" "$DEFAULT_BASE_DOMAIN" \
    '^[A-Za-z0-9]([A-Za-z0-9.-]*[A-Za-z0-9])?$'

step "CAPIO"
say "Each workflow gets a tag, 'tag:<workflow name>', which the policy can use for its servers."
ask WORKFLOWS "Names of the CAPIO workflows (CAPIO_WORKFLOW_NAME), separated by commas" \
    "$DEFAULT_WORKFLOWS" '^[A-Za-z0-9_.-]+(,[A-Za-z0-9_.-]+)*$'
ask CAPIO_PORT "Port on which the CAPIO servers listen in the network" "$DEFAULT_CAPIO_PORT" \
    '^[0-9]{1,5}$'
say "Access policy: 'all' lets every node reach every other, 'capio' lets only the tagged"
say "servers reach each other, on that port: every server must then have its tag."
ask ACL "Access policy (all/capio)" "$DEFAULT_ACL" '^(all|capio)$'

step "Login"
ask_yes AUTHELIA "Install Authelia, to log in with a user name and a password (OIDC)?" y
AUTH_HOST=
ADMIN_USER=
ADMIN_NAME=
ADMIN_EMAIL=
ADMIN_PASSWORD=
EXTRA_OWNERS=
if [[ -n $AUTHELIA ]]; then
    ask AUTH_HOST "DNS name of Authelia (same IP address)" "$AUTH_SUBDOMAIN.$HOST" \
        '^[A-Za-z0-9]([A-Za-z0-9.-]*[A-Za-z0-9])?$'
    ask ADMIN_USER "User name of the administrator" "$DEFAULT_ADMIN_USER" '^[A-Za-z0-9_.-]+$'
    ask ADMIN_NAME "Display name" "$ADMIN_USER"
    ask ADMIN_EMAIL "Email (it only identifies the user)" "$ADMIN_USER@$BASE_DOMAIN" '^[^@ ]+@[^@ ]+$'
    ask_secret ADMIN_PASSWORD "Password of the administrator"
    ask EXTRA_OWNERS "Other Authelia users who may give the tags to their nodes (commas, or empty)" ""
else
    say "Without Authelia the nodes join with a pre-auth key, created with the Headscale CLI."
fi
ask_yes HEADPLANE "Install Headplane, the web UI of Headscale?" y

step "Start"
if $no_start; then
    START=
else
    ask_yes START "Start the containers when the files are written?" y
fi

# --- The variables of the templates ---------------------------------------------------------

TAGS=
OWNERS=
IFS=',' read -r -a workflow_list <<<"$WORKFLOWS"
for workflow in "${workflow_list[@]}"; do TAGS+="$(tag_of "$workflow")"$'\n'; done
FIRST_WORKFLOW=${workflow_list[0]}
FIRST_TAG=$(tag_of "$FIRST_WORKFLOW")
if [[ -n $AUTHELIA ]]; then
    OWNERS="$ADMIN_USER@"$'\n'
    IFS=',' read -r -a extra_owners <<<"$EXTRA_OWNERS"
    for owner in ${extra_owners[@]+"${extra_owners[@]}"}; do
        owner=${owner//[[:space:]]/}
        [[ -n $owner ]] && OWNERS+="$owner@"$'\n'
    done
fi
ACL_ALL=
ACL_CAPIO=
[[ $ACL == all ]] && ACL_ALL=yes
[[ $ACL == capio ]] && ACL_CAPIO=yes
RUN_UID=$(id -u)
RUN_GID=$(id -g)
STARTED=
# Headplane gets the real key once Headscale runs
HEADSCALE_API_KEY=__HEADSCALE_API_KEY__
COOKIE_SECRET=$(random_hex 16)
for secret in HEADSCALE_CLIENT_SECRET HEADPLANE_CLIENT_SECRET JWT_SECRET SESSION_SECRET \
    STORAGE_KEY HMAC_SECRET; do
    printf -v "$secret" '%s' "$(random_hex 32)"
done
ADMIN_HASH=
HEADSCALE_CLIENT_HASH=
HEADPLANE_CLIENT_HASH=
SIGNING_KEY=

export DIR HOST AUTH_HOST PUBLIC_IP BASE_DOMAIN CAPIO_PORT AUTHELIA HEADPLANE ACL_ALL ACL_CAPIO \
    TAGS OWNERS FIRST_WORKFLOW FIRST_TAG RUN_UID RUN_GID STARTED HEADSCALE_API_KEY COOKIE_SECRET \
    HEADSCALE_CLIENT_SECRET HEADPLANE_CLIENT_SECRET JWT_SECRET SESSION_SECRET STORAGE_KEY \
    HMAC_SECRET ADMIN_USER ADMIN_NAME ADMIN_EMAIL ADMIN_HASH HEADSCALE_CLIENT_HASH \
    HEADPLANE_CLIENT_HASH SIGNING_KEY HEADSCALE_IMAGE CADDY_IMAGE AUTHELIA_IMAGE HEADPLANE_IMAGE

# --- Summary --------------------------------------------------------------------------------

step "Summary"
say "Directory:    $DIR"
say "Server:       https://$HOST  (public IP $PUBLIC_IP)"
say "Tags:         $(printf '%s ' $TAGS)  Policy: $ACL   Port: $CAPIO_PORT"
if [[ -n $AUTHELIA ]]; then say "Authelia:     https://$AUTH_HOST  (user $ADMIN_USER)"; else say "Authelia:     no"; fi
say "Headplane:    ${HEADPLANE:-no}   Start now: ${START:-no}"
if interactive; then
    read -r -p "Write the files? (y/n) [y]: " go
    [[ ${go:-y} =~ ^[Yy] ]] || die "stopped, nothing was written"
fi

# --- Files ----------------------------------------------------------------------------------

# manifest_entries : the lines "template destination condition mode" of manifest.txt
manifest_entries() { grep -v -E '^[[:space:]]*(#|$)' "$here/manifest.txt"; }

# write_file TEMPLATE DESTINATION MODE
write_file() {
    mkdir -p "$(dirname "$2")"
    if ! render "$1" >"$2.new"; then
        rm -f "$2.new"
        die "cannot fill in the template $1"
    fi
    chmod "$3" "$2.new"
    mv "$2.new" "$2"
}

step "Writing the files"
if [[ -e $DIR/compose.yaml ]]; then
    backup="$DIR/backup-$(date +%Y%m%d-%H%M%S)"
    warn "$DIR already has a setup: the old files go to $backup"
    mkdir -p "$backup"
    for old in compose.yaml Caddyfile config authelia; do
        [[ -e $DIR/$old ]] && mv "$DIR/$old" "$backup/"
    done
fi
mkdir -p "$DIR"
cd "$DIR"

if [[ -n $AUTHELIA ]]; then
    say "Pulling Authelia, to hash the passwords..."
    password_hash() {
        docker run --rm "$AUTHELIA_IMAGE" authelia crypto hash generate "$1" --password "$2" |
            sed -n 's/^Digest: //p'
    }
    ADMIN_HASH=$(password_hash argon2 "$ADMIN_PASSWORD")
    HEADSCALE_CLIENT_HASH=$(password_hash pbkdf2 "$HEADSCALE_CLIENT_SECRET")
    [[ -n $HEADPLANE ]] && HEADPLANE_CLIENT_HASH=$(password_hash pbkdf2 "$HEADPLANE_CLIENT_SECRET")
    [[ -n $ADMIN_HASH && -n $HEADSCALE_CLIENT_HASH ]] || die "cannot hash the passwords"
    [[ -z $HEADPLANE || -n $HEADPLANE_CLIENT_HASH ]] || die "cannot hash the client secret"
    mkdir -p authelia
    openssl genrsa -out authelia/oidc.pem 2048 2>/dev/null
    chmod 600 authelia/oidc.pem
    SIGNING_KEY=$(<authelia/oidc.pem)
    export ADMIN_HASH HEADSCALE_CLIENT_HASH HEADPLANE_CLIENT_HASH SIGNING_KEY
fi

while read -r template destination condition mode; do
    [[ $destination == - ]] && continue
    if [[ $condition != - && -z ${!condition:-} ]]; then continue; fi
    write_file "$template" "$destination" "$mode"
    say "  $destination"
done < <(manifest_entries)

docker compose config -q || die "the compose file is not valid"

# --- Start ----------------------------------------------------------------------------------

if [[ -n $START ]]; then
    step "Starting"
    say "Ports 80/tcp, 443/tcp and 3478/udp must be open to the internet, and $HOST must"
    say "resolve to $PUBLIC_IP: Caddy gets the certificates from Let's Encrypt."
    services=(caddy headscale)
    [[ -n $AUTHELIA ]] && services+=(authelia)
    docker compose up -d "${services[@]}"
    say "Waiting for Headscale (the first certificate can take a minute)..."
    ready=
    for _ in $(seq 1 "$START_WAIT_STEPS"); do
        if docker compose exec -T headscale headscale users list >/dev/null 2>&1; then
            ready=yes
            break
        fi
        sleep 5
    done
    if [[ -z $ready ]]; then
        warn "Headscale is not answering: see 'docker compose logs headscale caddy authelia' in $DIR"
    else
        STARTED=yes
        export STARTED
        if [[ -n $HEADPLANE ]]; then
            key=$(docker compose exec -T headscale headscale apikeys create \
                --expiration "$HEADPLANE_API_KEY_EXPIRATION" | tail -n 1 | tr -d '\r')
            if [[ -n $key ]]; then
                HEADSCALE_API_KEY=$key
                export HEADSCALE_API_KEY
                write_file headplane.yaml.tmpl config/headplane.yaml 600
                docker compose up -d headplane
            else
                warn "cannot create the API key of Headplane: see config/headplane.yaml"
            fi
        fi
    fi
fi

# --- What to do next ------------------------------------------------------------------------

step "Done"
render summary.txt.tmpl
