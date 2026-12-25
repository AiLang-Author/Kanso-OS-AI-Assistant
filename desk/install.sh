#!/usr/bin/env bash
# AssistantGTK one-shot install: build the GTK desk, menu entry, keys.
# Copyright (c) 2026 Sean Collins, 2 Paws Machine and Engineering. MIT.
#
# Usage:
#   ./install.sh
#   ./install.sh --skip-keys --skip-postgres --skip-olympus
#   ./install.sh --no-build          # desktop + keys only
#   ./install.sh --no-desktop
set -euo pipefail

SKIP_KEYS=0
SKIP_POSTGRES=0
SKIP_OLYMPUS=0
NO_BUILD=0
NO_DESKTOP=0
while [[ $# -gt 0 ]]; do
    case "$1" in
        --skip-keys) SKIP_KEYS=1; shift ;;
        --skip-postgres) SKIP_POSTGRES=1; shift ;;
        --skip-olympus) SKIP_OLYMPUS=1; shift ;;
        --no-build) NO_BUILD=1; shift ;;
        --no-desktop) NO_DESKTOP=1; shift ;;
        -h|--help)
            sed -n '2,12p' "$0" | sed 's/^# \?//'
            exit 0
            ;;
        *) echo "unknown option: $1" >&2; exit 2 ;;
    esac
done

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT"
export ASSISTANT_ROOT="$ROOT"

log()  { printf '==> %s\n' "$*"; }
info() { printf '    %s\n' "$*"; }
die()  { printf 'ERROR: %s\n' "$*" >&2; exit 1; }

if [[ -z "${AILANG_ROOT:-}" ]]; then
    if [[ -d "$HOME/Ailang-Self-Hosting-" ]]; then
        AILANG_ROOT="$HOME/Ailang-Self-Hosting-"
    elif command -v ailang.x >/dev/null 2>&1; then
        AILANG_ROOT="$(cd "$(dirname "$(readlink -f "$(command -v ailang.x)")")" && pwd)"
    else
        AILANG_ROOT=""
    fi
fi
export AILANG_ROOT

if [[ "$NO_BUILD" -eq 0 ]]; then
    command -v cc >/dev/null 2>&1 || die "cc not found (install gcc or clang)"
    log "Building assistant-host, the CLI, and the Desktop tools"
    make -C "$ROOT/host"
    [[ -x "$ROOT/assistant-host" ]] || die "assistant-host missing"
fi

if [[ "$NO_DESKTOP" -eq 0 ]]; then
    log "Applications menu + ~/.local/bin/assistant"
    chmod +x "$ROOT/scripts/launch_assistant.sh" "$ROOT/scripts/install_desktop.sh"
    "$ROOT/scripts/install_desktop.sh"
fi

log "Postgres stays the database named in pg.env. This install does not create one."

if [[ ! -f "$HOME/.config/kanso/assistant/system_prompt.txt" && -f "$ROOT/config/system_prompt.txt" ]]; then
    mkdir -p "$HOME/.config/kanso/assistant"
    chmod 700 "$HOME/.config/kanso/assistant"
    cp "$ROOT/config/system_prompt.txt" "$HOME/.config/kanso/assistant/system_prompt.txt"
    if [[ ! -f "$HOME/.config/kanso/assistant/assistant.json" ]]; then
        printf '%s\n' '{ "max_tokens": 16384, "system_prompt_file": "system_prompt.txt" }' \
            > "$HOME/.config/kanso/assistant/assistant.json"
    fi
    info "wrote $HOME/.config/kanso/assistant/system_prompt.txt"
fi

log "Done"
info "Launch:  assistant"
info "Or:      $ROOT/scripts/launch_assistant.sh"
info "Prompt:  $HOME/.config/kanso/assistant/system_prompt.txt"
info "Rebuild: make -C $ROOT && assistant"
