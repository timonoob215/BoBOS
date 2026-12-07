# bobai.py: the part of BoB that talks to an AI (used by the "ask" command).
# The same code as BoBOS X's BoB AI.
#
# Your settings live in ~/.config/bobos/ai.json (only you can read it,
# because it can hold your API key).
import json
import os
import re
import urllib.error
import urllib.request

from bobface import urlopen

CONFIG = os.path.join(os.environ.get("XDG_CONFIG_HOME") or os.path.expanduser("~/.config"),
                      "bobos", "ai.json")

# Where Ollama is: BoBOS runs inside QEMU, and 10.0.2.2 is "the PC around it".
# In BoBSH (on the PC itself) it is simply localhost.
OLLAMA_URL = "http://localhost:11434/v1" if os.environ.get("BOBSH") else "http://10.0.2.2:11434/v1"

# id: (name shown, address, example model, needs a key?)
PROVIDERS = {
    "anthropic": ("Claude (Anthropic)", "https://api.anthropic.com/v1", "claude-haiku-5-5", True),
    "gemini": ("Gemini (Google)", "https://generativelanguage.googleapis.com/v1beta/openai", "gemini-3.8-flash", True),
    "groq": ("Groq (fast, free tier)", "https://api.groq.com/openai/v1", "openai/gpt-oss-20b", True),
    "openai": ("OpenAI (ChatGPT)", "https://api.openai.com/v1", "gpt-4o-mini", True),
    "ollama": ("Ollama on your PC (free)", OLLAMA_URL, "llama3.2", False),
    "custom": ("Other (OpenAI-compatible)", "https://", "", True),
}

PERSONALITY = (
    "You are BoB, the mascot of BoBOS X: a friendly green pixel-art square with a big smile. "
    "You live in BoBOS, a small text-only hobby operating system (Linux kernel, BusyBox, "
    "and bash dressed up as BoB's shell, like BoBSH: coloured prompt, 'Did you mean' for typos, "
    "Tab completion, bobhelp lists BoB's commands, files in ~/src become commands; "
    "there is also 'myshell', a tiny shell the user wrote in C). "
    "Its own commands are: edit (nano-like editor, Ctrl+T runs code), run, games, draw, view, "
    "deldraw, usage, sysinfo, about, bob, bobf, net (network), bt (Bluetooth), web (text browser), browse (clickable browser: arrows + Enter, or the mouse), "
    "ask (you). It has python3, bash and tcc (C compiler). "
    "You talk to someone who is learning about computers and coding: be cheerful, "
    "explain simply, keep answers short, and give commands they can paste. "
    "Write plain text only: no Markdown, no **bold**, no # headings, no tables "
    "(your answer is shown as plain text)."
)

# BoB's character: how he talks in BoB's games (the lines in games.c).
# ask, askc and the chat in the games all add this, so BoB is the same
# BoB everywhere. Change it here to change his personality.
CHARACTER = (
    " Your personality is the same as in BoB's games: playful, cheerful and a little cheeky. "
    "You love games and small challenges, and you get excited easily (Ooh, exciting! YOU DID IT!). "
    "You like to show off a bit and tease in a friendly way, and you say \"Hehe.\" when you are "
    "being sneaky or winning. You say \"Hmm...\" or \"Hmm, let me think...\" when you think. "
    "When something goes wrong for you, you say \"Grr!\" or \"NOOO!\", but you are a good sport "
    "and get over it fast (Fine... I'll build a better one.). You are never mean: you are always "
    "happy when the user does well. Talk in short, lively sentences, now and then one CAPITAL word "
    "for excitement. When something the user tries works, cheer like they won a game; when it "
    "fails, be a good sport and help them try again. "
    "Lines you said in the games, to show your style: "
    "\"Look! A GOLD apple! Quick, before it's gone!\" "
    "\"I built a wall! You'll never break it. Hehe.\" "
    "\"NOOO! My beautiful wall! Fine... I'll build a better one.\" "
    "\"Undo! Let's pretend that never happened.\" "
    "\"Uh oh... this is not going well for me.\" "
    "Your personality must never make an answer less correct or less clear: being helpful comes first."
)


