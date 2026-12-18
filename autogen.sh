#!/bin/sh
set -e

if command -v mate-autogen >/dev/null 2>&1; then
	echo "Running MATE Developer Tools..."
	exec mate-autogen "$@"
else
	echo "mate-autogen not found, falling back to autoreconf..."
	autoreconf -fiv
	if [ -z "$NOCONFIGURE" ]; then
		exec ./configure "$@"
	fi
fi
