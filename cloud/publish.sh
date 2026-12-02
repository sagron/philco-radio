#!/usr/bin/env bash
# Publishes everything from this clone in one go, from AWS CloudShell:
#   1. the voice service's code on AWS (cloud/update-voice.sh): Alexa, Google, the sign-in page
#      and Find My Radio, which need live data and secrets, so they run there
#   2. shantyman.app on Cloudflare (cloud/cf-setup.sh): the homepage, The Screen, Make It Yours,
#      the Virtual Room, the privacy notice, the icons and the firewall rules, then a protection
#      check (asks for the Cloudflare setup token)
#
#   cd ~/shantyman && git pull && bash cloud/publish.sh
#   bash cloud/publish.sh --skip-firewall    options after it go to cf-setup.sh
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
printf '\n\033[1m1/2  Voice service (AWS)\033[0m\n'
bash "$here/update-voice.sh"
printf '\n\033[1m2/2  shantyman.app (Cloudflare)\033[0m\n'
bash "$here/cf-setup.sh" "$@"
