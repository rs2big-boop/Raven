#!/usr/bin/env bash
# Raven Linux/macOS installer. Use RAVEN_VERSION=vX.Y.Z to pin a released
# version, RAVEN_INSTALL_PREFIX to isolate installation, and RAVEN_NO_PATH_UPDATE=1
# / RAVEN_NO_EDITOR=1 to skip optional integration.
set -euo pipefail

REPO="rs2big-boop/Raven"
SCRIPT_DIR=""
if [ -n "${BASH_SOURCE[0]:-}" ] && [ -f "${BASH_SOURCE[0]}" ]; then
    SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
fi
PREFIX="${RAVEN_INSTALL_PREFIX:-}"
if [ -z "$PREFIX" ]; then
    if [ "$(id -u)" -eq 0 ] || [ -w /usr/local/bin ]; then
        PREFIX=/usr/local
    else
        PREFIX="$HOME/.local"
    fi
fi
TMP_DIR=""
cleanup() { if [ -n "$TMP_DIR" ]; then rm -rf -- "$TMP_DIR"; fi; }
trap cleanup EXIT

ROOT="$SCRIPT_DIR"
BIN_SOURCE=""
VERSION=""
if [ -n "$ROOT" ] && [ -x "$ROOT/bin/raven" ]; then
    BIN_SOURCE="$ROOT/bin"
elif [ -n "$ROOT" ] && [ -x "$ROOT/build/raven" ]; then
    BIN_SOURCE="$ROOT/build"
elif [ -n "$ROOT" ] && [ -f "$ROOT/CMakeLists.txt" ]; then
    echo "Building Raven from the local checkout..."
    cmake -S "$ROOT" -B "$ROOT/build" -DCMAKE_BUILD_TYPE=Release -DRAVEN_BUILD_TESTS=OFF
    cmake --build "$ROOT/build" --parallel "$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 2)"
    BIN_SOURCE="$ROOT/build"
else
    VERSION="${RAVEN_VERSION:-}"
    VERSION="${VERSION#v}"
    if [ -z "$VERSION" ]; then
        latest="$(curl -fsSL -o /dev/null -w '%{url_effective}' "https://github.com/$REPO/releases/latest")"
        VERSION="${latest##*/}"
        VERSION="${VERSION#v}"
    fi
    if [[ ! "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
        echo "Could not determine a stable Raven release version." >&2
        exit 1
    fi
    OS="$(uname -s | tr '[:upper:]' '[:lower:]')"
    ARCH="$(uname -m)"
    case "$ARCH" in aarch64|arm64) ARCH=arm64 ;; x86_64|amd64) ARCH=x86_64 ;; esac
    NAME="raven-v$VERSION-$OS-$ARCH"
    URL="https://github.com/$REPO/releases/download/v$VERSION/$NAME.tar.gz"
    TMP_DIR="$(mktemp -d)"
    if curl -fsSL "$URL" -o "$TMP_DIR/$NAME.tar.gz"; then
        curl -fsSL "$URL.sha256" -o "$TMP_DIR/$NAME.tar.gz.sha256"
        expected="$(awk 'NR==1 { print tolower($1) }' "$TMP_DIR/$NAME.tar.gz.sha256")"
        if command -v sha256sum >/dev/null; then
            actual="$(sha256sum "$TMP_DIR/$NAME.tar.gz" | awk '{print $1}')"
        else
            actual="$(shasum -a 256 "$TMP_DIR/$NAME.tar.gz" | awk '{print $1}')"
        fi
        if [[ ! "$expected" =~ ^[0-9a-f]{64}$ ]] || [ "$expected" != "$actual" ]; then
            echo "Raven archive SHA-256 verification failed." >&2
            exit 1
        fi
        tar -xzf "$TMP_DIR/$NAME.tar.gz" -C "$TMP_DIR"
        ROOT="$TMP_DIR/$NAME"
        BIN_SOURCE="$ROOT/bin"
    else
        echo "No binary for $OS-$ARCH; building pinned source v$VERSION..."
        ROOT="$TMP_DIR/Raven"
        git clone --depth 1 --branch "v$VERSION" "https://github.com/$REPO.git" "$ROOT"
        cmake -S "$ROOT" -B "$ROOT/build" -DCMAKE_BUILD_TYPE=Release -DRAVEN_BUILD_TESTS=OFF
        cmake --build "$ROOT/build" --parallel "$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 2)"
        BIN_SOURCE="$ROOT/build"
    fi
