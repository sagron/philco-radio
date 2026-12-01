#!/usr/bin/env bash
# Publishes everything from this clone in one go, from AWS CloudShell:
#   1. the voice service's code on AWS (cloud/update-voice.sh): Alexa, Google, the sign-in page
#      and Find My Radio, which need live data and secrets, so they run there
#   2. shantyman.app on Cloudflare (cloud/cf-setup.sh): the homepage, The Screen, Build It In,
#      the Virtual Room, the privacy notice and the icons (asks for a temporary Cloudflare token)
#
#   cd ~/shantyman && git pull && bash cloud/publish.sh
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
printf '\n\033[1m1/2  Voice service (AWS)\033[0m\n'
bash "$here/update-voice.sh"
printf '\n\033[1m2/2  shantyman.app (Cloudflare)\033[0m\n'
bash "$here/cf-setup.sh" "$@"
