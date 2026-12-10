#!/bin/sh

mode="$1"
output="$HOME/Pictures/Screenshots/$(date +%Y-%m-%d_%H-%M-%S).png"

mkdir -p "$HOME/Pictures/Screenshots"

case "$mode" in
"region")
  grim -g "$(slurp)" - | swappy -f - -o "$output"
  ;;
"window")
  grim -g "$(swaymsg -t get_tree | jq -j '.. | select(.type?) | select(.focused).rect | "\(.x),\(.y) \(.width)x\(.height)"')" - |
    swappy -f - -o "$output"
  ;;
"output")
  grim -o "$(swaymsg -t get_outputs | jq -r '.[] | select(.focused) | .name')" - |
    swappy -f - -o "$output"
  ;;
"all")
  grim - | swappy -f - -o "$output"
  ;;
*)
  echo >&2 "Usage: screenshot.sh <region|window|output|all>"
  exit 1
  ;;
esac
