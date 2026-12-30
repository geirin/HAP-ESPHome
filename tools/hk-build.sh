#!/usr/bin/env bash
# Build the HomeKey reader on a Linux build host and flash it from this Mac.
#
#   tools/hk-build.sh [options] [yaml]
#
#   yaml            file in examples/ (default: homekey-test-revE-c3.yaml)
#   -b, --build     sync and build only (default)
#   -u, --usb       build, copy firmware.factory.bin here and flash over USB
#   -o, --ota       build and upload over Wi-Fi
#   -l, --logs      show the device log over Wi-Fi, no build
#   -d, --device H  device address for --ota/--logs (default: <name>.local)
#   -f, --force     build/upload even if nothing changed since the last upload
#   -e, --erase     with --usb: erase the whole flash first (first flash of a board)
#   -p, --port DEV  serial port (default: the only /dev/cu.usbmodem*)
#   -s KEY VALUE    substitution passed to esphome (repeatable), e.g.
#                   -s door_lock_entity lock.bedroom_test_door
#
# --ota and --logs run esphome on the build host, but the connection to the device goes through
# this Mac (ssh -R), so the build host does not need to reach the device and secrets.yaml stays there.
#
# --ota and --usb are skipped when components/, examples/ and the options are unchanged since the
# last successful upload of the same yaml (secrets.yaml on the build host is not checked: use -f).
#
# --usb writes firmware.factory.bin at 0x0 (bootloader, partition table, app). NVS is not
# touched, so the HomeKit pairing survives; --erase wipes it.
#
# secrets.yaml lives on the build host only (examples/secrets.yaml) and is never copied.
set -euo pipefail

# --- settings ------------------------------------------------------------------------------
# Defaults. Put your own values in tools/hk-build.local (same variable names); that file is
# ignored by git, so host names and addresses stay out of the repository.
BUILDER="user@buildhost"
REMOTE_DIR="hap-esphome"                              # relative to the home dir on the build host
REMOTE_VENV="~/esphome-venv"                          # venv with esphome==2026.12.2
LOCAL_DIR="$(cd "$(dirname "$0")/.." && pwd)"         # this repository
LOCAL_OUT="$HOME/homekey-build"                       # where firmware.factory.bin is copied
BAUD=460800
DEFAULT_SUBS=()                                       # e.g. (-s door_lock_entity lock.front_door)
LOCAL_SETTINGS="$(dirname "$0")/hk-build.local"
# shellcheck source=/dev/null
[[ -f "$LOCAL_SETTINGS" ]] && source "$LOCAL_SETTINGS"
# -------------------------------------------------------------------------------------------

mode=build
erase=0
port=""
device=""
force=0
yaml="homekey-test-revE-c3.yaml"
subs=(${DEFAULT_SUBS[@]+"${DEFAULT_SUBS[@]}"})
name_override=""

while [[ $# -gt 0 ]]; do
  case "$1" in
    -b|--build) mode=build ;;
    -u|--usb)   mode=usb ;;
    -o|--ota)   mode=ota ;;
    -l|--logs)  mode=logs ;;
    -e|--erase) erase=1 ;;
    -p|--port)  port="$2"; shift ;;
    -d|--device) device="$2"; shift ;;
    -f|--force) force=1 ;;
    -s)         subs+=(-s "$2" "$3"); [[ "$2" == name ]] && name_override="$3"; shift 2 ;;
    -h|--help)  sed -n '2,27p' "$0"; exit 0 ;;
    *.yaml)     yaml="$1" ;;
    *) echo "Unknown argument: $1" >&2; exit 1 ;;
  esac
  shift
done

[[ -f "$LOCAL_DIR/examples/$yaml" ]] || { echo "Not found: $LOCAL_DIR/examples/$yaml" >&2; exit 1; }

# device name = substitutions: name: ...  (decides the build directory)
name=$(awk '/^substitutions:/{s=1;next} s&&/^[^ #]/{s=0} s&&/^  name:/{print $2; exit}' "$LOCAL_DIR/examples/$yaml")
[[ -n "$name_override" ]] && name="$name_override"
[[ -n "$name" ]] || { echo "Could not read 'name' under substitutions in $yaml" >&2; exit 1; }

OTA_PORT=3232
API_PORT=6053
[[ -n "$device" ]] || device="$name.local"