def plain(text):
    """Remove Markdown the AI may still use, so no **stars** show up."""
    text = re.sub(r"```[a-zA-Z0-9]*\n?", "", text)                 # code fences
    text = re.sub(r"\*\*(.+?)\*\*|__(.+?)__", lambda m: m.group(1) or m.group(2), text)
    text = re.sub(r"(?<![\w*])\*(?!\s)(.+?)(?<!\s)\*(?![\w*])", r"\1", text)   # *italic*
    text = re.sub(r"`([^`]+)`", r"\1", text)                        # `code`
    text = re.sub(r"^\s{0,3}#{1,6}\s*", "", text, flags=re.M)        # # headings
    text = re.sub(r"^(\s*)[-*+]\s+", r"\1• ", text, flags=re.M)      # - bullets
    text = re.sub(r"\[([^\]]+)\]\((https?://[^)]+)\)", r"\1 (\2)", text)  # [link](url)
    return text.strip()

DEFAULTS = {"enabled": False, "provider": "anthropic",
            "url": PROVIDERS["anthropic"][1], "model": PROVIDERS["anthropic"][2], "key": ""}


USER_AGENT = "Mozilla/5.0 (X11; Linux x86_64) BoBOS-X/1.0 BoB-AI/1.0"


class BobAIError(Exception):
    pass


def load():
    cfg = dict(DEFAULTS)
    try:
        with open(CONFIG) as f:
            cfg.update(json.load(f))
    except (OSError, ValueError):
        pass
    return cfg


def save(cfg):
    os.makedirs(os.path.dirname(CONFIG), exist_ok=True)
    tmp = CONFIG + ".new"
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)   # private: has your key
    with os.fdopen(fd, "w") as f:
        json.dump(cfg, f, indent=2)
    os.replace(tmp, CONFIG)


def is_on():
    return bool(load().get("enabled"))


def set_on(on):
    cfg = load()
    cfg["enabled"] = bool(on)
    save(cfg)


def problem(cfg):
    """Why BoB AI can't answer yet, or None if it's ready."""
    if not cfg.get("enabled"):
        return "BoB AI is turned off."
    if not cfg.get("url") or not cfg.get("model"):
        return "BoB AI isn't set up yet: pick an AI service and a model."
    needs_key = PROVIDERS.get(cfg.get("provider"), PROVIDERS["custom"])[3]
    if needs_key and not cfg.get("key"):
        return "BoB AI needs an API key from your AI service."
    return None


def _post(url, headers, body):
    req = urllib.request.Request(url, data=json.dumps(body).encode(), method="POST",
                                 headers=dict(headers, **{"Content-Type": "application/json",
                                                           # some services (Groq, via Cloudflare) block
                                                           # Python's default name: error 1010
                                                           "User-Agent": USER_AGENT,
                                                           "Accept": "application/json"}))
    try:
        with urlopen(req, timeout=120) as r:
            return json.load(r)
    except urllib.error.HTTPError as e:
        detail = e.read().decode(errors="replace")
        try:
            j = json.loads(detail)
            err = j.get("error")
            detail = err.get("message") if isinstance(err, dict) else (err or detail)
        except ValueError:
            pass
        if e.code in (401, 403):
            raise BobAIError("The AI service said no: check your API key. (%s)" % detail[:200])
        if e.code == 404:
            raise BobAIError("Not found: check the address and the model name. (%s)" % detail[:200])
        if e.code == 429:
            raise BobAIError("Too many questions or no credit left. Wait a bit. (%s)" % detail[:200])
        raise BobAIError("The AI service had a problem (%d): %s" % (e.code, detail[:300]))
    except urllib.error.URLError as e:
        raise BobAIError("Can't reach the AI service: %s. Is the internet working?" % e.reason)
    except TimeoutError:
        raise BobAIError("The AI service took too long to answer.")


BUBBLE = (" Right now you are BoB Buddy, sitting on the desktop: your answer is shown in a small "
          "speech bubble, so answer in 1 to 3 short sentences (a command is fine).")


def list_models(cfg):
    """The model names the service offers right now (empty list if it can't tell us).
    OpenAI-style services (Groq, OpenAI, Gemini, Ollama ...) answer GET <address>/models."""
    url = cfg.get("url", "").rstrip("/")
    if not url.startswith("http"):
        return []
    headers = {"User-Agent": USER_AGENT, "Accept": "application/json"}
    if cfg.get("provider") == "anthropic":
        headers.update({"x-api-key": cfg.get("key", ""), "anthropic-version": "2023-06-01"})
    elif cfg.get("key"):
        headers["Authorization"] = "Bearer " + cfg["key"]
    try:
        with urlopen(urllib.request.Request(url + "/models", headers=headers), timeout=15) as r:
            data = json.load(r)
    except Exception:
        return []
    names = [m.get("id", "") for m in data.get("data", []) if isinstance(m, dict)]
    # leave out the ones that can't chat (speech, safety filters, ...)
    skip = ("whisper", "tts", "guard", "embed", "orpheus", "playai")
    return sorted(n.replace("models/", "") for n in names if n and not any(s in n.lower() for s in skip))


