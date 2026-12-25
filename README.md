# Kanso OS AI Assistant

Desk character and host for Kanso. Copyright (c) 2026 Sean Collins, 2 Paws Machine and Engineering. MIT license.

The desk model calls tools itself. `Write` saves files in the user's `Assistant` folder. `Read` and `Find` stay under the home directory. `Launch` starts a program by its `/usr/bin` name. `Open` opens a file in StyledEdit. A whole application, or anything past a small file, is too big for the desk: it should say so and offer a starting point.

Long URLs are drawn inside the speech bubble. The click uses the full address.

## Layout

- `desk/` is the host, the door, and the desk tools.
- `agent/` is the workspace agent.
- `kanso/apps/assistant/` and `kanso/data/assistant/` are the Kanso replicant and its poses.
- `face/` is the animated face.

`/usr/bin/Assistant` on a Kanso system is the mascot. The host binary is `assistant-host`.
