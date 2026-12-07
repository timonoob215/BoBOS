#!/bin/python3
# ask - BoB AI, the assistant. BoB's brain is an AI service you choose
# (Groq, Gemini, Claude, ChatGPT, Ollama...), using your own API key.
#
#   ask                      chat with BoB (type "bye" to stop)
#   ask how do I make a folder    one question
#   ask setup                choose the AI service and type your API key
#   ask on / ask off         turn BoB AI on or off
#   ask name Timo            BoB calls you Timo (ask name = show it, ask name - = forget it)
#   ask forget               BoB forgets everything you talked about
#
# BoB remembers your chats (here and in the games) until you tell him to
# forget: "forget everything", /forget, or ask forget. (bobai.py: memory)
#
# Your settings are saved in /root/.config/bobos/ai.json (home.img keeps them).
import getpass
import os
import sys

sys.path.insert(0, "/usr/lib/bobos")
import bobai
from bobface import B, D, G, N, NO, OK, R, show, wrap, ask_line, need_network, thinking, line_editing


def say(text, mood="happy"):
    """BoB's answer: a small BoB, then the text."""
    lines = [G + B + "BoB:" + N] + wrap(text, width=80 - 22)
    show(lines, mood, size=8, talking=True)      # letter by letter, with his voice
    print()


def setup():
    cfg = bobai.load()
    show([B + "BoB AI setup" + N,
          "BoB sends your questions to an AI service",
          "and answers as BoB. Most services need an",
          "API key from their website (Groq and Gemini",
          "have free ones)."], "happy", size=8)
    print()
    ids = list(bobai.PROVIDERS)
    for i, pid in enumerate(ids, 1):
        mark = G + " <- now" + N if pid == cfg.get("provider") else ""
        print("  " + G + str(i).rjust(2) + N + "  " + bobai.PROVIDERS[pid][0] + mark)
    hints = {
        "groq": "key from console.groq.com -> API Keys",
        "gemini": "key from aistudio.google.com -> Get API key",
        "anthropic": "key from console.anthropic.com",
        "openai": "key from platform.openai.com",
        "ollama": "runs on your PC, no key (install it from ollama.com, then: ollama pull llama3.2)"
                  if os.environ.get("BOBSH") else "runs on your PC, no key (start it with OLLAMA_HOST=0.0.0.0)",
        "custom": "any service that speaks the OpenAI chat API",
    }
    current = str(ids.index(cfg["provider"]) + 1) if cfg.get("provider") in ids else "1"
    choice = ask_line("AI service (number)", current)
    if not choice.isdigit() or not 1 <= int(choice) <= len(ids):
        print(NO + " Not a number from the list.")
        return
    pid = ids[int(choice) - 1]
    name, url, model, needs_key = bobai.PROVIDERS[pid]
    print(D + "  " + hints.get(pid, "") + N)
    if pid != cfg.get("provider"):
        cfg["url"], cfg["model"] = url, model
    if pid == "ollama" and os.environ.get("BOBSH") and "10.0.2.2" in cfg.get("url", ""):
        cfg["url"] = url        # 10.0.2.2 only works inside BoBOS (QEMU); here it's localhost
    cfg["provider"] = pid
    cfg["url"] = ask_line("Address", cfg.get("url") or url)
    if needs_key or pid == "custom":
        have = " (Enter keeps the one you have)" if cfg.get("key") else ""
        try:
            key = getpass.getpass("API key" + have + " (it stays hidden while you type): ").strip()
        except (EOFError, KeyboardInterrupt):
            key = ""
        if key:
            cfg["key"] = key
    # Ask the service which models it has right now (names change over time),
    # and let the user pick one by number. If that doesn't work: type a name.
    models = bobai.list_models(cfg)
    current = cfg.get("model") or model
    if models:
        print("  Models this service has now:")
        for i, m in enumerate(models[:30]):
            print("  %s%2d%s  %s%s" % (G, i + 1, N, m, "  " + G + "<- now" + N if m == current else ""))
        pick = ask_line("Model (number or name)", current)
        if pick.isdigit() and 1 <= int(pick) <= min(len(models), 30):
            pick = models[int(pick) - 1]
        cfg["model"] = pick
    else:
        cfg["model"] = ask_line("Model", current)
    cfg["enabled"] = True
    bobai.save(cfg)
    print(OK + " Saved. Testing...")
    try:
        say(bobai.ask([{"role": "user", "content": "Say hi in 5 words."}], cfg, short=True))
        print(OK + " BoB AI works! Try:  " + B + "ask what is a kernel" + N)
    except KeyboardInterrupt:
        print("\n" + NO + " Test stopped (your settings are saved). Try again with " + B + "ask setup" + N)
    except bobai.BobAIError as e:
        print(NO + " " + str(e))
        print("   Check the key and the model, then try " + B + "ask setup" + N + " again.")


def answer(question):
    """BoB answers, with his memory (the old chats go along, this one is saved)."""
    try:
        text, forgot = thinking("BoB is thinking", bobai.chat, question, "ask", short=True)
    except bobai.BobAIError as e:
        say(str(e), "sad")
        return None
    say(text)
    if forgot:
        print(D + "  (BoB forgot everything you talked about)" + N + "\n")
    return text


def forget():
    bobai.memory_forget()
    say("Okay... it's all gone! I forgot everything we talked about. Fresh start!")


def name_cmd(words):
    """Show, set or forget the user's name."""
    if not words:
        name = bobai.get_name()
        print(("Your name: " + B + name + N) if name else "No name set. Try:  " + B + "ask name Timo" + N)
        return
    name = bobai.set_name("" if words == ["-"] else " ".join(words))
    print((OK + " Hi " + name + "! BoB will call you " + name + ".") if name else OK + " Name forgotten.")


def main():
    args = sys.argv[1:]
    if args == ["setup"]:
        return setup()
    if args[:1] == ["name"]:                # ask name / ask name Timo / ask name -
        return name_cmd(args[1:])
    if args == ["forget"]:
        return forget()
    if args in (["on"], ["off"]):
        bobai.set_on(args[0] == "on")
        print(OK + " BoB AI is now " + args[0] + ".")
        return
    cfg = bobai.load()
    if not cfg.get("enabled") and not cfg.get("key") and cfg.get("provider") != "ollama":
        show([B + "BoB AI isn't set up yet." + N,
              "Type  " + B + "ask setup" + N + "  to pick an AI service",
              "and give BoB your API key."], "sad", size=8)
        return 1
    why = bobai.problem(cfg)
    if why:
        say(why + " (type: ask setup, or ask on)", "sad")
        return 1
    if not need_network():
        return 1
    if args:
        answer(" ".join(args))
        return
    show([B + "Hi! I'm BoB." + N, "Ask me anything.",
          D + "I remember our chats. /forget = I forget them" + N,
          D + "/name Timo = set your name" + N,
          D + "Type bye to stop." + N], "happy", size=8)
    print()
    line_editing("ask")                     # arrow keys, and up = what you typed before
    while True:
        try:
            q = input(B + bobai.you() + "> " + N).strip()
        except (EOFError, KeyboardInterrupt):
            print()
            break
        if q.lower() in ("bye", "exit", "quit", "q"):
            say("Bye! Come back anytime.")
            break
        if not q:
            continue
        if q.startswith("/name"):           # /name Timo
            name_cmd(q.split()[1:])
            continue
        if q in ("/forget", "/new"):        # BoB forgets everything
            forget()
            continue
        answer(q)


if __name__ == "__main__":
    sys.exit(main())
