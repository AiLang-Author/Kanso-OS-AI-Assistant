# Assistant

One service, two ways to answer. A provider API, or a local model. Neither replaces the other. Empty upstream stays HTTP 503 `assistant_upstream`. No invented reply.

The local model is a server on an IP, the same raw chat API a provider speaks. Ollama's own harness, pull UI, and native `/api/chat` stay out. `llama-server` is that local server. The middle has one outbound HTTP client and two possible upstreams, so the tool, session, and pose path is written once.

`assistant-host` is that middle. It is the forked HalCode, the program in `desk/host/assistant-host.c`. It listens on `~/.config/kanso/assistant/session/host.sock`, accepts only its own user, and sends chat to the configured upstream. The door on `127.0.0.1:8765` only forwards there. The mascot, the Be window, and the terminal are clients of the door. They do not open the model port.

```
mascot / Be window / terminal
            |
     assistant-api :8765
            |
     assistant-host   (the forked HalCode service)
        /        \
 local model    provider API
 llama-server   mode-600 key
```

## Stopped here

Do not keep rebooting, copying disks, or restating this.

- Engine guest: shut down. It was idle (`llama-server`, the door, and Postgres were up and not serving a job). Pid 688103 is gone. Port 2223 is closed. Disk `/home/bob/kanso-vm/kanso-dev.img` was synced, then powered off. Do not boot it again unless you ask. Do not `dd` that disk.
- Face image is still gone. Assistant is installed on the running R3 mule instead (QEMU pid 991624, SSH port 2224, disk `/home/bob/kanso-vm/r3-mule/rootfs.ext4`). `/users` is FUSE and refuses Unix sockets, so the session directory is a symlink to `/run/user/1000/assistant-session`. That socket is tmpfs and disappears when the desk user logs out. The binaries, poses, and Deskbar links are on the ext4 disk.
- Image `/home/bob/kanso-br/images/rootfs.ext2` has the mascot, `assistant-workspace`, the door, the eight poses, `llama-server`, and the GGUF. It does not have `assistant-host`.
- `/home/bob/assistant-fork/desk/assistant-host` is the Pop build. It links Debian `libcurl` and `libpq`. It will not run in the guest.
- Original `/home/bob/HalCodeGTK` and `/home/bob/HalCode9000` stay named HalCode.
- Voice and MemryX stay parked.

## API proof

Done. The Pop `assistant-host` called `https://api.deepseek.com/v1` as `deepseek-flash`. `assistant-cli` printed DeepSeek's own sentence: "Hello! I'm here at your desk—what can I help you find, launch, or adjust?" `pose.txt` says `speaking`. The host is stopped. The key and the mode-600 config are still in place. Do not print the key. The empty-upstream error is unchanged. No guest was booted. Do not run this proof again.

## Settings window

The BeAPI workspace has a Settings button. It opens "Assistant settings" on the R3 mule. The provider menu, upstream, model id, and hidden key field are still there. Save writes `upstream.txt`, `model.txt`, and `server.conf` mode 600. A typed key goes to `<hint>_key` mode 600 and is cleared from the field. Local model writes no key line. The host still only calls `{upstream}/chat/completions`, so Anthropic, Gemini, MiniMax, and Ollama are not in the Answer with menu.

The model menu reads `picker.txt` lines `hint:model-id` for the selected provider. Update models runs `python3 /usr/share/kanso/assistant/scripts/fetch_providers.py` and reloads that menu. Sessions are files under `~/.config/kanso/assistant/sessions/<id>/` (`meta` has title, model, and turns; `transcript` is the workspace text). New starts a session. Open loads one into the workspace. Source is `kanso-wt/main/src/kanso/apps/assistant-workspace/`.

## Face renderer

The bitmap supplier is a byte copy of the arcade kernel, in `assistant/arcade/App/`. The originals under `/home/bob/Arcade` were not edited. Copied files: `Assets.ailang` (SVG or TVG to a cached sheet), `Blit.ailang` (span blit), `World.ailang` (framebuffer), `State.ailang` (shared pools), `Entity.ailang` and `Formation.ailang` (Assets imports them), and `Ipc.ailang` (publishes the finished BGRA frame). Games, the cabinet, and `host/arcade_shell_gtk` were not copied. That host only presents a frame the kernel already drew. The current Assistant window stays. A free-standing replicant is later. Motion v3 in Downloads is not wired in yet. `Downloads/Kanso_Arcade_Fork.zip` was reviewed and left there. Its actor calls `Gfx_Sheet` and `Blit_Cell`, but `kanso_app.ailang` still imports the cabinet and the games, and that source has not been compiled with `ailang.x`.

## Next

After that proof, build `assistant-host` from `/home/bob/assistant-fork/desk/host` with the Kanso toolchain. Put that binary on the face guest and start it so the socket exists for the user who is logged in. The upstream is the `llama-server` already running on `127.0.0.1:8080`, model `smollm2:135m`.

Done when a chat to `127.0.0.1:8765/v1/chat/completions` inside a face guest you asked to boot returns the model's own text, and `pose.txt` in that user's session says `speaking`.

After that, the same host is the provider path: a window to pick the provider and write a mode-600 key, and the updater (`./build.sh --self-update` on the Linux tree). Do not start that until the local chat works.

## Do not

- Boot either guest unless asked. Do not `dd` either disk. The face boot is snapshot, so do not expect writes to survive a reboot of that guest.
- Copy the Pop `assistant-host` into the guest.
- Port Ollama's library, pull UI, or native `/api/chat`. The local engine is `llama-server`.
- Rename or push the original HalCode repos.
- Invent a reply when no upstream is set.
