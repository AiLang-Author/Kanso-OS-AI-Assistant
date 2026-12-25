# Prompt

This proof is already done. Do not run it again.

The Pop `assistant-host` called `https://api.deepseek.com/v1` as `deepseek-flash`. `assistant-cli` printed: "Hello! I'm here at your desk—what can I help you find, launch, or adjust?" `~/.config/kanso/assistant/session/pose.txt` says `speaking`. The host is stopped. The key and the mode-600 config stay where they are. Do not read or print the key. Do not boot a guest. Do not build the Kanso host unless a new prompt says so.

The original task, kept so the result can be checked:

The key is already copied. Source was `~/.halcode/deepseek_key`. Destination is `/home/bob/.config/kanso/assistant/deepseek_key`, mode 600, same bytes. Do not read it, print it, log it, or commit it. Do not send it anywhere except the host's own `Authorization` header.

Config, already written, mode 600:

- `/home/bob/.config/kanso/assistant/server.conf` sets `upstream https://api.deepseek.com/v1`, `model deepseek-flash`, and `api_key_file` to that key file.
- `upstream.txt` and `model.txt` in the same directory are the values the host reads last. Leave them.

Start `/home/bob/assistant-fork/desk/assistant-host` as user bob. It listens on `/home/bob/.config/kanso/assistant/session/host.sock` and accepts only that user. Then run:

```
/home/bob/assistant-fork/desk/assistant-cli 'Say hello in one sentence.'
```

Done when that command prints DeepSeek's own sentence and `/home/bob/.config/kanso/assistant/session/pose.txt` says `speaking`. An empty upstream must still be HTTP-shaped `{"error":{"message":"no upstream configured","type":"assistant_upstream"}}`. Do not invent a reply. If `deepseek-flash` is rejected, try `deepseek-v4-pro` in `model.txt` (mode 600) and say which id answered.

Stop the host after the proof. Leave the key file and the config in place.

Do not boot either QEMU. Do not `dd` a disk. Do not copy the Pop binary into a guest. Do not rename or push `/home/bob/HalCodeGTK` or `/home/bob/HalCode9000`. Do not port Ollama. Do not add voice or MemryX. Do not start HalBot. Do not start the Kanso cross-compile.
