"""bobface.py - things the Python commands (net, bt, ask, web) share:
drawing BoB next to text, colors, simple menus, and opening web addresses.

BoB's pictures come from face.h (run.sh copies it to /usr/share/bobos/face.h),
so the C programs and the Python programs always draw the same BoB.
"""
import os
import re
import shutil
import ssl
import subprocess
import sys
import textwrap
import time
import urllib.request

FACE_H = "/usr/share/bobos/face.h"
MOODS = ["happy", "sad", "angry-happy", "angry-sad"]

# terminal colors (ANSI escape codes)
G = "\033[1;32m"   # green
C = "\033[1;36m"   # cyan
Y = "\033[1;33m"   # yellow
R = "\033[1;31m"   # red
B = "\033[1m"      # bold
D = "\033[2m"      # dim
N = "\033[0m"      # normal again

OK = "[ " + G + "OK" + N + " ]"
NO = "[ " + R + "!!" + N + " ]"


def load_faces():
    """Read the 32x32 BoB pictures out of face.h: {"happy": [32 rows of G/K/.]}"""
    faces = {}
    try:
        src = open(FACE_H).read()
    except OSError:
        return faces
    for i, block in enumerate(re.findall(r"\[FACE_\w+\]\s*=\s*\{(.*?)\}", src, re.S)):
        rows = re.findall(r'"([GK.]{32})"', block)
        if len(rows) == 32 and i < len(MOODS):
            faces[MOODS[i]] = rows
    return faces


def face_lines(mood="happy", size=16):
    """BoB as text lines. Each character shows 2 pixels (top half + bottom half: '▀'),
    so 32x32 pixels become 32 columns x 16 lines. size=8 makes a small BoB (16x8)."""
    rows = load_faces().get(mood)
    if not rows:
        return []
    step = 32 // (size * 2) if size < 16 else 1      # skip pixels for a smaller BoB
    rows = rows[::step]
    rows = [r[::step] for r in rows]
    color = {"G": "42", "K": "40", ".": None}        # background colors: green / black
    fg = {"G": "32", "K": "30"}                       # same colors as text color
    out = []
    for y in range(0, len(rows) - 1, 2):
        line = ""
        for x in range(len(rows[y])):
            top, bot = rows[y][x], rows[y + 1][x]
            if top == "." and bot == ".":
                line += " "
            elif top == ".":
                line += "\033[%sm▄\033[0m" % fg[bot]
            elif bot == ".":
                line += "\033[%sm▀\033[0m" % fg[top]
            else:
                line += "\033[%s;%sm▀\033[0m" % (fg[top], color[bot])
        out.append(line)
    return out


def visible_len(s):
    return len(re.sub(r"\033\[[0-9;]*m", "", s))


# BoB's sound for each face (the sounds are in sound.h, played by bobsound)
MOOD_SOUND = {"happy": "happy", "sad": "sad", "angry-happy": "smug", "angry-sad": "mad"}


