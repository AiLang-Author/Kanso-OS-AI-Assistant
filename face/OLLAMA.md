# Port the inference engine only

HalCode, forked as the Assistant service, is the middle layer between API clients and the model. Clients talk to that service. This task keeps a small CPU inference engine and nothing else from Ollama.

Do not port Ollama's library, model pull UI, native `POST /api/chat`, or its OpenAI shim as the thing clients use. Those jobs belong to the Assistant service. The engine only runs the model.

## Contract

Listen: `127.0.0.1:8765` (see `server.conf`).

- `GET /v1/health` returns `ready`, `upstream`, `model`, and whether a key is set. It does not print the key.
- `GET /v1/models` is proxied to `{upstream}/models`.
- `POST /v1/chat/completions` is proxied to `{upstream}/chat/completions`.

The request and response bodies are OpenAI chat completions. If the request omits `model`, the socket inserts the configured model. If it omits a system role, the socket inserts the `system` line from the config. A caller that already sends either field is left alone on that field.

Upstream is only the `/v1` base, with no extra path. The engine this task installs is llama.cpp:

- llama.cpp `llama-server`: `http://127.0.0.1:8080/v1`
- A remote model, later: `https://api.x.ai/v1` plus `api_key_file`

Clients never see that upstream. They use port 8765. Do not teach them Ollama's native `/api/chat`.

## What to install

A small CPU model only. SmolLM2 135M or 360M instruct, or another model in that weight class. GPUs are available and out of scope. Do not build a CUDA or ROCm path. QEMU without KVM will be slow. Do not start HalBot, and do not give this process HalBot's user or files.

`llama-server` is the engine. It may listen on `127.0.0.1:8080` for the service. Clients do not use that port.

Write the choice into `/boot/home/config/settings/Assistant/server.conf`, which overrides `/usr/share/kanso/assistant/server.conf`:

```
listen 127.0.0.1:8765
upstream http://127.0.0.1:8080/v1
model smollm2:360m
system You are Assistant, a desk character on Kanso. Answer in one or two short sentences.
```

A remote key goes in `api_key_file`, mode 600, one line, not in the conf.

## Done when

1. `llama-server` is up on the guest with a small CPU model. Ollama itself is not required.
2. `curl -s http://127.0.0.1:8765/v1/health` shows `"ready":true` and the model name.
3. This returns a short answer, not a transport error:

```
curl -s http://127.0.0.1:8765/v1/chat/completions \
  -H 'content-type: application/json' \
  -d '{"messages":[{"role":"user","content":"Say hello in five words."}]}'
```

The desk app reads `client.conf` (`api http://127.0.0.1:8765/v1`) and never sees the upstream or the key. Poses are already the desk app's job: thinking while the request is open, speaking on a 2xx, error otherwise.

## Leave these alone

- Do not change the Assistant UI, the pose files, or `Library.SVG`.
- The shipped `server.conf` keeps `upstream` empty. Chat then returns HTTP 503 `{"error":{"message":"no upstream configured","type":"assistant_upstream"}}`. Do not invent a reply for that case.
- Do not start HalBot. Do not give this process HalBot's user or files.
- Do not kill QEMU. Do not `dd` a disk. The release guest is `ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -i ~/.ssh/id_ed25519 -p 2223 root@127.0.0.1`. An older USB guest is on port 2225. Leave both running.
- Kanso may not have the engine yet. Porting that engine is this task. The desk app and the HalCode fork are other tasks.
- Do not add speech, MemryX, or a GPU build.
