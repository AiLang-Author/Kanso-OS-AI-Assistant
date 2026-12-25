# Assistant service

Fork HalCode and rename the fork. It becomes the backend of one Assistant service. Ollama stays a model underneath that service. The original HalCode trees stay HalCode and stay where they are.

```
Desktop mascot          Native Be window         Terminal
quick interactions      full workspace           CLI / automation
        \                      |                      /
         \                     |                     /
                    same IPC, Assistant names
                             |
                    Assistant service
                    renamed backend
              Sessions   Tools   Memory   Skills
                 /              |               \
         inference engine    Remote APIs      PostgreSQL
         small CPU model     cloud providers  persistent state
```

The desk mascot is the Assistant window already in the tree. The native window is the forked desk with the GTK shell replaced by a Haiku `BWindow`. The terminal is a CLI on the same service. All three are clients. None of them is the brain.

## Fork

Both source repos are MIT, copyright Sean Collins, 2 Paws Machine and Engineering. Keep that license and the copyright notice.

- Desk: https://github.com/AiLang-Author/HalCodeGTK at `b4833a8`
- Agent: https://github.com/AiLang-Author/HalCode9000 at `6234549`

Put the fork in a new directory. Do not clone over `/home/bob/HalCodeGTK` or `/home/bob/HalCode9000`. Do not commit or push to those checkouts, or to `AiLang-Author/HalCodeGTK` or `AiLang-Author/HalCode9000`. A new remote waits until Bob asks.

## Rename

This is a clean break. The fork does not answer to HalCode. Bob will backport the other way later. Do not leave a compatibility socket, path, binary, import, or environment variable under the old name.

Replace every `HalCode`, `halcode`, and `HALCODE` in the fork, including comments and the user agent. In particular:

| In the source trees | In the fork |
| --- | --- |
| `HalCode9000`, `HalCode9000.x`, `HalCode9000.ailang` | `Assistant` |
| `Import.Applications.HalCode9000` | `Import.Applications.Assistant` |
| `@halcode/` abstract sockets, including `AgentProxy` | `@assistant/` |
| `/tmp/halcode_app/` | a per-user session directory, not this path |
| `127.0.0.1:47631` | gone |
| `~/.halcode` | the Assistant settings directory |
| `User-Agent: HalCode9000/1.0` | `User-Agent: Assistant/1.0` |
| `halcode_desk.x`, `halcode_shell_gtk` | not shipped; the Kanso window is Be kits |
| error prefix `hal:` | `assistant:` |

No alias keeps the old socket or the old directory working. A search of the fork for `halcode`, case-insensitive, returns nothing.

`/usr/bin/Assistant` is already the mascot. The host process must not be installed on top of that binary. Name the host `assistant-host`. That is still Assistant, not a second product.

The checkouts at `/home/bob/HalCodeGTK` and `/home/bob/HalCode9000` keep the HalCode name. Do not rename them in place.

## Clients

They use the length-prefixed JSON stream the agent already speaks, on the renamed `@assistant/` sockets. Do not design a new frame format. Do not keep `@halcode/`.

- Mascot: quick chat only. It already posts to `assistant-api` on `127.0.0.1:8765`. Leave `Assistant.cpp` and the pose files alone. `assistant-api` is the mascot's door into this service, not a second brain.
- Native window: full workspace. Replace `shell/halcode_shell_gtk.c` with a kits `BWindow`. No GTK shell in the fork. Normal app, `/usr/bin/Assistant` is already the mascot, so the workspace binary needs its own path and must not overwrite it. Deskbar, Desktop applets, one new line between the two that exist:

```
applets Moe-AI
applets <workspace name on the binary>
applets Assistant
```

Do not remove Moe-AI or Assistant. Not a replicant. Not the flat Applications list.

- Terminal: a CLI that speaks the same IPC for automation. Third-party programs that speak OpenAI chat completions keep using port 8765. They drive the same service. They do not get their own model socket.

## Below the service

