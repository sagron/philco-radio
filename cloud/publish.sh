#!/usr/bin/env bash
# Publishes everything from this clone in one go, from AWS CloudShell:
#   1. the voice service's code on AWS (cloud/update-voice.sh): Alexa, Google, the sign-in page
#      and Find My Radio, which need live data and secrets, so they run there
#   2. shantyman.app on Cloudflare (cloud/cf-setup.sh): the homepage, The Screen, Make It Yours,
#      the Virtual Room, the privacy notice, the icons and the firewall rules, then a protection
#      check (asks for the Cloudflare setup token)
#   3. the alerts and monthly budget (cloud/alerts-setup.sh): asks for an email and budget the first
#      time, then reuses them
#
#   cd ~/shantyman && git pull && bash cloud/publish.sh
#   bash cloud/publish.sh --skip-firewall    other options go to cf-setup.sh
#   bash cloud/publish.sh --skip-alerts      leave the alerts alone
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
ALERTS=1 CF_ARGS=()
for a in "$@"; do [[ "$a" == --skip-alerts ]] && ALERTS=0 || CF_ARGS+=("$a"); done
printf '\n\033[1m1/3  Voice service (AWS)\033[0m\n'
bash "$here/update-voice.sh"
printf '\n\033[1m2/3  shantyman.app (Cloudflare)\033[0m\n'
bash "$here/cf-setup.sh" "${CF_ARGS[@]}"
printf '\n\033[1m3/3  Alerts and budget (AWS)\033[0m\n'
if (( ALERTS )); then
  bash "$here/alerts-setup.sh" || printf '\033[31mThe alerts step failed (above); everything else is published.\033[0m\n'
else echo "  skipped (--skip-alerts)"; fi