esphome_remote() {  # run esphome on the build host in the examples dir: esphome_remote <command> [args]
  local cmd=$1; shift
  local args=""
  if [[ -n "${subs[*]-}" ]]; then args=$(printf ' %q' "${subs[@]}"); fi
  args+=" $cmd"$(printf ' %q' "$@")
  ssh -t ${SSH_EXTRA[@]+"${SSH_EXTRA[@]}"} "$BUILDER" "cd $REMOTE_DIR/examples && $REMOTE_VENV/bin/esphome$args"
}
SSH_EXTRA=()

via_mac() {  # forward the device's OTA and API ports from the build host through this Mac
  # keepalives: a connection that stalls is noticed within a minute and closed, instead of
  # the device buffering log output for a client that no longer reads it
  SSH_EXTRA=(-o ExitOnForwardFailure=yes -o ServerAliveInterval=15 -o ServerAliveCountMax=4
             -R "$OTA_PORT:$device:$OTA_PORT"
             -R "$API_PORT:$device:$API_PORT")
}

# --- skip when nothing changed since the last upload -------------------------------------
state_file="$LOCAL_OUT/.last-upload-$name"
source_hash() {
  {
    printf '%s\n' "$yaml" ${subs[@]+"${subs[@]}"}
    (cd "$LOCAL_DIR" && find components examples -type f -not -path '*/.esphome/*' -not -name 'secrets.yaml' \
       -not -name '.DS_Store' | LC_ALL=C sort | xargs shasum)
  } | shasum | cut -d' ' -f1
}
if [[ "$mode" == ota || "$mode" == usb ]]; then
  current_hash=$(source_hash)
  if [[ $force -eq 0 && -f "$state_file" && "$(cat "$state_file")" == "$current_hash" ]]; then
    echo "Nothing changed since the last upload of $yaml; not building. Use -f to force, -l for logs."
    exit 0
  fi
fi
mark_uploaded() { mkdir -p "$LOCAL_OUT"; echo "$current_hash" > "$state_file"; }
# -------------------------------------------------------------------------------------------

if [[ "$mode" == logs ]]; then
  echo "==> Logs from $device (through this Mac)"
  via_mac
  esphome_remote logs "$yaml" --device 127.0.0.1
  exit 0
fi

echo "==> Sync to $BUILDER:$REMOTE_DIR"
rsync -a --exclude '.esphome/' --exclude '.git/' --exclude 'secrets.yaml' \
  "$LOCAL_DIR/" "$BUILDER:$REMOTE_DIR/"

case "$mode" in
  build)
    echo "==> Build $yaml"
    esphome_remote compile "$yaml"
    ;;
  ota)
    echo "==> Build $yaml"
    esphome_remote compile "$yaml"
    echo "==> Upload over Wi-Fi to $device (through this Mac)"
    via_mac
    esphome_remote upload "$yaml" --device 127.0.0.1
    mark_uploaded
    ;;
  usb)
    echo "==> Build $yaml"
    esphome_remote compile "$yaml"
    mkdir -p "$LOCAL_OUT"
    echo "==> Copy firmware.factory.bin"
    scp "$BUILDER:$REMOTE_DIR/examples/.esphome/build/$name/build/firmware.factory.bin" "$LOCAL_OUT/$name.factory.bin"
    if [[ -z "$port" ]]; then
      ports=(/dev/cu.usbmodem*)
      [[ -e "${ports[0]}" ]] || { echo "No /dev/cu.usbmodem* found; is the board connected?" >&2; exit 1; }
      [[ ${#ports[@]} -eq 1 ]] || { echo "Several ports: ${ports[*]} - use --port" >&2; exit 1; }
      port="${ports[0]}"
    fi
    if [[ $erase -eq 1 ]]; then
      echo "==> Erase flash on $port"
      python3 -m esptool -p "$port" erase_flash
    fi
    echo "==> Flash $port"
    # chip type is detected, so this also works for the C6
    python3 -m esptool -p "$port" -b "$BAUD" write_flash 0x0 "$LOCAL_OUT/$name.factory.bin"
    mark_uploaded
    echo "==> Done. Log over USB: python3 -m serial.tools.miniterm --raw --exit-char 24 $port 115200"
    ;;
esac
