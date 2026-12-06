#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Updates this xgs126-armada-pfsense checkout from GitHub (fast-forward only), reports what
# changed, download speed and whether a reboot is recommended, and reruns ./install.sh only
# if install-relevant files changed in the pulled commits.
#   repo-update.sh           pull + install if required
#   repo-update.sh --check   report only, no pull, no install
# install.sh needs root; the pull itself does not. Run the whole thing as root (this is
# what the status page's "Pull & install updates" button does) so both steps succeed.
set -eu
GIT=/usr/local/bin/git
TOP=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$TOP"

[ -x "$GIT" ] || GIT=$(command -v git || true)
[ -n "$GIT" ] && [ -x "$GIT" ] || { echo "xgs-repo-update: git not found (pkg install git)"; exit 1; }
[ -d .git ] || { echo "xgs-repo-update: $TOP is not a git checkout"; exit 1; }

ver() { "$GIT" describe --tags --always --dirty 2>/dev/null || "$GIT" rev-parse --short HEAD; }

before=$("$GIT" rev-parse HEAD)
before_ver=$(ver)
echo "xgs-repo-update: current $before_ver"

t0=$(date +%s)
fetch_log=$("$GIT" fetch --progress origin 2>&1) || { echo "$fetch_log"; echo "xgs-repo-update: fetch failed"; exit 1; }
t1=$(date +%s)
dt=$((t1 - t0))
[ "$dt" -gt 0 ] || dt=1

# Pull the "NNN.NN KiB/s" (or MiB/s) token out of git's own progress line, normalized to KiB/s.
# grep -oE + awk only (no gawk match() extension), portable to FreeBSD/BSD awk and busybox awk.
speed_line=$(printf '%s\n' "$fetch_log" | grep -E 'Receiving objects' | tail -n 1)
speed_kibps=0
if [ -n "$speed_line" ]; then
	echo "xgs-repo-update: fetch: $speed_line (${dt}s elapsed)"
	tok=$(printf '%s\n' "$speed_line" | grep -oE '[0-9]+(\.[0-9]+)? (K|M)iB/s' | tail -n 1)
	if [ -n "$tok" ]; then
		num=$(printf '%s\n' "$tok" | awk '{print $1}')
		unit=$(printf '%s\n' "$tok" | sed -E 's/.*([KM])iB\/s/\1/')
		speed_kibps=$(awk -v n="$num" -v u="$unit" 'BEGIN { if (u == "M") printf "%.2f", n * 1024; else printf "%.2f", n }')
	fi
else
	echo "xgs-repo-update: fetch: nothing new to receive (${dt}s elapsed)"
fi
echo "xgs-repo-update: speed_kibps=$speed_kibps"

behind=$("$GIT" rev-list --count 'HEAD..@{u}' 2>/dev/null || echo 0)

if [ "${1:-}" = "--check" ]; then
	if [ "$behind" -gt 0 ]; then
		echo "xgs-repo-update: $behind commit(s) behind origin"
		echo "xgs-repo-update: changed files:"
		"$GIT" diff --stat 'HEAD..@{u}'
	else
		echo "xgs-repo-update: up to date"
	fi
	exit 0
fi

if [ "$behind" -eq 0 ]; then
	echo "xgs-repo-update: up to date, nothing to pull"
	exit 0
fi

if ! merge_log=$("$GIT" merge --ff-only '@{u}' 2>&1); then
	echo "$merge_log"
	echo "xgs-repo-update: UPDATE BLOCKED - files in $TOP differ from the published project,"
	echo "xgs-repo-update: and git will not overwrite them. Changed or added by hand:"
	"$GIT" status --short | sed 's/^/  /'
	echo "xgs-repo-update: to set them aside (they are kept, see 'git stash list') and update:"
	echo "  cd $TOP"
	echo "  $GIT stash push -u -m before-update"
	echo "  /bin/sh ./repo-update.sh"
	exit 1
fi
after=$("$GIT" rev-parse HEAD)
after_ver=$(ver)
echo "xgs-repo-update: pulled $before_ver -> $after_ver ($behind commit(s))"

changed=$("$GIT" diff --name-only "$before" "$after")
echo "xgs-repo-update: files changed:"
echo "$changed" | sed 's/^/  /'
echo "xgs-repo-update: diffstat:"
"$GIT" diff --shortstat "$before" "$after" | sed 's/^/  /'

install_relevant=0
reboot_relevant=0
if printf '%s\n' "$changed" | grep -Eq '^(driver/)'; then
	reboot_relevant=1
fi
if printf '%s\n' "$changed" | grep -Eq '^(driver/|lan_bridge/|repo_update/|npu-status-testing/|install\.sh)'; then
	install_relevant=1
fi

if [ "$install_relevant" -eq 1 ]; then
	echo "xgs-repo-update: install-relevant files changed, running install.sh"
	if [ "$(id -u)" -eq 0 ]; then
		./install.sh
	else
		echo "xgs-repo-update: need root to run install.sh (re-run as root)"
		exit 1
	fi
else
	echo "xgs-repo-update: no install-relevant changes, nothing to reinstall"
fi

if [ "$reboot_relevant" -eq 1 ]; then
	echo "xgs-repo-update: REBOOT_RECOMMENDED=1 (driver/module files changed; the new module starts at the next full power-off and on)"
else
	echo "xgs-repo-update: REBOOT_RECOMMENDED=0 (only scripts, pages or docs changed, no reboot required)"
fi