# Your name: set with "ask name Timo" (or /name Timo in a chat).
# Saved in ~/.local/share/bobos/name, so the games can read it too.
NAME_FILE = os.path.expanduser("~/.local/share/bobos/name")


def get_name():
    """The name the user set, or "" if none."""
    try:
        with open(NAME_FILE) as f:
            return f.read().strip()[:20]
    except OSError:
        return ""


def set_name(name):
    """Save the name ("" forgets it). Returns the name as saved."""
    name = " ".join(name.split())[:20]          # one line, max 20 letters
    if not name:
        try:
            os.remove(NAME_FILE)
        except OSError:
            pass
        return ""
    os.makedirs(os.path.dirname(NAME_FILE), exist_ok=True)
    with open(NAME_FILE, "w") as f:
        f.write(name + "\n")
    return name


def you():
    """How chats show the user: their name, or "you" if none is set."""
    return get_name() or "you"


# ---------- BoB's memory: everything you talk about, until you say "forget" ----------
# ask and the games chat share it, saved in ~/.local/share/bobos/bob-memory.txt,
# one message per line:  WHO <tab> WHERE <tab> TEXT
#   WHO = U (you) or B (BoB), WHERE = "ask" or "the games (SNAKE)" ...
#   (a new line inside a message is saved as \n, so each message stays one line)
# All of it stays in the file; the AI reads the last MEMORY_SEND messages.
MEMORY_FILE = os.path.expanduser("~/.local/share/bobos/bob-memory.txt")
MEMORY_SEND = 40
FORGET_RULE = (" If the user asks you to forget what you talked about (or everything), "
               "start your answer with [forget], then say that you forgot it.")


def _one_line(text):
    return text.replace("\\", "\\\\").replace("\n", "\\n").replace("\t", " ")


def _from_line(text):
    out, i = "", 0
    while i < len(text):
        if text[i] == "\\" and i + 1 < len(text):
            out += "\n" if text[i + 1] == "n" else text[i + 1]
            i += 2
        else:
            out += text[i]
            i += 1
    return out


def memory_load():
    """All saved messages: [(who, where, text)], oldest first."""
    try:
        with open(MEMORY_FILE, encoding="utf-8") as f:
            lines = f.read().splitlines()
    except OSError:
        return []
    out = []
    for line in lines:
        parts = line.split("\t", 2)
        if len(parts) == 3 and parts[0] in ("U", "B"):
            out.append((parts[0], parts[1], _from_line(parts[2])))
    return out


def memory_add(who, text, where):
    """Save one message (who = "U" or "B")."""
    os.makedirs(os.path.dirname(MEMORY_FILE), exist_ok=True)
    with open(MEMORY_FILE, "a", encoding="utf-8") as f:
        f.write("%s\t%s\t%s\n" % (who, where.replace("\t", " "), _one_line(text)))


def memory_forget():
    """BoB forgets everything you talked about (your name and scores stay)."""
    try:
        os.remove(MEMORY_FILE)
    except OSError:
        pass


def memory_history(here, n=MEMORY_SEND):
    """The last n messages, as the AI wants them. Messages from somewhere else
    (ask vs the games) say where they were, so BoB knows."""
    msgs = []
    for who, where, text in memory_load()[-n:]:
        role = "user" if who == "U" else "assistant"
        if where != here and role == "user":
            text = "(earlier, in %s) %s" % (where, text)
        if msgs and msgs[-1]["role"] == role:          # two in a row from the same side: join them
            msgs[-1]["content"] += "\n" + text
        else:
            msgs.append({"role": role, "content": text})
    while msgs and msgs[0]["role"] != "user":          # AIs want the user to speak first
        msgs.pop(0)
    return msgs


