#!/bin/sh
set -eu
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
javac --release 17 -d "$out" app/src/main/java/org/fastota/client/Protocol.java tests/ProtocolTest.java
java -cp "$out" org.fastota.client.ProtocolTest
