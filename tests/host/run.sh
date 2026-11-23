#!/bin/sh
# Builds and runs the host tests (test.cpp and motors_test.cpp) with g++. Needs g++ (C++17) and python3, which checks the JSON.
set -e
here=$(cd "$(dirname "$0")" && pwd)
sketch="$here/../../sketchbook/Scout32MX1508"
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT
# app_server.cpp without startCameraServer(), which needs the real web server
awk '/^\/\/ Finally, if all is well/ {skip = 1} /^\/\/ Failsafe, called from loop\(\)/ {skip = 0} !skip' \
    "$sketch/app_server.cpp" > "$build/app_server_part.cpp"
grep -q "^void checkFailsafe" "$build/app_server_part.cpp" || { echo "Couldn't cut app_server.cpp, see run.sh"; exit 1; }
# web_files.h next to it. Not the sketch folder itself, so its ota_password.h, if any, is left out: the tests use
# their own update password.
cp "$sketch/web_files.h" "$build/"
g++ -std=c++17 -DOTA_PASSWORD='"s3cret-pw"' -I"$here/stubs" -I"$build" "$here/test.cpp" -o "$build/test"
"$build/test"
# motors.cpp on its own
g++ -std=c++17 -I"$here/stubs" "$here/motors_test.cpp" "$sketch/motors.cpp" -o "$build/motors_test"
"$build/motors_test"
