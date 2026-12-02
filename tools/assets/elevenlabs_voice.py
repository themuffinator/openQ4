#!/usr/bin/env python3
"""Generate openQ4 voice lines with the ElevenLabs API and process them for the game.

The lines, their voices and the voice profiles live in
docs/dev/voice-generation-lines.json; docs/dev/voice-generation-breakdown.md
explains them. Everything this tool writes goes under .tmp/voice/<voice>/ and
nothing is installed: a chosen take is integrated by hand.

  python tools/assets/elevenlabs_voice.py list   --voice valkaryne
  python tools/assets/elevenlabs_voice.py voice  --voice strauss [--voice-id ID]
  python tools/assets/elevenlabs_voice.py design --voice valkaryne [--seed N] [--previews-only]
  python tools/assets/elevenlabs_voice.py create --voice valkaryne --preview <generated_voice_id> [--name NAME]
  python tools/assets/elevenlabs_voice.py speak  --voice valkaryne [--takes 3] [--only ID ...] [--dry-run]
  python tools/assets/elevenlabs_voice.py align  --voice darnell [--only ID ...] [--all-takes]
  python tools/assets/elevenlabs_voice.py process --voice valkaryne [--input DIR] [--only ID ...] [--all-takes]
  python tools/assets/elevenlabs_voice.py install --voice valkaryne [--awakening DIR]

install encodes the processed takes as Ogg Vorbis (needs the soundfile package;
run without python -I if it is installed for the user only) and lays them out as
retail Quake 4 does its voice: the declarations (sound/openq4_<voice>.sndshd, in
pak3) name sound/vo/..., and the takes go to the English language pack,
zpak_english_awakening.pk4, under sound/vo_english/..., which the engine finds
from the player's language, then English. The lip sync (lipsync/openq4_<voice>.
lipsync: English captions and mouth shapes) goes to the language pack too. A
profile with "visemes" speaks face to face: speak asks for word timings with each
take, and install writes a lip-sync declaration per line whose mouth shapes are
the original line's, retimed to the new take's words.

voice records a voice id the user supplies and refuses one the account lists as
cloned: openQ4 voices are designed.

design, create and speak call the API and spend the account's credits; they
read the key from ELEVENLABS_API_KEY, or else from the file
~/.elevenlabs/api_key (ELEVENLABS_API_KEY_FILE names another), and never
print it. --dry-run and
process make no requests. Voice ids are account-specific and are kept in
.tmp/voice/<voice>/voice.json, never in the repository.

Never clone or remix a recording of a real performer: voices come from Voice
Design (docs/dev/voice-generation-breakdown.md, "Decisions before generating").
"""

from __future__ import annotations

import argparse
import base64
import io
import json
import math
import os
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

import numpy as np
from scipy import signal
from scipy.io import wavfile

ROOT = Path(__file__).resolve().parents[2]
LINES = ROOT / "docs" / "dev" / "voice-generation-lines.json"
API = "https://api.elevenlabs.io"
GAME_RATE = 44100           # Awakening voice: 44.1 kHz, 16-bit mono WAV


# ---- the line list -------------------------------------------------------------

def load(voice: str) -> tuple[dict, list[dict]]:
    data = json.loads(LINES.read_text(encoding="utf-8"))
    profile = data.get("voices", {}).get(voice)
    if profile is None:
        sys.exit(f"{LINES.name}: no voice profile '{voice}'")
    lines = [l for l in data["lines"] if l["voice"].split(" ")[0] == voice]
    return profile, lines


def out_dir(voice: str) -> Path:
    path = ROOT / ".tmp" / "voice" / voice
    path.mkdir(parents=True, exist_ok=True)
    return path


def select(lines: list[dict], only: list[str] | None) -> list[dict]:
    if not only:
        return lines
    unknown = set(only) - {l["id"] for l in lines}
    if unknown:
        sys.exit(f"unknown ids: {', '.join(sorted(unknown))}")
    return [l for l in lines if l["id"] in only]


# ---- the API ------------------------------------------------------------------

KEY_FILE = Path.home() / ".elevenlabs" / "api_key"


def api_key() -> str:
    """ELEVENLABS_API_KEY, or a key file outside the repository; never printed."""
    key = os.environ.get("ELEVENLABS_API_KEY")
    if key:
        return key.strip()
    path = Path(os.environ.get("ELEVENLABS_API_KEY_FILE") or KEY_FILE)
    if path.is_file():
        return path.read_text(encoding="utf-8").strip()
    sys.exit(f"no API key: set ELEVENLABS_API_KEY, or put the key alone in {path} "
             "(set it yourself; this tool never asks for it)")


def request(method: str, path: str, body: dict | None = None, query: dict | None = None,
            expect_json: bool = True, attempts: int = 5):
    key = api_key()
    url = API + path
    if query:
        url += "?" + "&".join(f"{k}={v}" for k, v in query.items())
    data = json.dumps(body).encode("utf-8") if body is not None else None
    for attempt in range(attempts):
        req = urllib.request.Request(url, data=data, method=method,
                                     headers={"xi-api-key": key, "Content-Type": "application/json",
                                              "Accept": "application/json" if expect_json else "*/*"})
        try:
            with urllib.request.urlopen(req, timeout=180) as response:
                payload = response.read()
                return json.loads(payload) if expect_json else payload
        except urllib.error.HTTPError as error:
            detail = error.read().decode("utf-8", "replace")[:400]
            if error.code in (409, 429, 500, 502, 503) and attempt + 1 < attempts:
                time.sleep(2 ** attempt * 2)
                continue
            sys.exit(f"{method} {path}: HTTP {error.code}: {detail}")
        except urllib.error.URLError as error:
            if attempt + 1 < attempts:
                time.sleep(2 ** attempt * 2)
                continue
            sys.exit(f"{method} {path}: {error.reason}")
    raise AssertionError("unreachable")


def forced_align(wav: Path, text: str, attempts: int = 5) -> dict:
    """ElevenLabs Forced Alignment: word and character times in a recording of the text."""
    import re
    import uuid
    text = re.sub(r"\[[^\]]*\]\s*", "", text).strip()     # performance tags are not spoken
    boundary = uuid.uuid4().hex
    parts = [f"--{boundary}\r\nContent-Disposition: form-data; name=\"text\"\r\n\r\n{text}\r\n".encode("utf-8"),
             (f"--{boundary}\r\nContent-Disposition: form-data; name=\"file\"; filename=\"{wav.name}\"\r\n"
              "Content-Type: audio/wav\r\n\r\n").encode("utf-8") + wav.read_bytes() + b"\r\n",
             f"--{boundary}--\r\n".encode("utf-8")]
    body = b"".join(parts)
    for attempt in range(attempts):
        req = urllib.request.Request(API + "/v1/forced-alignment", data=body, method="POST",
                                     headers={"xi-api-key": api_key(), "Accept": "application/json",
                                              "Content-Type": f"multipart/form-data; boundary={boundary}"})
        try:
            with urllib.request.urlopen(req, timeout=180) as response:
                return json.loads(response.read())
        except urllib.error.HTTPError as error:
            detail = error.read().decode("utf-8", "replace")[:400]
            if error.code in (409, 429, 500, 502, 503) and attempt + 1 < attempts:
                time.sleep(2 ** attempt * 2)
                continue
            if error.code in (401, 403) and "permission" in detail:
                raise PermissionError(detail)
            sys.exit(f"POST /v1/forced-alignment: HTTP {error.code}: {detail}")
        except urllib.error.URLError as error:
            if attempt + 1 < attempts:
                time.sleep(2 ** attempt * 2)
                continue
            sys.exit(f"POST /v1/forced-alignment: {error.reason}")
    raise AssertionError("unreachable")


