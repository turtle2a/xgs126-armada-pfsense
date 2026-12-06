#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
# Updates this xgs126-armada-pfsense checkout from GitHub (fast-forward only), reports what
# changed, download speed and whether a reboot is recommended, and reruns ./install.sh only
# if install-relevant files changed in the pulled commits.
#   repo-update.sh           pull + install if required
#   repo-update.sh --check   report only, no pull, no install
#   repo-update.sh --force   first set aside every file changed or added by hand (git stash,
#                            nothing is deleted), then pull and install. For a folder that
#                            refuses to update.
# install.sh needs root; the pull itself does not. Run the whole thing as root (this is
# what the status page's "Pull & install updates" button does) so both steps succeed.
set -eu
GIT=/usr/local/bin/git
# Run from a copy: the update may replace this file while it is running.
if [ -z "${XGS_UPD_TOP:-}" ]; then
	XGS_UPD_TOP=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
	XGS_UPD_COPY=$(mktemp /tmp/xgs-repo-update.XXXXXX) && cp "$0" "$XGS_UPD_COPY" &&
		export XGS_UPD_TOP XGS_UPD_COPY && exec /bin/sh "$XGS_UPD_COPY" "$@"
fi
[ -n "${XGS_UPD_COPY:-}" ] && trap 'rm -f "$XGS_UPD_COPY"' EXIT
TOP=$XGS_UPD_TOP
cd "$TOP"

CHECK=0
FORCE=0
for a in "$@"; do
	case "$a" in
	--check) CHECK=1 ;;
	--force) FORCE=1 ;;
	*) echo "usage: repo-update.sh [--check|--force]"; exit 2 ;;
	esac
done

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

if [ "$CHECK" -eq 1 ]; then
	if [ "$behind" -gt 0 ]; then
		echo "xgs-repo-update: $behind commit(s) behind origin"
		echo "xgs-repo-update: changed files:"
		"$GIT" diff --stat 'HEAD..@{u}'
	else
		echo "xgs-repo-update: up to date"
	fi
	exit 0
fi

stashed=0
if [ "$FORCE" -eq 1 ] && [ -n "$("$GIT" status --porcelain)" ]; then
	echo "xgs-repo-update: FORCE - setting aside the files changed or added by hand:"
	"$GIT" status --short | sed 's/^/  /'
	"$GIT" stash push -u -m "before-update $(date +%Y%m%d-%H%M%S)" >/dev/null ||
		{ echo "xgs-repo-update: could not set them aside; nothing was changed"; exit 1; }
	stashed=1
	echo "xgs-repo-update: they are kept in the stash. List: $GIT -C $TOP stash list"
	echo "xgs-repo-update: to get them back later: $GIT -C $TOP stash pop"
fi

if [ "$behind" -eq 0 ]; then
	if [ "$stashed" -eq 1 ]; then
		echo "xgs-repo-update: no newer release; the project files are as published again, running install.sh"
		if [ "$(id -u)" -eq 0 ]; then ./install.sh; else echo "xgs-repo-update: need root to run install.sh (re-run as root)"; exit 1; fi
		echo "xgs-repo-update: REBOOT_RECOMMENDED=0 (no newer release)"
	else
		echo "xgs-repo-update: up to date, nothing to pull"
	fi
	exit 0
fi

if ! merge_log=$("$GIT" merge --ff-only '@{u}' 2>&1); then
	echo "$merge_log"
	echo "xgs-repo-update: UPDATE BLOCKED - files in $TOP differ from the published project,"
	echo "xgs-repo-update: and git will not overwrite them. Changed or added by hand:"
	"$GIT" status --short | sed 's/^/  /'
	if [ "$FORCE" -eq 1 ]; then
		keep="before-update-$(date +%Y%m%d-%H%M%S)"
		"$GIT" branch "$keep" >/dev/null 2>&1
		"$GIT" reset --hard '@{u}' >/dev/null ||
			{ echo "xgs-repo-update: FORCE could not move to the published release; nothing more was changed"; exit 1; }
		echo "xgs-repo-update: FORCE - this folder had its own commits; they are kept as branch $keep"
	else
		echo "xgs-repo-update: to set them aside (nothing is deleted) and update, either press"
		echo "xgs-repo-update: Force update on the Updates page, or run:"
		echo "  /bin/sh $TOP/repo-update.sh --force"
		exit 1
	fi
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
