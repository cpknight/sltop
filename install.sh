#!/usr/bin/env bash
# sltop installer: build from source and install for you or for all users.
#
#   ./install.sh                 # from a checkout; asks user or system
#   ./install.sh --user          # ~/.local/bin, no sudo
#   ./install.sh --system        # /usr/local/bin for everyone, uses sudo
#   ./install.sh --uninstall     # remove it again (add --system for a system install)
#
# Without a checkout it downloads the source first:
#
#   curl -fsSL https://raw.githubusercontent.com/cpknight/sltop/main/install.sh | bash -s -- --user
#
set -euo pipefail

REPO="cpknight/sltop"
MODE=""            # user | system
PREFIX=""
ACTION="install"
DEPS="ask"         # ask | yes | no
SETCAP=0
ASSUME_YES=0
REF=""
WORK=""

if [ -t 1 ] && [ -t 2 ]; then
    C_OK=$'\033[1;32m' C_NOTE=$'\033[1;34m' C_WARN=$'\033[1;33m' C_ERR=$'\033[1;31m' C_OFF=$'\033[0m'
else
    C_OK="" C_NOTE="" C_WARN="" C_ERR="" C_OFF=""
fi
say()  { printf '%s==>%s %s\n' "$C_OK" "$C_OFF" "$*"; }
note() { printf '%s  ->%s %s\n' "$C_NOTE" "$C_OFF" "$*"; }
warn() { printf '%swarning:%s %s\n' "$C_WARN" "$C_OFF" "$*" >&2; }
die()  { printf '%serror:%s %s\n' "$C_ERR" "$C_OFF" "$*" >&2; exit 1; }

usage() {
    cat <<EOF
usage: install.sh [options]

  --user          install for you only, under ~/.local (default when not root)
  --system        install for all users, under /usr/local (uses sudo)
  --prefix DIR    install under DIR instead
  --uninstall     remove an installed sltop (combine with --system or --prefix)
  --deps          install missing build tools with the system package manager
  --no-deps       never install packages; stop if something is missing
  --setcap        give the binary CAP_NET_RAW for ICMP probes (uses sudo);
                  only needed when unprivileged ICMP is disabled
  --ref REF       without a checkout: build this tag or branch
                  (default: the latest release)
  -y, --yes       answer yes to every question
  -h, --help      show this help
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --user) MODE=user ;;
        --system) MODE=system ;;
        --prefix) [ $# -ge 2 ] || die "--prefix needs a directory"; PREFIX="$2"; shift ;;
        --prefix=*) PREFIX="${1#*=}" ;;
        --uninstall) ACTION=uninstall ;;
        --deps) DEPS=yes ;;
        --no-deps) DEPS=no ;;
        --setcap) SETCAP=1 ;;
        --ref) [ $# -ge 2 ] || die "--ref needs a tag or branch"; REF="$2"; shift ;;
        --ref=*) REF="${1#*=}" ;;
        -y|--yes) ASSUME_YES=1 ;;
        -h|--help) usage; exit 0 ;;
        *) usage >&2; die "unknown option: $1" ;;
    esac
    shift
done

[ "$(uname -s)" = Linux ] || die "sltop runs on Linux only"

cleanup() { if [ -n "$WORK" ]; then rm -rf "$WORK"; fi; }
trap cleanup EXIT

# Reading answers from /dev/tty keeps prompts working under `curl | bash`.
have_tty() { [ -r /dev/tty ] && [ -w /dev/tty ] && { : </dev/tty; } 2>/dev/null; }

ask() { # ask "question" default(y|n)
    local q="$1" def="$2" ans hint="[y/N]"
    [ "$def" = y ] && hint="[Y/n]"
    if [ "$ASSUME_YES" = 1 ]; then return 0; fi
    if ! have_tty; then [ "$def" = y ]; return; fi
    printf '%s %s ' "$q" "$hint" >/dev/tty
    read -r ans </dev/tty || ans=""
    ans="${ans:-$def}"
    case "$ans" in [Yy]*) return 0 ;; *) return 1 ;; esac
}

SUDO=""
need_root() {
    if [ "$(id -u)" -eq 0 ]; then SUDO=""; return; fi
    command -v sudo >/dev/null 2>&1 || die "this needs root: run as root or install sudo"
    SUDO="sudo"
}

# ---------- where ----------

if [ -z "$MODE" ] && [ -z "$PREFIX" ]; then
    if [ "$(id -u)" -eq 0 ]; then
        MODE=system
    elif [ "$ASSUME_YES" = 0 ] && have_tty; then
        printf 'Install sltop for:\n  1) just you      (~/.local/bin, no sudo)\n  2) all users     (/usr/local/bin, needs sudo)\nChoose [1]: ' >/dev/tty
        read -r choice </dev/tty || choice=""
        case "${choice:-1}" in 2) MODE=system ;; *) MODE=user ;; esac
    else
        MODE=user
    fi
