#!/bin/sh
## make-tarball.sh: build the haikuwebkit2 source tarball.
##
## Copyright 2026, Dru Satori @ Druware Software Designs.
## All rights reserved. Distributed under the terms of the MIT License.
##
## Usage: tools/make-tarball.sh <haikuwebkit clone> <output .tar.gz> [rev]
##
## Writes a git archive of the WebKit directories the haikuwebkit2 recipe
## builds from, at the pinned revision, under the prefix haikuwebkit/, and
## prints its size and sha256 for the recipe's CHECKSUM_SHA256. The output
## is reproducible for a given revision with git's built-in gzip (git 2.38
## or later).
##
## Never commit the tarball; it is uploaded as a release asset.

set -eu

if [ $# -lt 2 ] || [ $# -gt 3 ]; then
	echo "usage: $0 <haikuwebkit clone> <output .tar.gz> [rev]" >&2
	exit 2
fi

clone=$1
out=$2
rev=${3:-90e4d4e60b5dd8b3161e8f16e6c827a05b261ead}

case $out in
	/*) ;;
	*) out=$(pwd)/$out ;;
esac

# Pin git's defaults (built-in gzip, umask 0002) so a user's git config
# cannot change the bytes.
git -C "$clone" -c tar.umask=0002 -c tar.tar.gz.command="git archive gzip" \
	archive --format=tar.gz --prefix=haikuwebkit/ -o "$out" "$rev" \
	CMakeLists.txt Configurations README.markdown Source Tools

size=$(wc -c < "$out" | tr -d ' ')
if command -v sha256sum >/dev/null 2>&1; then
	sum=$(sha256sum "$out" | cut -d' ' -f1)
else
	sum=$(shasum -a 256 "$out" | cut -d' ' -f1)
fi

echo "file:   $out"
echo "rev:    $rev"
echo "size:   $size bytes"
echo "sha256: $sum"
