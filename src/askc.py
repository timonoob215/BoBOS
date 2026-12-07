#!/bin/python3
# askc - BoB the coding helper (like Claude Code): BoB can RUN commands.
#
#   askc                     tell BoB what to do, step by step (type bye to stop)
#   askc make a hello.c and run it      one task
#   askc -y ...              run BoB's commands without asking you first
#
# How it works (an "agent loop"):
#   1. You give a task. We send it to the AI with instructions (SYSTEM below).
#   2. When the AI wants to run something it writes  <run>command</run>
#   3. We show you the command; you press y (run), n (don't), or a (always).
#   4. We run it with /bin/sh and send the output back to the AI.
#   5. Repeat until the AI answers without <run>: then the task is done.
# It uses the same AI service and key as "ask" (set it up with: ask setup).
import os
import re
import subprocess
import sys

sys.path.insert(0, "/usr/lib/bobos")
import bobai
import time
from bobface import B, D, G, N, NO, R, Y, show, wrap, need_network, thinking, line_editing, sound
from bobface import talk_sound, talk_speed, type_out

MAX_STEPS = 25          # stop a runaway loop
MAX_OUTPUT = 4000       # characters of output sent back to the AI
TIMEOUT = 120           # seconds a command may run

SYSTEM = """You are BoB, the friendly helper of BoBOS, a tiny hobby operating system \
(a Linux kernel + BusyBox + small C and Python programs, running in QEMU). \
You work like a coding agent: you can run shell commands on BoBOS to do the user's task.

To run a command, write it inside <run> and </run>, like:
<run>
ls -l /root
</run>
Rules:
- At most ONE <run> block per reply. Before it, say in one short sentence what you are doing.
- After the user's computer runs it, you get the output and exit code. Then continue.
- When the task is done (or you need the user), answer WITHOUT a <run> block: \
a short plain-text summary. No Markdown headings.
- Commands run in /bin/sh (BusyBox ash: pipes, &&, here-documents work). \
To write a file use:  cat > file <<'EOF' ... EOF
- No interactive programs (no vi, nano, top, less, ask, browse): they would hang. \
Every command is stopped after %d seconds.
- Available: BusyBox tools, a C compiler: cc (it is tcc, the Tiny C Compiler; \
build with  cc -o prog prog.c  or run a file directly with  tcc -run prog.c ; \
there is no gcc and no make), bash, python3, wget, \
and BoBOS commands: net (network), bt, web, bob, bobf. \
More programs: apt install NAME (real Ubuntu 24.04 packages; apt search WORD).
- /root is the user's saved home folder; everything else is lost at power off.
- Be careful: never delete or overwrite files the user didn't ask about.
- The user is learning: keep explanations short and simple.
The current folder is shown with each output.""" % TIMEOUT

# In BoBSH (BoB's shell on the user's Linux Mint, see ~/BoBOS/bobsh) the
# commands run on the REAL computer, with the user's real files.
if os.environ.get("BOBSH"):
    SYSTEM = """You are BoB, the friendly helper in BoBSH, a shell (bash) on the user's \
Linux Mint computer. You work like a coding agent: you can run shell commands to do \
the user's task. These run on the user's REAL computer, with their real files: be careful.

To run a command, write it inside <run> and </run>, like:
<run>
ls -l
</run>
Rules:
- At most ONE <run> block per reply. Before it, say in one short sentence what you are doing.
- After it runs, you get the output and exit code. Then continue.
- When the task is done (or you need the user), answer WITHOUT a <run> block: \
a short plain-text summary. No Markdown headings.
- Commands run in /bin/sh. Never use sudo, never install or remove system software, \
never delete or overwrite files the user didn't ask about.
- No interactive programs (no vi, nano, top, less): they would hang. \
Every command is stopped after %d seconds.
- Available: the normal Linux Mint tools, gcc, python3, and BoBOS commands: \
edit (editor, interactive), run FILE (runs C/Python/shell), bob, games.
- The user is learning: keep explanations short and simple.
The current folder is shown with each output.""" % TIMEOUT

# BoB's personality from the games (in bobai.py), so he sounds like himself here too
SYSTEM += "\n" + getattr(bobai, "CHARACTER", "").strip()


def bob(text):
    """Print what BoB says (without the <run> block), letter by letter, with his voice."""
    lines = wrap(text.strip(), width=76)
    step = talk_speed(" ".join(lines)) if sys.stdout.isatty() else 0
    if step:
        talk_sound("happy", step * len(" ".join(lines)) * 1.15)
    for line in lines:
        sys.stdout.write(G + "BoB " + N)
        if step:
            type_out(line, step)
        else:
            sys.stdout.write(line)
        print()


