#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
swiftc Sources/FastOTAKit/Protocol.swift Tests/FastOTATests/ProtocolTests.swift Check.swift -o "$tmp/protocol-check"
"$tmp/protocol-check"
plutil -lint Info.plist FastOTA.xcodeproj/project.pbxproj
xmllint --noout FastOTA.xcodeproj/xcshareddata/xcschemes/FastOTA.xcscheme