fi
if [ -z "$PREFIX" ]; then
    if [ "$MODE" = system ]; then PREFIX=/usr/local; else PREFIX="$HOME/.local"; fi
fi
[ -n "$MODE" ] || { case "$PREFIX" in "$HOME"/*) MODE=user ;; *) MODE=system ;; esac; }

# Does writing under PREFIX need root?
writable_prefix() {
    local d="$PREFIX"
    while [ ! -e "$d" ]; do d="$(dirname "$d")"; done
    [ -w "$d" ]
}
PRIV=""
if ! writable_prefix; then need_root; PRIV="$SUDO"; fi

MANIFEST="$PREFIX/share/sltop/install_manifest.txt"

# ---------- uninstall ----------

uninstall() {
    say "Removing sltop from $PREFIX"
    local files=()
    if [ -f "$MANIFEST" ]; then
        mapfile -t files <"$MANIFEST"
    else
        files=("$PREFIX/bin/sltop" "$PREFIX/share/man/man1/sltop.1" "$PREFIX/share/applications/sltop.desktop")
    fi
    local removed=0
    for f in "${files[@]}"; do
        [ -n "$f" ] || continue
        if [ -e "$f" ] || [ -L "$f" ]; then
            $PRIV rm -f -- "$f"
            note "removed $f"
            removed=$((removed + 1))
        fi
    done
    if [ -d "$PREFIX/share/sltop" ]; then
        $PRIV rm -rf -- "$PREFIX/share/sltop"
    fi
    refresh_desktop_db
    if [ "$removed" -eq 0 ]; then
        warn "nothing found under $PREFIX (try --system, --user or --prefix)"
    else
        say "sltop uninstalled"
    fi
    if command -v sltop >/dev/null 2>&1; then
        note "another sltop is still on your PATH: $(command -v sltop)"
    fi
}

refresh_desktop_db() {
    if command -v update-desktop-database >/dev/null 2>&1 && [ -d "$PREFIX/share/applications" ]; then
        $PRIV update-desktop-database -q "$PREFIX/share/applications" 2>/dev/null || true
    fi
}

if [ "$ACTION" = uninstall ]; then
    uninstall
    exit 0
fi

# ---------- dependencies ----------

PM=""
detect_pm() {
    for pm in pacman apt-get dnf zypper apk xbps-install; do
        if command -v "$pm" >/dev/null 2>&1; then PM="$pm"; return; fi
    done
}

pm_install_cmd() {
    case "$PM" in
        pacman) echo "pacman -S --needed --noconfirm gcc make cmake curl" ;;
        apt-get) echo "apt-get install -y build-essential cmake libcurl4-openssl-dev" ;;
        dnf) echo "dnf install -y gcc make cmake libcurl-devel" ;;
        zypper) echo "zypper --non-interactive install gcc make cmake libcurl-devel" ;;
        apk) echo "apk add build-base cmake curl-dev linux-headers" ;;
        xbps-install) echo "xbps-install -Sy gcc make cmake libcurl-devel" ;;
    esac
}

CC_BIN=""
missing_deps() {
    local miss=()
    CC_BIN="$(command -v cc || command -v gcc || command -v clang || true)"
    [ -n "$CC_BIN" ] || miss+=("C compiler")
    command -v cmake >/dev/null 2>&1 || miss+=("cmake")
    command -v make >/dev/null 2>&1 || command -v ninja >/dev/null 2>&1 || miss+=("make")
    if [ -n "$CC_BIN" ] && ! printf '#include <curl/curl.h>\n' | "$CC_BIN" -E -x c - >/dev/null 2>&1; then
        miss+=("libcurl headers")
    fi
    if [ "$ACTION" = install ] && [ -z "$SRC_LOCAL" ] && ! command -v curl >/dev/null 2>&1 && ! command -v git >/dev/null 2>&1; then
        miss+=("curl or git")
    fi
    printf '%s\n' "${miss[@]}"
}

ensure_deps() {
    local missing
    missing="$(missing_deps)"
    [ -z "$missing" ] && return 0
    warn "missing: $(echo "$missing" | paste -sd, - | sed 's/,/, /g')"
    detect_pm
    if [ -z "$PM" ]; then
        die "install a C compiler, cmake, make and the libcurl development headers, then run this again"
    fi
    local cmd
    cmd="$(pm_install_cmd)"
    [ "$DEPS" = no ] && die "missing build dependencies; install them with: sudo $cmd"
    if [ "$DEPS" = ask ] && ! ask "Install them now with '$cmd'?" y; then
        die "missing build dependencies; install them with: sudo $cmd"
    fi
    need_root
    if [ "$PM" = apt-get ]; then $SUDO apt-get update -qq; fi
    # shellcheck disable=SC2086
    $SUDO $cmd
    missing="$(missing_deps)"
    [ -z "$missing" ] || die "still missing after install: $missing"
}

# ---------- source ----------

SCRIPT_DIR=""
if [ -n "${BASH_SOURCE[0]:-}" ] && [ -f "${BASH_SOURCE[0]}" ]; then
    SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
fi
SRC_LOCAL=""
if [ -n "$SCRIPT_DIR" ] && grep -q 'project(sltop' "$SCRIPT_DIR/CMakeLists.txt" 2>/dev/null; then
    SRC_LOCAL="$SCRIPT_DIR"
fi

ensure_deps

WORK="$(mktemp -d "${TMPDIR:-/tmp}/sltop-install.XXXXXX")"
if [ -n "$SRC_LOCAL" ]; then
    SRC="$SRC_LOCAL"
    say "Building from $SRC"
else
    if [ -z "$REF" ]; then
        REF="$(curl -fsSL "https://api.github.com/repos/$REPO/releases/latest" 2>/dev/null |
            sed -n 's/.*"tag_name": *"\([^"]*\)".*/\1/p' | head -n1 || true)"
        REF="${REF:-main}"
    fi
    say "Downloading sltop $REF"
    SRC="$WORK/src"
    if command -v git >/dev/null 2>&1; then
        git -c advice.detachedHead=false clone -q --depth 1 --branch "$REF" "https://github.com/$REPO.git" "$SRC"
    else
        mkdir -p "$SRC"
        curl -fsSL "https://github.com/$REPO/archive/$REF.tar.gz" | tar -xz -C "$SRC" --strip-components=1
    fi
fi

# ---------- build ----------

BUILD="$WORK/build"
JOBS="$(nproc 2>/dev/null || echo 2)"
say "Configuring"
cmake -S "$SRC" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX" >/dev/null
say "Compiling"
cmake --build "$BUILD" -j "$JOBS" >/dev/null
say "Testing"
ctest --test-dir "$BUILD" --output-on-failure >/dev/null || die "unit tests failed; not installing"
"$BUILD/sltop" --version >/dev/null

# ---------- install ----------

say "Installing to $PREFIX${PRIV:+ (with sudo)}"
$PRIV cmake --install "$BUILD" >/dev/null
$PRIV mkdir -p "$PREFIX/share/sltop"
$PRIV cp "$BUILD/install_manifest.txt" "$MANIFEST"
while read -r f || [ -n "$f" ]; do note "$f"; done <"$BUILD/install_manifest.txt"
refresh_desktop_db

BIN="$PREFIX/bin/sltop"

# ---------- ICMP permission ----------

icmp_allowed() {
    local lo hi g
    read -r lo hi </proc/sys/net/ipv4/ping_group_range 2>/dev/null || return 1
    for g in $(id -G); do
        if [ "$g" -ge "$lo" ] && [ "$g" -le "$hi" ]; then return 0; fi
    done
    return 1
}

if [ "$SETCAP" = 1 ]; then
    command -v setcap >/dev/null 2>&1 || die "--setcap needs the setcap tool (package libcap or libcap2-bin)"
    need_root
    $SUDO setcap cap_net_raw+ep "$BIN"
    note "granted CAP_NET_RAW to $BIN"
elif ! icmp_allowed; then
    warn "unprivileged ICMP is disabled here (net.ipv4.ping_group_range)."
    note "sltop will time TCP connects instead. For real ICMP probes either:"
    note "  rerun with --setcap, or"
    note "  sudo sysctl -w net.ipv4.ping_group_range='0 2147483647'"
fi

# ---------- done ----------

say "Installed $("$BIN" --version)"
case ":$PATH:" in
    *":$PREFIX/bin:"*) ;;
    *)
        warn "$PREFIX/bin is not on your PATH"
        case "${SHELL##*/}" in
            fish) note "fish_add_path $PREFIX/bin" ;;
            zsh) note "echo 'export PATH=\"$PREFIX/bin:\$PATH\"' >> ~/.zshrc" ;;
            *) note "echo 'export PATH=\"$PREFIX/bin:\$PATH\"' >> ~/.bashrc" ;;
        esac
        ;;
esac
other="$(command -v sltop 2>/dev/null || true)"
if [ -n "$other" ] && [ "$other" != "$BIN" ]; then
    warn "another sltop comes first on your PATH: $other"
fi
case "$PREFIX" in
    /usr/local) where="--system" ;;
    "$HOME/.local") where="--user" ;;
    *) where="--prefix $PREFIX" ;;
esac
note "run: sltop    manual: man sltop    remove: ./install.sh --uninstall $where"