fi

for tool in raven ravenc rvm; do
    [ -x "$BIN_SOURCE/$tool" ] || { echo "Missing executable: $BIN_SOURCE/$tool" >&2; exit 1; }
done
[ -d "$ROOT/stdlib" ] && [ -f "$ROOT/stdlib/math.rvn" ] || {
    echo "Missing Raven standard library in $ROOT" >&2; exit 1;
}
source_banner="$("$BIN_SOURCE/raven" --version)"
if [[ ! "$source_banner" =~ ^Raven[[:space:]]([0-9]+\.[0-9]+\.[0-9]+)([[:space:]]|$) ]]; then
    echo "Raven binary version could not be verified: $source_banner" >&2
    exit 1
fi
if [ -n "$VERSION" ] && [ "${BASH_REMATCH[1]}" != "$VERSION" ]; then
    echo "Release v$VERSION contains a binary reporting v${BASH_REMATCH[1]}; refusing a mislabelled installation." >&2
    exit 1
fi
# Resolve the chosen directory only after package validation, before writing
# any bins or shell-profile PATH entry. Relative prefixes must never leave a
# working-directory-dependent PATH in future shells.
mkdir -p -- "$PREFIX"
PREFIX="$(CDPATH= cd -- "$PREFIX" && pwd -P)"
BIN_DIR="$PREFIX/bin"
STDLIB_DIR="$PREFIX/share/raven/stdlib"
mkdir -p "$BIN_DIR" "$STDLIB_DIR"
for tool in raven ravenc rvm rvndb; do
    if [ -x "$BIN_SOURCE/$tool" ]; then
        cp "$BIN_SOURCE/$tool" "$BIN_DIR/$tool"
        chmod +x "$BIN_DIR/$tool"
    fi
done
cp -R "$ROOT/stdlib/." "$STDLIB_DIR/"
if [ -d "$ROOT/licenses" ]; then
    mkdir -p "$PREFIX/share/raven/licenses"
    cp -R "$ROOT/licenses/." "$PREFIX/share/raven/licenses/"
fi

# Verify the installed tools before changing profiles or announcing success.
banner="$("$BIN_DIR/raven" --version)"
echo "$banner"
if [[ ! "$banner" =~ ^Raven[[:space:]][0-9]+\.[0-9]+\.[0-9]+([[:space:]]|$) ]]; then
    echo "Installed binary did not report a Raven version." >&2
    exit 1
fi

if [ "${RAVEN_NO_PATH_UPDATE:-0}" != 1 ]; then
    case ":$PATH:" in
        *":$BIN_DIR:"*) ;;
        *)
            path_line="$(printf 'export PATH=%q:"$PATH"' "$BIN_DIR")"
            for rc in "$HOME/.bashrc" "$HOME/.zshrc" "$HOME/.profile"; do
                if [ -f "$rc" ] && ! grep -Fxq -- "$path_line" "$rc" && ! grep -Fq -- "$BIN_DIR" "$rc"; then
                    printf '\n%s\n' "$path_line" >> "$rc"
                fi
            done
            ;;
    esac
fi
if [ "${RAVEN_NO_EDITOR:-0}" != 1 ] && [ -f "$ROOT/scripts/install_vscode_ext.sh" ]; then
    bash "$ROOT/scripts/install_vscode_ext.sh" || echo "Editor integration skipped." >&2
fi
echo "Raven installed to $BIN_DIR. Standard library: $STDLIB_DIR"
