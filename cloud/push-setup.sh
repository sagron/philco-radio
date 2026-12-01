#!/usr/bin/env bash
# Alexa skill access and live updates to Alexa and Google (cloud/lambda/push.mjs). Run in AWS
# CloudShell, us-east-1:
#   bash push-setup.sh            set up (asks for the skill ID and each assistant's credentials;
#                                 Enter skips any of them, so it can be run again later)
#   bash push-setup.sh --remove   undo everything this script did
# If ~/shantyman-voice.zip is there, the function's code is updated first.
#
# What it does: an AWS IoT rule that hands each radio's shadow change to the voice function;
# permission for IoT to call it; the credentials kept in AWS's encrypted settings
# (/shantyman/alexa-events, /shantyman/google-homegraph); and two switches on the function
# (ALEXA_PROACTIVE, GOOGLE_REPORT_STATE) so Alexa and Google expect the updates.
set -euo pipefail
FN=${FN:-shantyman-voice}
REGION=${REGION:-us-east-1}
RULE=shantyman_push
say() { printf '\n\033[1m%s\033[0m\n' "$*"; }
die() { printf '\n\033[31m%s\033[0m\n' "$*"; exit 1; }
command -v jq >/dev/null || die "jq is missing"

ACCOUNT=$(aws sts get-caller-identity --query Account --output text)
FN_ARN=$(aws lambda get-function --region "$REGION" --function-name "$FN" --query Configuration.FunctionArn --output text) || die "No function $FN in $REGION."
aws lambda get-function-configuration --region "$REGION" --function-name "$FN" --query Environment > /tmp/push-env.json
IOT_REGION=$(jq -r '.Variables.IOT_REGION // empty' /tmp/push-env.json); IOT_REGION=${IOT_REGION:-$REGION}
SSM_REGION=$(jq -r '.Variables.CODES_REGION // empty' /tmp/push-env.json); SSM_REGION=${SSM_REGION:-$REGION}
[[ "$IOT_REGION" == "$REGION" ]] || die "The radios' IoT connection is in $IOT_REGION, the function in $REGION; an IoT rule can only call a function in its own region."

