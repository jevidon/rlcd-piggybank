#!/usr/bin/env python3
"""Talk to the Piggybank over USB.

  pb.py screen out.bmp        save what is on the panel
  pb.py state                 status: an @@SRC line per wallet, then @@STATE with the totals
  pb.py sync                  refresh now
  pb.py demo on|off           sample numbers for layout work
  pb.py set '{"display":{"face":"goal"}}'   change settings
  pb.py set '{"source_add":{"label":"Spending","text":"bc1q..."}}'   add a wallet or address
  pb.py set '{"source_update":{"id":2,"label":"Pocket"}}'          also source_remove: id, source_order: [ids]
  pb.py set '{"liquid":{"url":"http://192.0.2.10:7041","rpc_user":"piggy","rpc_pass":"..."}}'   the Liquid node
  pb.py log [seconds]         print the device log
  pb.py sleep 30              one deep sleep of 30 s now, even on USB: waits for the port to come back and
                              prints the wake (cause, time asleep, battery) and the record of recent wakes
  pb.py sleep 30 refresh      the same, and the wake runs exactly as a timer refresh on battery (USB or not,
                              whatever the settings); then the device sleeps 5 s and wakes awake. Waits for
                              that and prints the record, with the refresh's own log lines
  pb.py sleeplog              the record of recent wakes, and the log lines of the last refresh or face wake

Needs pyserial (it comes with the ESP-IDF Python environment). Port defaults to the first /dev/cu.usbmodem*.
"""
import base64
import glob
import os
import re
import sys
import time

import serial


def open_port():
    port = os.environ.get("PB_PORT") or (glob.glob("/dev/cu.usbmodem*") or [None])[0]
    if not port:
        sys.exit("No device found. Set PB_PORT.")
    return serial.Serial(port, 115200, timeout=0.3)


def command(s, line, wait=6.0):
    s.reset_input_buffer()
    s.write((line + "\n").encode())
    end = time.time() + wait
    buf = b""
    while time.time() < end:
        buf += s.read(8192)
        text = buf.decode("utf-8", "replace")
        if "@@END" in text or "@@OK" in text or "@@ERR" in text or "@@STATE" in text and text.rstrip().endswith("\n") is False and "\n" in text.split("@@STATE", 1)[1]:
            break
        if "@@STATE" in text and "\n" in text.split("@@STATE", 1)[1]:
            break
    return buf.decode("utf-8", "replace")


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    cmd = sys.argv[1]
    s = open_port()
    if cmd == "log":
        end = time.time() + float(sys.argv[2] if len(sys.argv) > 2 else 10)
        while time.time() < end:
            sys.stdout.write(s.read(4096).decode("utf-8", "replace"))
            sys.stdout.flush()
        return
    if cmd == "sleep":
        args = sys.argv[2:]
        secs = int(args[0]) if args and args[0].isdigit() else 30
        refresh = "refresh" in args
        try:
            reply = command(s, f"sleep {secs}" + (" refresh" if refresh else ""), 3).strip()
        except (serial.SerialException, OSError):
            reply = ""
        print(reply)
        m = re.search(r"test #(\d+)", reply)
        try:
            s.close()
        except (serial.SerialException, OSError):
            pass
        if not m:
            sys.exit("The device did not say it was going to sleep.")
        # the record is complete once the device has woken from the test: after the sleep (and for a refresh,
        # after the refresh and its 5 s sleep), "now: woke (test, after test #N)"
        want = f"now: woke (test, after test #{m.group(1)})"
        budget = secs + (5 + 180 + 60 if refresh else 60)
        print(f"asleep; waiting up to {budget} s for the device to wake{' and refresh' if refresh else ''}")
        end = time.time() + budget
        time.sleep(min(secs, 5))
        while time.time() < end:
            time.sleep(2)
            try:
                s = open_port()
                text = command(s, "sleeplog", 6)
            except (SystemExit, serial.SerialException, OSError):
                continue          # no port yet, or it dropped while asking
            finally:
                try:
                    s.close()
                except Exception:
                    pass
            if want in text:
                for l in text.splitlines():
                    if l.startswith(("@@LOG", "@@LINE")):
                        print(l)
                return
        sys.exit("The device did not come back with the record. Press reset if it does not answer.")
    if cmd == "screen":
        out = sys.argv[2] if len(sys.argv) > 2 else "screen.bmp"
        text = command(s, "screen", 10)
        if "@@BMP" not in text or "@@END" not in text:
            sys.exit("No screen data received:\n" + text[-400:])
        body = text.split("@@BMP", 1)[1].split("\n", 1)[1].split("@@END", 1)[0]
        data = base64.b64decode("".join(l.strip() for l in body.splitlines() if l and not l.startswith(("I (", "W (", "E ("))))
        with open(out, "wb") as f:
            f.write(data)
        print(f"saved {out} ({len(data)} bytes)")
        return
    line = " ".join(sys.argv[1:])
    text = command(s, line)
    for l in text.splitlines():
        if l.startswith("@@"):
            print(l)


if __name__ == "__main__":
    main()
