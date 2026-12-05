#!/usr/bin/env bash
# A stand-in for Spectacle in tests: writes a noisy 2560x1440 "desktop" to $1
# (noise, so the image is as large as a real screenshot). Needs ImageMagick.
#
#   PLASMALLM_SCREENSHOT_COMMAND="$PWD/tests/fake_screenshot.sh %f"
#
# tests/headless.sh sets this up.
exec magick -size 2560x1440 plasma:steelblue-navy "$1"