set_flags() {  # name=value … ; empty value removes it
  aws lambda wait function-updated --region "$REGION" --function-name "$FN"
  aws lambda get-function-configuration --region "$REGION" --function-name "$FN" --query Environment > /tmp/push-env.json
  local f='.Variables'
  for kv in "$@"; do k=${kv%%=*}; v=${kv#*=}
    if [[ -n "$v" ]]; then f="$f + {\"$k\": \"$v\"}"; else f="($f | del(.$k))"; fi
  done
  jq "{Variables: ($f)}" /tmp/push-env.json > /tmp/push-env2.json
  aws lambda update-function-configuration --region "$REGION" --function-name "$FN" --environment file:///tmp/push-env2.json --query LastModified --output text >/dev/null
  rm -f /tmp/push-env.json /tmp/push-env2.json
}

if [[ "${1:-}" == "--remove" ]]; then
  say "Removing live updates"
  aws iot delete-topic-rule --region "$REGION" --rule-name "$RULE" 2>/dev/null && echo "  rule removed" || echo "  no rule"
  aws lambda remove-permission --region "$REGION" --function-name "$FN" --statement-id iot-push 2>/dev/null && echo "  permission removed" || true
  echo "  (the Alexa skill's permission stays; remove it with: aws lambda remove-permission --function-name $FN --statement-id alexa-skill)"
  for p in /shantyman/alexa-events /shantyman/google-homegraph; do
    aws ssm delete-parameter --region "$SSM_REGION" --name "$p" 2>/dev/null && echo "  $p removed" || true
  done
  set_flags ALEXA_PROACTIVE= GOOGLE_REPORT_STATE=
  say "Done. Alexa and Google go back to asking the radio when they need its state."
  exit 0
fi

if [[ -f "$HOME/shantyman-voice.zip" ]]; then
  say "Updating the voice service code (~/shantyman-voice.zip)"
  aws lambda update-function-code --region "$REGION" --function-name "$FN" --zip-file "fileb://$HOME/shantyman-voice.zip" --query CodeSha256 --output text
fi

say "Alexa skill (Enter to skip if it's already allowed or not made yet)"
echo "In the Alexa developer console, the Skill ID is at the top of your skill's page (amzn1.ask.skill.…)."
read -rp "Skill ID: " SKILL
SKILL=$(printf '%s' "$SKILL" | tr -d '[:space:]')
if [[ -n "$SKILL" ]]; then
  [[ "$SKILL" == amzn1.ask.skill.* ]] || die "That doesn't look like a Skill ID."
  aws lambda remove-permission --region "$REGION" --function-name "$FN" --statement-id alexa-skill >/dev/null 2>&1 || true
  aws lambda add-permission --region "$REGION" --function-name "$FN" --statement-id alexa-skill --action lambda:InvokeFunction \
    --principal alexa-connectedhome.amazon.com --event-source-token "$SKILL" >/dev/null
  echo "  allowed. Now paste this as the skill's Default endpoint: $FN_ARN"
fi

say "IoT rule: each radio's shadow change → $FN"
SQL="SELECT topic(3) AS thing, previous.state.reported AS before, current.state.reported AS after, 'shadow' AS shantymanEvent FROM '\$aws/things/+/shadow/update/documents' WHERE startswith(topic(3), 'shantyman-')"
PAYLOAD=$(jq -n --arg sql "$SQL" --arg arn "$FN_ARN" '{sql: $sql, awsIotSqlVersion: "2016-03-23", ruleDisabled: false, actions: [{lambda: {functionArn: $arn}}]}')
if aws iot get-topic-rule --region "$REGION" --rule-name "$RULE" >/dev/null 2>&1; then
  aws iot replace-topic-rule --region "$REGION" --rule-name "$RULE" --topic-rule-payload "$PAYLOAD"
else
  aws iot create-topic-rule --region "$REGION" --rule-name "$RULE" --topic-rule-payload "$PAYLOAD"
fi
aws lambda remove-permission --region "$REGION" --function-name "$FN" --statement-id iot-push >/dev/null 2>&1 || true
aws lambda add-permission --region "$REGION" --function-name "$FN" --statement-id iot-push --action lambda:InvokeFunction \
  --principal iot.amazonaws.com --source-arn "arn:aws:iot:$REGION:$ACCOUNT:rule/$RULE" --source-account "$ACCOUNT" >/dev/null
echo "  done"

FLAGS=()
say "Alexa (skip with Enter if Send Alexa Events isn't on yet)"
echo "In the Alexa developer console: your skill › Permissions › turn on Send Alexa Events."
echo "It then shows an Alexa Skill Messaging client ID and secret."
read -rp "Alexa Skill Messaging client ID: " AID
if [[ -n "$AID" ]]; then
  read -rsp "Alexa Skill Messaging client secret (not shown): " ASEC; echo
  ASEC=$(printf '%s' "$ASEC" | tr -d '[:space:]'); AID=$(printf '%s' "$AID" | tr -d '[:space:]')
  [[ -n "$ASEC" ]] || die "No secret."
  aws ssm put-parameter --region "$SSM_REGION" --name /shantyman/alexa-events --type SecureString --overwrite \
    --value "$(jq -nc --arg i "$AID" --arg s "$ASEC" '{clientId: $i, clientSecret: $s}')" >/dev/null
  unset ASEC
  FLAGS+=(ALEXA_PROACTIVE=1)
  echo "  stored. Existing Alexa links need linking again (disable and enable the skill) to start getting updates."
fi

say "Google (skip with Enter if you haven't made the key yet)"
echo "Upload the service account key file to CloudShell first (Actions › Upload file)."
read -rp "Path to the key file (e.g. ~/homegraph-key.json): " GK
GK=${GK/#\~/$HOME}
if [[ -n "$GK" ]]; then
  [[ -f "$GK" ]] || die "No file at $GK."
  jq -e '.private_key and .client_email' "$GK" >/dev/null || die "That isn't a service account key file."
  aws ssm put-parameter --region "$SSM_REGION" --name /shantyman/google-homegraph --type SecureString --overwrite \
    --value "$(jq -c '{client_email, private_key}' "$GK")" >/dev/null
  shred -u "$GK" 2>/dev/null || rm -f "$GK"
  FLAGS+=(GOOGLE_REPORT_STATE=1)
  echo "  stored, and the key file deleted from CloudShell. Say \"Hey Google, sync my devices\" once."
fi

if ((${#FLAGS[@]})); then set_flags "${FLAGS[@]}"; fi
say "Done."
echo "Undo any time: bash push-setup.sh --remove"
