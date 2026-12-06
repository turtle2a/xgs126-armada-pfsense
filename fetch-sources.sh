#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
#
# Download the kernel source tree needed to build the driver and keep only its
# sys/ folder. The last line printed is SYSDIR=<path>, for driver/install.sh.
#
# Usage: sh fetch-sources.sh [ref]
#   ref   branch, tag or commit of the source repository. Without it, the
#         RELENG_x_y_z name in `uname -v` is used.
# Settings (environment):
#   REPO  GitHub repository, default pfsense/FreeBSD-src (public branches
#         RELENG_2_2 to RELENG_2_7_2 and devel-main). For a FreeBSD 15 based
#         pfSense CE kernel use REPO=freebsd/freebsd-src with releng/15.x,
#         stable/15, or the commit shown by `uname -v`.
#   DST   where to put the tree, default src/<repo>-<ref> beside this script.
# The sources must be those of the running kernel: compare with `uname -v`.
set -eu

say() { echo "fetch-sources: $*"; }
die() { echo "fetch-sources: $*" >&2; exit 1; }

repo=${REPO:-pfsense/FreeBSD-src}
kernel=$(uname -v)

ref=${1:-}
if [ -z "$ref" ]; then
	for word in $kernel; do
		case $word in
		RELENG_[0-9]*) ref=$(echo "$word" | sed 's/[^A-Z0-9_].*$//'); break ;;
		esac
	done
fi
[ -n "$ref" ] || die "cannot tell the source branch from '$kernel'; give it: [REPO=freebsd/freebsd-src] sh fetch-sources.sh <ref>"

top=$(cd "$(dirname "$0")" && pwd)
dest=${DST:-$top/src/$(echo "$repo-$ref" | sed 's,/,-,g')}
marker=sys/sys/param.h

if [ -f "$dest/$marker" ]; then
	say "sources for $ref are already in $dest"
	echo "SYSDIR=$dest/sys"
	exit 0
fi

url=https://codeload.github.com/$repo/tar.gz/$ref
work=$dest.tmp.$$
archive=$work/tree.tar.gz
cleanup() { rm -rf "$work"; }
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
mkdir -p "$work/tree"

say "running kernel: $kernel"
say "downloading $repo at $ref (only sys/ is kept)"
if command -v fetch >/dev/null 2>&1; then
	fetch -q -o "$archive" "$url" || die "download failed: $url"
else
	curl -fsSL -o "$archive" "$url" || die "download failed: $url"
fi

# the archive holds one top folder; take sys/ from inside it
tar -xzf "$archive" -C "$work/tree" --strip-components=1 '*/sys/*' ||
	die "could not unpack sys/ from the archive"
[ -f "$work/tree/$marker" ] || die "no $marker in the archive: is '$ref' the right branch or commit?"

mkdir -p "$(dirname "$dest")"
rm -rf "$dest"
mv "$work/tree" "$dest"
say "sources are in $dest"
echo "SYSDIR=$dest/sys"