def sound(name):
    """Play one of BoB's sounds, e.g. sound("ding"). It doesn't wait, and if
    there is no bobsound or no speaker, nothing happens (no error)."""
    exe = shutil.which("bobsound")
    if not exe:
        return
    try:
        subprocess.Popen([exe, name], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except OSError:
        pass


def talk_sound(mood, seconds):
    """BoB's voice (babble) for this many seconds, while his words appear."""
    exe = shutil.which("bobsound")
    if not exe:
        return
    try:
        subprocess.Popen([exe, "talk", MOOD_SOUND.get(mood, mood), str(int(seconds * 1000))],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except OSError:
        pass


def talk_speed(text):
    """Seconds per letter when BoB talks: long answers go faster (about 1.5 s in all)."""
    n = max(1, visible_len(text))
    return min(0.028, max(0.006, 1.5 / n))


def type_out(text, step):
    """Print text one letter at a time (colour codes at once), like BoB talking."""
    for part in re.split(r"(\033\[[0-9;]*m)", text):
        if part.startswith("\033["):
            sys.stdout.write(part)                  # a colour code: no waiting
            continue
        for ch in part:
            sys.stdout.write(ch)
            sys.stdout.flush()
            if ch != " ":
                time.sleep(step * (4 if ch in ".!?" else 1))


def show(text_lines, mood="happy", size=8, quiet=False, talking=False):
    """Print BoB on the left and the text lines on the right.
    BoB also makes the sound of his face (quiet=True: no sound).
    talking=True: the text appears letter by letter, and BoB babbles meanwhile."""
    talking = talking and sys.stdout.isatty()     # (not when the output goes to a file)
    step = talk_speed("".join(text_lines)) if talking else 0
    if talking and not quiet:                     # his voice, as long as the typing takes
        talk_sound(mood, step * visible_len("".join(text_lines)) * 1.15)
    elif not quiet:
        sound(MOOD_SOUND.get(mood, "happy"))
    face = face_lines(mood, size)
    width = visible_len(face[0]) if face else 0
    for i in range(max(len(face), len(text_lines))):
        left = face[i] if i < len(face) else " " * width
        right = text_lines[i] if i < len(text_lines) else ""
        if talking:
            sys.stdout.write("  " + left + "   ")
            type_out(right, step)
            print()
        else:
            print("  " + left + "   " + right)


def cols():
    return shutil.get_terminal_size((80, 24)).columns


def rows():
    return shutil.get_terminal_size((80, 24)).lines


def wrap(text, indent=0, width=None):
    width = (width or cols()) - indent - 1
    out = []
    for para in text.split("\n"):
        out += textwrap.wrap(para, max(20, width)) or [""]
    return [" " * indent + l for l in out]


def ask_line(prompt, default=""):
    """Ask for one line of text. Enter keeps the default."""
    hint = (D + " [" + default + "]" + N) if default else ""
    try:
        answer = input(prompt + hint + ": ").strip()
    except EOFError:
        return default
    return answer or default


def menu(title, options):
    """Show numbered options, return the chosen key ('q' = quit).
    Type the key and Enter, or click an option with the mouse."""
    print()
    print(B + title + N)
    for key, label in options:
        print("  " + G + key.rjust(2) + N + "  " + label)
    prompt = B + "Choose: " + N
    if sys.stdin.isatty() and sys.stdout.isatty():
        try:
            return choose_with_mouse(prompt, [key for key, _ in options])
        except OSError:
            pass
    try:
        return input(prompt).strip().lower()
    except EOFError:
        return "q"


def choose_with_mouse(prompt, keys):
    """menu()'s "Choose:" line, where a click on an option chooses it too.
    The options are the lines just above this one. We ask the terminal which
    line the cursor is on (ESC [ 6n, it answers ESC [ row ; col R), so we know
    which line each option is on. Typing works as usual (Backspace, Enter)."""
    import termios
    import tty
    old = termios.tcgetattr(0)
    typed = ""
    try:
        tty.setraw(0)
        os.write(1, b"\033[6n")                    # where's the cursor?
        reply = b""
        while not reply.endswith(b"R") and len(reply) < 32:
            if not select_read(0.5):
                raise OSError("no answer")
            reply += os.read(0, 1)
        row = int(re.search(rb"\[(\d+);", reply).group(1))
        first = row - len(keys)                     # the line of the first option
        os.write(1, (prompt + "\033[?1000h\033[?1006h").encode())   # mouse on
        while True:
            c = os.read(0, 1)
            if c in (b"\r", b"\n"):
                break
            if c == b"\x03":                         # Ctrl+C
                raise KeyboardInterrupt
            if c == b"\x04":                         # Ctrl+D
                typed = "q"
                break
            if c in (b"\x7f", b"\x08"):
                if typed:
                    typed = typed[:-1]
                    os.write(1, b"\b \b")
                continue
            if c == b"\x1b":                         # the mouse (or a key like an arrow)
                seq = b""
                while select_read(0.05) and len(seq) < 24:
                    seq += os.read(0, 1)
                    if len(seq) >= 2 and 0x40 <= seq[-1] <= 0x7e:   # the last letter of it
                        break
                m = re.match(rb"\[<(\d+);(\d+);(\d+)M", seq)
                if m and m.group(1) == b"0" and first <= int(m.group(3)) < row:
                    typed = keys[int(m.group(3)) - first]     # clicked an option
                    os.write(1, typed.encode())
                    break
                continue
            ch = c.decode("latin-1")
            if ch.isprintable():
                typed += ch
                os.write(1, c)
    finally:
        os.write(1, b"\033[?1000l\033[?1006l\r\n")
        termios.tcsetattr(0, termios.TCSADRAIN, old)
    return typed.strip().lower()


def select_read(seconds):
    """is there something to read from the keyboard within this many seconds?"""
    import select
    return bool(select.select([0], [], [], seconds)[0])


# ---- the internet ----
USER_AGENT = "Mozilla/5.0 (X11; Linux x86_64) BoBOS/1.0"
CA_FILE = "/etc/ssl/certs/ca-certificates.crt"


def ssl_context():
    """Secure connections check websites against the list of trusted authorities
    that run.sh copied from your PC."""
    if os.path.exists(CA_FILE):
        return ssl.create_default_context(cafile=CA_FILE)
    return ssl.create_default_context()


def urlopen(req, timeout=30):
    if isinstance(req, str):
        req = urllib.request.Request(req)
    if not req.has_header("User-agent"):
        req.add_header("User-Agent", USER_AGENT)
    return urllib.request.urlopen(req, timeout=timeout, context=ssl_context())


def need_network():
    """True if there is an address to talk from; else explain how to connect."""
    try:
        with open("/proc/net/route") as f:
            if any(l.split()[1] == "00000000" for l in f.readlines()[1:]):
                return True
    except OSError:
        pass
    print(NO + " No network. Type " + B + "net" + N + " to connect.")
    return False


def thinking(label, func, *args, **kwargs):
    """Run func(*args) while showing a little animation, so a slow AI or a
    slow web page doesn't look frozen:   BoB is thinking  ■··  ·■·  ··■
    (It runs func in a helper thread and animates until it's done.)"""
    if not sys.stdout.isatty():
        return func(*args, **kwargs)
    import threading
    import time
    result = {}

    def work():
        try:
            result["value"] = func(*args, **kwargs)
        except BaseException as e:          # hand the error over to the main thread
            result["error"] = e

    t = threading.Thread(target=work, daemon=True)
    t.start()
    frames = ["■··", "·■·", "··■", "·■·"]
    i = 0
    try:
        while t.is_alive():
            sys.stdout.write("\r" + G + label + " " + frames[i % 4] + N + " ")
            sys.stdout.flush()
            t.join(0.15)
            i += 1
    finally:
        sys.stdout.write("\r\033[K")         # wipe the animation line
        sys.stdout.flush()
    if "error" in result:
        raise result["error"]
    return result.get("value")


def line_editing(name):
    """Make input() nicer: arrow keys move in the line, up/down bring back
    what you typed before (also next time: it's saved in ~/.local/share/bobos)."""
    try:
        import readline
        import atexit
    except ImportError:
        return
    path = os.path.expanduser("~/.local/share/bobos/" + name + "_history")
    try:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        readline.read_history_file(path)
    except OSError:
        pass
    readline.set_history_length(200)

    def save():
        try:
            readline.write_history_file(path)
        except OSError:
            pass
    atexit.register(save)
