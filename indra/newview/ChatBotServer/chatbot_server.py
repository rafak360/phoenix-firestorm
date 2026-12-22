#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
ChatBot Server (Python) - substituto do ChatBotServer em C#/C++CLI.

Mantém o MESMO protocolo usado pelo client Firestorm modificado:
  * TCP, o viewer conecta na porta passada por "-port".
  * Cada mensagem = 4 bytes de tamanho (uint32 big-endian / network order) + JSON em UTF-8.
  * Entrada:  {"senderId","senderName","message","sessionId","userId","chatType"}
  * Saída:    {"sessionId","userId","chatType"(int),"message"}

Uso (igual ao antigo):
    chatbot_server.exe -port 5000 -mode local
    chatbot_server.exe -port 5000 -mode ims

Dependências: só a biblioteca padrão do Python.
Opcionais (recomendados):
    pip install sv-ttk           -> visual Windows 11 (claro/escuro)
    pip install pyspellchecker   -> verificação ortográfica melhor

Gerar .exe:
    pip install pyinstaller sv-ttk pyspellchecker
    pyinstaller --onefile --windowed --name ChatBotServer --icon ChatBotServer.ico ^
                --collect-data sv_ttk --collect-data spellchecker chatbot_server.py
"""

from __future__ import annotations

import argparse
import base64
import copy
import json
import logging
import logging.handlers
import os
import queue
import random
import re
import socket
import struct
import sys
import threading
import time
import urllib.error
import urllib.request
from collections import deque
from dataclasses import asdict, dataclass, field, fields

APP_NAME = "ChatBot Server"
APP_VERSION = "2.3"

# Pasta dos arquivos de configuração: ao lado do .exe (ou do script).
if getattr(sys, "frozen", False):
    BASE_DIR = os.path.dirname(os.path.abspath(sys.executable))
else:
    BASE_DIR = os.path.dirname(os.path.abspath(__file__))

CONFIG_PATH = os.path.join(BASE_DIR, "config.json")
LOG_PATH = os.path.join(BASE_DIR, "chatbot_server.log")

OPENAI_URL = "https://api.openai.com/v1"

DEFAULT_MODELS = [
    "gpt-5.4-mini",
    "gpt-5.4-nano",
    "gpt-5.4",
    "gpt-5-mini",
    "gpt-4.1-mini",
    "gpt-4o-mini",
]
REASONING_CHOICES = ["(não enviar)", "none", "minimal", "low", "medium", "high"]

log = logging.getLogger("chatbot")


# =============================================================================
# Configurações
# =============================================================================
@dataclass
class Settings:
    model: str = "gpt-5.4-mini"
    api_key: str = ""                 # nunca é salvo em texto puro (ver save_settings)
    bot_name: str = "dav"
    role_text: str = ("You are a gamer that plays Second Life and loves to roleplay "
                      "however you keep it short with a few words.")
    temperature: float = 1.0
    frequency_penalty: float = 1.0
    presence_penalty: float = 1.0
    send_sampling: bool = True        # envia temperature/penalties (removidos sozinhos se o modelo recusar)
    reasoning_effort: str = "(não enviar)"
    max_chars: int = 512
    max_history: int = 5
    max_tokens: int = 2048
    spell_count: int = 3
    cooldown: int = 5
    timeout: int = 30                 # segundos da requisição HTTP (o antigo era 5)
    filter_mode: str = "block"        # "block" | "white" | "off"
    block_list: list = field(default_factory=list)
    white_list: list = field(default_factory=list)
    silence: bool = False
    casual_lowercase: bool = True     # primeira letra minúscula (estilo do antigo)
    close_on_disconnect: bool = True  # fecha quando o viewer desconectar (igual ao antigo)
    too_long_reply: str = "Awwwww... my reply is too long! Let's skip it up so we save the chat from spam."
    default_port: int = 5000          # usado só se o programa abrir sem "-port"
    theme: str = "system"             # "system" | "dark" | "light"


# ---- Proteção da API key (DPAPI do Windows: só o seu usuário consegue abrir) ----
def _dpapi(data: bytes, protect: bool) -> bytes:
    import ctypes
    from ctypes import wintypes

    class BLOB(ctypes.Structure):
        _fields_ = [("cbData", wintypes.DWORD), ("pbData", ctypes.POINTER(ctypes.c_char))]

    buf = ctypes.create_string_buffer(data, len(data))
    blob_in = BLOB(len(data), ctypes.cast(buf, ctypes.POINTER(ctypes.c_char)))
    blob_out = BLOB()
    crypt32 = ctypes.windll.crypt32
    fn = crypt32.CryptProtectData if protect else crypt32.CryptUnprotectData
    if not fn(ctypes.byref(blob_in), None, None, None, None, 0x01, ctypes.byref(blob_out)):
        raise ctypes.WinError()
    try:
        return ctypes.string_at(blob_out.pbData, blob_out.cbData)
    finally:
        ctypes.windll.kernel32.LocalFree(ctypes.cast(blob_out.pbData, ctypes.c_void_p))


def protect_key(key: str) -> str:
    raw = key.encode("utf-8")
    if os.name == "nt":
        return "dpapi:" + base64.b64encode(_dpapi(raw, True)).decode()
    return "b64:" + base64.b64encode(raw).decode()


def unprotect_key(value: str) -> str:
    if not value:
        return ""
    try:
        kind, payload = value.split(":", 1)
        raw = base64.b64decode(payload)
        if kind == "dpapi":
            raw = _dpapi(raw, False)
        return raw.decode("utf-8")
    except Exception as exc:  # noqa: BLE001
        log.warning("Não foi possível ler a API key salva (%s). Digite-a novamente.", exc)
        return ""


def _import_legacy_settings(s: Settings) -> bool:
    """Importa config.cfg / key.key / blockList.txt / whiteList.txt do programa antigo."""
    found = False
    for folder in dict.fromkeys([BASE_DIR, os.getcwd()]):
        cfg = os.path.join(folder, "config.cfg")
        if not os.path.isfile(cfg):
            continue
        found = True
        mapping = {
            "model": ("model", str), "modelName": ("bot_name", str), "modelRole": ("role_text", str),
            "temperature": ("temperature", float), "frequencyPenalty": ("frequency_penalty", float),
            "presencePenalty": ("presence_penalty", float), "maxChars": ("max_chars", int),
            "maxHistory": ("max_history", int), "maxTokens": ("max_tokens", int),
            "spellCount": ("spell_count", int), "cooldown": ("cooldown", int),
        }
        with open(cfg, encoding="utf-8-sig") as fh:
            for line in fh:
                k, _, v = line.rstrip("\r\n").partition("=")
                if k in mapping:
                    attr, conv = mapping[k]
                    try:
                        setattr(s, attr, conv(v))
                    except ValueError:
                        pass
        if "(Legacy)" in s.model:          # modelos de "completions" foram desativados pela OpenAI
            s.model = Settings.model
        key_path = os.path.join(folder, "key.key")
        if os.path.isfile(key_path):       # XOR do programa antigo
            xor = "$99234~00Jkj)_kkjJ864@_k"
            with open(key_path, encoding="utf-8-sig") as fh:
                enc = fh.read()
            s.api_key = "".join(chr(ord(c) ^ ord(xor[i % len(xor)])) for i, c in enumerate(enc)).strip()
        for name, attr in (("blockList.txt", "block_list"), ("whiteList.txt", "white_list")):
            p = os.path.join(folder, name)
            if os.path.isfile(p):
                with open(p, encoding="utf-8-sig") as fh:
                    setattr(s, attr, [x.strip().lower() for x in fh if x.strip()])
        log.info("Configurações antigas importadas de %s", folder)
        break
    return found


def load_settings() -> Settings:
    s = Settings()
    if os.path.isfile(CONFIG_PATH):
        try:
            with open(CONFIG_PATH, encoding="utf-8") as fh:
                data = json.load(fh)
            names = {f.name for f in fields(Settings)}
            for k, v in data.items():
                if k in names and k != "api_key":
                    setattr(s, k, v)
            s.api_key = unprotect_key(data.get("api_key_protected", ""))
        except Exception as exc:  # noqa: BLE001
            log.error("config.json inválido (%s); usando padrões.", exc)
    elif _import_legacy_settings(s):
        save_settings(s)
    if not s.api_key:
        s.api_key = os.environ.get("OPENAI_API_KEY", "")
    return s


def save_settings(s: Settings) -> None:
    data = asdict(s)
    data.pop("api_key")
    data["api_key_protected"] = protect_key(s.api_key) if s.api_key else ""
    tmp = CONFIG_PATH + ".tmp"
    with open(tmp, "w", encoding="utf-8") as fh:
        json.dump(data, fh, ensure_ascii=False, indent=2)
    os.replace(tmp, CONFIG_PATH)


# =============================================================================
# Verificação ortográfica (substitui o NHunspell)
# =============================================================================
class Speller:
    def __init__(self) -> None:
        self._checker = None
        self._words: set[str] | None = None
        try:
            from spellchecker import SpellChecker  # pip install pyspellchecker
            self._checker = SpellChecker(language="en")
            log.info("Ortografia: pyspellchecker carregado.")
            return
        except Exception:  # noqa: BLE001
            pass
        for folder in dict.fromkeys([BASE_DIR, os.getcwd()]):
            dic = os.path.join(folder, "en_US.dic")
            if os.path.isfile(dic):
                with open(dic, encoding="utf-8", errors="ignore") as fh:
                    next(fh, None)  # primeira linha = quantidade de palavras
                    self._words = {ln.split("/")[0].strip().lower() for ln in fh if ln.strip()}
                log.info("Ortografia: en_US.dic carregado (%d palavras).", len(self._words))
                return
        log.warning("Ortografia indisponível: instale 'pyspellchecker' ou coloque en_US.dic ao lado do programa. "
                    "Todas as palavras com 3+ letras serão aceitas.")

    def is_word(self, word: str) -> bool:
        w = word.lower()
        if self._checker is not None:
            return bool(self._checker.known([w]))
        if self._words is not None:
            return w in self._words or (w.endswith("s") and w[:-1] in self._words)
        return True


# =============================================================================
# Cliente OpenAI (Chat Completions) - sem dependências externas
# =============================================================================
class ApiError(Exception):
    def __init__(self, msg: str, status: int = 0, retryable: bool = True):
        super().__init__(msg)
        self.status = status
        self.retryable = retryable


class OpenAIClient:
    OPTIONAL_PARAMS = ("temperature", "frequency_penalty", "presence_penalty", "reasoning_effort")

    def __init__(self) -> None:
        # Lembra, por modelo, os parâmetros que a API recusou (para não errar de novo).
        self._unsupported: dict[str, set[str]] = {}
        self._no_names: set[str] = set()
        self._lock = threading.Lock()

    def _request(self, method: str, path: str, api_key: str, body: dict | None, timeout: int) -> dict:
        data = json.dumps(body).encode("utf-8") if body is not None else None
        req = urllib.request.Request(OPENAI_URL + path, data=data, method=method)
        req.add_header("Authorization", "Bearer " + api_key)
        req.add_header("Content-Type", "application/json")
        req.add_header("User-Agent", f"ChatBotServer-Python/{APP_VERSION}")
        try:
            with urllib.request.urlopen(req, timeout=timeout) as resp:
                return json.loads(resp.read().decode("utf-8"))
        except urllib.error.HTTPError as exc:
            try:
                err = json.loads(exc.read().decode("utf-8")).get("error", {})
            except Exception:  # noqa: BLE001
                err = {}
            e = ApiError(err.get("message") or str(exc), exc.code, retryable=exc.code in (408, 409, 429, 500, 502, 503, 504))
            e.param = err.get("param") or ""  # type: ignore[attr-defined]
            e.code = err.get("code") or ""    # type: ignore[attr-defined]
            raise e from None
        except (urllib.error.URLError, socket.timeout, TimeoutError) as exc:
            raise ApiError(f"Falha de rede/timeout: {exc}") from None

    def list_models(self, api_key: str, timeout: int = 15) -> list[str]:
        data = self._request("GET", "/models", api_key, None, timeout)
        ids = [m.get("id", "") for m in data.get("data", [])]
        keep = re.compile(r"^(gpt-|o\d|chatgpt-)")
        skip = re.compile(r"(audio|realtime|transcribe|tts|image|search|embedding|moderation|codex)")
        return sorted((i for i in ids if keep.match(i) and not skip.search(i)), reverse=True)

    def chat(self, s: Settings, messages: list[dict]) -> str:
        model = s.model.strip()
        payload: dict = {"model": model, "messages": messages, "max_completion_tokens": int(s.max_tokens)}
        if s.send_sampling:
            payload["temperature"] = float(s.temperature)
            payload["frequency_penalty"] = float(s.frequency_penalty)
            payload["presence_penalty"] = float(s.presence_penalty)
        if s.reasoning_effort and s.reasoning_effort in REASONING_CHOICES[1:]:
            payload["reasoning_effort"] = s.reasoning_effort
        with self._lock:
            for p in self._unsupported.get(model, ()):
                payload.pop(p, None)
            if model in self._no_names:
                for m in payload["messages"]:
                    m.pop("name", None)

        for _ in range(6):  # ajusta sozinho parâmetros recusados pelo modelo
            try:
                data = self._request("POST", "/chat/completions", s.api_key, payload, s.timeout)
            except ApiError as exc:
                param = getattr(exc, "param", "")
                if exc.status == 400 and param in self.OPTIONAL_PARAMS and param in payload:
                    log.info("Modelo %s não aceita '%s'; reenviando sem ele.", model, param)
                    payload.pop(param)
                    with self._lock:
                        self._unsupported.setdefault(model, set()).add(param)
                    continue
                if exc.status == 400 and param.startswith("messages") and param.endswith("name"):
                    log.info("Modelo %s não aceita 'name' nas mensagens; reenviando sem.", model)
                    for m in payload["messages"]:
                        m.pop("name", None)
                    with self._lock:
                        self._no_names.add(model)
                    continue
                if exc.status in (401, 403, 404):
                    exc.retryable = False
                raise
            choice = (data.get("choices") or [{}])[0]
            content = (choice.get("message") or {}).get("content") or ""
            if not content and choice.get("finish_reason") == "length":
                log.warning("Resposta vazia: os tokens acabaram (modelos com raciocínio gastam tokens pensando). "
                            "Aumente 'Max Tokens' ou use reasoning 'none'/'minimal'.")
            usage = data.get("usage") or {}
            if usage:
                log.debug("Tokens: entrada=%s saída=%s", usage.get("prompt_tokens"), usage.get("completion_tokens"))
            return content
        raise ApiError("Parâmetros recusados repetidamente pelo modelo.", 400, retryable=False)


# =============================================================================
# Lógica do bot (mesmas regras do servidor antigo)
# =============================================================================
def api_name(value: str) -> str:
    """O campo 'name' da API só aceita ^[a-zA-Z0-9_-]{1,64}$."""
    return (re.sub(r"[^a-zA-Z0-9_-]", "_", value or "") or "user")[:64]


def casualize(text: str) -> str:
    """Primeira letra minúscula, exceto siglas ('OK'), 'I ', "I'm", 'A.' etc."""
    if len(text) == 1:
        return text if text == "I" else text.lower()
    a, b = text[0], text[1]
    if (a.isupper() and b.isupper()) or (a.isupper() and b in ".-") or (a == "I" and b in " '"):
        return text
    return a.lower() + text[1:]


class ChatBot:
    def __init__(self, settings_getter, client: OpenAIClient, speller: Speller):
        self._get_settings = settings_getter
        self.client = client
        self.speller = speller
        self.history: dict[str, deque] = {}
        self._lock = threading.Lock()

    def clear_history(self) -> None:
        with self._lock:
            self.history.clear()

    def validate(self, name: str, sentence: str, spell_count: int, max_tokens: int) -> str | None:
        """Retorna None se válido, ou o motivo da recusa."""
        low = sentence.lower()
        if name and not (low.startswith(name.lower() + " ") or low.startswith(name.lower() + ",")):
            return "não começa com o nome do bot"
        if not sentence or len(sentence) / 4 > max_tokens:
            return "vazia ou longa demais"
        if spell_count <= 0:
            return None
        correct = 0
        for word in sentence.split(" "):
            w = word.replace('"', "").rstrip(".,?!:;")
            if len(w) > 2 and self.speller.is_word(w):
                correct += 1
                if correct >= spell_count:
                    return None
        return f"menos de {spell_count} palavras em inglês reconhecidas"

    def handle(self, info: dict, mode: str) -> tuple[str | None, str]:
        """Processa uma mensagem do viewer. Retorna (resposta | None, motivo/log)."""
        s: Settings = self._get_settings()
        sender_id = str(info.get("senderId", ""))
        sender_name = str(info.get("senderName", ""))
        message = str(info.get("message", "")).strip()
        sid = sender_id.lower()

        if s.filter_mode == "block" and sid in s.block_list:
            return None, "remetente na Block List"
        if s.filter_mode == "white" and sid not in s.white_list:
            return None, "remetente fora da White List"

        name = "" if mode == "ims" else s.bot_name.strip()
        reason = self.validate(name, message, s.spell_count, s.max_tokens)
        if reason:
            return None, reason
        message = message[len(name):].lstrip(",").lstrip(".").lstrip()

        with self._lock:
            hist = self.history.get(sender_id)
            if hist is None or hist.maxlen != max(1, s.max_history):
                hist = deque(hist or (), maxlen=max(1, s.max_history))
                self.history[sender_id] = hist
            past = list(hist)
        if mode == "ims" and any(message == u for u, _ in past):
            return None, "mensagem repetida (anti-spam IMS)"

        uname = api_name(sender_id)
        messages = [{"role": "developer", "content": s.role_text}]
        for user_msg, bot_msg in past:
            messages.append({"role": "user", "content": user_msg, "name": uname})
            messages.append({"role": "assistant", "content": bot_msg})
        messages.append({"role": "user", "content": message, "name": uname})

        reply = None
        for attempt in range(3):  # 1 tentativa + 2 novas tentativas (igual ao antigo)
            try:
                reply = self.client.chat(s, copy.deepcopy(messages))
                break
            except ApiError as exc:
                log.error("Erro da API (%s): %s", exc.status or "rede", exc)
                if not exc.retryable or attempt == 2:
                    return None, "falha na API"
                time.sleep(1.5 * (attempt + 1))

        reply = (reply or "").strip("\n").strip()
        if not reply:
            return None, "o modelo devolveu resposta vazia (pode ter ignorado o remetente)"
        if len(reply) > s.max_chars:
            if mode == "ims":
                return None, "resposta maior que Max Chars"
            reply = s.too_long_reply
        if s.casual_lowercase:
            reply = casualize(reply)

        with self._lock:
            self.history.setdefault(sender_id, hist).append((message, reply))

        if mode == "local":
            reply = f"{sender_name}, {reply}"
        return reply, "ok"


# =============================================================================
# Servidor TCP (protocolo do viewer)
# =============================================================================
class StopRequested(Exception):
    pass


class ChatServer(threading.Thread):
    def __init__(self, host: str, port: int, mode: str, bot: ChatBot, settings_getter, on_status, on_finished):
        super().__init__(daemon=True, name="ChatServer")
        self.host, self.port, self.mode = host, port, mode
        self.bot = bot
        self._get_settings = settings_getter
        self.on_status = on_status
        self.on_finished = on_finished
        self.stop_event = threading.Event()
        self._listen_sock: socket.socket | None = None
        self._client: socket.socket | None = None
        self._last_raw = b""
        self.handled = 0

    # ---- framing: 4 bytes big-endian + payload ----
    def _recv_exact(self, sock: socket.socket, n: int) -> bytes | None:
        buf = bytearray()
        while len(buf) < n:
            if self.stop_event.is_set():
                raise StopRequested
            try:
                chunk = sock.recv(n - len(buf))
            except socket.timeout:
                continue
            if not chunk:
                return None
            buf += chunk
        return bytes(buf)

    def _recv_message(self, sock: socket.socket) -> bytes | None:
        head = self._recv_exact(sock, 4)
        if head is None:
            return None
        (length,) = struct.unpack("!I", head)
        if length > 10 * 1024 * 1024:
            raise ConnectionError(f"Tamanho de mensagem absurdo: {length}")
        return self._recv_exact(sock, length) if length else b""

    @staticmethod
    def _send_message(sock: socket.socket, text: str) -> None:
        data = text.encode("utf-8")
        sock.sendall(struct.pack("!I", len(data)) + data)

    def stop(self) -> None:
        self.stop_event.set()
        for s in (self._client, self._listen_sock):
            if s is not None:
                try:
                    s.close()
                except OSError:
                    pass

    def run(self) -> None:
        exit_code = 0
        try:
            while not self.stop_event.is_set():
                self._serve_one_client()
                if self._get_settings().close_on_disconnect:
                    break
        except StopRequested:
            pass
        except Exception as exc:  # noqa: BLE001
            if not self.stop_event.is_set():
                log.exception("Servidor parou com erro: %s", exc)
                exit_code = 1
        finally:
            self.stop()
            self.on_status("Servidor parado.")
            self.on_finished(exit_code)

    def _serve_one_client(self) -> None:
        ls = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self._listen_sock = ls
        ls.bind((self.host, self.port))
        ls.listen(1)
        ls.settimeout(0.5)
        self.on_status(f"Aguardando o viewer na porta {self.port}...")
        log.info("Aguardando conexão em %s:%d (modo %s)", self.host, self.port, self.mode)
        while True:
            if self.stop_event.is_set():
                raise StopRequested
            try:
                client, addr = ls.accept()
                break
            except socket.timeout:
                continue
        ls.close()
        self._listen_sock = None
        self._client = client
        client.settimeout(0.5)
        client.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.on_status(f"Conectado ao viewer ({addr[0]}:{addr[1]})")
        log.info("Viewer conectado de %s:%d", *addr)

        try:
            while True:
                raw = self._recv_message(client)
                if raw is None:
                    log.info("O viewer encerrou a conexão.")
                    self.on_status("Viewer desconectado.")
                    return
                self._process(client, raw)
        finally:
            try:
                client.close()
            except OSError:
                pass
            self._client = None

    def _process(self, client: socket.socket, raw: bytes) -> None:
        s = self._get_settings()
        if s.silence:
            return
        if self.mode == "local":          # anti-spam: ignora mensagem idêntica à anterior
            if raw == self._last_raw:
                return
            self._last_raw = raw
        try:
            info = json.loads(raw.decode("utf-8"))
            if not isinstance(info, dict):
                raise ValueError("JSON não é um objeto")
        except Exception as exc:  # noqa: BLE001
            log.warning("Mensagem inválida do viewer: %s", exc)
            return

        who = info.get("senderName") or info.get("senderId")
        log.info("← %s: %s", who, str(info.get("message", ""))[:200])
        try:
            reply, reason = self.bot.handle(info, self.mode)
        except Exception as exc:  # noqa: BLE001
            log.exception("Erro processando mensagem: %s", exc)
            return
        if reply is None:
            log.info("   ignorada: %s", reason)
            return

        try:
            chat_type = int(info.get("chatType", 0))
        except (TypeError, ValueError):
            chat_type = 0
        out = json.dumps({"sessionId": info.get("sessionId", ""), "userId": info.get("userId", ""),
                          "chatType": chat_type, "message": reply}, ensure_ascii=False)

        if self.mode == "ims":            # atraso aleatório para parecer humano
            delay = random.choice((10, 20, 40, 10, 60))
            log.info("   aguardando %ds antes de responder (IMS)...", delay)
            if self.stop_event.wait(delay):
                raise StopRequested
        self._send_message(client, out)
        self.handled += 1
        log.info("→ %s", reply)
        if self.mode == "local" and s.cooldown > 0:
            if self.stop_event.wait(s.cooldown):
                raise StopRequested


# =============================================================================
# Logging: arquivo + janela
# =============================================================================
class QueueLogHandler(logging.Handler):
    def __init__(self, q: queue.Queue):
        super().__init__()
        self.q = q

    def emit(self, record: logging.LogRecord) -> None:
        try:
            self.q.put_nowait((record.levelno, self.format(record)))
        except Exception:  # noqa: BLE001
            pass


def setup_logging(q: queue.Queue | None) -> None:
    log.setLevel(logging.DEBUG)
    fmt = logging.Formatter("%(asctime)s  %(message)s", "%H:%M:%S")
    try:
        fh = logging.handlers.RotatingFileHandler(LOG_PATH, maxBytes=1_000_000, backupCount=2, encoding="utf-8")
        fh.setFormatter(logging.Formatter("%(asctime)s %(levelname)s %(message)s"))
        fh.setLevel(logging.INFO)
        log.addHandler(fh)
    except OSError:
        pass
    if q is not None:
        h = QueueLogHandler(q)
        h.setFormatter(fmt)
        log.addHandler(h)
    if sys.stdout is not None:
        sh = logging.StreamHandler(sys.stdout)
        sh.setFormatter(fmt)
        sh.setLevel(logging.INFO)
        log.addHandler(sh)


# =============================================================================
# Tema (segue o modo claro/escuro e a cor de destaque do Windows)
# =============================================================================
def windows_prefers_dark() -> bool:
    if os.name != "nt":
        return True
    try:
        import winreg
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER,
                            r"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize") as k:
            return winreg.QueryValueEx(k, "AppsUseLightTheme")[0] == 0
    except OSError:
        return False


def windows_accent_color(default: str = "#3b82f6") -> str:
    if os.name != "nt":
        return default
    try:
        import winreg
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\Microsoft\Windows\DWM") as k:
            abgr = winreg.QueryValueEx(k, "AccentColor")[0]
        r, g, b = abgr & 0xFF, (abgr >> 8) & 0xFF, (abgr >> 16) & 0xFF
        return f"#{r:02x}{g:02x}{b:02x}"
    except OSError:
        return default


def _mix(c1: str, c2: str, t: float) -> str:
    a = [int(c1[i:i + 2], 16) for i in (1, 3, 5)]
    b = [int(c2[i:i + 2], 16) for i in (1, 3, 5)]
    return "#" + "".join(f"{round(x + (y - x) * t):02x}" for x, y in zip(a, b))


PALETTES = {
    "dark": dict(bg="#202020", surface="#2b2b2b", field="#1c1c1c", border="#3d3d3d", fg="#f3f3f3",
                 muted="#a0a0a0", disabled="#6b6b6b", hover="#353535", log_bg="#161616", log_fg="#d6d6d6",
                 warn="#f5c451", error="#ff7a7a", debug="#7c7c7c", ok="#6ccb5f"),
    "light": dict(bg="#f3f3f3", surface="#fbfbfb", field="#ffffff", border="#d1d1d1", fg="#1b1b1b",
                  muted="#5f5f5f", disabled="#a0a0a0", hover="#eaeaea", log_bg="#ffffff", log_fg="#202020",
                  warn="#9a6700", error="#c42b1c", debug="#8a8a8a", ok="#0f7b0f"),
}


def windows_text_scale() -> float:
    """'Tamanho do texto' de Acessibilidade do Windows (100% a 225%)."""
    if os.name != "nt":
        return 1.0
    try:
        import winreg
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\Microsoft\Accessibility") as k:
            return max(1.0, min(2.25, winreg.QueryValueEx(k, "TextScaleFactor")[0] / 100.0))
    except OSError:
        return 1.0


def _scaled_sv_ttk_dir(sv_module, factor: float) -> str | None:
    """Cria uma cópia do tema Sun Valley com imagens e medidas ampliadas (ele vem em pixels fixos,
    o que deixa tudo minúsculo com escala de 150%/200%)."""
    import shutil
    import tempfile
    from fractions import Fraction
    frac = Fraction(factor).limit_denominator(4)
    zoom, sub = frac.numerator, frac.denominator
    src = os.path.dirname(os.path.abspath(sv_module.__file__))
    dst = tempfile.mkdtemp(prefix="chatbot_svttk_")
    shutil.copytree(src, os.path.join(dst, "sv_ttk"))
    root_dir = os.path.join(dst, "sv_ttk")
    import atexit
    atexit.register(shutil.rmtree, dst, True)

    def mul(match):
        nums = re.sub(r"\d+", lambda n: str(max(1, round(int(n.group()) * factor))), match.group(2))
        return match.group(1) + nums

    for name in ("dark.tcl", "light.tcl"):
        path = os.path.join(root_dir, "theme", name)
        with open(path, encoding="utf-8") as fh:
            tcl = fh.read()
        old = ("set I($name) [image create photo -width $width -height $height]\n"
               "      $I($name) copy spritesheet -from $x $y [expr {$x+$width}] [expr {$y+$height}]")
        new = ("set _t1 [image create photo -width $width -height $height]\n"
               "      $_t1 copy spritesheet -from $x $y [expr {$x+$width}] [expr {$y+$height}]\n"
               f"      set _t2 [image create photo]\n      $_t2 copy $_t1 -zoom {zoom}\n"
               "      set I($name) [image create photo]\n"
               f"      $I($name) copy $_t2 -subsample {sub}\n"
               "      image delete $_t1 $_t2")
        if old not in tcl:
            return None  # versão diferente do sv_ttk: não arrisca
        tcl = tcl.replace(old, new)
        tcl = re.sub(r"(-(?:border|padding|width|height|borderwidth|sashthickness)\s+)(\{[\d\s]+\}|\d+)",
                     mul, tcl)
        with open(path, "w", encoding="utf-8") as fh:
            fh.write(tcl)
    return root_dir


class ThemeManager:
    """Tema escuro/claro no estilo Windows 11. Usa o 'sv_ttk' (Sun Valley) se estiver instalado
    (pip install sv-ttk); senão usa um tema próprio baseado no 'clam'."""

    def __init__(self, root, mode: str = "system"):
        from tkinter import ttk
        self.root = root
        self.style = ttk.Style(root)
        self.mode = mode
        self.dark = None
        self.accent = windows_accent_color()
        self.pal = PALETTES["dark"]
        self._tk_widgets: list = []
        self._combos: list = []
        # Escala: DPI da tela (ex.: 200% = 2.0) e "Tamanho do texto" da Acessibilidade.
        self.dpi_scale = max(1.0, root.winfo_fpixels("1i") / 96.0)
        self.text_scale = windows_text_scale()
        self.family = "Segoe UI" if os.name == "nt" else "DejaVu Sans"
        self.font = self.f(10)
        self.mono = ("Consolas" if os.name == "nt" else "DejaVu Sans Mono", self.fs(9))
        try:
            import sv_ttk
            self.sv = sv_ttk
            self._load_sv_scaled()
        except Exception:  # noqa: BLE001
            self.sv = None
        self._scale_fonts()

    # tamanhos em pontos: o Tk já converte pela DPI; aqui só entra o "Tamanho do texto"
    def fs(self, size: int) -> int:
        return max(6, round(size * self.text_scale))

    def f(self, size: int, *style):
        return (self.family, self.fs(size), *style)

    def px(self, n: float) -> int:
        """Medida em pixels ajustada à escala da tela."""
        return max(1, round(n * self.dpi_scale))

    def _load_sv_scaled(self):
        factor = round(self.dpi_scale * 4) / 4  # múltiplos de 25%
        if factor <= 1.0 or "sun-valley-dark" in self.style.theme_names():
            return
        folder = _scaled_sv_ttk_dir(self.sv, factor)
        if folder:
            self.root.tk.call("source", os.path.join(folder, "sv.tcl"))
            self.root._sv_ttk_loaded = True  # avisa o sv_ttk que o tema já foi carregado
            log.debug("Tema Sun Valley ampliado para %.0f%%.", factor * 100)

    def _scale_fonts(self):
        """Fontes definidas em pixels (o sv_ttk usa assim) passam a seguir a escala do Windows."""
        import tkinter.font as tkfont
        if self.sv is not None and "sun-valley-dark" not in self.style.theme_names():
            self.sv.set_theme("dark")  # carrega o tema (e cria as fontes SunValley*)
        for name in tkfont.names(self.root):
            try:
                fnt = tkfont.nametofont(name, root=self.root)
                size = int(fnt.cget("size"))
            except Exception:  # noqa: BLE001
                continue
            if size < 0:   # pixels
                fnt.configure(size=-max(8, round(-size * self.dpi_scale * self.text_scale)))
            elif size > 0 and self.text_scale != 1.0:
                fnt.configure(size=self.fs(size))

    # ---- registro de widgets "tk" clássicos (Text/Listbox), que o ttk não pinta ----
    def add(self, widget, kind: str = "field"):
        self._tk_widgets.append((widget, kind))
        if self.dark is not None:
            self._paint(widget, kind)
        return widget

    def add_combo(self, combo):
        self._combos.append(combo)
        return combo

    def _paint(self, w, kind):
        p = self.pal
        if kind == "canvas":
            bg = self.style.lookup("TFrame", "background") or p["bg"]
            w.configure(background=bg, highlightthickness=0, borderwidth=0)
            return
        if kind == "log":
            w.configure(background=p["log_bg"], foreground=p["log_fg"], insertbackground=p["log_fg"],
                        selectbackground=self.accent, selectforeground="#ffffff",
                        highlightthickness=1, highlightbackground=p["border"], highlightcolor=p["border"])
            w.tag_config("warn", foreground=p["warn"])
            w.tag_config("error", foreground=p["error"])
            w.tag_config("debug", foreground=p["debug"])
            w.tag_config("ok", foreground=p["ok"])
        else:
            opts = dict(font=self.font, background=p["field"], foreground=p["fg"], selectbackground=self.accent,
                        selectforeground="#ffffff", highlightthickness=1, highlightbackground=p["border"],
                        highlightcolor=self.accent, relief="flat", borderwidth=0)
            if kind == "text":
                opts["insertbackground"] = p["fg"]
            w.configure(**opts)

    def _paint_combo_popdown(self, combo):
        p = self.pal
        try:
            pop = self.root.tk.eval(f"ttk::combobox::PopdownWindow {combo}")
            self.root.tk.call(f"{pop}.f.l", "configure", "-background", p["field"], "-foreground", p["fg"],
                              "-selectbackground", self.accent, "-selectforeground", "#ffffff")
        except Exception:  # noqa: BLE001
            pass

    def resolved_dark(self) -> bool:
        return windows_prefers_dark() if self.mode == "system" else self.mode == "dark"

    def apply(self, force: bool = False):
        dark = self.resolved_dark()
        accent = windows_accent_color()
        if not force and dark == self.dark and accent == self.accent:
            return
        self.dark, self.accent = dark, accent
        self.pal = p = PALETTES["dark" if dark else "light"]

        if self.sv is not None:
            self.sv.set_theme("dark" if dark else "light")
        else:
            self._apply_clam(p)

        self._finish()
        # o sv_ttk/tk_setPalette repinta tudo depois do evento <<ThemeChanged>>; reaplica por cima
        self.root.after(80, self._finish)
        self.set_titlebar(dark)

    def _finish(self):
        p, accent, st = self.pal, self.accent, self.style
        # estilos próprios (valem nos dois casos)
        st.configure("Status.TLabel", font=self.f(11, "bold"), foreground=p["fg"])
        st.configure("Hint.TLabel", font=self.f(9), foreground=p["muted"])
        st.configure("Footer.TLabel", font=self.f(9), foreground=p["muted"])
        for name, color in (("Dot", p["muted"]), ("DotOk", p["ok"]), ("DotWait", p["warn"])):
            st.configure(f"{name}.TLabel", font=self.f(14), foreground=color)
        self._reset_ttk_overrides(self.root)
        if self.sv is None:
            st.configure("Accent.TButton", background=accent, foreground="#ffffff", bordercolor=accent,
                         focuscolor=accent, padding=(self.px(14), self.px(6)))
            st.map("Accent.TButton", background=[("pressed", _mix(accent, "#000000", .25)),
                                                 ("active", _mix(accent, "#ffffff", .12))],
                   foreground=[("disabled", p["disabled"])])

        self.root.configure(background=p["bg"])
        for w, kind in self._tk_widgets:
            try:
                self._paint(w, kind)
            except Exception:  # noqa: BLE001
                pass
        for c in self._combos:
            self._paint_combo_popdown(c)
        self.root.option_add("*TCombobox*Listbox.background", p["field"])
        self.root.option_add("*TCombobox*Listbox.foreground", p["fg"])
        self.root.option_add("*TCombobox*Listbox.selectBackground", accent)

    def _reset_ttk_overrides(self, widget):
        """O tk_setPalette (usado pelo sv_ttk) grava cor/fonte direto nos widgets ttk,
        o que anula os estilos. Limpa isso para os estilos valerem."""
        for child in widget.winfo_children():
            if child.winfo_class().startswith("T"):
                for opt in ("foreground", "background"):
                    try:
                        if child.cget(opt):
                            child.configure(**{opt: ""})
                    except Exception:  # noqa: BLE001
                        pass
            self._reset_ttk_overrides(child)

    def _apply_clam(self, p):
        st = self.style
        st.theme_use("clam")
        acc = self.accent
        st.configure(".", background=p["bg"], foreground=p["fg"], fieldbackground=p["field"],
                     bordercolor=p["border"], lightcolor=p["bg"], darkcolor=p["bg"], troughcolor=p["surface"],
                     selectbackground=acc, selectforeground="#ffffff", insertcolor=p["fg"],
                     focuscolor=acc, font=self.font)
        st.map(".", foreground=[("disabled", p["disabled"])])
        st.configure("TFrame", background=p["bg"])
        st.configure("TLabel", background=p["bg"], foreground=p["fg"])
        st.configure("TLabelframe", background=p["bg"], bordercolor=p["border"], relief="solid", borderwidth=1)
        st.configure("TLabelframe.Label", background=p["bg"], foreground=p["muted"], font=self.f(9, "bold"))
        st.configure("TButton", background=p["surface"], foreground=p["fg"], bordercolor=p["border"],
                     lightcolor=p["surface"], darkcolor=p["surface"], padding=(self.px(12), self.px(5)), relief="flat")
        st.map("TButton", background=[("pressed", p["border"]), ("active", p["hover"])],
               bordercolor=[("focus", acc)])
        for w in ("TEntry", "TSpinbox", "TCombobox"):
            st.configure(w, fieldbackground=p["field"], foreground=p["fg"], bordercolor=p["border"],
                         lightcolor=p["field"], darkcolor=p["field"], insertcolor=p["fg"], padding=self.px(4),
                         arrowcolor=p["muted"], background=p["surface"], arrowsize=self.px(12))
            st.map(w, bordercolor=[("focus", acc)], lightcolor=[("focus", acc)],
                   fieldbackground=[("readonly", p["field"]), ("disabled", p["bg"])],
                   foreground=[("disabled", p["disabled"])],
                   arrowcolor=[("active", p["fg"])], background=[("active", p["hover"])])
        for w in ("TCheckbutton", "TRadiobutton"):
            st.configure(w, background=p["bg"], foreground=p["fg"], indicatorbackground=p["field"],
                         indicatorforeground="#ffffff", upperbordercolor=p["border"], lowerbordercolor=p["border"],
                         indicatorsize=self.px(13), indicatormargin=(0, 0, self.px(6), 0))
            st.map(w, background=[("active", p["bg"])],
                   indicatorbackground=[("selected", acc), ("active", p["hover"])])
        st.configure("TNotebook", background=p["bg"], bordercolor=p["border"], tabmargins=(0, 4, 0, 0))
        st.configure("TNotebook.Tab", background=p["bg"], foreground=p["muted"], bordercolor=p["border"],
                     lightcolor=p["bg"], padding=(self.px(16), self.px(6)))
        st.map("TNotebook.Tab", background=[("selected", p["surface"]), ("active", p["hover"])],
               foreground=[("selected", p["fg"])], lightcolor=[("selected", acc)])
        st.configure("Horizontal.TScale", background=acc, troughcolor=p["border"], bordercolor=p["bg"],
                     lightcolor=acc, darkcolor=acc, sliderthickness=self.px(14), sliderlength=self.px(28),
                     gripcount=0)
        st.configure("Vertical.TScrollbar", background=p["surface"], troughcolor=p["bg"], bordercolor=p["bg"],
                     arrowcolor=p["muted"], lightcolor=p["surface"], darkcolor=p["surface"], gripcount=0,
                     arrowsize=self.px(14))
        st.map("Vertical.TScrollbar", background=[("active", p["hover"])])
        st.configure("TPanedwindow", background=p["bg"])
        st.configure("Sash", sashthickness=self.px(6), background=p["bg"], bordercolor=p["bg"],
                     lightcolor=p["bg"], darkcolor=p["bg"])
        st.configure("TSeparator", background=p["border"])

    def set_titlebar(self, dark: bool):
        """Barra de título escura no Windows 10/11 (DWMWA_USE_IMMERSIVE_DARK_MODE)."""
        if os.name != "nt":
            return
        try:
            import ctypes
            self.root.update_idletasks()
            hwnd = ctypes.windll.user32.GetParent(self.root.winfo_id())
            value = ctypes.c_int(1 if dark else 0)
            for attr in (20, 19):
                if ctypes.windll.dwmapi.DwmSetWindowAttribute(hwnd, attr, ctypes.byref(value),
                                                              ctypes.sizeof(value)) == 0:
                    break
            # força o Windows a redesenhar a barra de título
            w, h = self.root.winfo_width(), self.root.winfo_height()
            self.root.geometry(f"{w + 1}x{h}")
            self.root.after(10, lambda: self.root.geometry(f"{w}x{h}"))
        except Exception:  # noqa: BLE001
            pass

    def watch(self, interval_ms: int = 2000):
        """Acompanha mudanças do tema do Windows enquanto o programa está aberto."""
        if self.mode == "system":
            self.apply()
        self.root.after(interval_ms, self.watch, interval_ms)


class ScrollFrame:
    """Área com barra de rolagem vertical: o conteúdo nunca fica cortado,
    mesmo com escala de tela (DPI) alta ou janela pequena."""

    def __init__(self, parent, theme, padding=12):
        from tkinter import ttk
        import tkinter as tk
        self.outer = ttk.Frame(parent)
        self.canvas = theme.add(tk.Canvas(self.outer, highlightthickness=0, borderwidth=0), "canvas")
        self.vbar = ttk.Scrollbar(self.outer, orient="vertical", command=self.canvas.yview)
        self.canvas.configure(yscrollcommand=self.vbar.set)
        self.canvas.pack(side="left", fill="both", expand=True)
        self.inner = ttk.Frame(self.canvas, padding=theme.px(padding))
        self._win = self.canvas.create_window(0, 0, window=self.inner, anchor="nw")
        self._bar_visible = False
        self.inner.bind("<Configure>", lambda e: self._update())
        self.canvas.bind("<Configure>", self._on_canvas)
        self.canvas.bind("<Enter>", lambda e: self.canvas.bind_all("<MouseWheel>", self._wheel))
        self.canvas.bind("<Leave>", lambda e: self.canvas.unbind_all("<MouseWheel>"))
        self.canvas.bind_all("<Button-4>", lambda e: self._scroll_if_inside(e, -1), add="+")
        self.canvas.bind_all("<Button-5>", lambda e: self._scroll_if_inside(e, 1), add="+")

    def _on_canvas(self, event):
        self.canvas.itemconfigure(self._win, width=event.width)
        self._update()

    def _needs_scroll(self) -> bool:
        return self.inner.winfo_reqheight() > self.canvas.winfo_height() + 1

    def _update(self):
        h = max(self.inner.winfo_reqheight(), self.canvas.winfo_height())
        self.canvas.configure(scrollregion=(0, 0, self.canvas.winfo_width(), h))
        need = self._needs_scroll()
        if need and not self._bar_visible:
            self.vbar.pack(side="right", fill="y", before=self.canvas)
            self._bar_visible = True
        elif not need and self._bar_visible:
            self.vbar.pack_forget()
            self.canvas.yview_moveto(0)
            self._bar_visible = False
        # faz o conteúdo crescer na altura quando sobra espaço (para a caixa de texto esticar)
        self.canvas.itemconfigure(self._win, height=h)

    def _wheel(self, event):
        if self._needs_scroll():
            self.canvas.yview_scroll(int(-event.delta / 120) or (-1 if event.delta > 0 else 1), "units")

    def _scroll_if_inside(self, event, step):
        w = event.widget
        while w is not None:
            if w is self.canvas:
                if self._needs_scroll():
                    self.canvas.yview_scroll(step, "units")
                return
            w = getattr(w, "master", None)


# =============================================================================
# Interface gráfica (tkinter)
# =============================================================================
def run_gui(args) -> int:
    import tkinter as tk
    from tkinter import messagebox, ttk

    log_queue: queue.Queue = queue.Queue()
    setup_logging(log_queue)

    settings = load_settings()
    settings_lock = threading.Lock()

    def get_settings() -> Settings:
        with settings_lock:
            return copy.deepcopy(settings)

    port = args.port or settings.default_port
    mode = args.mode
    client = OpenAIClient()
    speller = Speller()
    bot = ChatBot(get_settings, client, speller)
    exit_code = {"value": 0}

    if os.name == "nt":  # texto nítido em telas com escala 125%/150%
        try:
            import ctypes
            ctypes.windll.shcore.SetProcessDpiAwareness(1)
        except Exception:  # noqa: BLE001
            pass
    root = tk.Tk()
    root.title(f"ChatBot {'IMS' if mode == 'ims' else 'Local'} — porta {port}")
    scale = max(1.0, root.winfo_fpixels("1i") / 96.0)
    win_w = min(int(900 * scale), root.winfo_screenwidth() - 40)
    win_h = min(int(820 * scale), root.winfo_screenheight() - 80)
    root.geometry(f"{win_w}x{win_h}")
    root.minsize(int(640 * scale), int(520 * scale))
    icon = os.path.join(getattr(sys, "_MEIPASS", BASE_DIR), "ChatBotServer.ico")
    if os.path.isfile(icon):
        try:
            root.iconbitmap(icon)
        except tk.TclError:
            pass

    theme = ThemeManager(root, settings.theme)
    P = theme.px  # medidas em pixels acompanham a escala da tela
    theme.apply(force=True)
    default_font = theme.font

    # ---------- variáveis ----------
    v = {
        "model": tk.StringVar(value=settings.model),
        "api_key": tk.StringVar(value=settings.api_key),
        "bot_name": tk.StringVar(value=settings.bot_name),
        "temperature": tk.DoubleVar(value=settings.temperature),
        "frequency_penalty": tk.DoubleVar(value=settings.frequency_penalty),
        "presence_penalty": tk.DoubleVar(value=settings.presence_penalty),
        "send_sampling": tk.BooleanVar(value=settings.send_sampling),
        "reasoning_effort": tk.StringVar(value=settings.reasoning_effort),
        "max_chars": tk.IntVar(value=settings.max_chars),
        "max_history": tk.IntVar(value=settings.max_history),
        "max_tokens": tk.IntVar(value=settings.max_tokens),
        "spell_count": tk.IntVar(value=settings.spell_count),
        "cooldown": tk.IntVar(value=settings.cooldown),
        "timeout": tk.IntVar(value=settings.timeout),
        "filter_mode": tk.StringVar(value=settings.filter_mode),
        "silence": tk.BooleanVar(value=settings.silence),
        "casual_lowercase": tk.BooleanVar(value=settings.casual_lowercase),
        "close_on_disconnect": tk.BooleanVar(value=settings.close_on_disconnect),
    }
    status_var = tk.StringVar(value="Iniciando...")

    # ---------- barra superior ----------
    top = ttk.Frame(root, padding=(P(14), P(10), P(14), P(6)))
    top.pack(fill="x")
    status_dot = ttk.Label(top, text="●", style="Dot.TLabel")
    status_dot.pack(side="left", padx=(P(0), P(6)))
    ttk.Label(top, textvariable=status_var, style="Status.TLabel").pack(side="left")

    def apply_live(*_):
        with settings_lock:
            settings.silence = v["silence"].get()
            settings.filter_mode = v["filter_mode"].get()
            settings.close_on_disconnect = v["close_on_disconnect"].get()

    ttk.Checkbutton(top, text="Silêncio (não responder)", variable=v["silence"],
                    command=apply_live).pack(side="right", padx=P(4))

    paned = ttk.PanedWindow(root, orient="vertical")
    paned.pack(fill="both", expand=True, padx=P(14), pady=(P(0), P(8)))
    nb = ttk.Notebook(paned)
    paned.add(nb, weight=5)

    # ---------- aba Modelo ----------
    sf_model = ScrollFrame(nb, theme)
    nb.add(sf_model.outer, text="  Modelo  ")
    tab = sf_model.inner
    tab.columnconfigure(1, weight=1)
    r = 0

    ttk.Label(tab, text="API Key:").grid(row=r, column=0, sticky="w", pady=P(4))
    key_entry = ttk.Entry(tab, textvariable=v["api_key"], show="•")
    key_entry.grid(row=r, column=1, sticky="ew", pady=P(4))
    show_key = tk.BooleanVar(value=False)
    ttk.Checkbutton(tab, text="mostrar", variable=show_key,
                    command=lambda: key_entry.config(show="" if show_key.get() else "•")
                    ).grid(row=r, column=2, padx=P(6))
    r += 1

    ttk.Label(tab, text="Modelo:").grid(row=r, column=0, sticky="w", pady=P(4))
    model_box = theme.add_combo(ttk.Combobox(tab, textvariable=v["model"], values=DEFAULT_MODELS))
    model_box.grid(row=r, column=1, sticky="ew", pady=P(4))
    mbtns = ttk.Frame(tab)
    mbtns.grid(row=r, column=2, padx=P(6))
    r += 1
    ttk.Label(tab, text="Digite qualquer modelo novo ou clique em 'Listar' para buscar os da sua conta.",
              style="Hint.TLabel").grid(row=r, column=1, columnspan=2, sticky="w")
    r += 1

    ttk.Label(tab, text="Nome do bot:").grid(row=r, column=0, sticky="w", pady=P(4))
    name_entry = ttk.Entry(tab, textvariable=v["bot_name"])
    name_entry.grid(row=r, column=1, sticky="ew", pady=P(4))
    if mode == "ims":
        name_entry.state(["disabled"])
        ttk.Label(tab, text="(não usado no modo IMS)", style="Hint.TLabel").grid(row=r, column=2, sticky="w")
    r += 1

    ttk.Label(tab, text="Instruções\n(papel do bot):").grid(row=r, column=0, sticky="nw", pady=P(4))
    role_text = theme.add(tk.Text(tab, height=6, wrap="word", font=default_font, padx=P(8), pady=P(6)), "text")
    role_text.insert("1.0", settings.role_text)
    role_text.grid(row=r, column=1, columnspan=2, sticky="nsew", pady=P(4))
    tab.rowconfigure(r, weight=1)
    r += 1

    ttk.Label(tab, text="Reasoning effort:").grid(row=r, column=0, sticky="w", pady=P(4))
    theme.add_combo(ttk.Combobox(tab, textvariable=v["reasoning_effort"], values=REASONING_CHOICES,
                                 state="readonly", width=16)).grid(row=r, column=1, sticky="w", pady=P(4))
    r += 1
    ttk.Label(tab, text="Para modelos com raciocínio (GPT-5…). 'none'/'minimal' = respostas mais rápidas e baratas.",
              style="Hint.TLabel", wraplength=P(560), justify="left").grid(row=r, column=1, columnspan=2, sticky="w")
    r += 1

    # ---------- aba Ajustes ----------
    sf_adj = ScrollFrame(nb, theme)
    nb.add(sf_adj.outer, text="  Ajustes  ")
    atab = sf_adj.inner
    atab.columnconfigure(0, weight=1)

    sliders = ttk.LabelFrame(atab, text=" Amostragem ", padding=P(10))
    sliders.grid(row=0, column=0, sticky="ew", pady=(P(0), P(10)))
    sliders.columnconfigure(1, weight=1)

    def add_slider(row, label, key, lo, hi):
        ttk.Label(sliders, text=label).grid(row=row, column=0, sticky="w", padx=(P(0), P(10)))
        val_lbl = ttk.Label(sliders, width=5, anchor="e")
        val_lbl.grid(row=row, column=2)

        def on_move(_=None):
            v[key].set(round(v[key].get(), 1))
            val_lbl.config(text=f"{v[key].get():.1f}")
        ttk.Scale(sliders, from_=lo, to=hi, variable=v[key], command=on_move).grid(
            row=row, column=1, sticky="ew", padx=P(8), pady=P(4))
        on_move()

    add_slider(0, "Temperature", "temperature", 0.0, 2.0)
    add_slider(1, "Freq. Penalty", "frequency_penalty", -2.0, 2.0)
    add_slider(2, "Pre. Penalty", "presence_penalty", -2.0, 2.0)
    ttk.Checkbutton(sliders, text="Enviar esses valores", variable=v["send_sampling"]).grid(
        row=3, column=0, columnspan=3, sticky="w", pady=(P(6), P(0)))
    ttk.Label(sliders, text="Se o modelo não aceitar algum deles, ele é removido automaticamente.",
              style="Hint.TLabel").grid(row=4, column=0, columnspan=3, sticky="w")

    nums = ttk.LabelFrame(atab, text=" Limites ", padding=P(10))
    nums.grid(row=1, column=0, sticky="ew", pady=(P(0), P(10)))
    nums.columnconfigure(2, weight=1)
    spec = [("Max Tokens", "max_tokens", 16, 200000, "Tokens máximos da resposta"),
            ("Max Chars", "max_chars", 16, 4096, "Respostas maiores são descartadas"),
            ("Max History", "max_history", 1, 100, "Mensagens lembradas por pessoa"),
            ("Spell Count", "spell_count", 0, 50, "Mínimo de palavras em inglês para responder"),
            ("Cooldown (s)", "cooldown", 0, 60, "Pausa depois de responder (modo local)"),
            ("Timeout (s)", "timeout", 5, 300, "Tempo máximo esperando a API")]
    for i, (lbl, key, lo, hi, hint) in enumerate(spec):
        ttk.Label(nums, text=lbl + ":").grid(row=i, column=0, sticky="w", padx=(P(0), P(10)), pady=P(3))
        ttk.Spinbox(nums, from_=lo, to=hi, textvariable=v[key], width=10).grid(
            row=i, column=1, sticky="w", pady=P(3))
        ttk.Label(nums, text=hint, style="Hint.TLabel").grid(row=i, column=2, sticky="w", padx=(P(14), P(0)))

    opts = ttk.LabelFrame(atab, text=" Opções ", padding=P(10))
    opts.grid(row=2, column=0, sticky="ew")
    ttk.Checkbutton(opts, text="Primeira letra minúscula (estilo casual)",
                    variable=v["casual_lowercase"]).pack(anchor="w", pady=P(2))
    ttk.Checkbutton(opts, text="Fechar quando o viewer desconectar", variable=v["close_on_disconnect"],
                    command=apply_live).pack(anchor="w", pady=P(2))

    # ---------- aba Filtros ----------
    ftab = ttk.Frame(nb, padding=P(12))
    nb.add(ftab, text="  Filtros  ")
    modes = ttk.LabelFrame(ftab, text=" Quem o bot responde ", padding=P(8))
    modes.pack(fill="x")
    for text, val in (("Todos, exceto a Block List", "block"),
                      ("Somente a White List", "white"),
                      ("Todos (sem filtro)", "off")):
        ttk.Radiobutton(modes, text=text, value=val, variable=v["filter_mode"],
                        command=apply_live).pack(side="left", padx=P(8))

    lists = ttk.Frame(ftab)
    lists.pack(fill="both", expand=True, pady=P(8))
    lists.columnconfigure((0, 1), weight=1)
    lists.rowconfigure(0, weight=1)

    def make_list(col, title, attr):
        frame = ttk.LabelFrame(lists, text=f" {title} ", padding=P(8))
        frame.grid(row=0, column=col, sticky="nsew", padx=P(4))
        lb = theme.add(tk.Listbox(frame, height=10, activestyle="none"), "list")
        lb.pack(fill="both", expand=True)
        for item in getattr(settings, attr):
            lb.insert("end", item)
        row = ttk.Frame(frame)
        row.pack(fill="x", pady=(P(6), P(0)))
        ent = ttk.Entry(row)
        ent.pack(side="left", fill="x", expand=True)

        def sync():
            with settings_lock:
                setattr(settings, attr, list(lb.get(0, "end")))
            save_settings(get_settings())

        def add(_=None):
            val = ent.get().strip().lower()
            if val and val not in lb.get(0, "end"):
                lb.insert("end", val)
                sync()
            ent.delete(0, "end")

        def remove():
            for idx in reversed(lb.curselection()):
                lb.delete(idx)
            sync()
        ent.bind("<Return>", add)
        ttk.Button(row, text="Adicionar", command=add).pack(side="left", padx=P(4))
        ttk.Button(row, text="Remover", command=remove).pack(side="left")

    make_list(0, "Block List (ID do avatar)", "block_list")
    make_list(1, "White List (ID do avatar)", "white_list")
    ttk.Label(ftab, text="Use o senderId (UUID do avatar). As listas são salvas na hora.",
              style="Hint.TLabel").pack(anchor="w")

    # ---------- aba Teste ----------
    ttab = ttk.Frame(nb, padding=P(12))
    nb.add(ttab, text="  Testar  ")
    ttab.columnconfigure(1, weight=1)
    t_name = tk.StringVar(value="Tester Resident")
    t_msg = tk.StringVar(value=(f"{settings.bot_name}, hello how are you doing today" if mode != "ims"
                                else "hello how are you doing today"))
    ttk.Label(ttab, text="Remetente:").grid(row=0, column=0, sticky="w", pady=P(4))
    ttk.Entry(ttab, textvariable=t_name).grid(row=0, column=1, sticky="ew", pady=P(4))
    ttk.Label(ttab, text="Mensagem:").grid(row=1, column=0, sticky="w", pady=P(4))
    t_entry = ttk.Entry(ttab, textvariable=t_msg)
    t_entry.grid(row=1, column=1, sticky="ew", pady=P(4))
    t_out = theme.add(tk.Text(ttab, height=6, wrap="word", font=default_font, padx=P(8), pady=P(6),
                              state="disabled"), "text")
    t_out.grid(row=3, column=0, columnspan=3, sticky="nsew", pady=P(8))
    ttab.rowconfigure(3, weight=1)
    ttk.Label(ttab, text="Simula uma mensagem do Second Life usando as configurações atuais (salve antes). "
                         "Nada é enviado ao viewer.", style="Hint.TLabel").grid(row=2, column=1, sticky="w")

    def set_test_output(text):
        t_out.config(state="normal")
        t_out.delete("1.0", "end")
        t_out.insert("1.0", text)
        t_out.config(state="disabled")

    def run_test(_=None):
        info = {"senderId": "tester-" + api_name(t_name.get()).lower(), "senderName": t_name.get(),
                "message": t_msg.get(), "sessionId": "test", "userId": "test", "chatType": 0}
        set_test_output("Pensando...")

        def work():
            try:
                reply, reason = bot.handle(info, mode)
                text = reply if reply else f"(sem resposta: {reason})"
            except Exception as exc:  # noqa: BLE001
                text = f"Erro: {exc}"
            root.after(0, set_test_output, text)
        threading.Thread(target=work, daemon=True).start()

    t_entry.bind("<Return>", run_test)
    ttk.Button(ttab, text="Enviar", command=run_test).grid(row=1, column=2, padx=P(6))

    # ---------- log ----------
    log_frame = ttk.LabelFrame(paned, text=" Log ", padding=P(4))
    paned.add(log_frame, weight=1)
    log_box = theme.add(tk.Text(log_frame, height=5, wrap="word", font=theme.mono, state="disabled",
                                relief="flat", borderwidth=0, padx=P(8), pady=P(6)), "log")
    log_scroll = ttk.Scrollbar(log_frame, orient="vertical", command=log_box.yview)
    log_box.configure(yscrollcommand=log_scroll.set)
    log_scroll.pack(side="right", fill="y")
    log_box.pack(side="left", fill="both", expand=True)

    def pump_log():
        try:
            while True:
                level, text = log_queue.get_nowait()
                tag = "error" if level >= logging.ERROR else "warn" if level >= logging.WARNING else \
                      "debug" if level < logging.INFO else "ok" if text.split("  ", 1)[-1].startswith("→") else ""
                log_box.config(state="normal")
                log_box.insert("end", text + "\n", tag)
                if int(log_box.index("end-1c").split(".")[0]) > 2000:
                    log_box.delete("1.0", "500.0")
                log_box.see("end")
                log_box.config(state="disabled")
        except queue.Empty:
            pass
        root.after(150, pump_log)

    # ---------- botões inferiores ----------
    bottom = ttk.Frame(root, padding=(P(14), P(0), P(14), P(12)))
    bottom.pack(fill="x", side="bottom", before=paned)

    def collect() -> Settings | None:
        try:
            new = get_settings()
            new.model = v["model"].get().strip()
            new.api_key = v["api_key"].get().strip()
            new.bot_name = v["bot_name"].get().strip()
            new.role_text = role_text.get("1.0", "end").strip()
            for k in ("temperature", "frequency_penalty", "presence_penalty"):
                setattr(new, k, round(float(v[k].get()), 1))
            for k in ("max_chars", "max_history", "max_tokens", "spell_count", "cooldown", "timeout"):
                setattr(new, k, int(v[k].get()))
            for k in ("send_sampling", "casual_lowercase", "close_on_disconnect", "silence"):
                setattr(new, k, bool(v[k].get()))
            new.reasoning_effort = v["reasoning_effort"].get()
            new.filter_mode = v["filter_mode"].get()
        except (tk.TclError, ValueError) as exc:
            messagebox.showerror(APP_NAME, f"Valor inválido: {exc}")
            return None
        if not new.model:
            messagebox.showerror(APP_NAME, "Informe o modelo.")
            return None
        return new

    def save(_=None):
        new = collect()
        if new is None:
            return
        with settings_lock:
            for f in fields(Settings):
                setattr(settings, f.name, getattr(new, f.name))
        try:
            save_settings(new)
            log.info("Configurações salvas (modelo %s).", new.model)
            status_tmp = status_var.get()
            status_var.set("✔ Configurações salvas")
            root.after(1800, lambda: status_var.set(status_tmp))
        except OSError as exc:
            messagebox.showerror(APP_NAME, f"Não consegui salvar: {exc}")

    def list_models():
        key = v["api_key"].get().strip()
        if not key:
            messagebox.showwarning(APP_NAME, "Informe a API key primeiro.")
            return
        log.info("Buscando modelos da sua conta...")

        def work():
            try:
                models = client.list_models(key)
                root.after(0, lambda: model_box.config(values=models or DEFAULT_MODELS))
                log.info("%d modelos encontrados. Abra a lista de Modelo para escolher.", len(models))
            except ApiError as exc:
                log.error("Não consegui listar modelos: %s", exc)
        threading.Thread(target=work, daemon=True).start()

    def test_key():
        new = collect()
        if new is None:
            return
        log.info("Testando %s...", new.model)

        def work():
            try:
                t0 = time.time()
                out = client.chat(new, [{"role": "user", "content": "Reply with just: OK"}])
                log.info("API OK em %.1fs. Resposta: %r", time.time() - t0, out)
            except ApiError as exc:
                log.error("Teste falhou: %s", exc)
        threading.Thread(target=work, daemon=True).start()

    ttk.Button(mbtns, text="Listar", command=list_models).pack(side="left")
    ttk.Button(mbtns, text="Testar", command=test_key).pack(side="left", padx=(P(4), P(0)))
    ttk.Button(bottom, text="Salvar", command=save, style="Accent.TButton").pack(side="right")
    ttk.Button(bottom, text="Limpar histórico", command=lambda: (bot.clear_history(),
               log.info("Histórico de conversas apagado."))).pack(side="right", padx=P(6))
    theme_names = {"Tema do sistema": "system", "Escuro": "dark", "Claro": "light"}
    theme_var = tk.StringVar(value=next(k for k, val in theme_names.items() if val == settings.theme)
                             if settings.theme in theme_names.values() else "Tema do sistema")

    def change_theme(_=None):
        theme.mode = theme_names[theme_var.get()]
        with settings_lock:
            settings.theme = theme.mode
        theme.apply(force=True)
        try:
            save_settings(get_settings())
        except OSError:
            pass
    ttk.Label(bottom, text="Tema:").pack(side="left")
    theme_box = theme.add_combo(ttk.Combobox(bottom, textvariable=theme_var, values=list(theme_names),
                                             state="readonly", width=16))
    theme_box.pack(side="left", padx=(P(6), P(14)))
    theme_box.bind("<<ComboboxSelected>>", change_theme)
    ttk.Label(bottom, text=f"v{APP_VERSION} • modo {mode}", style="Footer.TLabel").pack(side="left")
    root.bind("<Control-s>", save)

    # ---------- servidor ----------
    def on_status(text):
        def upd():
            status_var.set(text)
            status_dot.configure(style="DotOk.TLabel" if text.startswith("Conectado") else
                                 "DotWait.TLabel" if text.startswith("Aguardando") else "Dot.TLabel")
        root.after(0, upd)

    closing = {"flag": False}

    def on_finished(code):
        exit_code["value"] = code
        if closing["flag"]:
            return
        if code != 0:
            root.after(0, lambda: messagebox.showerror(APP_NAME, "O servidor parou com erro. Veja o Log."))
        elif get_settings().close_on_disconnect:
            root.after(0, shutdown)

    server = ChatServer(args.host, port, mode, bot, get_settings, on_status, on_finished)

    def shutdown():
        closing["flag"] = True
        server.stop()
        server.join(timeout=3)
        root.destroy()

    root.protocol("WM_DELETE_WINDOW", shutdown)
    if not settings.api_key:
        log.warning("Nenhuma API key configurada: preencha na aba Modelo e clique em Salvar.")
    log.info("%s v%s iniciado. Configuração: %s", APP_NAME, APP_VERSION, CONFIG_PATH)
    try:
        server.start()
    except Exception as exc:  # noqa: BLE001
        log.error("Falha ao iniciar servidor: %s", exc)
    theme.apply(force=True)
    theme.watch()
    pump_log()
    root.mainloop()
    return exit_code["value"]


# =============================================================================
# Modo sem janela (útil para testes)
# =============================================================================
def run_headless(args) -> int:
    setup_logging(None)
    settings = load_settings()
    lock = threading.Lock()

    def get_settings():
        with lock:
            return copy.deepcopy(settings)
    bot = ChatBot(get_settings, OpenAIClient(), Speller())
    done = threading.Event()
    result = {"code": 0}

    def finished(code):
        result["code"] = code
        done.set()
    server = ChatServer(args.host, args.port or settings.default_port, args.mode, bot, get_settings,
                        lambda t: log.info("[status] %s", t), finished)
    server.start()
    try:
        while not done.wait(0.5):
            pass
    except KeyboardInterrupt:
        server.stop()
    return result["code"]


def parse_args(argv):
    p = argparse.ArgumentParser(description=APP_NAME)
    p.add_argument("-port", "--port", type=int, default=0, help="porta TCP (enviada pelo viewer)")
    p.add_argument("-mode", "--mode", default="local", type=str.lower, choices=["local", "ims"])
    p.add_argument("-host", "--host", default="127.0.0.1",
                   help="interface (padrão 127.0.0.1; use 0.0.0.0 só se o viewer estiver em outra máquina)")
    p.add_argument("--headless", action="store_true", help="sem janela (logs no console)")
    return p.parse_args(argv)


def main() -> int:
    args = parse_args(sys.argv[1:])
    if args.headless:
        return run_headless(args)
    return run_gui(args)


if __name__ == "__main__":
    sys.exit(main())
