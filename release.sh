#!/usr/bin/env bash
# Builds the two installers for a release: ./release.sh v0.6.0-preview.4
set -euo pipefail
export TMPDIR=/var/tmp CGO_ENABLED=0 GOARCH=amd64
cd "$(dirname "$0")"
version=${1:?usage: ./release.sh <tag>}
tests/check.sh
tests/install.sh
rm -rf dist && mkdir dist
flags=(-trimpath -buildvcs=false -ldflags="-s -w -X main.version=$version")
GOOS=windows go build "${flags[@]}" -o dist/Install-LeonidaPC.exe .
GOOS=linux go build "${flags[@]}" -o dist/install-leonidapc-linux .
ls -l dist
