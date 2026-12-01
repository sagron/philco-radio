#!/usr/bin/env bash
# Updates the voice service's code (cloud/lambda) and nothing else: no settings, secrets, links or
# permissions change. Run from AWS CloudShell in a clone of this repo:
#
#   git clone https://github.com/sagron/philco-radio.git ~/shantyman     (once)
#   cd ~/shantyman && git pull && bash cloud/update-voice.sh             (each update)
#
# (cloud/deploy.sh is for setting the service up; run in a fresh clone it would make new secrets,
# which signs everyone out. This script never touches them.)
set -euo pipefail
# The function lives in N. Virginia (where Alexa calls it), whatever region CloudShell opened in
# (CloudShell sets AWS_REGION to the console's region). VOICE_REGION picks another.
FN=${FN:-shantyman-voice} REGION=${VOICE_REGION:-us-east-1}
cd "$(dirname "$0")/lambda"
command -v zip >/dev/null || { echo "zip is missing"; exit 1; }
aws lambda get-function --region "$REGION" --function-name "$FN" --query Configuration.FunctionName --output text >/dev/null \
  || { echo "No function $FN in $REGION (signed in to the right AWS account?)"; exit 1; }
ZIP=$(mktemp -d)/voice.zip
zip -q -r "$ZIP" ./*.mjs package.json
echo "Updating $FN in $REGION from $(git rev-parse --short HEAD 2>/dev/null || echo 'this folder')…"
aws lambda update-function-code --region "$REGION" --function-name "$FN" --zip-file "fileb://$ZIP" --query CodeSha256 --output text >/dev/null
aws lambda wait function-updated --region "$REGION" --function-name "$FN"
rm -f "$ZIP"
echo "Done. Say \"Alexa, discover devices\" and \"Hey Google, sync my devices\" if devices or names changed."
