#!/usr/bin/env python3
# Left click on a mako notification: run the app's default action, then focus
# its window through niri. The focus step is what makes restored
# notifications work, since the app has already forgotten them.
import json, subprocess, sys

nid = sys.argv[1]

def run(*cmd):
    return subprocess.run(cmd, capture_output=True, text=True).stdout

notes = json.loads(run("makoctl", "list", "-j") or "[]")
note = next((n for n in notes if str(n["id"]) == nid), None)
if note is None:
    sys.exit()

if "default" in (note.get("actions") or {}):
    run("makoctl", "invoke", "-n", nid, "default")

names = {(note.get(k) or "").lower() for k in ("desktop_entry", "app_name")} - {""}
text = (note.get("summary") or "") + " " + (note.get("body") or "")
wins = [w for w in json.loads(run("niri", "msg", "--json", "windows"))
        if (w.get("app_id") or "").lower() in names]
if wins:
    # Prefer the window whose title shows up in the notification text
    titled = [w for w in wins if w.get("title") and w["title"] in text]
    win = max(titled, key=lambda w: len(w["title"])) if titled else wins[0]
    run("niri", "msg", "action", "focus-window", "--id", str(win["id"]))

run("makoctl", "dismiss", "-n", nid)
