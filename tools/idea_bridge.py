#!/usr/bin/env python3
"""Receive AI Passport voice notes and place them in a local Codex-readable inbox.

This bridge intentionally does not write to Codex chat history. It creates a
reviewable local folder containing the original WAV and a Markdown note. A
local whisper.cpp executable can be configured for transcription.
"""

import argparse
import hashlib
import hmac
import http.server
import json
import os
import re
import ssl
import shutil
import subprocess
import tempfile
import threading
import time
from pathlib import Path
from urllib.parse import unquote

MAX_AUDIO_BYTES = 1024 * 1024
DEVICE_RE = re.compile(r"^[A-Za-z0-9_-]{1,32}$")
NOTE_ID_RE = re.compile(r"^[0-9]{1,6}$")


class BridgeError(Exception):
    def __init__(self, status, message):
        super().__init__(message)
        self.status = status


class WhisperCppTranscriber:
    def __init__(self, executable, model, timeout):
        self.executable = executable
        self.model = model
        self.timeout = timeout

    def transcribe(self, audio_path, work_dir):
        prefix = work_dir / "recognized"
        try:
            result = subprocess.run(
                [self.executable, "-m", self.model, "-f", str(audio_path),
                 "-l", "auto", "-otxt", "-of", str(prefix)],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.PIPE,
                timeout=self.timeout,
                check=False,
            )
        except subprocess.TimeoutExpired as exc:
            raise BridgeError(504, "local transcription timed out") from exc
        except OSError as exc:
            raise BridgeError(502, "local transcription executable failed") from exc
        transcript_path = prefix.with_suffix(".txt")
        if result.returncode != 0 or not transcript_path.is_file():
            detail = result.stderr.decode("utf-8", "replace")[-500:]
            raise BridgeError(502, "local transcription failed: " + detail)
        return transcript_path.read_text(encoding="utf-8").strip()


