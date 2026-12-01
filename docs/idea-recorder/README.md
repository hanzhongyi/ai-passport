<p align="right"><a href="README.zh_CN.md">简体中文</a> · <strong>English</strong></p>

# Idea Recorder

This branch replaces the hardware-test menu with an application for capturing
short voice ideas on FoloToy AI Passport.

## Current implementation

- The device records 16 kHz, 16-bit, mono WAV audio in 512-sample chunks.
- A recording is capped at 20 seconds and stored in the `idea_store` SPIFFS partition.
- OK click starts or stops recording; holding OK plays the selected clip; UP/DOWN
  browse saved clips.
- A local HTTP bridge accepts WAV notes and writes a Markdown note plus the
  original audio to a configurable inbox folder.
- The bridge can call a locally installed `whisper.cpp` executable when given a
  model path. It does not send audio to a cloud transcription service.

## Not connected yet

- The firmware does not yet provision Wi-Fi, upload clips, or expose a sync URL.
- NFC is a passive NTAG213 tag without an MCU-facing API. The intended flow is a
  tag that opens a phone setup page, followed by explicit phone confirmation and
  BLE provisioning. The device-side BLUFI integration is not in this increment.
- The bridge currently stores `pending_codex_review` metadata. It does not add
  messages to Codex or ChatGPT project conversations. The Codex app exposes no
  device-facing conversation write API; its project “Ideas” is a ChatGPT project,
  not a local folder. The inbox is therefore a handoff point until an approved
  Codex integration is available.
- Non-loopback bridge listeners require TLS certificate/key files. The device
  client still needs certificate trust and bridge-address provisioning before
  it can connect safely.

## Storage format

Each device recording is `idea-XXXXXX.wav` under SPIFFS. In-progress audio uses
the `.tmp` suffix and is renamed only after the WAV header is finalized, so an
interrupted recording is not counted as a saved idea. The partition is 3 MiB.
No automatic deletion is performed.

The bridge writes one directory per received clip, containing `voice.wav`,
`metadata.json`, `idea.md`, and (when local transcription is configured)
`transcript.txt`. The default inbox is `data/ideas/inbox/` in this checkout.

## Running the local bridge

Set `IDEA_BRIDGE_TOKEN` to a random value at least 24 characters long, then run:

```text
python3 tools/idea_bridge.py
```

The server listens on `127.0.0.1:8765` by default. To listen on a LAN address,
also pass `--tls-cert` and `--tls-key`; never expose an unauthenticated plain HTTP
listener. The device must trust the certificate before upload. To transcribe locally, provide
both `--whisper-cli` and `--whisper-model` with an installed whisper.cpp binary
and a local model file. The HTTP endpoint accepts `audio/wav` at
`POST /v1/ideas/<device-id>/<idea-id>` with a bearer token and the optional
`X-Captured-At` header. `GET /health` reports readiness.

Use a destination folder deliberately: incoming voice recordings are private.
The bridge creates files with owner-only permissions and does not log note IDs
or request paths.

## Remaining product work

1. Add the phone-confirmed BLE provisioning flow and bind the device to its
   selected Wi-Fi network.
2. Add secure bridge discovery/configuration and queued upload with retries and
   acknowledgements.
3. Decide how Codex should receive a transcript: local inbox files, a supported
   project API, or a user-triggered Codex action. Do not automate private app
   internals.
4. Add a way to delete or archive clips after a confirmed sync, and tune the
   storage cap on real hardware.
5. Validate microphone capture, flash write continuity, playback, fonts/layout,
   Wi-Fi/BLE coexistence, and NDEF launch behavior on a real device.
