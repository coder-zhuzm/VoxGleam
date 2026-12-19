#!/bin/sh
set -eu
umask 077
scratch=$(mktemp -d "${TMPDIR:-/tmp}/voxgleam-timeline.XXXXXXXX")
trap 'rm -rf -- "$scratch"' EXIT
"$1" "$scratch"