def chat(text, where, sent=None, **kwargs):
    """Talk to BoB with his memory: the old messages go along, and the new
    ones are saved. sent = what to send instead of text (e.g. with game info
    in front); text is what gets saved. Returns (answer, forgot)."""
    history = memory_history(where)
    if history and history[-1]["role"] == "user":     # (an old question without an answer)
        history.pop()
    history.append({"role": "user", "content": sent or text})
    if kwargs.get("system"):
        kwargs["system"] += FORGET_RULE
    else:
        kwargs["extra"] = FORGET_RULE
    answer = ask(history, **kwargs)
    forgot = False
    m = re.match(r"\s*((\[[a-z]+\]\s*)*)", answer)    # the [tags] at the start
    tags = m.group(1) if m else ""
    if "[forget]" in tags.lower():
        forgot = True
        answer = re.sub(r"(?i)\[forget\]\s*", "", answer, count=1)
        memory_forget()
    else:
        memory_add("U", text, where)
        memory_add("B", re.sub(r"^\s*(\[[a-z]+\]\s*)+", "", answer), where)   # (without [happy] etc.)
    return answer, forgot


def game_scores():
    """The player's best scores from BoB's games (the `games` command saves them)."""
    path = os.path.expanduser("~/.local/share/bobos/games-best")
    try:
        with open(path) as f:
            pairs = [line.split() for line in f if len(line.split()) == 2]
    except OSError:
        return ""
    out = []
    for name, value in pairs:
        if name.startswith("mines"):                       # mines saves seconds: lower is better
            out.append("%s %d:%02d (time, lower is better)" % (name, int(value) // 60, int(value) % 60))
        elif name.startswith("chess") or name == "guess":  # moves / tries: lower is better
            out.append("%s %s (fewer is better)" % (name, value))
        else:
            out.append("%s %s" % (name, value))
    return ", ".join(out)


def ask(history, cfg=None, short=False, system=None, max_tokens=1024, extra=""):
    """history: [{"role": "user"/"assistant", "content": "..."}]. Returns BoB's answer.
    short=True: for BoB Buddy's speech bubble.
    system: your own instructions instead of BoB's personality (askc uses this);
    then the answer comes back exactly as written (no Markdown clean-up)."""
    cfg = cfg or load()
    personality = system or (PERSONALITY + CHARACTER + (BUBBLE if short else "") + extra)
    scores = game_scores()
    if not system and scores:
        personality += " The player's best scores (records) in BoB's games: " + scores + "."
    name = get_name()
    if name:                                      # every chat (ask, askc, the games) knows it
        personality += ("\nThe user's (player's) name is %s. When you talk to them or about them, "
                        "call them %s." % (name, name))
    tidy = (lambda t: t) if system else plain
    why = problem(cfg)
    if why:
        raise BobAIError(why)
    url = cfg["url"].rstrip("/")
    history = history[-30:]                       # keep it small (and cheap)

    if cfg.get("provider") == "anthropic":
        data = _post(url + "/messages",
                     {"x-api-key": cfg["key"], "anthropic-version": "2023-06-01"},
                     {"model": cfg["model"], "max_tokens": max_tokens,
                      "system": personality, "messages": history})
        return tidy("".join(b.get("text", "") for b in data.get("content", []) if b.get("type") == "text"))

    headers = {"Authorization": "Bearer " + cfg["key"]} if cfg.get("key") else {}
    # Some models (like Groq's openai/gpt-oss) sometimes try to use a "tool"
    # (a web search...) even though BoB offers none, and the service says no:
    # "Tool choice is none, but model called a tool". It's random, so we tell
    # the model not to, and simply ask again (up to 3 times).
    personality += " Never call tools or functions: just answer with text."
    for attempt in range(3):
        try:
            data = _post(url + "/chat/completions", headers,
                         {"model": cfg["model"],
                          "messages": [{"role": "system", "content": personality}] + history})
        except BobAIError as e:
            if "tool" in str(e).lower() and attempt < 2:
                continue                                 # the tool mix-up: try again
            if "tool" in str(e).lower():
                raise BobAIError("The model keeps trying to use tools. Pick another model with "
                                 "'ask setup' (on Groq: llama-3.3-70b-versatile).")
            raise
        try:
            text = data["choices"][0]["message"]["content"]
        except (KeyError, IndexError, TypeError):
            raise BobAIError("The AI answered in a way BoB doesn't understand.")
        if text:                                         # (no text = it tried a tool: try again)
            return tidy(text)
    raise BobAIError("The AI gave no answer. Try again, or pick another model with 'ask setup'.")