def pcm_to_game(pcm: bytes, rate: int) -> np.ndarray:
    """Speech: headerless mono 16-bit PCM."""
    audio = np.frombuffer(pcm, dtype="<i2").astype(np.float64) / 32768.0
    if rate != GAME_RATE:
        g = math.gcd(GAME_RATE, rate)
        audio = signal.resample_poly(audio, GAME_RATE // g, rate // g)
    return audio


def wav_to_game(data: bytes) -> np.ndarray:
    """Sound effects: a WAV, whose header gives the channels. Their raw PCM is
    stereo (measured 28 November 2026), so a headerless read doubles its length."""
    rate, audio = wavfile.read(io.BytesIO(data))
    audio = audio.astype(np.float64) / (32768.0 if audio.dtype == np.int16 else 1.0)
    if audio.ndim > 1:
        audio = audio.mean(axis=1)
    if rate != GAME_RATE:
        g = math.gcd(GAME_RATE, rate)
        audio = signal.resample_poly(audio, GAME_RATE // g, rate // g)
    return audio


def write_wav(path: Path, audio: np.ndarray) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    wavfile.write(str(path), GAME_RATE, (np.clip(audio, -1.0, 1.0) * 32767.0).astype(np.int16))


def read_wav(path: Path) -> np.ndarray:
    rate, data = wavfile.read(str(path))
    audio = data.astype(np.float64)
    if data.dtype == np.int16:
        audio /= 32768.0
    if audio.ndim > 1:
        audio = audio.mean(axis=1)
    if rate != GAME_RATE:
        g = math.gcd(GAME_RATE, rate)
        audio = signal.resample_poly(audio, GAME_RATE // g, rate // g)
    return audio


# ---- commands -----------------------------------------------------------------

def cmd_list(args) -> None:
    profile, lines = load(args.voice)
    speech = [l for l in lines if l.get("kind") != "sfx"]
    print(f"{args.voice}: {len(speech)} lines ({sum(len(l['text']) for l in speech)} characters), "
          f"{len(lines) - len(speech)} sound effects")
    for l in lines:
        extra = f" [{l.get('preset')}{', hive' if l.get('hive') else ''}]"
        print(f"  {l['id']:24s} {l['tier']:9s}{extra:16s} {l['text']}")


def cmd_design(args) -> None:
    profile, _ = load(args.voice)
    body = {"voice_description": profile["description"], "text": profile["preview_text"],
            "model_id": profile.get("design_model", "eleven_ttv_v3"),
            "guidance_scale": profile.get("guidance_scale", 5)}
    if args.seed is not None:
        body["seed"] = args.seed
    result = request("POST", "/v1/text-to-voice/design", body)
    folder = out_dir(args.voice) / "design"
    folder.mkdir(exist_ok=True)
    stamp = time.strftime("%Y%m%d-%H%M%S")
    record = []
    for i, preview in enumerate(result.get("previews", [])):
        path = folder / f"{stamp}_{i}.mp3"
        path.write_bytes(base64.b64decode(preview["audio_base_64"]))
        record.append({"file": path.name, "generated_voice_id": preview["generated_voice_id"],
                       "duration_secs": preview.get("duration_secs")})
        print(f"preview {i}: {path}  generated_voice_id={preview['generated_voice_id']}")
    log = folder / "previews.json"
    history = json.loads(log.read_text()) if log.exists() else []
    history.append({"time": stamp, "seed": args.seed, "body": {k: v for k, v in body.items() if k != "text"},
                    "previews": record})
    log.write_text(json.dumps(history, indent=1))
    print("Listen, then save one: create --preview <generated_voice_id>")


def cmd_create(args) -> None:
    profile, _ = load(args.voice)
    result = request("POST", "/v1/text-to-voice", {
        "voice_name": args.name or f"openQ4 {args.voice}",
        "voice_description": profile["description"],
        "generated_voice_id": args.preview,
        "labels": {"project": "openQ4", "character": args.voice},
    })
    state = out_dir(args.voice) / "voice.json"
    state.write_text(json.dumps({"voice_id": result["voice_id"], "generated_voice_id": args.preview,
                                 "name": result.get("name")}, indent=1))
    print(f"voice saved: {result['voice_id']} (recorded in {state})")


def cmd_voice(args) -> None:
    """Check a voice id from the account and record it. Cloned voices are refused:
    a clone copies a real person's voice (docs/dev/voice-generation-breakdown.md)."""
    state = out_dir(args.voice) / "voice.json"
    voice_id = args.voice_id or (json.loads(state.read_text())["voice_id"] if state.exists() else None)
    if not voice_id:
        sys.exit("give --voice-id")
    info = request("GET", f"/v1/voices/{voice_id}")
    category = info.get("category", "?")
    print(f"{voice_id}: '{info.get('name')}', category {category}")
    for field in ("description", "labels"):
        if info.get(field):
            print(f"  {field}: {info[field]}")
    if category in ("cloned", "professional"):
        sys.exit("refused: a cloned voice copies a real person's; openQ4 designs its voices")
    state.write_text(json.dumps({"voice_id": voice_id, "name": info.get("name"), "category": category}, indent=1))
    print(f"recorded in {state.relative_to(ROOT)}")


def cmd_speak(args) -> None:
    profile, lines = load(args.voice)
    lines = select(lines, args.only)
    speech = [l for l in lines if l.get("kind") != "sfx"]
    effects = [l for l in lines if l.get("kind") == "sfx"] if args.sfx else []
    characters = sum(len(l["text"]) for l in speech) * args.takes
    print(f"{len(speech)} lines x {args.takes} takes = {characters} characters"
          + (f", {len(effects)} sound effects x {args.takes}" if effects else "")
          + f"; output {args.format}")
    if args.dry_run:
        for l in speech + effects:
            print(f"  {l['id']}: {l['text']}")
        return
    state = out_dir(args.voice) / "voice.json"
    voice_id = args.voice_id or (json.loads(state.read_text())["voice_id"] if state.exists() else None)
    if speech and not voice_id:
        sys.exit("no voice id: run create, or pass --voice-id")
    rate = int(args.format.split("_")[1])
    dry = out_dir(args.voice) / "dry"
    for l in speech:
        for take in range(args.takes):
            path = dry / f"{l['id']}.take{take}.wav"
            if path.exists() and not args.force:
                continue
            body = {"text": l["text"], "model_id": args.model or profile.get("tts_model", "eleven_v3"),
                    # a line may loosen or tighten the profile's settings (Navajas's rage: lower stability)
                    "voice_settings": {**profile.get("voice_settings", {}), **l.get("voice_settings", {})},
                    "seed": args.seed + take}
            if profile.get("visemes"):
                # word timings for the lip sync: character times in the returned audio
                result = request("POST", f"/v1/text-to-speech/{voice_id}/with-timestamps", body,
                                 {"output_format": args.format})
                pcm = base64.b64decode(result["audio_base64"])
                alignment = result.get("alignment") or result.get("normalized_alignment")
                path.parent.mkdir(parents=True, exist_ok=True)
                path.with_suffix(".json").write_text(json.dumps({"text": l["text"], "alignment": alignment}))
            else:
                pcm = request("POST", f"/v1/text-to-speech/{voice_id}", body, {"output_format": args.format},
                              expect_json=False)
            write_wav(path, pcm_to_game(pcm, rate))
            print(f"  {path.relative_to(ROOT)}")
    for l in effects:
        for take in range(args.takes):
            path = dry / f"{l['id']}.take{take}.wav"
            if path.exists() and not args.force:
                continue
            body = {"text": l["text"], "duration_seconds": l.get("duration_seconds"),
                    "loop": bool(l.get("loop")), "prompt_influence": 0.5,
                    "model_id": profile.get("sfx_model", "eleven_text_to_sound_v2")}
            data = request("POST", "/v1/sound-generation", body,
                           {"output_format": "wav_" + args.format.split("_")[1]}, expect_json=False)
            write_wav(path, wav_to_game(data))
            print(f"  {path.relative_to(ROOT)}")


# ---- processing ----------------------------------------------------------------
#
# Presets (docs/dev/voice-generation-breakdown.md, "The Valkaryne re-voiced"):
#   nexus    her global taunts: vocoder-led machine voice, dark 1.3 s space
#   monitor  Cryofac's screens: the same voice through a 300 Hz-3.5 kHz speaker
#   creature non-speech vocalisations: metal and grit without a vocoder
# "hive" lines add detuned, delayed copies: the Strogg speaking through her.

def butter(kind: str, freq, order: int = 4):
    return signal.butter(order, freq, btype=kind, fs=GAME_RATE, output="sos")


def stretch(x: np.ndarray, rate: float, n_fft: int = 2048, hop: int = 512) -> np.ndarray:
    """Phase-vocoder time stretch (rate > 1 shortens)."""
    window = np.hanning(n_fft)
    frames = [np.fft.rfft(window * x[i:i + n_fft]) for i in range(0, max(1, len(x) - n_fft), hop)]
    if len(frames) < 2:
        return x.copy()
    spec = np.array(frames)
    steps = np.arange(0, len(spec) - 1, rate)
    expected = 2 * np.pi * hop * np.arange(spec.shape[1]) / n_fft
    phase = np.angle(spec[0])
    out = np.zeros(int(len(steps) * hop + n_fft))
    for k, t in enumerate(steps):
        i = int(t)
        frac = t - i
        mag = (1 - frac) * np.abs(spec[i]) + frac * np.abs(spec[i + 1])
        frame = np.fft.irfft(mag * np.exp(1j * phase), n_fft)
        out[k * hop:k * hop + n_fft] += window * frame
        delta = np.angle(spec[i + 1]) - np.angle(spec[i]) - expected
        delta -= 2 * np.pi * np.round(delta / (2 * np.pi))
        phase += expected + delta
    return out / (np.sum(window ** 2) / hop)


def pitch_shift(x: np.ndarray, semitones: float) -> np.ndarray:
    factor = 2.0 ** (semitones / 12.0)
    longer = stretch(x, 1.0 / factor)
    shifted = signal.resample(longer, max(1, int(round(len(longer) / factor))))
    return np.pad(shifted, (0, max(0, len(x) - len(shifted))))[:len(x)]


def f0_contour(x: np.ndarray, hop: int = 441, frame: int = 2048) -> np.ndarray:
    """Per-hop fundamental (Hz, 0 when unvoiced), by normalised autocorrelation."""
    lo, hi = int(GAME_RATE / 500), int(GAME_RATE / 70)
    out = []
    for i in range(0, len(x), hop):
        f = x[i:i + frame]
        if len(f) < frame or np.sqrt(np.mean(f ** 2)) < 0.01:
            out.append(0.0)
            continue
        f = f - f.mean()
        ac = np.fft.irfft(np.abs(np.fft.rfft(f, 2 * frame)) ** 2)[:frame]
        ac /= ac[0] + 1e-12
        lag = lo + int(np.argmax(ac[lo:hi]))
        out.append(GAME_RATE / lag if ac[lag] > 0.45 else 0.0)
    return np.array(out)


def carrier(x: np.ndarray, shift: float = -5.0, contour: float = 0.35) -> np.ndarray:
    """A sawtooth chord (root, fifth, octave) that follows a flattened, lowered pitch."""
    hop = 441
    f0 = f0_contour(x, hop)
    voiced = f0[f0 > 0]
    centre = float(np.median(voiced)) if len(voiced) else 180.0
    held, last = np.empty_like(f0), centre
    for i, f in enumerate(f0):
        last = f if f > 0 else last
        held[i] = last
    target = centre * 2 ** (shift / 12) * (held / centre) ** contour
    target = signal.medfilt(target, 5)
    per_sample = np.interp(np.arange(len(x)), np.arange(len(target)) * hop, target)
    out = np.zeros(len(x))
    for ratio, gain in ((1.0, 1.0), (1.5, 0.6), (2.0, 0.45), (1.004, 0.5)):
        phase = np.cumsum(per_sample * ratio / GAME_RATE) % 1.0
        out += gain * (2 * phase - 1)
    noise = np.random.default_rng(7).standard_normal(len(x))
    return out / 2.5 + 0.35 * signal.sosfilt(butter("highpass", 3000), noise)


def vocoder(modulator: np.ndarray, carrier_signal: np.ndarray, bands: int = 28) -> np.ndarray:
    edges = np.geomspace(80, 9000, bands + 1)
    smooth = butter("lowpass", 60, order=2)
    out = np.zeros(len(modulator))
    for low, high in zip(edges[:-1], edges[1:]):
        band = butter("bandpass", [low, high])
        envelope = signal.sosfilt(smooth, np.abs(signal.sosfilt(band, modulator)))
        out += signal.sosfilt(band, carrier_signal) * np.maximum(envelope, 0)
    return out


def comb(x: np.ndarray, delay_ms: float = 0.84, feedback: float = 0.65) -> np.ndarray:
    d = max(1, int(round(delay_ms * GAME_RATE / 1000)))
    a = np.zeros(d + 1)
    a[0], a[d] = 1.0, -feedback
    return signal.lfilter([1.0 - feedback], a, x)


def crush(x: np.ndarray, bits: int = 6, hold: int = 4) -> np.ndarray:
    held = np.repeat(x[::hold], hold)[:len(x)]
    levels = 2 ** (bits - 1)
    return np.round(held * levels) / levels


def space(x: np.ndarray, seconds: float, wet: float, cutoff: float) -> np.ndarray:
    n = int(seconds * GAME_RATE)
    t = np.arange(n) / GAME_RATE
    ir = np.random.default_rng(11).standard_normal(n) * np.exp(-6.9 * t / seconds)
    ir = signal.sosfilt(butter("lowpass", cutoff), ir)
    ir /= np.sqrt(np.sum(ir ** 2)) + 1e-12
    tail = np.zeros(len(x) + n)
    wet_signal = signal.fftconvolve(x, ir)[:len(tail)]
    tail[:len(wet_signal)] = wet_signal
    dry = np.pad(x, (0, n))
    return (1 - wet) * dry + wet * tail


def level(x: np.ndarray, active_db: float = -11.6, ceiling_db: float = -0.5) -> np.ndarray:
    """The game's levels: about -13 dBFS while speaking (the limiter costs ~1.4 dB), peaks under -0.5 dBFS."""
    frames = x[:len(x) // 1024 * 1024].reshape(-1, 1024)
    rms = np.sqrt(np.mean(frames ** 2, axis=1))
    active = rms[rms > rms.max() * 0.1] if len(rms) else np.array([1e-3])
    y = x * 10 ** (active_db / 20) / (np.sqrt(np.mean(active ** 2)) + 1e-12)
    ceiling = 10 ** (ceiling_db / 20)
    return ceiling * np.tanh(y / ceiling)


def trim_start(x: np.ndarray, threshold: float = 0.003, pad: float = 0.05) -> int:
    """The first sample trim keeps: word timings shift by this much."""
    loud = np.where(np.abs(x) > threshold)[0]
    return max(0, int(loud[0]) - int(pad * GAME_RATE)) if len(loud) else 0


def trim(x: np.ndarray, threshold: float = 0.003, pad: float = 0.05) -> np.ndarray:
    loud = np.where(np.abs(x) > threshold)[0]
    if not len(loud):
        return x
    p = int(pad * GAME_RATE)
    return x[trim_start(x, threshold, pad):loud[-1] + p]


# ---- retail Quake 4's radio ------------------------------------------------------
#
# Measured on 29 November 2026 from 60 of retail's 643 squad lines that ship
# twice, dry and as a helmet/ radio copy (zpak_english.pk4): the copy's transfer
# magnitude against its dry line (median over the pairs, 1/6 octave, relative
# to its peak), a soft drive that brings the speech's crest factor from about
# 14 to 12 dB, a key-up and a key-down at either end (two clicks ringing in the
# radio's band over a faint hiss, the same on almost every line), and speech
# about 2 dB hotter than the dry line's. Nothing of retail's audio is copied:
# the clicks and hiss are synthesised and shaped by the measured curve.
RADIO_CURVE = (
    (62, -37.0), (70, -37.3), (79, -38.7), (88, -39.7), (99, -40.9), (111, -41.8), (125, -42.6), (140, -42.4),
    (158, -42.1), (177, -41.5), (198, -40.6), (223, -39.3), (250, -37.7), (281, -35.3), (315, -32.9),
    (354, -30.8), (397, -29.1), (445, -28.5), (500, -29.1), (561, -30.7), (630, -30.3), (707, -24.2),
    (794, -15.4), (891, -9.2), (1000, -4.4), (1122, -2.5), (1260, -3.3), (1414, -7.1), (1587, -9.1),
    (1782, -9.2), (2000, -8.4), (2245, -10.8), (2520, -17.8), (2828, -23.9), (3175, -27.4), (3564, -28.2),
    (4000, -26.1), (4490, -24.2), (5040, -22.8), (5657, -25.7), (6350, -27.3), (7127, -32.1), (8000, -36.4),
    (8980, -42.9), (10079, -46.1))
# After the drive: a correction fitted by processing retail's own dry lines and
# matching their helmet copies band by band (1/3 octave): the drive's harmonics
# and the curve's noisy low end, which the transfer measurement cannot see.
RADIO_POST = (
    (62, -16.8), (79, -12.7), (99, -17.0), (125, -12.3), (157, -12.3), (198, -3.2), (250, -6.3), (315, -6.5),
    (397, -3.1), (500, -4.2), (630, -9.1), (794, -1.4), (1000, -2.0), (1260, -1.9), (1587, -3.2), (2000, 0.0),
    (2520, -0.5), (3175, -8.1), (4000, -12.3), (5040, -7.0), (6350, -2.2), (8000, 0.0), (10079, -2.1))
RADIO_DRIVE = 1.8
RADIO_FILTERS: dict = {}


def radio_filter(curve=None, edge: float = -12.0) -> np.ndarray:
    """A (Hz, dB) curve as a minimum-phase FIR: the radio rings after a click, never
    before. Homomorphic minimum phase halves the magnitude in dB, so the design
    squares it. The measured curve by default."""
    curve = RADIO_CURVE if curve is None else curve
    key = tuple(curve)
    if key not in RADIO_FILTERS:
        freq = [0.0] + [f for f, _ in curve] + [12000.0, GAME_RATE / 2]
        gain = [curve[0][1] + edge] + [d for _, d in curve] + [curve[-1][1] + 2 * edge, curve[-1][1] + 4 * edge]
        linear = signal.firwin2(2047, freq, 10 ** (2 * np.array(gain) / 20), fs=GAME_RATE)
        RADIO_FILTERS[key] = signal.minimum_phase(linear, method="homomorphic")
    return RADIO_FILTERS[key]


def radio_chain(x: np.ndarray) -> np.ndarray:
    """Curve, normalise, drive, correction: speech or keys as the set colours them."""
    y = signal.fftconvolve(x, radio_filter())[:len(x)]
    y /= np.max(np.abs(y)) + 1e-12
    y = np.tanh(RADIO_DRIVE * y) / np.tanh(RADIO_DRIVE)
    return signal.fftconvolve(y, radio_filter(RADIO_POST, 0.0))[:len(y)]


# The keys' hiss, as retail's measure in 10 ms frames: (from s, to s, dB at the
# start, dB at the end) against clicks that peak at full scale.
KEY_UP = {"seconds": 0.085, "clicks": (0.010, 0.041), "hiss": ((0.004, 0.041, -22, -20), (0.041, 0.080, -31, -34))}
KEY_DOWN = {"seconds": 0.115, "clicks": (0.052, 0.102), "hiss": ((0.000, 0.040, -52, -50), (0.040, 0.052, -46, -44),
                                                                 (0.052, 0.102, -19, -38), (0.102, 0.115, -22, -26))}


def radio_key(down: bool) -> np.ndarray:
    """A key-up (or key-down): two clicks ringing in the radio's band over a hiss,
    and the gate closing. Fixed seeds, so every line keys the same way, as retail's do."""
    shape = KEY_DOWN if down else KEY_UP
    rng = np.random.default_rng(29 if down else 11)
    n = int(shape["seconds"] * GAME_RATE)
    taps = radio_filter()
    hiss = signal.fftconvolve(rng.standard_normal(n + len(taps)), taps)[len(taps):len(taps) + n]
    hiss /= np.sqrt(np.mean(hiss ** 2)) + 1e-12
    envelope = np.zeros(n)
    for a, b, da, db in shape["hiss"]:
        i, j = int(a * GAME_RATE), min(n, int(b * GAME_RATE))
        envelope[i:j] = 10 ** (np.linspace(da, db, j - i) / 20) * 1.413
    clicks = np.zeros(n)
    width = int(0.0015 * GAME_RATE)
    for at in shape["clicks"]:
        k = int(at * GAME_RATE)
        clicks[k:k + width] += (rng.standard_normal(width) * np.hanning(width))[:n - k]
    clicks = signal.fftconvolve(clicks, taps)[:n]
    clicks /= np.max(np.abs(clicks)) + 1e-12
    y = np.tanh(RADIO_DRIVE * (2.0 * clicks + hiss * envelope)) / np.tanh(RADIO_DRIVE)
    y = signal.fftconvolve(y, radio_filter(RADIO_POST, 0.0))[:n]
    fade = int(0.001 * GAME_RATE)
    y[-fade:] *= np.linspace(1, 0, fade)       # the gate closes
    if not down:
        y = np.concatenate([y, np.zeros(int(0.005 * GAME_RATE))])
    return y


def radio_static(x: np.ndarray, spans: list[tuple[float, float]]) -> np.ndarray:
    """The signal breaks up: each (start, seconds) span of speech becomes crackle."""
    rng = np.random.default_rng(7)
    y = x.copy()
    peak = np.max(np.abs(x)) + 1e-12
    for start, seconds in spans:
        a, b = int(max(0.0, start) * GAME_RATE), int(min(len(x) / GAME_RATE, start + seconds) * GAME_RATE)
        if b <= a:
            continue
        noise = rng.standard_normal(b - a)
        # crackle: noise gated in random 4-25 ms grains, with a few dropouts
        gate = np.zeros(b - a)
        i = 0
        while i < len(gate):
            grain = int(rng.uniform(0.004, 0.025) * GAME_RATE)
            gate[i:i + grain] = rng.choice([0.0, 0.35, 0.7, 1.0], p=[0.15, 0.25, 0.3, 0.3])
            i += grain
        gate = signal.medfilt(gate, 31)
        burst = noise * gate * 0.5 * peak
        fade = min(int(0.005 * GAME_RATE), (b - a) // 2)
        ramp = np.ones(b - a)
        ramp[:fade], ramp[-fade:] = np.linspace(0, 1, fade), np.linspace(1, 0, fade)
        y[a:b] = y[a:b] * (1 - ramp) + burst * ramp
    return y


def radio(x: np.ndarray, static: list[tuple[float, float]] | None = None) -> np.ndarray:
    """A trimmed, normalised voice as retail Quake 4's radio plays it."""
    y = signal.sosfilt(butter("highpass", 70, order=2), x)
    if static:
        y = radio_static(y, static)
    y = radio_chain(y)
    y = np.concatenate([radio_key(False), y, radio_key(True)])
    return radio_level(y)


def radio_level(x: np.ndarray, active_db: float = -9.3, ceiling_db: float = -0.5) -> np.ndarray:
    """Retail's radio loudness (its helmet copies speak at about -10.4 dBFS, 2 dB
    over their dry lines) under a lookahead peak limiter: the gain rides down
    before each peak and recovers over 50 ms, instead of rounding peaks off, so
    it adds no harmonics of its own (level()'s tanh would, at this crest factor)."""
    from scipy.ndimage import minimum_filter1d
    frames = x[:len(x) // 1024 * 1024].reshape(-1, 1024)
    rms = np.sqrt(np.mean(frames ** 2, axis=1))
    active = rms[rms > rms.max() * 0.1] if len(rms) else np.array([1e-3])
    y = x * 10 ** (active_db / 20) / (np.sqrt(np.mean(active ** 2)) + 1e-12)
    ceiling = 10 ** (ceiling_db / 20)
    need = np.minimum(1.0, ceiling / (np.abs(y) + 1e-12))
    held = minimum_filter1d(need, 2 * int(0.003 * GAME_RATE) + 1)      # 3 ms either side
    release = float(np.exp(-1.0 / (0.050 * GAME_RATE)))
    gain = np.empty_like(held)
    g = 1.0
    for i, h in enumerate(held):
        g = h if h < g else release * g + (1.0 - release) * h
        gain[i] = g
    return np.clip(y * gain, -ceiling, ceiling)


def static_spans(line: dict, take: Path, offset: float) -> list[tuple[float, float]]:
    """A line's static points, (word index, seconds), as times in the trimmed take:
    the word's start (a fraction of the way into it for a fractional index)."""
    if not line.get("static"):
        return []
    tts = take.with_suffix(".json")
    if not tts.exists():
        sys.exit(f"{tts}: {line['id']} breaks into static, which needs the take's word timings")
    words = local_align(take, json.loads(tts.read_text())["alignment"])["words"]
    spans = []
    for index, seconds in line["static"]:
        word = words[min(int(index), len(words) - 1)]
        start = word["start"] + (index - int(index)) * (word["end"] - word["start"])
        spans.append((start - offset, seconds))
    return spans


def process(x: np.ndarray, preset: str, hive: bool, static: list[tuple[float, float]] | None = None) -> np.ndarray:
    x = trim(x)
    x = x / (np.max(np.abs(x)) + 1e-12)
    if preset == "radio":
        return radio(x, static)
    if preset == "announcer":
        # the multiplayer announcer: a dry, close voice played everywhere at once
        # (a global sound), as loud as retail's announcer clips, which are
        # mastered hot: the rumble goes, nothing else is coloured
        y = signal.sosfilt(butter("highpass", 60, order=2), x)
        return level(y, active_db=-11.2)
    if preset in ("human", "tube"):
        # a human voice, dry: only the rumble goes. The game places it in the room.
        y = signal.sosfilt(butter("highpass", 70, order=2), x)
        if preset == "human":
            return level(y, active_db=-11.2)
        # heard through a sealed transport tube: dull, hollow and quieter. The
        # alpha's two tube takes measure 250 Hz-2 kHz, most of it at 600-900 Hz,
        # with nothing of the chest below 250 Hz.
        y = signal.sosfilt(butter("highpass", 250, order=4), y)
        y = signal.sosfilt(butter("lowpass", 1500, order=4), y)
        y = comb(y, 2.6, 0.35)
        return level(space(y, 0.25, 0.2, 2500), active_db=-15.0)
    if preset == "creature":
        core = pitch_shift(x, -3)
        ring = core * (0.7 + 0.3 * np.sin(2 * np.pi * 45 * np.arange(len(core)) / GAME_RATE))
        y = comb(ring, 0.84, 0.55) + 0.15 * crush(signal.sosfilt(butter("bandpass", [2000, 8000]), ring))
        return level(space(y, 0.6, 0.15, 5000))
    core = pitch_shift(x, -5)
    voc = vocoder(x, carrier(x))
    voc /= np.max(np.abs(voc)) + 1e-12
    sub = pitch_shift(x, -12)
    ring = core * (0.7 + 0.3 * np.sin(2 * np.pi * 45 * np.arange(len(core)) / GAME_RATE))
    y = 0.70 * voc + 0.30 * ring + 0.40 * sub
    if hive:
        for cents, delay_ms in ((15, 12), (-20, 19), (25, 27)):
            copy = pitch_shift(voc, cents / 100)
            d = int(delay_ms * GAME_RATE / 1000)
            y += 0.35 * np.pad(copy, (d, 0))[:len(y)]
    y = comb(y, 0.84, 0.65)
    y = y + 0.12 * crush(signal.sosfilt(butter("bandpass", [2000, 8000]), y))
    if preset == "monitor":
        y = signal.sosfilt(butter("bandpass", [300, 3500]), y)
        y = space(y, 0.3, 0.15, 4000)
    else:
        y = space(y, 1.3, 0.28, 3500)
    return level(y)


def local_align(wav: Path, tts: dict) -> dict:
    """Word times without the API: text-to-speech's own character timings keep the
    words' order and relative lengths, but run late and loose (measured 28 November
    2026 on eleven_v3), so they are stretched onto the take's measured speech span,
    and the word boundary nearest each real pause moves into it."""
    audio = read_wav(wav)
    hop = GAME_RATE // 100
    energy = np.array([np.sqrt(np.mean(audio[i:i + hop] ** 2)) for i in range(0, len(audio) - hop, hop)])
    voiced = signal.medfilt((energy > energy.max() * 0.06).astype(float), 5) > 0.5
    frames = np.where(voiced)[0]
    words = aligned_words(tts)
    if not len(frames) or not words:
        return {"words": [{"text": w, "start": s, "end": e} for w, s, e in words], "method": "tts"}
    speech_start, speech_end = frames[0] / 100.0, (frames[-1] + 1) / 100.0
    tts_start, tts_end = words[0][1], max(e for _, _, e in words)
    scale = (speech_end - speech_start) / max(tts_end - tts_start, 1e-3)
    mapped = [[w, speech_start + (s - tts_start) * scale, speech_start + (e - tts_start) * scale]
              for w, s, e in words]
    # pauses: silent runs of 120 ms or more inside the speech
    pauses, run = [], None
    for k in range(frames[0], frames[-1] + 1):
        if not voiced[k]:
            run = k if run is None else run
        elif run is not None:
            if k - run >= 12:
                pauses.append((run / 100.0, k / 100.0))
            run = None
    for gap_start, gap_end in pauses:
        middle = (gap_start + gap_end) / 2
        best = min(range(len(mapped) - 1), key=lambda i: abs((mapped[i][2] + mapped[i + 1][1]) / 2 - middle),
                   default=None)
        if best is not None and abs((mapped[best][2] + mapped[best + 1][1]) / 2 - middle) < 0.35:
            mapped[best][2] = gap_start
            mapped[best + 1][1] = gap_end
    # keep each word inside its neighbours and at least 40 ms long
    for i, word in enumerate(mapped):
        low = mapped[i - 1][2] if i else speech_start
        word[1] = max(word[1], low)
        word[2] = max(word[2], word[1] + 0.04)
    return {"words": [{"text": w, "start": round(s, 3), "end": round(e, 3)} for w, s, e in mapped],
            "method": "local"}


def cmd_align(args) -> None:
    """Forced alignment of each line's chosen take (every take with --all-takes): dry/<take>.align.json."""
    _, lines = load(args.voice)
    lines = [l for l in select(lines, args.only) if l.get("kind") != "sfx"]
    dry = out_dir(args.voice) / "dry"
    picks_path = out_dir(args.voice) / "picks.json"
    picks = json.loads(picks_path.read_text()) if picks_path.exists() else {}
    done, local = 0, args.local
    for l in lines:
        takes = sorted(dry.glob(f"{l['id']}.take*.wav")) if args.all_takes else             [dry / f"{l['id']}.take{picks.get(l['id'], 0)}.wav"]
        for wav in takes:
            target = wav.with_suffix(".align.json")
            if not wav.exists() or (target.exists() and not args.force):
                continue
            result = None
            if not local:
                try:
                    result = forced_align(wav, l["text"])
                except PermissionError:
                    local = True
                    print("Forced Alignment is not permitted for this account: aligning locally instead")
            if result is None:
                tts = wav.with_suffix(".json")
                if not tts.exists():
                    sys.exit(f"{tts}: no text-to-speech timings to align from")
                result = local_align(wav, json.loads(tts.read_text())["alignment"])
            target.write_text(json.dumps(result))
            done += 1
    print(f"{done} takes aligned in {dry.relative_to(ROOT)}" + (" (locally)" if local else ""))


def cmd_process(args) -> None:
    _, lines = load(args.voice)
    lines = select(lines, args.only)
    source = Path(args.input) if args.input else out_dir(args.voice) / "dry"
    picks_path = out_dir(args.voice) / "picks.json"
    picks = json.loads(picks_path.read_text()) if picks_path.exists() else {}
    target = out_dir(args.voice) / ("processed" if not args.input else "audition")
    done = 0
    if args.all_takes:
        # every take, processed, for choosing: processed/takes/<id>.takeN.wav
        for l in lines:
            for found in sorted(source.glob(f"{l['id']}.take*.wav")):
                audio = process(read_wav(found), l.get("preset", "nexus"), bool(l.get("hive")))
                write_wav(target / "takes" / found.name, audio)
                done += 1
        print(f"{done} takes processed into {(target / 'takes').relative_to(ROOT)}; "
              f"record the choices in {picks_path.relative_to(ROOT)}, then run process")
        return
    for l in lines:
        candidates = [source / f"{l['id']}.take{picks.get(l['id'], 0)}.wav", source / f"{l['id']}.wav",
                      source / f"{l['id'][3:]}.wav", source / f"{l['id']}.take0.wav"]
        found = next((c for c in candidates if c.exists()), None)
        if found is None:
            continue
        raw = read_wav(found)
        offset = trim_start(raw) / GAME_RATE
        preset = l.get("preset", "nexus")
        static = static_spans(l, found, offset) if preset == "radio" else []
        audio = process(raw, preset, bool(l.get("hive")), static)
        path = target / f"{l['id']}.wav"
        write_wav(path, audio)
        # what install needs to retime the lip sync: the take and the trimmed lead
        # (a radio line's words start after its key-up)
        lead = len(radio_key(False)) / GAME_RATE if preset == "radio" else 0.0
        path.with_suffix(".json").write_text(json.dumps({
            "take": found.name, "offset": offset - lead, "seconds": len(audio) / GAME_RATE}))
        if l.get("radio_copy"):
            # spoken face to face and played by radio: a radio copy for the radio
            write_wav(target / f"{l['id']}.radio.wav", process(raw, "radio", False, static_spans(l, found, offset)))
        done += 1
        print(f"  {found.name} -> {path.relative_to(ROOT)} ({len(audio) / GAME_RATE:.2f} s)")
    print(f"{done} processed into {target.relative_to(ROOT)}"
          + ("" if done else f" (no takes in {source}; picks.json maps an id to its chosen take)"))


# openQ4's Awakening voices (tools/build/content_packs.json): the declarations in the
# Awakening's pack, the English takes and lip sync in its English language pack, laid
# out as retail's zpak_english.pk4 is (sound/vo/... is found under sound/vo_english/...).
PACK = ROOT / "content" / "baseoq4" / "pak3"
VOICE_PACK = ROOT / "content" / "baseoq4" / "zpak_english_awakening"
VOICE_LANGUAGE = "english"


def pack_path(target: str) -> Path:
    """Where a declared sample installs: a sound/vo/ take in the language pack's
    sound/vo_<language>/ tree, anything else (the Valkaryne's creature sounds) in pak3."""
    if target.startswith("sound/vo/"):
        return VOICE_PACK / f"sound/vo_{VOICE_LANGUAGE}" / target[len("sound/vo/"):]
    return PACK / target
# Installed voice is Ogg Vorbis, as retail Quake 4's voice is: at 44.1 kHz mono,
# quality 0.6 is about 112 kbps on speech, a sixth of the WAV (measured
# 28 November 2026 on Darnell's 165 lines: 34.3 MB to 5.5 MB).
OGG_QUALITY = 0.6


def encode_ogg(source: Path, target: Path, quality: float) -> None:
    """Encode a processed WAV with libsndfile's Vorbis encoder (pip install soundfile;
    run this tool without python -I if it is installed for the user only)."""
    try:
        import soundfile
    except ImportError:
        sys.exit("encoding Ogg Vorbis needs the soundfile package (python -m pip install --user soundfile)")
    audio, rate = soundfile.read(str(source), dtype="float64")
    if rate != GAME_RATE or audio.ndim != 1:
        sys.exit(f"{source}: expected {GAME_RATE} Hz mono")
    # in blocks: handed a long take in one write, libvorbis overflows the stack on
    # Windows (Tak's 10 s explanations did, 29 November 2026)
    with soundfile.SoundFile(str(target), "w", rate, 1, format="OGG", subtype="VORBIS",
                             compression_level=1.0 - quality) as out:
        for start in range(0, len(audio), 16384):
            out.write(audio[start:start + 16384])


def radio_target(line: dict) -> str:
    """Where a line's radio copy installs: beside its take, as <name>_radio."""
    target = Path(line["target"])
    return target.with_name(f"{target.stem}_radio{target.suffix}").as_posix()


def original_shaders(awakening: Path) -> dict[str, str]:
    """The installed content's sound declarations: name -> body. Inside a sound
    folder the "sound" keyword is optional, and valkaryne.sndshd omits it."""
    import re
    shaders: dict[str, str] = {}
    for path in sorted((awakening / "sound").glob("*.sndshd")):
        text = path.read_text(encoding="cp1252", errors="replace")
        text = re.sub(r"//[^\n]*", "", re.sub(r"/\*.*?\*/", "", text, flags=re.S))
        for match in re.finditer(r"^\s*(?:sound\s+)?([A-Za-z0-9_]+)\s*\{(.*?)^\s*\}", text, re.M | re.S):
            shaders[match.group(1).lower()] = match.group(2)
    return shaders


# ---- lip sync ------------------------------------------------------------------
#
# A lip-sync declaration's visemes are tokens of a phoneme (one lower-case or two
# upper-case letters), a duration in 10 ms units (1-2 digits) and an intensity
# letter, with <word> markers between them (src/game/LipSync.cpp). A new take says
# the same words at a different pace, so each original word's mouth shapes are
# stretched over the time the new take spends on that word, from ElevenLabs'
# character timings; silences fill the gaps. A word the original lacks gets
# shapes from its letters.

VISEME_TOKEN = None
LETTER_PHONEMES = {"a": "AE", "e": "EH", "i": "IH", "o": "AA", "u": "AH", "y": "IY", "m": "m", "b": "b",
                   "p": "p", "f": "f", "v": "v", "w": "w", "r": "r", "l": "l", "t": "t", "d": "d", "n": "n",
                   "s": "s", "z": "z", "c": "k", "k": "k", "g": "g", "q": "k", "x": "k", "j": "j", "h": "h"}


def parse_visemes(visemes: str) -> list[tuple[str, list[tuple[str, int, str]]]]:
    """[(word, [(phoneme, units, intensity), ...]), ...]; the first entry's word is "" for the lead."""
    import re
    global VISEME_TOKEN
    VISEME_TOKEN = VISEME_TOKEN or re.compile(r"^([A-Z]{2}|[a-z])(\d{1,2})([a-z])$")
    words: list[tuple[str, list]] = [("", [])]
    for token in re.findall(r"<[^>]*>|\{[^}]*\}|\S+", visemes):
        if token.startswith("<"):
            words.append((token[1:-1].strip(), []))
        elif not token.startswith("{"):
            match = VISEME_TOKEN.match(token)
            if match:
                words[-1][1].append((match.group(1), int(match.group(2)), match.group(3)))
    return words


def aligned_words(alignment: dict) -> list[tuple[str, float, float]]:
    """Words and their start and end, in seconds: forced alignment's words, or
    text-to-speech's per-character timings."""
    if "words" in alignment:
        return [(w["text"].strip(), float(w["start"]), float(w["end"])) for w in alignment["words"]
                if any(c.isalnum() for c in w["text"])]
    words, current, tag = [], None, False
    for c, start, end in zip(alignment["characters"], alignment["character_start_times_seconds"],
                             alignment["character_end_times_seconds"]):
        # eleven_v3 performance tags ("[shouting]") are directions, not words
        if c in "[]":
            tag = c == "["
            c = " "
        if tag:
            continue
        if c.isalnum() or c == "'":
            if current is None:
                current = [c, start, end]
            else:
                current[0] += c
                current[2] = end
        elif current is not None:
            words.append(tuple(current))
            current = None
    if current is not None:
        words.append(tuple(current))
    return words


def retime_visemes(original: str, alignment: dict, offset: float, seconds: float) -> str:
    import difflib
    import re
    def norm(word: str) -> str:
        return re.sub(r"[^a-z0-9]", "", word.lower())
    old = [w for w in parse_visemes(original or "")[1:]]
    new = [(w, s - offset, e - offset) for w, s, e in aligned_words(alignment)]
    matcher = difflib.SequenceMatcher(None, [norm(w) for w, _ in old], [norm(w) for w, _, _ in new], autojunk=False)
    pairs = {}
    for a, b, size in matcher.get_matching_blocks():
        for k in range(size):
            pairs[b + k] = a + k
    out: list[str] = []
    emitted = 0                 # 10 ms units written so far

    def emit(phoneme: str, end: float, intensity: str) -> None:
        nonlocal emitted
        units = max(1, int(round(end * 100)) - emitted)
        emitted += units
        while units > 99:
            out.append(f"{phoneme}99{intensity}")
            units -= 99
        out.append(f"{phoneme}{units}{intensity}")

    cursor = 0.0
    for i, (word, start, end) in enumerate(new):
        start = max(start, cursor)
        following = new[i + 1][1] if i + 1 < len(new) else seconds
        # short gaps between words are coarticulation, not silence
        end = following if following - end < 0.15 else end
        end = max(end, start + 0.05)
        if start - cursor >= 0.02:
            emit("x", start, "a")
        shapes = [t for t in old[pairs[i]][1] if t[0] != "x"] if i in pairs else []
        if not shapes:
            letters = [c for c in word.lower() if c in LETTER_PHONEMES]
            shapes = [(LETTER_PHONEMES[c], 1, "q") for j, c in enumerate(letters) if j == 0 or c != letters[j - 1]]
            shapes = shapes or [("AH", 1, "q")]
        out.append(f"<{norm(word) or 'word'}>")
        total = sum(t[1] for t in shapes)
        elapsed = 0
        for phoneme, units, intensity in shapes:
            elapsed += units
            emit(phoneme, start + (end - start) * elapsed / total, intensity)
        cursor = end
    if seconds - cursor >= 0.02:
        emit("x", seconds, "a")
    return " ".join(out) + " "


# The multiplayer announcer (profile "install": "announcer"): its own declarations
# and takes in pak0, the core pack every client and server loads, beside retail's
# announcer (sound/mp.sndshd, sound/vo/mp/), which stays as the stock announcer.
ANNOUNCER_PACK = ROOT / "content" / "baseoq4" / "pak0"
# retail's announcer declarations: heard everywhere at full volume
ANNOUNCER_BODY = ("minDistance", "40"), ("maxDistance", "400"), ("volumeDb", "0"), ("global", None)


def announcer_path(target: str) -> Path:
    """A take named sound/vo/... installs in pak0's English tree, as retail's do in
    zpak_english.pk4: the engine looks under sound/vo_<language>/, then English."""
    if not target.startswith("sound/vo/"):
        sys.exit(f"{target}: announcer takes are named sound/vo/...")
    return ANNOUNCER_PACK / f"sound/vo_{VOICE_LANGUAGE}" / target[len("sound/vo/"):]


def cmd_install_announcer(args, profile: dict, lines: list[dict]) -> None:
    """Install the announcer: one oq4_<shader> declaration per shader (grouping
    lines that share a shader into a multi-sample non-repeating declaration),
    which the game plays in place of <shader> (or for an event retail never
    voiced) while the openQ4 announcer is chosen."""
    processed = out_dir(args.voice) / "processed"
    groups: dict[str, list[dict]] = {}
    for line in lines:
        if not line.get("install", True):
            continue
        groups.setdefault(line["shader"], []).append(line)
    declarations = []
    for shader, members in groups.items():
        targets = []
        texts = []
        for line in members:
            source = processed / f"{line['id']}.wav"
            if not source.exists():
                sys.exit(f"{source}: run process first")
            out_path = announcer_path(line["target"])
            out_path.parent.mkdir(parents=True, exist_ok=True)
            if not out_path.exists() or out_path.stat().st_mtime < source.stat().st_mtime:
                encode_ogg(source, out_path, profile.get("ogg_quality", OGG_QUALITY))
            targets.append(line["target"])
            texts.append(line["text"].encode("ascii", "ignore").decode("ascii").replace('"', "'"))
        description = " / ".join(texts)
        body = [f"sound oq4_{shader} {{", f'\tdescription\t"<Announcer:> {description}"']
        body += [f"\t{key} {value}" if value else f"\t{key}" for key, value in ANNOUNCER_BODY]
        if len(targets) > 1:
            body.append("\tno_dups")
        body += [f"\t{target}" for target in targets]
        body.append("}")
        declarations.append("\n".join(body))
    header = ("// The openQ4 multiplayer announcer: original audio generated with ElevenLabs\n"
              "// from the profile in docs/dev/voice-generation-lines.json and processed by\n"
              "// tools/assets/elevenlabs_voice.py, which writes this file (install).\n"
              f"// Each oq4_<name> plays in place of retail's <name> while {profile['cvar']} is 1;\n"
              "// names retail never had are events only this announcer voices.\n")
    out = ANNOUNCER_PACK / "sound" / f"openq4_{args.voice}.sndshd"
    out.write_text(header + "\n" + "\n\n".join(declarations) + "\n", encoding="ascii", newline="\n")
    print(f"{len(declarations)} declarations in {out.relative_to(ROOT)}, takes in "
          f"{announcer_path('sound/vo/mp_openq4/x').parent.relative_to(ROOT)}")


def cmd_install(args) -> None:
    """Copy the processed takes into pak0 and declare them as oq4_<shader>."""
    import re
    profile, lines = load(args.voice)
    if profile.get("install") == "announcer":
        cmd_install_announcer(args, profile, lines)
        return
    awakening = Path(args.awakening) if args.awakening else ROOT / ".home" / "q4xbase"
    shaders = original_shaders(awakening)
    if not shaders:
        sys.exit(f"no Awakening sound declarations under {awakening}: give --awakening")
    processed = out_dir(args.voice) / "processed"
    groups: dict[str, list[dict]] = {}
    for line in lines:
        if line.get("install", True):
            groups.setdefault(line["shader"], []).append(line)
    declarations = []
    for shader, members in groups.items():
        body = shaders.get(shader.lower())
        like = members[0].get("like")
        if body is None and like:
            # an openQ4 original line, which the content never declared: the
            # distances and volume of the line it sits beside, and its own caption
            body = shaders.get(like.lower())
            if body is None:
                sys.exit(f"{shader}: the line it is like, {like}, is not declared")
            caption_text = members[0].get("caption", "").replace('"', "'")
            speaker_tag = profile.get("character", args.voice.capitalize())
            body = re.sub(r'description\s+"[^"]*"', "", body) + f'\n description "<{speaker_tag}:> {caption_text}"\n'
        if body is None:
            sys.exit(f"{shader}: the installed content does not declare it")
        for line in members:
            source = processed / f"{line['id']}.wav"
            if not source.exists():
                sys.exit(f"{source}: run process first")
            target = pack_path(line["target"])
            target.parent.mkdir(parents=True, exist_ok=True)
            copies = [(source, target)]
            if line.get("radio_copy"):
                copies.append((processed / f"{line['id']}.radio.wav", pack_path(radio_target(line))))
            for wav, out_path in copies:
                if not wav.exists():
                    sys.exit(f"{wav}: run process first")
                out_path.parent.mkdir(parents=True, exist_ok=True)
                # an unchanged take keeps its file: each Vorbis encode draws a new
                # stream serial, so re-encoding the same audio churns every byte
                if out_path.exists() and out_path.stat().st_mtime >= wav.stat().st_mtime:
                    continue
                if out_path.suffix.lower() == ".ogg":
                    encode_ogg(wav, out_path, profile.get("ogg_quality", OGG_QUALITY))
                else:
                    out_path.write_bytes(wav.read_bytes())
        # keep the original's distances, volume and flags; replace its samples
        kept = []
        for raw in body.splitlines():
            entry = raw.strip()
            if not entry or re.match(r"(?i)sound/|description\b", entry):
                continue
            kept.append(entry)
        description = re.search(r'description\s+"([^"]*)"', body)
        caption = (description.group(1) if description else "").translate(
            {0x2026: "...", 0x2018: "'", 0x2019: "'", 0x201C: "'", 0x201D: "'", 0x2013: "-", 0x2014: "-"})
        caption = caption.encode("ascii", "ignore").decode("ascii")
        lines_out = [f"sound oq4_{shader} {{"]
        if caption:
            lines_out.append(f'\tdescription\t"{caption}"')
        lines_out += [f"\t{entry}" for entry in kept]
        lines_out += [f"\t{line['target']}" for line in members]
        lines_out.append("}")
        declarations.append("\n".join(lines_out))
        # the radio copy of a line spoken both ways: the radio prefers oq4_<name>_radio
        for line in members:
            if line.get("radio_copy"):
                radio_out = [f"sound oq4_{shader}_radio {{"] + lines_out[1:-1 - len(members)]
                radio_out += [f"\t{radio_target(line)}", "}"]
                declarations.append("\n".join(radio_out))
    character = profile.get("character", f"The {args.voice.capitalize()}")
    cvar = profile.get("cvar", "g_awakeningValkaryneVoice")
    header = (f"// {character}'s openQ4 voice: original audio generated with ElevenLabs\n"
              f"// from the profile in docs/dev/voice-generation-lines.json and processed by\n"
              f"// tools/assets/elevenlabs_voice.py, which writes this file (install).\n"
              f"// Each oq4_<name> replaces the Awakening's <name> while {cvar} is 1;\n"
              f"// distances, volume and captions are the original declarations'.\n")
    out = PACK / "sound" / f"openq4_{args.voice}.sndshd"
    out.write_text(header + "\n" + "\n\n".join(declarations) + "\n", encoding="ascii", newline="\n")
    # Captions: the originals take theirs from a lip-sync declaration named like
    # the shader. A single-sample shader's authored caption is subtitle/<shader>.
    lipsyncs, visemes = {}, {}
    for path in sorted((awakening / "lipsync").glob("*.lipsync")):
        text = path.read_text(encoding="cp1252", errors="replace")
        for match in re.finditer(r"^\s*lipSync\s+(\S+)\s*\{(.*?)^\s*\}", text, re.M | re.S):
            said = re.search(r'\btext\s+"([^"]*)"', match.group(2))
            if said:
                lipsyncs[match.group(1).lower()] = said.group(1)
            shapes = re.search(r'\bvisemes\s+"[^"]*"\s+"([^"]*)"', match.group(2))
            if shapes:
                visemes[match.group(1).lower()] = shapes.group(1)
    captions = []
    for shader, members in groups.items():
        said = lipsyncs.get(shader.lower())
        if said is None and len(members) == 1 and members[0].get("caption"):
            # the content declares no lip sync for it (Dekard's m06 lines): the line's own caption,
            # and mouth shapes from its words' letters
            said = members[0]["caption"]
        if said is None or len(members) != 1:
            continue
        said = said.translate({0x2026: "...", 0x2018: "'", 0x2019: "'", 0x201C: "'", 0x201D: "'",
                               0x2013: "-", 0x2014: "-"}).encode("ascii", "ignore").decode("ascii")
        if members[0].get("radio_copy"):
            captions.append(f'lipSync subtitle/oq4_{shader}_radio\n{{\n\ttext\t"{said}"\n}}')
        if not profile.get("visemes"):
            captions.append(f'lipSync subtitle/oq4_{shader}\n{{\n\ttext\t"{said}"\n}}')
            continue
        # face to face: the actor's head reads oq4_<shader> for its mouth, the caption the same
        line = members[0]
        timing = json.loads((processed / f"{line['id']}.json").read_text())
        take = out_dir(args.voice) / "dry" / timing["take"]
        aligned = take.with_suffix(".align.json")
        if not aligned.exists():
            sys.exit(f"{aligned}: no forced alignment for this take (run align)")
        shapes = retime_visemes(visemes.get(shader.lower(), ""), json.loads(aligned.read_text()),
                                timing["offset"], timing["seconds"])
        captions.append(f'lipSync oq4_{shader}\n{{\n\ttext\t\t"{said}"\n\tvisemes\t"english"\t"{shapes}"\n}}')
    caption_file = VOICE_PACK / "lipsync" / f"openq4_{args.voice}.lipsync"
    caption_file.parent.mkdir(parents=True, exist_ok=True)
    caption_file.write_text("// Captions for sound/openq4_" + args.voice + ".sndshd: the original lines' text,\n"
                            "// written by tools/assets/elevenlabs_voice.py (install).\n\n"
                            + "\n\n".join(captions) + "\n", encoding="ascii", newline="\n")
    files = sum(len(m) for m in groups.values())
    folders = sorted({str(Path(l["target"]).parent) for m in groups.values() for l in m})
    print(f"{files} files into {VOICE_PACK.relative_to(ROOT)} ({', '.join(folders)}), "
          f"{len(groups)} declarations in {out.relative_to(ROOT)}, {len(captions)} captions in "
          f"{caption_file.relative_to(ROOT)}")


def main() -> int:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("list", "voice", "design", "create", "speak", "align", "process", "install"):
        p = sub.add_parser(name)
        p.add_argument("--voice", default="valkaryne")
        if name == "voice":
            p.add_argument("--voice-id")
        if name == "design":
            p.add_argument("--seed", type=int)
        if name == "create":
            p.add_argument("--preview", required=True, help="a generated_voice_id from design")
            p.add_argument("--name")
        if name in ("speak", "align", "process"):
            p.add_argument("--only", nargs="+")
        if name == "align":
            p.add_argument("--all-takes", action="store_true")
            p.add_argument("--local", action="store_true", help="align from the audio, without the API")
            p.add_argument("--force", action="store_true")
        if name == "speak":
            p.add_argument("--takes", type=int, default=3)
            p.add_argument("--seed", type=int, default=1000)
            p.add_argument("--model")
            p.add_argument("--voice-id")
            p.add_argument("--format", default="pcm_24000",
                           help="pcm_24000 works on every plan; pcm_44100 needs Pro")
            p.add_argument("--sfx", action="store_true", help="also generate the optional vocalisations")
            p.add_argument("--force", action="store_true")
            p.add_argument("--dry-run", action="store_true")
        if name == "process":
            p.add_argument("--input", help="a folder of <id>.wav or <id>.takeN.wav files (local auditions)")
            p.add_argument("--all-takes", action="store_true",
                           help="process every take into processed/takes/, to choose between them")
        if name == "install":
            p.add_argument("--awakening", help="the expansion's q4xbase folder (default .home/q4xbase)")
    args = parser.parse_args()
    {"list": cmd_list, "voice": cmd_voice, "align": cmd_align, "design": cmd_design, "create": cmd_create, "speak": cmd_speak,
     "process": cmd_process, "install": cmd_install}[args.command](args)
    return 0


if __name__ == "__main__":
    sys.exit(main())
