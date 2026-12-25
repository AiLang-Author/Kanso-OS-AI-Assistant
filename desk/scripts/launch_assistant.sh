#!/usr/bin/env bash
# Start the Assistant service for this user.
# The session directory is $HOME/.config/kanso/assistant/session.
# It is not taken from the environment.
#
# Copyright (c) 2026 Sean Collins, 2 Paws Machine and Engineering. MIT.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
HOST="$ROOT/assistant-host"
CLI="$ROOT/assistant-cli"
if [[ -z "${HOME:-}" ]]; then
    echo "assistant: HOME is missing" >&2
    exit 1
fi
SESSION="$HOME/.config/kanso/assistant/session"
mkdir -p "$HOME/.config" "$HOME/.config/kanso"
mkdir -p "$HOME/.config/kanso/assistant" "$SESSION"
chmod 700 "$HOME/.config/kanso/assistant" "$SESSION"
if [[ ! -x "$HOST" ]]; then
    echo "assistant: missing $HOST — make -C $ROOT/host" >&2
    exit 1
fi
if [[ -S "$SESSION/host.sock" && -x "$CLI" ]]; then
    "$CLI" --shutdown >/dev/null 2>&1 || true
    sleep 0.2
fi
exec "$HOST"