- The local model is an inference engine only, `llama-server` on `127.0.0.1:8080` with a SmolLM-class CPU model. The other session ports that engine. This session does not. Do not port Ollama's library, pull UI, or native `/api/chat`. Clients never open 8080 or 11434.
- Remote APIs are the cloud providers the forked agent already knows. Keys stay in the existing mode-600 key files. Do not put keys in `server.conf`. Do not print them.
- PostgreSQL is the persistent store the fork already uses for memory. Do not add a new database.

The shipped Assistant `server.conf` keeps `upstream` empty until the engine, or a remote base, is filled in. Empty still returns HTTP 503 `assistant_upstream`. Do not invent a chat reply.

The mascot already opens a chat window on a click. Voice comes later. MemryX accelerator cards are the later speech-to-text and text-to-speech path. Do not add either in this fork.

## Session privacy

The current host is single-user. `HalCodeGTK/HalCode9000.ailang` binds a fixed control port, `127.0.0.1:47631`, and the line `shutdown` on that port stops the host. Live turn files are world-shared:

```
/tmp/halcode_app/session.txt
/tmp/halcode_app/reply.txt
/tmp/halcode_app/think.txt
/tmp/halcode_app/pickup.txt
/tmp/halcode_app/ready.txt
```

On Kanso each logged-in user gets a private session directory and an authenticated local socket. Another user must not read the reply files or shut the host down. Do not keep port 47631. Do not keep `/tmp/halcode_app` as a shared mailbox. The same rule applies to every frontend of this backend, including the Linux GTK shell and the CLI, because there is one backend.

Persistent configuration moves into the PostgreSQL already on Kanso. That is the tool profile, the selected model, and the upstream. Key files stay mode 600. Do not put a provider key in a world-readable table.

## Tool profiles

A small CPU model should not receive every tool schema. The host already loads tools from a manifest. Add profiles there and send the model only the profile's schemas.

| Profile | What the model may call |
| --- | --- |
| Desktop | Find files, launch apps, settings, help |
| General | Desktop tools plus memory, documents, and search |
| Developer | Programming and filesystem tools |
| Custom | The tool services the user turned on |

The mascot and a new Kanso session use Desktop. Developer is opt-in. Do not follow the June design note that lists seven tools and an Anthropic-only client. The current agent is the source. Count the tools from the manifest in the tree you forked.

## Mascot events

`HalCodeGTK/UI.ailang` already has the hooks. Several are empty bodies: `UI.SetState`, `UI.SetActiveTool`, `UI.SetReasoning`, `UI.SetTokens`, `UI.TickMascot`, `UI.AnimTick`, `UI.ToolGroupStart`, `UI.ToolCallStart`, `UI.ToolCallEnd`, `UI.ToolGroupEnd`.

Those become presentation events for the native window and the SVG character. The model is not told about the character and does not emit pose commands. Map execution to the poses that already exist: thinking while a request or tool runs, speaking when a reply is ready, error when the call fails, idle when the group ends. `UI.SetActiveTool` is the label, not a new pose language.

## Leave these alone

- Do not edit `Assistant.cpp`, the pose PPMs, `Library.SVG`, or `Library.FixedPointTrig`.
- Do not edit `assistant/OLLAMA.md`.
- Do not port Ollama's client stack. Do not start HalBot. Do not add voice, MemryX, or a GPU path.
- Do not recreate `/home/bob/HalCode-Haiku`. Do not boot the Haiku VM on port 2222. Do not bring back the framebuffer desk, `sys_compat`, or `frame.raw`.
- Do not run the GTK desk or `HalCode9000.x --host` out of the original trees.
- Do not kill QEMU. Do not `dd` a disk. Release guest: `ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -i ~/.ssh/id_ed25519 -p 2223 root@127.0.0.1`. Leave port 2225 alone.

## Done when

1. The fork is outside the two HalCode checkouts. A case-insensitive search for `halcode` in the fork is empty. The MIT notice is still in the files. `/usr/bin/Assistant` is still the mascot, and `assistant-host` is the service.
2. Mascot, native window, and terminal reach one service. The window is kits code.
3. A user message returns the model's `content` when an upstream is configured, and the 503 when it is not.
4. Ollama, a remote provider, and Postgres are reached only by the service.
5. Port 8765 still answers `curl`. The originals under `/home/bob/HalCodeGTK` and `/home/bob/HalCode9000` are unchanged.
