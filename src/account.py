#!/bin/python3
# account - change your user name, the computer name and the sudo password.
#
#   account                  show them, then a menu
#   account user timo        change the user name
#   account computer bobpc   change the computer name
#   account password         set (or change, or remove) the sudo password
#
# The prompt shows them:  user@computer:/folder$
# Changing them needs the sudo password (if you set one).
import getpass
import sys

sys.path.insert(0, "/usr/lib/bobos")
import bobaccount as acc
from bobface import B, D, G, N, NO, OK, show, ask_line


def need_password():
    """Changing the account is an admin job: ask the sudo password first."""
    if not acc.has_password() or acc.ticket_ok():
        return True
    for _ in range(3):
        try:
            pw = getpass.getpass("[sudo] password for %s: " % acc.load()["BOBOS_USER"])
        except (EOFError, KeyboardInterrupt):
            print()
            return False
        if acc.check_password(pw):
            acc.give_ticket()
            return True
        print("Sorry, try again.")
    print(NO + " 3 wrong passwords.")
    return False


def change_user(name):
    if not acc.USER_RE.match(name):
        print(NO + " User names use small letters, numbers, - and _ (start with a letter).")
        return 1
    if not need_password():
        return 1
    acc.set_user(name)
    print(OK + " User name is now " + B + name + N + ".")


def change_host(name):
    if not acc.HOST_RE.match(name):
        print(NO + " Computer names use letters, numbers and - (no spaces).")
        return 1
    if not need_password():
        return 1
    acc.set_host(name)
    print(OK + " Computer name is now " + B + name + N + ".")


def change_password():
    if not need_password():               # the old password, if there is one
        return 1
    try:
        new = getpass.getpass("New password (Enter = no password): ")
        if new and getpass.getpass("Type it again: ") != new:
            print(NO + " The two passwords are different. Nothing changed.")
            return 1
    except (EOFError, KeyboardInterrupt):
        print()
        return 1
    if new and len(new) < 4:
        print(NO + " Use at least 4 characters.")
        return 1
    acc.set_password(new)
    acc.drop_ticket()
    if new:
        print(OK + " Password set. " + B + "sudo" + N + " and " + B + "account" + N + " will ask for it.")
    else:
        print(OK + " Password removed. sudo won't ask anymore.")


def main():
    args = sys.argv[1:]
    if len(args) == 2 and args[0] == "user":
        return change_user(args[1])
    if len(args) == 2 and args[0] in ("computer", "host", "hostname"):
        return change_host(args[1])
    if args == ["password"]:
        return change_password()
    if args:
        print("Use: account | account user NAME | account computer NAME | account password")
        return 1

    cfg = acc.load()
    show([B + "Your account" + N,
          "User:      " + G + cfg["BOBOS_USER"] + N,
          "Computer:  " + G + cfg["BOBOS_HOST"] + N,
          "Password:  " + (G + "set" + N if acc.has_password() else D + "none" + N),
          "",
          "1  change user name",
          "2  change computer name",
          "3  change sudo password",
          "Enter  nothing"], "happy", size=8)
    choice = ask_line("Choose", "")
    if choice == "1":
        return change_user(ask_line("New user name", cfg["BOBOS_USER"]))
    if choice == "2":
        return change_host(ask_line("New computer name", cfg["BOBOS_HOST"]))
    if choice == "3":
        return change_password()


if __name__ == "__main__":
    sys.exit(main())
