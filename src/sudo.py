#!/bin/python3
# sudo - run a command after typing the sudo password.
#
#   sudo apt install cowsay
#   sudo -k            forget the password now (it is remembered 5 minutes)
#
# Set the password with:  account password
#
# Note: in BoBOS everything already runs as root (the administrator), so this
# sudo is a lock you practise with, like on Linux Mint, not real protection:
# a program could still change things without it.
import getpass
import os
import sys

sys.path.insert(0, "/usr/lib/bobos")
import bobaccount as acc
from bobface import B, N, NO


def main():
    args = sys.argv[1:]
    if args == ["-k"]:
        acc.drop_ticket()
        return 0
    if not args:
        print("Use: sudo COMMAND   (set the password with: account password)")
        return 1
    if acc.has_password() and not acc.ticket_ok():
        user = acc.load()["BOBOS_USER"]
        for _ in range(3):
            try:
                pw = getpass.getpass("[sudo] password for %s: " % user)
            except (EOFError, KeyboardInterrupt):
                print()
                return 1
            if acc.check_password(pw):
                acc.give_ticket()
                break
            print("Sorry, try again.")
        else:
            print("sudo: 3 incorrect password attempts")
            return 1
    elif not acc.has_password():
        print("(no sudo password yet: set one with " + B + "account password" + N + ")")
    # exec: replace this program with the command (same as typing it)
    try:
        os.execvp(args[0], args)
    except OSError:
        print(NO + " sudo: " + args[0] + ": command not found")
        return 127


if __name__ == "__main__":
    sys.exit(main())
