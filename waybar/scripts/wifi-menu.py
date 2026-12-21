#!/usr/bin/env python3
# Wi-Fi dropdown for the waybar network icon, drawn with fuzzel.
import subprocess, sys, time

CONFIG = "/home/henri/.config/fuzzel/wifi.ini"
BARS = ["󰤯", "󰤟", "󰤢", "󰤥", "󰤨"]

def nm(*args):
    return subprocess.run(["nmcli", *args], capture_output=True, text=True)

def menu(rows):
    """Show rows, return the picked index or None."""
    cmd = ["fuzzel", "--config", CONFIG, "--dmenu", "--index",
           "--minimal-lines"]
    r = subprocess.run(cmd, input="\n".join(rows), capture_output=True, text=True)
    out = r.stdout.strip()
    return int(out) if r.returncode == 0 and out.lstrip("-").isdigit() and int(out) >= 0 else None

def ask_password(ssid):
    cmd = ["fuzzel", "--config", CONFIG, "--dmenu", "--password",
           "--prompt-only", "  ", "--placeholder", f"Password for {ssid}"]
    r = subprocess.run(cmd, input="", capture_output=True, text=True)
    return r.stdout.rstrip("\n") if r.returncode == 0 else None

def notify(title, body=""):
    subprocess.run(["notify-send", "-a", "Wi-Fi", "-i", "network-wireless", title, body])

def main():
    if subprocess.run(["pkill", "-f", "fuzzel --config " + CONFIG]).returncode == 0:
        return  # second click closes the menu
    show()

def show():
    if nm("-t", "-g", "WIFI", "radio").stdout.strip() != "enabled":
        if menu(["󰤨  Turn Wi-Fi on"]) is not None:
            nm("radio", "wifi", "on")
        return

    # SSID is the last field, so colons in it don't break the split
    nets = {}
    out = nm("-t", "-e", "no", "-f", "IN-USE,SIGNAL,SECURITY,SSID",
             "device", "wifi", "list", "--rescan", "no").stdout
    for line in out.splitlines():
        parts = line.split(":", 3)
        if len(parts) < 4 or not parts[3]:
            continue
        inuse, signal, sec, ssid = parts
        sig = int(signal or 0)
        old = nets.get(ssid)
        if old is None or sig > old["signal"] or inuse == "*":
            nets[ssid] = {"signal": max(sig, old["signal"] if old else 0),
                          "secure": sec not in ("", "--"),
                          "active": inuse == "*" or (old and old["active"])}

    saved = {l.split(":", 1)[0] for l in nm("-t", "-g", "NAME,TYPE", "connection", "show").stdout.splitlines()
             if l.endswith(":802-11-wireless")}
    order = sorted(nets, key=lambda s: (not nets[s]["active"], -nets[s]["signal"]))

    rows = []
    for s in order:
        n = nets[s]
        bar = BARS[min(n["signal"] // 20, 4)]
        lock = "  \uf023" if n["secure"] else ""
        mark = "  \uf00c" if n["active"] else ""
        rows.append(f"{bar}  {s}{lock}{mark}")
    active = next((s for s in order if nets[s]["active"]), None)
    extra = (["󰑐  Rescan"] + (["󰖪  Disconnect"] if active else [])
             + ["󰤮  Turn Wi-Fi off", "\uf013  Network settings"])

    i = menu(rows + extra)
    if i is None:
        return
    if i >= len(order):
        action = extra[i - len(order)]
        if "Rescan" in action:
            nm("device", "wifi", "rescan")
            time.sleep(3)  # rescan returns before the scan results are in
            return show()
        if "Disconnect" in action:
            nm("connection", "down", "id", active)
        elif "off" in action:
            nm("radio", "wifi", "off")
        else:
            subprocess.Popen(["nm-connection-editor"])
        return

    ssid = order[i]
    if nets[ssid]["active"]:
        return
    if ssid in saved:
        r = nm("connection", "up", "id", ssid)
        if r.returncode == 0:
            return notify("Connected", ssid)
        # Saved but failing (e.g. changed password): fall through and ask again
        nm("connection", "delete", "id", ssid)
    args = ["device", "wifi", "connect", ssid]
    if nets[ssid]["secure"]:
        pw = ask_password(ssid)
        if not pw:
            return
        args += ["password", pw]
    r = nm(*args)
    if r.returncode == 0:
        notify("Connected", ssid)
    else:
        nm("connection", "delete", "id", ssid)  # don't keep a broken profile
        notify("Could not connect", f"{ssid}: {r.stderr.strip() or r.stdout.strip()}")

main()