def run(cmd, cwd):
    """Run one command in /bin/sh. Returns (output, exit code, new folder).
    We add a marker line with the exit code and folder at the end, so that
    'cd' still works in the next command (each command is a new shell)."""
    script = cmd + '\n__rc=$?; printf "\\n\\001%s\\001%s" "$__rc" "$(pwd)"'
    try:
        p = subprocess.run(["/bin/sh", "-c", script], cwd=cwd, stdin=subprocess.DEVNULL,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=TIMEOUT)
        out = p.stdout.decode(errors="replace")
    except subprocess.TimeoutExpired as e:
        out = (e.stdout or b"").decode(errors="replace")
        return out + "\n(stopped after %d seconds)" % TIMEOUT, 124, cwd
    except KeyboardInterrupt:
        return "(stopped with Ctrl-C by the user)", 130, cwd
    m = re.search("\n?\x01(\\d+)\x01(.*)$", out)
    if not m:                                    # the command did "exit"
        return out, p.returncode, cwd
    return out[:m.start()], int(m.group(1)), m.group(2) or cwd


def trim(history):
    """Keep the conversation small: the first task + the last 28 messages.
    It must start with a user message (Claude needs that)."""
    if len(history) <= 29:
        return history
    tail = history[-28:]
    while tail and tail[0]["role"] != "user":
        tail = tail[1:]
    return history[:1] + [{"role": "assistant", "content": "(older steps left out)"}] + tail


def agent(history, cwd, always):
    """Work on the task in history until BoB answers without a command."""
    ran = 0                                      # commands run for this task
    for step in range(MAX_STEPS):
        try:
            reply = thinking("BoB is thinking", bobai.ask, trim(history), system=SYSTEM, max_tokens=2048)
        except bobai.BobAIError as e:
            sound("error")
            print(NO + " " + str(e))
            return cwd, always
        except KeyboardInterrupt:
            print("\n" + NO + " Stopped.")
            return cwd, always
        history.append({"role": "assistant", "content": reply})
        m = re.search(r"<run>\s*\n?(.*?)\s*</run>", reply, re.S)
        bob(re.sub(r"<run>.*?(</run>|$)", "", reply, flags=re.S))
        if not m:                                # no command: the task is done
            if ran:
                print(D + "  (%d command%s run for this)" % (ran, "" if ran == 1 else "s") + N)
            return cwd, always
        cmd = m.group(1).strip()
        print(Y + "  ┌─ step %d: command" % (ran + 1) + N)
        for line in cmd.splitlines():
            print(Y + "  │ " + N + B + line + N)
        print(Y + "  └─" + N)
        if not always:
            try:
                yn = input("  Run it? " + B + "y" + N + "es / " + B + "n" + N + "o / "
                           + B + "a" + N + "lways > ").strip().lower()
            except (EOFError, KeyboardInterrupt):
                print()
                yn = "n"
            if yn == "a":
                always = True
            elif yn not in ("", "y", "yes"):
                why = input("  Tell BoB why, or what to do instead (Enter = stop): ").strip()
                if not why:
                    history.append({"role": "user", "content": "I said no to that command. Stop and wait."})
                    return cwd, always
                history.append({"role": "user", "content": "I did not run it. " + why})
                continue
        t0 = time.time()
        out, rc, cwd = run(cmd, cwd)
        took = time.time() - t0
        ran += 1
        shown = out.rstrip("\n").splitlines()
        for line in shown[:15]:
            print(D + "  " + line[:100] + N)
        if len(shown) > 15:
            print(D + "  ... (%d more lines)" % (len(shown) - 15) + N)
        sound("done" if rc == 0 else "error")
        print((G if rc == 0 else R) + "  ■ %s" % ("worked" if rc == 0 else "exit code %d" % rc)
              + D + "  (%.1f s)" % took + N)
        if len(out) > MAX_OUTPUT:
            out = out[:MAX_OUTPUT // 2] + "\n...(cut)...\n" + out[-MAX_OUTPUT // 2:]
        history.append({"role": "user",
                        "content": "Output:\n%s\nExit code: %d\nFolder: %s" % (out, rc, cwd)})
    print(NO + " BoB took %d steps; stopping here. Say 'go on' to continue." % MAX_STEPS)
    return cwd, always


def main():
    args = sys.argv[1:]
    always = False
    if args[:1] == ["-y"]:
        always, args = True, args[1:]
    cfg = bobai.load()
    why = bobai.problem(cfg)
    if why:
        print(NO + " " + why + " (type: ask setup)")
        return 1
    if not need_network():
        return 1
    cwd = os.getcwd()
    history = []
    if args:
        history.append({"role": "user", "content": " ".join(args)})
        agent(history, cwd, always)
        return
    show([B + "BoB code helper" + N, "Tell me what to make or fix.",
          "I'll run commands to do it,", "and ask you before each one.",
          D + "Type bye to stop." + N], "happy", size=8)
    print()
    line_editing("askc")                     # arrow keys, and up = what you typed before
    while True:
        try:
            q = input(B + bobai.you() + "> " + N).strip()
        except (EOFError, KeyboardInterrupt):
            print()
            break
        if q.lower() in ("bye", "exit", "quit", "q"):
            bob("Bye! Come back anytime.")
            break
        if q:
            history.append({"role": "user", "content": q})
            cwd, always = agent(history, cwd, always)
            if history[-1]["role"] == "user":    # keep user/assistant turns in order
                history.append({"role": "assistant", "content": "OK, I stopped."})


if __name__ == "__main__":
    sys.exit(main())
