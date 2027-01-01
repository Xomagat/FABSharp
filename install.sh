#!/usr/bin/env bash
set -euo pipefail

REPO="${REPO:-Xomagat/FABSharp}"
ASSET="${ASSET:-linux.zip}"
INSTALL_DIR="${INSTALL_DIR:-$HOME/fab}"
URL="https://github.com/${REPO}/releases/latest/download/${ASSET}"

info() { printf '[fab] %s\n' "$*"; }
err()  { printf '[fab] ERROR: %s\n' "$*" >&2; }

need_cmd() {
  if ! command -v "$1" >/dev/null 2>&1; then
    err "Required command '$1' was not found. Please install it and try again."
    exit 1
  fi
}

need_cmd unzip
if command -v curl >/dev/null 2>&1; then
  DOWNLOADER="curl"
elif command -v wget >/dev/null 2>&1; then
  DOWNLOADER="wget"
else
  err "Neither 'curl' nor 'wget' was found. Please install one of them and try again."
  exit 1
fi

tmp_root="$(mktemp -d "${TMPDIR:-/tmp}/fab-install.XXXXXX")"
cleanup() { rm -rf "$tmp_root"; }
trap cleanup EXIT

zip_path="$tmp_root/$ASSET"
extract_dir="$tmp_root/extract"
mkdir -p "$extract_dir"

info "Downloading $URL"
if [ "$DOWNLOADER" = "curl" ]; then
  if ! curl -fL --retry 3 --connect-timeout 15 -o "$zip_path" "$URL"; then
    err "Failed to download $URL. Make sure the latest release contains '$ASSET'."
    exit 1
  fi
else
  if ! wget -O "$zip_path" "$URL"; then
    err "Failed to download $URL. Make sure the latest release contains '$ASSET'."
    exit 1
  fi
fi

info "Extracting archive"
unzip -q "$zip_path" -d "$extract_dir"

fab_bin="$(find "$extract_dir" -type f \( -name 'fab' -o -name 'fab.exe' \) -print -quit 2>/dev/null || true)"
if [ -z "$fab_bin" ]; then
  err "Could not find the 'fab' binary inside the archive. The archive layout is unexpected."
  err "Archive contents:"
  find "$extract_dir" -maxdepth 3 -print >&2 || true
  exit 1
fi

# Prefer the shallowest directory that looks like a FAB# install root.
src_root=""
dir="$(dirname "$fab_bin")"
while [ -n "$dir" ] && [ "$dir" != "/" ]; do
  if [ -f "$dir/fab" ] || [ -f "$dir/fab.exe" ]; then
    if [ -d "$dir/lib" ] || [ -d "$dir/tools" ]; then
      src_root="$dir"
      break
    fi
  fi
  [ "$dir" = "$extract_dir" ] && break
  dir="$(dirname "$dir")"
done
if [ -z "$src_root" ]; then
  src_root="$(dirname "$fab_bin")"
fi

info "Found install files in: $src_root"

if [ -e "$INSTALL_DIR" ]; then
  info "Removing existing installation: $INSTALL_DIR"
  rm -rf "$INSTALL_DIR"
fi

info "Installing to $INSTALL_DIR"
mkdir -p "$(dirname "$INSTALL_DIR")"
mkdir -p "$INSTALL_DIR"
cp -R "$src_root"/. "$INSTALL_DIR"/

if [ ! -f "$INSTALL_DIR/fab" ] && [ ! -f "$INSTALL_DIR/fab.exe" ]; then
  err "Installation finished copying files, but 'fab' was not found in $INSTALL_DIR."
  exit 1
fi

if [ -f "$INSTALL_DIR/fab" ]; then
  chmod +x "$INSTALL_DIR/fab" || true
fi
if [ -d "$INSTALL_DIR/tools" ]; then
  find "$INSTALL_DIR/tools" -type f \( -name 'fab-*' -o -name 'lld*' -o -name '*.sh' \) -exec chmod +x {} \; 2>/dev/null || true
fi

add_path_block() {
  local rc_file="$1"
  local block_start="# >>> fabsharp >>>"
  local block_end="# <<< fabsharp <<<"
  local block
  block=$(cat <<BLOCK
# >>> fabsharp >>>
# FAB# compiler
if [ -d "$INSTALL_DIR" ]; then
  export PATH="$INSTALL_DIR:$INSTALL_DIR/tools:\$PATH"
fi
# <<< fabsharp <<<
BLOCK
)

  touch "$rc_file"
  if grep -Fq "$block_start" "$rc_file"; then
    local tmp_file
    tmp_file="$(mktemp "${TMPDIR:-/tmp}/fabrc.XXXXXX")"
    awk -v start="$block_start" -v end="$block_end" -v repl="$block" '
      $0 == start { print repl; skip=1; next }
      $0 == end { skip=0; next }
      !skip { print }
    ' "$rc_file" > "$tmp_file"
    mv "$tmp_file" "$rc_file"
    info "Updated PATH block in $rc_file"
  else
    printf '\n%s\n' "$block" >> "$rc_file"
    info "Added PATH block to $rc_file"
  fi
}

updated_any=0
for rc in "$HOME/.profile" "$HOME/.bashrc" "$HOME/.zshrc"; do
  if [ -f "$rc" ] || [ "$rc" = "$HOME/.profile" ]; then
    add_path_block "$rc"
    updated_any=1
  fi
done

fish_conf="$HOME/.config/fish/conf.d/fabsharp.fish"
if command -v fish >/dev/null 2>&1 || [ -d "$HOME/.config/fish" ]; then
  mkdir -p "$(dirname "$fish_conf")"
  cat > "$fish_conf" <<FISH
# FAB# compiler
if test -d "$INSTALL_DIR"
    set -gx PATH "$INSTALL_DIR" "$INSTALL_DIR/tools" \$PATH
end
FISH
  info "Added PATH config for fish: $fish_conf"
  updated_any=1
fi

if [ "$updated_any" = "0" ]; then
  info "Could not detect a shell profile file. Add these to PATH manually:"
  info "  $INSTALL_DIR"
  info "  $INSTALL_DIR/tools"
fi

export PATH="$INSTALL_DIR:$INSTALL_DIR/tools:$PATH"

if [ ! -d "$INSTALL_DIR/tools" ]; then
  info "Warning: tools folder was not found at $INSTALL_DIR/tools. The compiler may not be able to link programs."
fi
if [ ! -d "$INSTALL_DIR/lib" ]; then
  info "Warning: lib folder was not found at $INSTALL_DIR/lib. The compiler may not find the standard library."
fi

info ""
info "FAB# installed successfully to $INSTALL_DIR"
info "Open a new terminal (or 'source ~/.profile'), then run: fab --version"