class IdeaBridgeHandler(http.server.BaseHTTPRequestHandler):
    server_version = "IdeaBridge/0.1"

    def log_message(self, fmt, *args):
        # Request paths and payloads may contain private metadata; don't log them.
        print("idea-bridge: request processed")

    def send_json(self, status, payload):
        body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path != "/health":
            self.send_json(404, {"error": "not found"})
            return
        self.send_json(200, {"status": "ready", "protocol": 1})

    def do_POST(self):
        try:
            result = self.handle_idea()
            self.send_json(200, result)
        except BridgeError as exc:
            self.send_json(exc.status, {"error": str(exc)})
        except (OSError, ValueError, json.JSONDecodeError) as exc:
            self.send_json(400, {"error": str(exc)})

    def handle_idea(self):
        expected = "Bearer " + self.server.bearer_token
        received = self.headers.get("Authorization", "")
        if not hmac.compare_digest(received, expected):
            raise BridgeError(401, "unauthorized")
        if self.headers.get_content_type() != "audio/wav":
            raise BridgeError(415, "Content-Type must be audio/wav")

        content_length = self.headers.get("Content-Length")
        if not content_length or not content_length.isdigit():
            raise BridgeError(411, "Content-Length is required")
        size = int(content_length)
        if size < 44 or size > MAX_AUDIO_BYTES:
            raise BridgeError(413, "audio size is outside the accepted range")

        parts = [unquote(part) for part in self.path.split("?")[0].split("/")]
        if len(parts) != 5 or parts[1] != "v1" or parts[2] != "ideas":
            raise BridgeError(404, "route not found")
        device_id, idea_id = parts[3], parts[4]
        if not DEVICE_RE.fullmatch(device_id) or not NOTE_ID_RE.fullmatch(idea_id):
            raise BridgeError(400, "invalid device or idea id")

        captured_at = self.headers.get("X-Captured-At", "")[:80]
        audio_sha256 = hashlib.sha256()
        body = bytearray()
        remaining = size
        while remaining:
            chunk = self.rfile.read(min(64 * 1024, remaining))
            if not chunk:
                raise BridgeError(400, "request body ended early")
            body.extend(chunk)
            audio_sha256.update(chunk)
            remaining -= len(chunk)
        if (body[:4] != b"RIFF" or body[8:12] != b"WAVE" or
                int.from_bytes(body[4:8], "little") + 8 != size or
                int.from_bytes(body[40:44], "little") + 44 != size):
            raise BridgeError(415, "invalid WAV header")

        final_dir = self.server.output_dir / ("idea-{}-{}".format(device_id, idea_id))
        digest = audio_sha256.hexdigest()
        if final_dir.exists():
            meta_path = final_dir / "metadata.json"
            if meta_path.is_file():
                try:
                    previous = json.loads(meta_path.read_text(encoding="utf-8"))
                except (OSError, json.JSONDecodeError):
                    previous = {}
                if previous.get("audio_sha256") == digest:
                    return {"status": "duplicate", "idea_id": idea_id}
            raise BridgeError(409, "idea id already exists with different audio")

        staging = Path(tempfile.mkdtemp(prefix=".idea-bridge-", dir=str(self.server.output_dir)))
        try:
            audio_path = staging / "voice.wav"
            audio_path.write_bytes(body)
            transcript = None
            transcript_status = "pending"
            transcriber = self.server.transcriber
            if transcriber is not None:
                transcript = transcriber.transcribe(audio_path, staging)
                transcript_status = "complete"
                (staging / "transcript.txt").write_text(transcript + "\n", encoding="utf-8")

            metadata = {
                "protocol_version": 1,
                "device_id": device_id,
                "idea_id": int(idea_id),
                "captured_at": captured_at or None,
                "received_at_unix": int(time.time()),
                "audio_sha256": digest,
                "audio_bytes": size,
                "transcript_status": transcript_status,
                "route_status": "pending_codex_review",
                "category": None,
            }
            (staging / "metadata.json").write_text(
                json.dumps(metadata, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
            )
            transcript_section = (transcript.strip() if transcript else "_Pending local transcription._")
            note = (
                "# Voice idea {}\n\n".format(idea_id)
                + "- Device: `{}`\n".format(device_id)
                + "- Captured: `{}`\n".format(captured_at or "unknown")
                + "- Route: pending Codex review\n\n"
                + "## Transcript\n\n{}\n\n".format(transcript_section)
                + "## Original audio\n\n`voice.wav`\n"
            )
            (staging / "idea.md").write_text(note, encoding="utf-8")
            os.replace(str(staging), str(final_dir))
        except Exception:
            shutil.rmtree(str(staging), ignore_errors=True)
            raise

        return {
            "status": "received",
            "idea_id": int(idea_id),
            "transcript_status": transcript_status,
            "route_status": "pending_codex_review",
        }


class ThreadingIdeaServer(http.server.ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1", help="listen address (default: localhost only)")
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--output-dir", type=Path,
                        default=Path(__file__).resolve().parents[1] / "data" / "ideas" / "inbox")
    parser.add_argument("--whisper-cli", help="optional local whisper.cpp CLI executable")
    parser.add_argument("--whisper-model", type=Path, help="local whisper.cpp model file")
    parser.add_argument("--transcription-timeout", type=int, default=120)
    parser.add_argument("--tls-cert", type=Path, help="TLS certificate PEM for LAN listening")
    parser.add_argument("--tls-key", type=Path, help="TLS private key PEM for LAN listening")
    return parser.parse_args()


def main():
    args = parse_args()
    os.umask(0o077)
    token = os.environ.get("IDEA_BRIDGE_TOKEN", "")
    if len(token) < 24:
        raise SystemExit("Set IDEA_BRIDGE_TOKEN to a random value of at least 24 characters.")
    if bool(args.whisper_cli) != bool(args.whisper_model):
        raise SystemExit("--whisper-cli and --whisper-model must be supplied together.")
    if bool(args.tls_cert) != bool(args.tls_key):
        raise SystemExit("--tls-cert and --tls-key must be supplied together.")
    is_loopback = args.host in ("127.0.0.1", "::1", "localhost")
    if not is_loopback and not args.tls_cert:
        raise SystemExit("Non-loopback listening requires --tls-cert and --tls-key.")

    args.output_dir.mkdir(parents=True, exist_ok=True)
    os.chmod(args.output_dir, 0o700)
    server = ThreadingIdeaServer((args.host, args.port), IdeaBridgeHandler)
    server.bearer_token = token
    server.output_dir = args.output_dir.resolve()
    server.transcriber = (WhisperCppTranscriber(args.whisper_cli, str(args.whisper_model),
                                                args.transcription_timeout)
                          if args.whisper_cli else None)
    server.tls_enabled = bool(args.tls_cert)
    if server.tls_enabled:
        tls_context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls_context.load_cert_chain(str(args.tls_cert), str(args.tls_key))
        server.socket = tls_context.wrap_socket(server.socket, server_side=True)
    scheme = "https" if server.tls_enabled else "http"
    print("Idea bridge listening on {}://{}:{}; inbox: {}".format(
        scheme, args.host, args.port, server.output_dir
    ))
    try:
        server.serve_forever(poll_interval=0.5)
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
